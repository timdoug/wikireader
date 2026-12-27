// SPDX-License-Identifier: GPL-2.0-only
/* WikiReader userspace framebuffer terminal. */
#define _GNU_SOURCE	/* pipe2, accept4 */
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <linux/input.h>
#include <locale.h>
#include <time.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>

#include "wr-drm.h"
#include "wr-keymap.h"
#include "wr-panel.h"

#define PANEL_COLUMNS	(LCD_WIDTH / FONT_WIDTH)
/*
 * The text covers the rows above the soft keyboard of wr-keyboard. On a
 * board with a keyboard of keys, the OneChipBook-12, the text covers the
 * whole panel.
 */
#define SHORT_TEXT_ROWS	(KEYBOARD_Y / FONT_HEIGHT)
#define PANEL_TEXT_ROWS	(LCD_HEIGHT / FONT_HEIGHT)
#define MAX_TEXT_ROWS	(768 / (2 * FONT_HEIGHT))
#define TEXT_HEIGHT	(text_rows * FONT_HEIGHT)
static unsigned int text_rows = SHORT_TEXT_ROWS;
static unsigned int text_columns = PANEL_COLUMNS;
static unsigned int text_stride = LCD_STRIDE;
static uint8_t *surface = framebuffer;

#define OUTPUT_BATCH_BYTES	256
#define OUTPUT_QUIET_MS		8
#define SCROLL_FRAME_MS		16

/*
 * The terminal is the Linux console as TERM=linux describes it to curses
 * programs: cursor addressing and movement, insertion and deletion of
 * characters and lines, a scrolling region, reverse video, saving and
 * reporting the cursor.  Colours and the other renditions are accepted and
 * ignored, since the panel has one bit a pixel.
 */
#define ATTR_REVERSE	1
#define MAX_PARAMETERS	8

enum {
	ESCAPE_NONE,
	ESCAPE_START,
	ESCAPE_CSI,
	ESCAPE_SKIP,
	ESCAPE_OSC,
};

/* Zero marks the trailing column of a wide character, never a printable NUL.
 * Two combining marks fit the small bitmap cell; further marks are ignored.
 */
#define COMBINING_MARKS 2
struct text_cell {
	uint32_t codepoint;
	uint32_t marks[COMBINING_MARKS];
};
static struct text_cell cell_storage[PANEL_TEXT_ROWS][PANEL_COLUMNS];
static unsigned char attr_storage[PANEL_TEXT_ROWS][PANEL_COLUMNS];
/* Scrolling rotates row pointers, keeping the Unicode cells and their marks
 * in place. Only the recycled rows need clearing. */
static struct text_cell *cells[MAX_TEXT_ROWS];
static unsigned char *attrs[MAX_TEXT_ROWS];
static uint32_t utf8_value;
static unsigned int utf8_remaining;
static unsigned char utf8_lower = 0x80, utf8_upper = 0xbf;
static int cp437_mode;
static int g1_selected;
static int dec_graphics[2];
static int charset_slot;
static unsigned int cursor_x;
static unsigned int cursor_y;
static int wrap_pending;
static unsigned char rendition;
static unsigned int scroll_top;
static unsigned int scroll_bottom = SHORT_TEXT_ROWS - 1;
static unsigned int saved_x;
static unsigned int saved_y;
static unsigned char saved_rendition;
static int cursor_visible = 1;
static int cursor_drawn;
static unsigned int drawn_x;
static unsigned int drawn_y;
static unsigned int escape_state;
static unsigned int parameters[MAX_PARAMETERS];
static unsigned int parameter_count;
static int private_mode;
static int terminal_fd = -1;	/* the PTY master, for replies */
static unsigned int dirty_text_first = MAX_TEXT_ROWS;
static unsigned int dirty_text_last;
static struct wr_drm drm;
static int panel_listen = -1;	/* the socket wr-keyboard connects to */
static int panel_client = -1;
static int panel_blanked;
static int log_fd;
/*
 * The panel belongs to whichever program holds the foreground VT.  The
 * console holds VT 1 in process mode, so the kernel asks it before
 * switching away: while another VT has the panel (an X server, say) the
 * console draws only into its own copy, drops touches and keys, and stops
 * its blank and suspend timers; when the VT comes back it repaints.
 */
static int vt_fd = -1;
static int vt_pipe[2] = { -1, -1 };
static int vt_away;
/*
 * Key delivery.  No VT carries a terminal, so this program is the shell's
 * keyboard driver: everything that arrives on a keyboard-shaped evdev node
 * -- wr-keyboard's soft keyboard, the front buttons, anything added later,
 * which inotify on /dev/input reports -- is turned into bytes for the PTY.
 */
#define MAX_KEYBOARDS		8
static int keyboard_fds[MAX_KEYBOARDS];
static unsigned int keyboard_numbers[MAX_KEYBOARDS];
static unsigned int keyboard_count;
static int inotify_fd = -1;
static int shift_down;
static int control_down;
static int alt_down;
static int caps_lock;
static int keyboard_reported;
static int button_reported;
static unsigned int scrolls_pending;
/*
 * Pacing keeps a burst of output readable, but it must never sit between a
 * key and the first thing that key produced: that delay is the latency the
 * user feels.  The first frame after input is painted immediately and only
 * the continuation of the same burst is paced.
 */
static int burst_painted;

static void log_text(const char *text)
{
	size_t length = strlen(text);

	while (length) {
		ssize_t written = write(log_fd, text, length);

		if (written <= 0)
			return;
		text += written;
		length -= written;
	}
}

/*
 * The kernel's uptime once the prompt is up, into the kernel log: the
 * launcher's bootlog.txt (with bootlog.on on the card) has Grifo's part of
 * a boot, from the tap to the kernel starting, and this the rest.
 */
static void note_ready(void)
{
	char uptime[32], line[96];
	ssize_t length = -1;
	int fd = open("/proc/uptime", O_RDONLY | O_CLOEXEC);

	if (fd >= 0) {
		length = read(fd, uptime, sizeof(uptime) - 1);
		close(fd);
	}
	if (length <= 0)
		return;
	uptime[length] = '\0';
	uptime[strcspn(uptime, " ")] = '\0';
	snprintf(line, sizeof(line),
		 "C33 console: prompt up %s s after the kernel started\n", uptime);
	fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		length = write(fd, line, strlen(line));
		close(fd);
	}
}

/* The native console paints the same 6x8 glyphs, then doubles each
 * dimension on the way to the D1 mapping. Only the changed rows expand.
 * The physical panel keeps its small static buffers and soft keyboard. */
static int configure_console(void)
{
	struct text_cell *storage;
	unsigned char *attributes;

	if (drm.width == LCD_WIDTH && drm.height == LCD_HEIGHT)
		return drm.pitch >= LCD_STRIDE;
	if (!((drm.width == 1024 && drm.height == 768) ||
	      (drm.width == 800 && drm.height == 600)) || drm.pitch < drm.width / 8)
		return 0;
	text_rows = drm.height / (2 * FONT_HEIGHT);
	text_columns = drm.width / (2 * FONT_WIDTH);
	text_stride = drm.width / 16;
	surface = calloc(drm.height / 2, text_stride);
	storage = calloc(text_rows * text_columns, sizeof(*storage));
	attributes = calloc(text_rows, text_columns);
	if (!surface || !storage || !attributes)
		return 0;
	for (unsigned int row = 0; row < text_rows; row++) {
		cells[row] = storage + row * text_columns;
		attrs[row] = attributes + row * text_columns;
	}
	return 1;
}

static void clear_text_rows(unsigned int first, unsigned int count)
{
	memset(surface + first * text_stride, 0, count * text_stride);
}

static void write_rows(unsigned int first, unsigned int count)
{
	static const uint8_t twice[16] = {
		0, 3, 12, 15, 48, 51, 60, 63, 192, 195, 204, 207, 240, 243, 252, 255,
	};
	unsigned int height = surface == framebuffer ? LCD_HEIGHT : drm.height / 2;

	if (!count || first >= height || vt_away)
		return;
	if (count > height - first)
		count = height - first;
	for (unsigned int y = first; y < first + count; y++) {
		const uint8_t *src = surface + y * text_stride;

		if (surface == framebuffer) {
			memcpy(drm.map + y * drm.pitch, src, LCD_STRIDE);
		} else {
			uint8_t *out = drm.map + 2 * y * drm.pitch;

			for (unsigned int x = 0; x < text_stride; x++) {
				out[2 * x] = twice[src[x] >> 4];
				out[2 * x + 1] = twice[src[x] & 15];
			}
			memcpy(out + drm.pitch, out, 2 * text_stride);
		}
	}
}

static void mark_text_row(unsigned int row)
{
	if (row >= text_rows)
		return;
	if (row < dirty_text_first)
		dirty_text_first = row;
	if (row > dirty_text_last)
		dirty_text_last = row;
}

static void mark_all_text(void)
{
	dirty_text_first = 0;
	dirty_text_last = text_rows - 1;
}

/* Both BusyBox and the terminal use musl's width tables in a UTF-8 locale. */
static int character_width(uint32_t codepoint)
{
	return codepoint >= 0x20 && codepoint < 0x7f ? 1 :
		wcwidth((wchar_t)codepoint);
}

static void draw_text_cell(unsigned int row, unsigned int column, int inverse)
{
	const struct text_cell *cell = &cells[row][column];
	uint32_t codepoint = cell->codepoint;
	uint32_t overlays[COMBINING_MARKS];
	const uint8_t *glyph;
	uint8_t rows[FONT_HEIGHT];
	unsigned int i, y;

	if (!cell->marks[0]) {
		glyph = unicode_glyph(codepoint ? codepoint : ' ');
		if (!glyph)
			glyph = unicode_glyph(0xfffd);
		draw_glyph_into(surface, text_stride, column * FONT_WIDTH,
				row * FONT_HEIGHT, glyph, FONT_HEIGHT, inverse);
		return;
	}
	for (i = 0; i < COMBINING_MARKS; i++) {
		uint32_t composed = cell->marks[i] ?
			unicode_compose(codepoint, cell->marks[i]) : 0;

		overlays[i] = composed ? 0 : cell->marks[i];
		if (composed)
			codepoint = composed;
	}
	glyph = unicode_glyph(codepoint ? codepoint : ' ');
	if (!glyph)
		glyph = unicode_glyph(0xfffd);
	memcpy(rows, glyph, sizeof(rows));
	for (i = 0; i < COMBINING_MARKS; i++) {
		if (!overlays[i] || !(glyph = unicode_glyph(overlays[i])))
			continue;
		for (y = 0; y < FONT_HEIGHT; y++)
			rows[y] |= glyph[y];
	}
	draw_glyph_into(surface, text_stride, column * FONT_WIDTH,
			row * FONT_HEIGHT, rows, FONT_HEIGHT, inverse);
}

static void draw_text_rows(unsigned int first, unsigned int last)
{
	unsigned int row;
	unsigned int column;

	clear_text_rows(first * FONT_HEIGHT, (last - first + 1) * FONT_HEIGHT);
	for (row = first; row <= last; row++)
		for (column = 0; column < text_columns; column++)
			draw_text_cell(row, column,
				       (attrs[row][column] & ATTR_REVERSE) ^
				       (cursor_drawn && row == drawn_y &&
					column == drawn_x));
}

static void flush_text(void)
{
	unsigned int first = dirty_text_first;
	unsigned int last = dirty_text_last;

	if (first >= text_rows)
		return;
	write_rows(first * FONT_HEIGHT, (last - first + 1) * FONT_HEIGHT);
	dirty_text_first = MAX_TEXT_ROWS;
	dirty_text_last = 0;
	if (scrolls_pending) {
		if (burst_painted)
			poll(NULL, 0, SCROLL_FRAME_MS);
		scrolls_pending = 0;
	}
	burst_painted = 1;
}

static void flush_display(void)
{
	draw_text_rows(0, text_rows - 1);
	write_rows(0, TEXT_HEIGHT);
	dirty_text_first = MAX_TEXT_ROWS;
	dirty_text_last = 0;
}

static void draw_cell(unsigned int row, unsigned int column)
{
	int inverse = attrs[row][column] & ATTR_REVERSE;

	if (cursor_drawn && row == drawn_y && column == drawn_x)
		inverse = !inverse;
	draw_text_cell(row, column, inverse);
	mark_text_row(row);
}

static void redraw_row(unsigned int row)
{
	unsigned int column;

	for (column = 0; column < text_columns; column++)
		draw_cell(row, column);
}

/* The cursor is its cell drawn inverted, taken down while output is
   processed so that scrolling never moves it with the text. */
static void hide_cursor(void)
{
	if (!cursor_drawn)
		return;
	cursor_drawn = 0;
	draw_cell(drawn_y, drawn_x);
}

static void show_cursor(void)
{
	if (!cursor_visible)
		return;
	drawn_x = cursor_x;
	drawn_y = cursor_y;
	cursor_drawn = 1;
	draw_cell(drawn_y, drawn_x);
}

static void blank_cells(unsigned int row, unsigned int first,
			unsigned int count)
{
	for (unsigned int x = first; x < first + count; x++)
		cells[row][x] = (struct text_cell){ .codepoint = ' ' };
	memset(&attrs[row][first], 0, count);
}

/* Rotate the logical rows left; right rotation is rows - count. */
static void rotate_text_rows(unsigned int top, unsigned int bottom,
			     unsigned int count)
{
	struct text_cell *saved_cells[MAX_TEXT_ROWS];
	unsigned char *saved_attrs[MAX_TEXT_ROWS];
	unsigned int rows = bottom - top + 1;

	if (!count || count == rows)
		return;
	memcpy(saved_cells, cells + top, count * sizeof(cells[0]));
	memcpy(saved_attrs, attrs + top, count * sizeof(attrs[0]));
	memmove(cells + top, cells + top + count,
		(rows - count) * sizeof(cells[0]));
	memmove(attrs + top, attrs + top + count,
		(rows - count) * sizeof(attrs[0]));
	memcpy(cells + bottom + 1 - count, saved_cells,
	       count * sizeof(cells[0]));
	memcpy(attrs + bottom + 1 - count, saved_attrs,
	       count * sizeof(attrs[0]));
}

static void scroll_region_up(unsigned int top, unsigned int bottom,
			     unsigned int count)
{
	unsigned int rows = bottom - top + 1;
	unsigned int row;

	if (count > rows)
		count = rows;
	rotate_text_rows(top, bottom, count);
	for (row = bottom + 1 - count; row <= bottom; row++)
		blank_cells(row, 0, text_columns);
	memmove(surface + top * FONT_HEIGHT * text_stride,
		surface + (top + count) * FONT_HEIGHT * text_stride,
		(rows - count) * FONT_HEIGHT * text_stride);
	clear_text_rows((bottom + 1 - count) * FONT_HEIGHT, count * FONT_HEIGHT);
	for (row = top; row <= bottom; row++)
		mark_text_row(row);
	scrolls_pending++;
}

static void scroll_region_down(unsigned int top, unsigned int bottom,
			       unsigned int count)
{
	unsigned int rows = bottom - top + 1;
	unsigned int row;

	if (count > rows)
		count = rows;
	rotate_text_rows(top, bottom, rows - count);
	for (row = top; row < top + count; row++)
		blank_cells(row, 0, text_columns);
	memmove(surface + (top + count) * FONT_HEIGHT * text_stride,
		surface + top * FONT_HEIGHT * text_stride,
		(rows - count) * FONT_HEIGHT * text_stride);
	clear_text_rows(top * FONT_HEIGHT, count * FONT_HEIGHT);
	for (row = top; row <= bottom; row++)
		mark_text_row(row);
	scrolls_pending++;
}

/* Line feed: down a line, scrolling at the bottom of the region. */
static void terminal_index(void)
{
	if (cursor_y == scroll_bottom)
		scroll_region_up(scroll_top, scroll_bottom, 1);
	else if (cursor_y < text_rows - 1)
		cursor_y++;
}

static void terminal_reverse_index(void)
{
	if (cursor_y == scroll_top)
		scroll_region_down(scroll_top, scroll_bottom, 1);
	else if (cursor_y)
		cursor_y--;
}

static void erase_in_line(unsigned int row, unsigned int first,
			  unsigned int last)
{
	if (last >= text_columns)
		last = text_columns - 1;
	if (first > last)
		return;
	/* An erase through either half removes the whole wide character. */
	if (!cells[row][first].codepoint && first)
		first--;
	if (last + 1 < text_columns && !cells[row][last + 1].codepoint)
		last++;
	blank_cells(row, first, last - first + 1);
	redraw_row(row);
}

/* Column edits may split a wide pair at either end of a moved span. */
static void repair_wide_cells(unsigned int row)
{
	for (unsigned int x = 0; x < text_columns; x++) {
		if (!cells[row][x].codepoint) {
			blank_cells(row, x, 1);
		} else if (character_width(cells[row][x].codepoint) == 2) {
			if (x + 1 < text_columns && !cells[row][x + 1].codepoint)
				x++;
			else
				blank_cells(row, x, 1);
		}
	}
}

static void erase_in_display(unsigned int mode)
{
	unsigned int row;

	if (mode == 0) {
		erase_in_line(cursor_y, cursor_x, text_columns - 1);
		for (row = cursor_y + 1; row < text_rows; row++)
			erase_in_line(row, 0, text_columns - 1);
	} else if (mode == 1) {
		for (row = 0; row < cursor_y; row++)
			erase_in_line(row, 0, text_columns - 1);
		erase_in_line(cursor_y, 0, cursor_x);
	} else if (mode == 2 || mode == 3) {
		for (row = 0; row < text_rows; row++)
			blank_cells(row, 0, text_columns);
		clear_text_rows(0, TEXT_HEIGHT);
		mark_all_text();
	}
}

/* Characters shift within the cursor's line; the rest of the line is kept. */
static void shift_line(int insert, unsigned int count)
{
	unsigned int x = cursor_x;
	unsigned int keep;

	if (count > text_columns - x)
		count = text_columns - x;
	keep = text_columns - x - count;
	if (insert) {
		memmove(&cells[cursor_y][x + count], &cells[cursor_y][x],
			keep * sizeof(cells[0][0]));
		memmove(&attrs[cursor_y][x + count], &attrs[cursor_y][x], keep);
		blank_cells(cursor_y, x, count);
	} else {
		memmove(&cells[cursor_y][x], &cells[cursor_y][x + count],
			keep * sizeof(cells[0][0]));
		memmove(&attrs[cursor_y][x], &attrs[cursor_y][x + count], keep);
		blank_cells(cursor_y, text_columns - count, count);
	}
	repair_wide_cells(cursor_y);
	redraw_row(cursor_y);
}

static void terminal_reply(const char *text)
{
	if (terminal_fd >= 0)
		write(terminal_fd, text, strlen(text));
}

static void move_cursor(int row, int column)
{
	if (row < 0)
		row = 0;
	if (row >= (int)text_rows)
		row = text_rows - 1;
	if (column < 0)
		column = 0;
	if (column >= (int)text_columns)
		column = text_columns - 1;
	cursor_y = row;
	cursor_x = column;
	wrap_pending = 0;
}

/* The parameter, or @fallback when it is absent or zero. */
static unsigned int parameter(unsigned int index, unsigned int fallback)
{
	if (index >= parameter_count || !parameters[index])
		return fallback;
	return parameters[index];
}

static void control_sequence(unsigned char final)
{
	unsigned int n = parameter(0, 1);
	unsigned int i;
	char reply[24];

	if (private_mode) {
		/* DECTCEM; the other private modes do not apply here. */
		if ((final == 'h' || final == 'l') && parameter_count &&
		    parameters[0] == 25)
			cursor_visible = final == 'h';
		return;
	}
	switch (final) {
	case 'A':
		move_cursor(cursor_y - n, cursor_x);
		break;
	case 'B':
	case 'e':
		move_cursor(cursor_y + n, cursor_x);
		break;
	case 'C':
	case 'a':
		move_cursor(cursor_y, cursor_x + n);
		break;
	case 'D':
		move_cursor(cursor_y, cursor_x - n);
		break;
	case 'E':
		move_cursor(cursor_y + n, 0);
		break;
	case 'F':
		move_cursor(cursor_y - n, 0);
		break;
	case 'G':
	case '`':
		move_cursor(cursor_y, n - 1);
		break;
	case 'd':
		move_cursor(n - 1, cursor_x);
		break;
	case 'H':
	case 'f':
		move_cursor(parameter(0, 1) - 1, parameter(1, 1) - 1);
		break;
	case 'J':
		erase_in_display(parameter(0, 0));
		break;
	case 'K':
		if (parameter(0, 0) == 1)
			erase_in_line(cursor_y, 0, cursor_x);
		else if (parameter(0, 0) == 2)
			erase_in_line(cursor_y, 0, text_columns - 1);
		else
			erase_in_line(cursor_y, cursor_x, text_columns - 1);
		break;
	case 'X':
		erase_in_line(cursor_y, cursor_x, cursor_x + n - 1);
		break;
	case '@':
		shift_line(1, n);
		break;
	case 'P':
		shift_line(0, n);
		break;
	case 'L':
		if (cursor_y >= scroll_top && cursor_y <= scroll_bottom)
			scroll_region_down(cursor_y, scroll_bottom, n);
		break;
	case 'M':
		if (cursor_y >= scroll_top && cursor_y <= scroll_bottom)
			scroll_region_up(cursor_y, scroll_bottom, n);
		break;
	case 'S':
		scroll_region_up(scroll_top, scroll_bottom, n);
		break;
	case 'T':
		scroll_region_down(scroll_top, scroll_bottom, n);
		break;
	case 'r':
		i = parameter(1, text_rows);
		if (i > text_rows)
			i = text_rows;
		if (parameter(0, 1) < i) {
			scroll_top = parameter(0, 1) - 1;
			scroll_bottom = i - 1;
		}
		move_cursor(0, 0);
		break;
	case 'm':
		/* Reverse video is the rendition one bit a pixel can show. */
		if (!parameter_count)
			rendition = 0;
		for (i = 0; i < parameter_count; i++) {
			if (parameters[i] == 0)
				rendition = 0;
			else if (parameters[i] == 7)
				rendition |= ATTR_REVERSE;
			else if (parameters[i] == 27)
				rendition &= ~ATTR_REVERSE;
			/* TERM=linux's alternate font is raw CP437, explicitly
			   selected by narrow curses programs for line drawing. */
			else if (parameters[i] >= 10 && parameters[i] <= 12)
				cp437_mode = parameters[i] != 10;
		}
		break;
	case 'n':
		if (parameter(0, 0) == 5) {
			terminal_reply("\033[0n");
		} else if (parameter(0, 0) == 6) {
			snprintf(reply, sizeof(reply), "\033[%u;%uR",
				 cursor_y + 1, cursor_x + 1);
			terminal_reply(reply);
		}
		break;
	case 'c':
		terminal_reply("\033[?6c");
		break;
	case 's':
		saved_x = cursor_x;
		saved_y = cursor_y;
		saved_rendition = rendition;
		break;
	case 'u':
		move_cursor(saved_y, saved_x);
		rendition = saved_rendition;
		break;
	}
}

static void terminal_put(uint32_t codepoint)
{
	int width = character_width(codepoint);
	unsigned int x;

	if (width == 0) {
		if (!cursor_x && !wrap_pending)
			return;
		x = wrap_pending ? cursor_x : cursor_x - 1;
		if (!cells[cursor_y][x].codepoint && x)
			x--;
		for (unsigned int i = 0; i < COMBINING_MARKS; i++) {
			if (!cells[cursor_y][x].marks[i]) {
				cells[cursor_y][x].marks[i] = codepoint;
				draw_cell(cursor_y, x);
				break;
			}
		}
		return;
	}
	if (width < 0) {
		codepoint = 0xfffd;
		width = 1;
	}
	/* A character in the last column wraps only when the next one comes,
	   so a full-screen program can fill that column without scrolling. */
	if (!wrap_pending && width == 2 && cursor_x == text_columns - 1)
		erase_in_line(cursor_y, cursor_x, cursor_x);
	if (wrap_pending || (width == 2 && cursor_x == text_columns - 1)) {
		cursor_x = 0;
		terminal_index();
		wrap_pending = 0;
	}
	/* The usual one-column write cannot split a wide pair here. Avoid the
	 * general two-column editing loops, including their repeated row lookups. */
	if (width == 1 && cells[cursor_y][cursor_x].codepoint &&
	    (cursor_x + 1 == text_columns ||
	     cells[cursor_y][cursor_x + 1].codepoint)) {
		cells[cursor_y][cursor_x] = (struct text_cell){ .codepoint = codepoint };
		attrs[cursor_y][cursor_x] = rendition;
		draw_cell(cursor_y, cursor_x);
		if (cursor_x + 1 == text_columns)
			wrap_pending = 1;
		else
			cursor_x++;
		return;
	}
	/* Overwriting either half first clears its old partner. */
	for (x = cursor_x; x < cursor_x + (unsigned int)width; x++) {
		if (!cells[cursor_y][x].codepoint && x) {
			blank_cells(cursor_y, x - 1, 1);
			draw_cell(cursor_y, x - 1);
		} else if (x + 1 < text_columns &&
			   !cells[cursor_y][x + 1].codepoint) {
			blank_cells(cursor_y, x + 1, 1);
			draw_cell(cursor_y, x + 1);
		}
	}
	cells[cursor_y][cursor_x] = (struct text_cell){ .codepoint = codepoint };
	for (x = cursor_x; x < cursor_x + (unsigned int)width; x++) {
		if (x != cursor_x)
			cells[cursor_y][x] = (struct text_cell){0};
		attrs[cursor_y][x] = rendition;
		draw_cell(cursor_y, x);
	}
	if (cursor_x + width >= text_columns) {
		cursor_x = text_columns - 1;
		wrap_pending = 1;
	} else {
		cursor_x += width;
	}
}

static void terminal_reset(void)
{
	for (unsigned int row = 0; surface == framebuffer && row < PANEL_TEXT_ROWS; row++) {
		cells[row] = cell_storage[row];
		attrs[row] = attr_storage[row];
	}
	rendition = 0;
	scroll_top = 0;
	scroll_bottom = text_rows - 1;
	cursor_visible = 1;
	utf8_remaining = 0;
	cp437_mode = g1_selected = 0;
	dec_graphics[0] = dec_graphics[1] = 0;
	charset_slot = -1;
	escape_state = ESCAPE_NONE;
	erase_in_display(2);
	move_cursor(0, 0);
}

static void terminal_byte(unsigned char byte)
{
	/* Decode across reads. Reject overlong encodings, surrogates and values
	   above U+10FFFF at the first invalid byte; retry an interrupting byte
	   so neither an ASCII character nor an escape sequence is swallowed. */
	if (utf8_remaining) {
		if (byte >= utf8_lower && byte <= utf8_upper) {
			utf8_value = (utf8_value << 6) | (byte & 0x3f);
			utf8_lower = 0x80;
			utf8_upper = 0xbf;
			if (!--utf8_remaining)
				terminal_put(utf8_value);
			return;
		}
		utf8_remaining = 0;
		terminal_put(0xfffd);
	}
	switch (escape_state) {
	case ESCAPE_START:
		escape_state = ESCAPE_NONE;
		switch (byte) {
		case '[':
			escape_state = ESCAPE_CSI;
			parameter_count = 0;
			parameters[0] = 0;
			private_mode = 0;
			return;
		case ']':
			escape_state = ESCAPE_OSC;
			return;
		case '(': case ')':
			charset_slot = byte == ')';
			escape_state = ESCAPE_SKIP;
			return;
		case '*': case '+': case '#': case '%':
			charset_slot = -1;
			escape_state = ESCAPE_SKIP;
			return;
		case '7':
			saved_x = cursor_x;
			saved_y = cursor_y;
			saved_rendition = rendition;
			return;
		case '8':
			move_cursor(saved_y, saved_x);
			rendition = saved_rendition;
			return;
		case 'D':
			terminal_index();
			return;
		case 'E':
			cursor_x = 0;
			terminal_index();
			return;
		case 'M':
			wrap_pending = 0;
			terminal_reverse_index();
			return;
		case 'c':
			terminal_reset();
			return;
		}
		return;
	case ESCAPE_CSI:
		if (byte >= '0' && byte <= '9') {
			if (!parameter_count)
				parameter_count = 1;
			parameters[parameter_count - 1] =
				parameters[parameter_count - 1] * 10 + byte - '0';
			return;
		}
		if (byte == ';') {
			if (!parameter_count)
				parameter_count = 1;
			if (parameter_count < MAX_PARAMETERS)
				parameters[parameter_count++] = 0;
			return;
		}
		if (byte == '?' || byte == '>' || byte == '=') {
			private_mode = 1;
			return;
		}
		if (byte >= 0x20 && byte < 0x40)
			return;		/* intermediates */
		escape_state = ESCAPE_NONE;
		control_sequence(byte);
		return;
	case ESCAPE_SKIP:
		if (charset_slot >= 0)
			dec_graphics[charset_slot] = byte == '0';
		charset_slot = -1;
		escape_state = ESCAPE_NONE;
		return;
	case ESCAPE_OSC:
		/* A title or palette: ignored up to BEL or ESC \. */
		if (byte == 0x07)
			escape_state = ESCAPE_NONE;
		else if (byte == 0x1b) {
			charset_slot = -1;
			escape_state = ESCAPE_SKIP;
		}
		return;
	}

	switch (byte) {
	case 0x1b:
		escape_state = ESCAPE_START;
		return;
	case '\r':
		cursor_x = 0;
		wrap_pending = 0;
		return;
	case '\n':
	case '\v':
	case '\f':
		wrap_pending = 0;
		terminal_index();
		return;
	case '\b':
		if (wrap_pending)
			wrap_pending = 0;
		else if (cursor_x)
			cursor_x--;
		return;
	case '\t':
		move_cursor(cursor_y, (cursor_x / 8 + 1) * 8);
		return;
	case 0x0e:
		g1_selected = 1;
		return;
	case 0x0f:
		g1_selected = 0;
		return;
	}
	if (byte < 0x20 || byte == 0x7f)
		return;
	if (cp437_mode) {
		terminal_put(console_cp437[byte]);
	} else if (byte >= 0x80) {
		utf8_lower = 0x80;
		utf8_upper = 0xbf;
		if (byte >= 0xc2 && byte <= 0xdf) {
			utf8_value = byte & 0x1f;
			utf8_remaining = 1;
		} else if (byte >= 0xe0 && byte <= 0xef) {
			utf8_value = byte & 0x0f;
			utf8_remaining = 2;
			if (byte == 0xe0) utf8_lower = 0xa0;
			if (byte == 0xed) utf8_upper = 0x9f;
		} else if (byte >= 0xf0 && byte <= 0xf4) {
			utf8_value = byte & 7;
			utf8_remaining = 3;
			if (byte == 0xf0) utf8_lower = 0x90;
			if (byte == 0xf4) utf8_upper = 0x8f;
		} else {
			terminal_put(0xfffd);
		}
	} else if (dec_graphics[g1_selected] && byte >= 0x60 && byte <= 0x7e) {
		static const uint16_t graphics[] = {
			0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0,
			0x00b1, 0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514,
			0x253c, 0x23ba, 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c,
			0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x03c0,
			0x2260, 0x00a3, 0x00b7,
		};

		terminal_put(graphics[byte - 0x60]);
	} else {
		terminal_put(byte);
	}
}

static void consume_terminal_output(int master_fd)
{
	unsigned char output[OUTPUT_BATCH_BYTES];
	struct pollfd more = {
		.fd = master_fd,
		.events = POLLIN,
	};
	size_t total = 0;

	for (;;) {
		ssize_t count = read(master_fd, output, sizeof(output));
		ssize_t i;

		if (count <= 0)
			break;
		write(log_fd, output, count);
		hide_cursor();
		for (i = 0; i < count; i++)
			terminal_byte(output[i]);
		total += count;
		if (total >= OUTPUT_BATCH_BYTES || !burst_painted ||
		    poll(&more, 1, OUTPUT_QUIET_MS) <= 0 ||
		    !(more.revents & POLLIN))
			break;
	}
	show_cursor();
	flush_text();
}

/*
 * What a key press means to the shell.  The front buttons have no terminal
 * meaning of their own, so they get the three things a terminal on a device
 * with no other keys most wants: an interrupt, completion, and the last
 * command back.
 */
static size_t key_bytes(unsigned int code, int shift, int control,
			unsigned char out[4])
{
	static const unsigned short editing[] = {
		KEY_HOME, KEY_INSERT, KEY_DELETE, KEY_END, KEY_PAGEUP,
		KEY_PAGEDOWN,
	};
	unsigned int i;
	int character;

	/* TERM=linux: ESC [ 1 ~ for Home to ESC [ 6 ~ for Page Down. */
	for (i = 0; i < sizeof(editing) / sizeof(editing[0]); i++) {
		if (code != editing[i])
			continue;
		out[0] = 0x1b;
		out[1] = '[';
		out[2] = '1' + i;
		out[3] = '~';
		return 4;
	}

	switch (code) {
	case KEY_ENTER:
	case KEY_KPENTER:
		out[0] = '\r';
		return 1;
	case KEY_BACKSPACE:
		out[0] = 0x7f;
		return 1;
	case KEY_TAB:
	case KEY_SEARCH:
		out[0] = '\t';
		return 1;
	case KEY_ESC:
		out[0] = 0x1b;
		return 1;
	case KEY_F1:
		out[0] = 0x03;			/* random: interrupt */
		return 1;
	case KEY_LEFT:
	case KEY_RIGHT:
	case KEY_UP:
	case KEY_DOWN:
	case KEY_BACK:
		out[0] = 0x1b;
		out[1] = '[';
		out[2] = code == KEY_LEFT ? 'D' : code == KEY_RIGHT ? 'C' :
			 code == KEY_DOWN ? 'B' : 'A';
		return 3;
	default:
		character = character_for_key(code, shift);
		if (character < 0)
			return 0;
		if (control &&
		    (character == ' ' ||
		     (character >= '@' && character <= '_') ||
		     (character >= 'a' && character <= 'z')))
			character &= 0x1f;
		out[0] = (unsigned char)character;
		return 1;
	}
}

/* Alt sends the key after an escape, the meta prefix of a terminal. */
static int deliver_key(int master_fd, unsigned int code, int shift,
		       int control, int alt)
{
	unsigned char output[5] = { 0x1b };
	size_t length = key_bytes(code, shift, control, output + 1);

	if (!length)
		return 0;
	burst_painted = 0;
	if (alt)
		return write(master_fd, output, length + 1) ==
			(ssize_t)length + 1;
	return write(master_fd, output + 1, length) == (ssize_t)length;
}

static void set_window_size(int fd)
{
	struct winsize size = {
		.ws_row = text_rows,
		.ws_col = text_columns,
		.ws_xpixel = drm.width,
		.ws_ypixel = surface == framebuffer ? TEXT_HEIGHT : 2 * TEXT_HEIGHT,
	};

	ioctl(fd, TIOCSWINSZ, &size);
}

/*
 * A keyboard with letter keys that is a device and not the uinput keyboard
 * of wr-keyboard: the laptop keyboard of a OneChipBook-12. The soft
 * keyboard is not drawn with one present (wr-keyboard.c), and the text
 * covers those rows of the panel.
 */
static int is_hardware_keyboard(int fd)
{
	unsigned long keys[KEY_Q / (8 * sizeof(unsigned long)) + 1] = { 0 };
	struct input_id id;

	return ioctl(fd, EVIOCGID, &id) == 0 && id.bustype != BUS_VIRTUAL &&
		ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
		((keys[KEY_Q / (8 * sizeof(keys[0]))] >>
		  (KEY_Q % (8 * sizeof(keys[0])))) & 1);
}

static void use_whole_panel(void)
{
	if (text_rows >= PANEL_TEXT_ROWS)
		return;
	if (scroll_top == 0 && scroll_bottom == text_rows - 1)
		scroll_bottom = PANEL_TEXT_ROWS - 1;
	text_rows = PANEL_TEXT_ROWS;
	log_text("C33 console: a keyboard is present, text on the whole panel\n");
	/* Before the shell starts, the PTY is opened at this size. */
	if (terminal_fd < 0)
		return;
	set_window_size(terminal_fd);
	hide_cursor();
	flush_display();
	show_cursor();
	flush_text();
}

/* Open event node N if it is a keyboard: keys and no absolute axes. */
static void add_keyboard(unsigned int n)
{
	unsigned long evbits = 0;
	char path[32];
	unsigned int k;
	int fd;

	for (k = 0; k < keyboard_count; k++)
		if (keyboard_numbers[k] == n)
			return;
	if (keyboard_count == MAX_KEYBOARDS)
		return;
	snprintf(path, sizeof(path), "/dev/input/event%u", n);
	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits) < 0 ||
	    (evbits & (1ul << EV_ABS)) || !(evbits & (1ul << EV_KEY))) {
		close(fd);
		return;
	}
	keyboard_numbers[keyboard_count] = n;
	keyboard_fds[keyboard_count++] = fd;
	if (is_hardware_keyboard(fd))
		use_whole_panel();
}

static void scan_keyboards(void)
{
	unsigned int n;

	for (n = 0; n < 32; n++)
		add_keyboard(n);
}

/* A node came or went in /dev/input: wr-keyboard's may come after this. */
static void input_nodes_changed(void)
{
	char buffer[512];

	while (read(inotify_fd, buffer, sizeof(buffer)) > 0)
		;
	scan_keyboards();
}

static void drop_keyboard(unsigned int k)
{
	close(keyboard_fds[k]);
	keyboard_count--;
	keyboard_fds[k] = keyboard_fds[keyboard_count];
	keyboard_numbers[k] = keyboard_numbers[keyboard_count];
}

/* One event from a keyboard device.  Returns 1 if the shell got bytes. */
static int keyboard_event(int master_fd, const struct input_event *event)
{
	const char *button;
	char line[64];
	int character;
	int shift;

	if (event->type != EV_KEY)
		return 0;
	switch (event->code) {
	case KEY_LEFTSHIFT:
	case KEY_RIGHTSHIFT:
		shift_down = event->value != 0;
		return 0;
	case KEY_LEFTCTRL:
	case KEY_RIGHTCTRL:
		control_down = event->value != 0;
		return 0;
	case KEY_LEFTALT:
	case KEY_RIGHTALT:
		alt_down = event->value != 0;
		return 0;
	case KEY_CAPSLOCK:
		if (event->value == 1)
			caps_lock = !caps_lock;
		return 0;
	default:
		break;
	}
	if (!event->value)
		return 0;
	shift = shift_down;
	character = character_for_key(event->code, 0);
	if (caps_lock && character >= 'a' && character <= 'z')
		shift = !shift;
	button = button_name(event->code);
	if (button && !button_reported) {
		snprintf(line, sizeof(line), "C33 input: front button %s\n",
			 button);
		log_text(line);
		button_reported = 1;
	}
	if (!deliver_key(master_fd, event->code, shift, control_down,
			 alt_down))
		return 0;
	if (!keyboard_reported) {
		log_text("C33 input: keyboards feed the PTY through evdev\n");
		keyboard_reported = 1;
	}
	return 1;
}

static int open_pty(int *slave_fd)
{
	char path[] = "/dev/pts/0000000000";
	char digits[10];
	unsigned int number;
	unsigned int count = 0;
	unsigned int i;
	int master;
	int unlock = 0;

	master = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
	if (master < 0)
		return -1;
	if (ioctl(master, TIOCSPTLCK, &unlock) < 0 ||
	    ioctl(master, TIOCGPTN, &number) < 0) {
		close(master);
		return -1;
	}
	do {
		digits[count++] = '0' + number % 10;
		number /= 10;
	} while (number && count < sizeof(digits));
	for (i = 0; i < count; i++)
		path[9 + i] = digits[count - i - 1];
	path[9 + count] = '\0';
	*slave_fd = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (*slave_fd < 0) {
		close(master);
		return -1;
	}
	set_window_size(*slave_fd);
	struct termios tty;
	if (tcgetattr(*slave_fd, &tty) == 0) {
		tty.c_iflag |= IUTF8;
		tcsetattr(*slave_fd, TCSANOW, &tty);
	}
	return master;
}

static pid_t start_shell(int slave)
{
	char *const argv[] = { "sh", "-l", "-i", NULL };
	/* Programs in the SD card's bin folder run by name, so a short command
	   can be added without rebuilding the image. */
	char *const envp[] = {
		"HOME=/root", "PATH=/bin:/sbin:/usr/bin:/usr/sbin:/mnt/sd/bin",
		"TERM=linux", "LANG=C.UTF-8", NULL,
	};
	pid_t child = vfork();

	if (child == 0) {
		if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 ||
		    dup2(slave, STDIN_FILENO) < 0 ||
		    dup2(slave, STDOUT_FILENO) < 0 ||
		    dup2(slave, STDERR_FILENO) < 0)
			_exit(126);
		/* The PTY's two ends, like every descriptor here, close on
		   exec. */
		execve("/bin/sh", argv, envp);
		_exit(127);
	}
	return child;
}

static void vt_signalled(int sig)
{
	char byte = sig == SIGUSR1 ? 'r' : 'a';

	write(vt_pipe[1], &byte, 1);
}

static void take_vt(void)
{
	struct vt_mode mode = {
		.mode = VT_PROCESS, .relsig = SIGUSR1, .acqsig = SIGUSR2,
	};
	struct sigaction action = { .sa_handler = vt_signalled };

	if (pipe2(vt_pipe, O_NONBLOCK | O_CLOEXEC) < 0)
		return;
	vt_fd = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (vt_fd < 0)
		return;
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGUSR2, &action, NULL);
	/* The console reads the keyboards itself; the VT only owns the panel. */
	ioctl(vt_fd, KDSETMODE, KD_GRAPHICS);
	ioctl(vt_fd, KDSKBMODE, K_OFF);
	if (ioctl(vt_fd, VT_SETMODE, &mode) < 0) {
		close(vt_fd);
		vt_fd = -1;
		return;
	}
	log_text("C33 console: holding VT 1\n");
}

static void vt_request(void)
{
	char byte;

	while (read(vt_pipe[0], &byte, 1) == 1) {
		if (byte == 'r' && !vt_away) {
			/* DRM master goes before the VT, so that the next
			   VT's program finds it free. */
			vt_away = 1;
			wr_drm_master(&drm, 0);
			ioctl(vt_fd, VT_RELDISP, 1);
			log_text("C33 console: panel handed to another VT\n");
		} else if (byte == 'a' && vt_away) {
			ioctl(vt_fd, VT_RELDISP, VT_ACKACQ);
			vt_away = 0;
			wr_drm_master(&drm, 1);
			wr_drm_show(&drm, !panel_blanked);
			write_rows(0, drm.height);
			log_text("C33 console: panel back\n");
		}
	}
}

static void panel_open(void)
{
	struct sockaddr_un address = { .sun_family = AF_UNIX };

	panel_listen = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK |
			      SOCK_CLOEXEC, 0);
	if (panel_listen < 0)
		return;
	memcpy(address.sun_path + 1, PANEL_SOCKET, strlen(PANEL_SOCKET));
	if (bind(panel_listen, (struct sockaddr *)&address,
		 offsetof(struct sockaddr_un, sun_path) + 1 +
		 strlen(PANEL_SOCKET)) < 0 ||
	    listen(panel_listen, 1) < 0) {
		close(panel_listen);
		panel_listen = -1;
	}
}

/* wr-keyboard's rows, and its blanking, which on this panel is the CRTC
   off. */
static void panel_message(void)
{
	static uint8_t message[sizeof(struct panel_message) + LCD_BYTES];
	const struct panel_message *header = (const void *)message;
	ssize_t length = recv(panel_client, message, sizeof(message), 0);

	if (length <= 0) {
		if (length == 0 || errno != EAGAIN) {
			close(panel_client);
			panel_client = -1;
		}
		return;
	}
	if ((size_t)length < sizeof(*header))
		return;
	switch (header->type) {
	case PANEL_ROWS:
		/* The text has the rows of the soft keyboard. */
		if (text_rows != SHORT_TEXT_ROWS)
			return;
		if (header->first + header->count > LCD_HEIGHT ||
		    (size_t)length != sizeof(*header) +
		    (size_t)header->count * LCD_STRIDE)
			return;
		memcpy(framebuffer + header->first * LCD_STRIDE,
		       message + sizeof(*header), header->count * LCD_STRIDE);
		write_rows(header->first, header->count);
		break;
	case PANEL_BLANK:
	case PANEL_UNBLANK:
		panel_blanked = header->type == PANEL_BLANK;
		if (!vt_away)
			wr_drm_show(&drm, !panel_blanked);
		break;
	}
}

int main(void)
{
	struct pollfd poll_fds[5 + MAX_KEYBOARDS];
	struct input_event events[8];
	int slave_fd;
	int master_fd;
	pid_t shell;

	setlocale(LC_CTYPE, "C.UTF-8");
	log_fd = open("/dev/ttyEP0", O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (log_fd < 0)
		log_fd = STDERR_FILENO;
	inotify_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (inotify_fd >= 0)
		inotify_add_watch(inotify_fd, "/dev/input", IN_CREATE);
	scan_keyboards();

	if (wr_drm_open_mode(&drm, "/dev/dri/card0", text_rows == PANEL_TEXT_ROWS) < 0 ||
	    !configure_console() || wr_drm_show(&drm, 1) < 0) {
		log_text("C33 userspace console: device setup FAILED\n");
		return 1;
	}
	panel_open();
	terminal_reset();
	for (const char *banner = "C33 USERSPACE CONSOLE\r\n"; *banner; banner++)
		terminal_byte(*banner);
	master_fd = open_pty(&slave_fd);
	if (master_fd < 0) {
		log_text("C33 userspace console: PTY allocation FAILED\n");
		return 1;
	}
	terminal_fd = master_fd;
	shell = start_shell(slave_fd);
	close(slave_fd);
	if (shell < 0) {
		log_text("C33 userspace console: shell start FAILED\n");
		return 1;
	}
	flush_display();
	log_text("C33 userspace console: DRM + evdev + PTY shell ready\n");
	note_ready();
	take_vt();

	for (;;) {
		unsigned int poll_count = 1;
		unsigned int vt_index = 0;
		unsigned int inotify_index = 0;
		unsigned int listen_index = 0;
		unsigned int client_index = 0;
		unsigned int first_keyboard;
		unsigned int k;

		poll_fds[0].fd = master_fd;
		poll_fds[0].events = POLLIN;
		if (vt_fd >= 0) {
			vt_index = poll_count;
			poll_fds[poll_count].fd = vt_pipe[0];
			poll_fds[poll_count++].events = POLLIN;
		}
		if (inotify_fd >= 0) {
			inotify_index = poll_count;
			poll_fds[poll_count].fd = inotify_fd;
			poll_fds[poll_count++].events = POLLIN;
		}
		if (panel_listen >= 0) {
			listen_index = poll_count;
			poll_fds[poll_count].fd = panel_listen;
			poll_fds[poll_count++].events = POLLIN;
		}
		if (panel_client >= 0) {
			client_index = poll_count;
			poll_fds[poll_count].fd = panel_client;
			poll_fds[poll_count++].events = POLLIN;
		}
		first_keyboard = poll_count;
		for (k = 0; k < keyboard_count; k++) {
			poll_fds[poll_count].fd = keyboard_fds[k];
			poll_fds[poll_count++].events = POLLIN;
		}
		if (poll(poll_fds, poll_count, -1) < 0)
			continue;
		if (vt_index && (poll_fds[vt_index].revents & POLLIN))
			vt_request();
		if (client_index &&
		    (poll_fds[client_index].revents & (POLLIN | POLLHUP | POLLERR)))
			panel_message();
		if (listen_index && (poll_fds[listen_index].revents & POLLIN)) {
			int client = accept4(panel_listen, NULL, NULL,
					     SOCK_NONBLOCK | SOCK_CLOEXEC);

			if (client >= 0) {
				if (panel_client >= 0)
					close(panel_client);
				panel_client = client;
			}
		}
		/* Backwards, since dropping one moves the last into its place. */
		for (k = keyboard_count; k-- > 0;) {
			short revents = poll_fds[first_keyboard + k].revents;
			ssize_t count;
			unsigned int i;

			if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
				drop_keyboard(k);
				continue;
			}
			if (!(revents & POLLIN))
				continue;
			count = read(keyboard_fds[k], events, sizeof(events));
			if (count <= 0 || vt_away)
				continue;
			for (i = 0; i < count / sizeof(events[0]); i++)
				keyboard_event(master_fd, &events[i]);
		}
		/* After the drops: a new node may reuse a dropped one's number. */
		if (inotify_index && (poll_fds[inotify_index].revents & POLLIN))
			input_nodes_changed();
		if (poll_fds[0].revents & POLLIN)
			consume_terminal_output(master_fd);
		if (poll_fds[0].revents & (POLLERR | POLLHUP))
			break;
	}
	waitpid(shell, NULL, 0);
	return 1;
}
