/*
 * The board display and input of wikireaderd -o.
 *
 * The panel image is drawn at the largest whole scale that fits into a dumb
 * buffer of the PS display controller, with the three buttons of the
 * WikiReader in a column at the right. The mode already on the output, such
 * as the one of the console, is kept. The format is r5g6b5, which the
 * graphics layer of the controller scans out directly. Only the panel rows
 * that changed and the rectangle around the pointer are drawn again.
 *
 * Every keyboard and mouse under /dev/input is grabbed, so the events reach
 * only wikireaderd. The left mouse button is the finger on the panel and
 * presses the drawn buttons. F1 or S, F2 or H and F3 or R are the search,
 * history and random buttons.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "wr-board.h"

#define MAX_WIDTH	4096
#define MAX_HEIGHT	2160
/* Sizes at up to 1080 lines. On a larger mode, these and the mouse motion are
 * multiplied by unit. */
#define BUTTON_COLUMN	(300 * unit)	/* kept free at the right of the panel */
#define BUTTON_WIDTH	(240 * unit)
#define BUTTON_HEIGHT	(110 * unit)
#define BUTTON_GAP	(40 * unit)

#define RGB(r, g, b)	(uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3)
#define BACKGROUND	RGB(40, 40, 44)
#define PAPER		RGB(224, 228, 216)
#define PAPER_OFF	RGB(96, 98, 94)	/* the guest is powered off */
#define INK		RGB(16, 16, 16)
#define BUTTON_UP	RGB(200, 200, 200)
#define BUTTON_DOWN	RGB(120, 120, 120)

static int drm = -1;
static uint32_t fb_id, connector_id, dumb_handle;
static drmModeCrtcPtr saved_crtc;
static uint16_t *pixels;
static size_t pixels_size;
static int stride;			/* in pixels */

static int width, height, scale, unit = 1;
static int panel_x, panel_y, buttons_x, buttons_y, button_step;
static uint32_t words[WR_IMAGE_WORDS], shown[WR_IMAGE_WORDS];
static bool powered_off;
static int pointer_x, pointer_y;
static bool finger;			/* the left button went down on the panel */
static unsigned mouse_button, held_keys, sent_buttons;

static const struct {
	unsigned mask;
	const char *label;
} buttons[3] = {
	{ WR_BUTTON_SEARCH, "SEARCH" },
	{ WR_BUTTON_HISTORY, "HISTORY" },
	{ WR_BUTTON_RANDOM, "RANDOM" },
};

/* 5x7 letters, a row in each byte, for the labels above. */
static const struct {
	char letter;
	uint8_t rows[7];
} font[] = {
	{ 'A', { 0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 } },
	{ 'C', { 0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e } },
	{ 'D', { 0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e } },
	{ 'E', { 0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f } },
	{ 'H', { 0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11 } },
	{ 'I', { 0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e } },
	{ 'M', { 0x11, 0x1b, 0x15, 0x15, 0x11, 0x11, 0x11 } },
	{ 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
	{ 'O', { 0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e } },
	{ 'R', { 0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11 } },
	{ 'S', { 0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e } },
	{ 'T', { 0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
	{ 'Y', { 0x11, 0x11, 0x0a, 0x04, 0x04, 0x04, 0x04 } },
};
#define FONT_SCALE	(4 * unit)

/* The pointer: '#' is ink, '.' is white, and the tip is the first pixel. */
static const char *const arrow[] = {
	"#           ",
	"##          ",
	"#.#         ",
	"#..#        ",
	"#...#       ",
	"#....#      ",
	"#.....#     ",
	"#......#    ",
	"#.......#   ",
	"#........#  ",
	"#.....##### ",
	"#..#..#     ",
	"#.# #..#    ",
	"##  #..#    ",
	"#    #..#   ",
	"     #..#   ",
	"      ##    ",
};
#define ARROW_SCALE	(2 * unit)
#define ARROW_WIDTH	(12 * ARROW_SCALE)
#define ARROW_HEIGHT	((int)(sizeof arrow / sizeof arrow[0]) * ARROW_SCALE)

static bool label_pixel(const char *label, int x, int y)
{
	int length = (int)strlen(label);

	x -= (BUTTON_WIDTH - (length * 6 - 1) * FONT_SCALE) / 2;
	y -= (BUTTON_HEIGHT - 7 * FONT_SCALE) / 2;
	if (x < 0 || y < 0 || y >= 7 * FONT_SCALE || x >= length * 6 * FONT_SCALE)
		return false;
	int column = x / FONT_SCALE % 6;
	char letter = label[x / FONT_SCALE / 6];

	for (size_t i = 0; column < 5 && i < sizeof font / sizeof font[0]; i++)
		if (font[i].letter == letter)
			return font[i].rows[y / FONT_SCALE] >> (4 - column) & 1;
	return false;
}

/* The drawn button at a position, as an index, or -1. */
static int button_at(int x, int y)
{
	x -= buttons_x;
	y -= buttons_y;
	if (x < 0 || x >= BUTTON_WIDTH || y < 0 || y >= 3 * button_step ||
	    y % button_step >= BUTTON_HEIGHT)
		return -1;
	return y / button_step;
}

static bool on_panel(int x, int y)
{
	return x >= panel_x && x < panel_x + WR_WIDTH * scale &&
	       y >= panel_y && y < panel_y + WR_HEIGHT * scale;
}

static uint16_t pixel(int x, int y)
{
	int ax = x - pointer_x, ay = y - pointer_y, b;

	if (ax >= 0 && ay >= 0 && ax < ARROW_WIDTH && ay < ARROW_HEIGHT) {
		char c = arrow[ay / ARROW_SCALE][ax / ARROW_SCALE];

		if (c != ' ')
			return c == '#' ? INK : 0xffff;
	}
	if (on_panel(x, y)) {
		int px = (x - panel_x) / scale, py = (y - panel_y) / scale;

		if (powered_off)
			return PAPER_OFF;
		return shown[py * 8 + px / 32] >> (px % 32) & 1 ? INK : PAPER;
	}
	b = button_at(x, y);
	if (b >= 0) {
		if (label_pixel(buttons[b].label, x - buttons_x, y - buttons_y - b * button_step))
			return INK;
		return sent_buttons & buttons[b].mask ? BUTTON_DOWN : BUTTON_UP;
	}
	return BACKGROUND;
}

static void draw(int x, int y, int w, int h)
{
	uint16_t line[MAX_WIDTH];
	int right = x + w < width ? x + w : width, bottom = y + h < height ? y + h : height;

	x = x < 0 ? 0 : x;
	y = y < 0 ? 0 : y;
	if (x >= right)
		return;
	/* The display lines of one panel row are equal away from the pointer. */
	bool panel_only = on_panel(x, panel_y) && on_panel(right - 1, panel_y);
	int drawn = -1;

	for (; y < bottom; y++) {
		bool plain = panel_only && on_panel(x, y) &&
			     (y < pointer_y || y >= pointer_y + ARROW_HEIGHT);
		int row = plain ? (y - panel_y) / scale : -1;

		if (!plain || row != drawn)
			for (int i = x; i < right; i++)
				line[i] = pixel(i, y);
		drawn = row;
		memcpy(pixels + (size_t)y * stride + x, line + x, (size_t)(right - x) * 2);
	}
}

/* For an output that is off: the preferred mode, or the first one that fits. */
static const drmModeModeInfo *find_mode(const drmModeConnector *c)
{
	const drmModeModeInfo *first = NULL;

	for (int i = 0; i < c->count_modes; i++) {
		const drmModeModeInfo *m = &c->modes[i];

		if (m->hdisplay > MAX_WIDTH || m->vdisplay > MAX_HEIGHT)
			continue;
		if (m->type & DRM_MODE_TYPE_PREFERRED)
			return m;
		if (!first)
			first = m;
	}
	return first;
}

/* The CRTC driving the connector now, or the first one that can. */
static uint32_t find_crtc(const drmModeRes *res, const drmModeConnector *c)
{
	uint32_t crtc = 0;

	for (int pass = 0; pass < 2 && !crtc; pass++)
		for (int i = 0; i < c->count_encoders && !crtc; i++) {
			drmModeEncoderPtr e = drmModeGetEncoder(drm, c->encoders[i]);

			if (!e)
				continue;
			if (pass == 0 && e->encoder_id == c->encoder_id)
				crtc = e->crtc_id;
			for (int j = 0; pass == 1 && j < res->count_crtcs && !crtc; j++)
				if (e->possible_crtcs & (1u << j))
					crtc = res->crtcs[j];
			drmModeFreeEncoder(e);
		}
	return crtc;
}

static bool failed(const char *what)
{
	fprintf(stderr, "wikireaderd: %s: %s\r\n", what, strerror(errno));
	return false;
}

static bool display_open(const char *path)
{
	drmModeModeInfo mode;
	drmModeRes *res;
	uint32_t crtc = 0;

	drm = open(path, O_RDWR | O_CLOEXEC);
	if (drm < 0)
		return failed(path);
	res = drmModeGetResources(drm);
	if (!res)
		return failed(path);
	for (int i = 0; i < res->count_connectors && !crtc; i++) {
		drmModeConnectorPtr c = drmModeGetConnector(drm, res->connectors[i]);
		const drmModeModeInfo *m;

		if (!c)
			continue;
		if (c->connection == DRM_MODE_CONNECTED && (m = find_mode(c))) {
			crtc = find_crtc(res, c);
			connector_id = c->connector_id;
			mode = *m;
		}
		drmModeFreeConnector(c);
	}
	drmModeFreeResources(res);
	if (!crtc) {
		fprintf(stderr, "wikireaderd: a connected output was not found on %s\r\n", path);
		return false;
	}
	saved_crtc = drmModeGetCrtc(drm, crtc);
	if (saved_crtc && saved_crtc->mode_valid && saved_crtc->mode.hdisplay <= MAX_WIDTH &&
	    saved_crtc->mode.vdisplay <= MAX_HEIGHT)
		mode = saved_crtc->mode;

	width = mode.hdisplay;
	height = mode.vdisplay;
	unit = height >= 2 * 1080 ? height / 1080 : 1;
	scale = (width - BUTTON_COLUMN) / WR_WIDTH;
	if (scale > height / WR_HEIGHT)
		scale = height / WR_HEIGHT;
	if (scale < 1) {
		fprintf(stderr, "wikireaderd: %s is too small for the panel\r\n", mode.name);
		return false;
	}
	panel_x = (width - BUTTON_COLUMN - WR_WIDTH * scale) / 2;
	panel_y = (height - WR_HEIGHT * scale) / 2;
	button_step = BUTTON_HEIGHT + BUTTON_GAP;
	buttons_x = panel_x + WR_WIDTH * scale + (BUTTON_COLUMN - BUTTON_WIDTH) / 2;
	buttons_y = (height - 3 * button_step + BUTTON_GAP) / 2;
	pointer_x = panel_x + WR_WIDTH * scale / 2;
	pointer_y = panel_y + WR_HEIGHT * scale / 2;

	struct drm_mode_create_dumb create = {
		.width = (uint32_t)width, .height = (uint32_t)height, .bpp = 16,
	};
	if (drmIoctl(drm, DRM_IOCTL_MODE_CREATE_DUMB, &create) < 0)
		return failed("allocating the framebuffer");
	dumb_handle = create.handle;
	pixels_size = create.size;
	stride = (int)create.pitch / 2;

	uint32_t handles[4] = { create.handle }, pitches[4] = { create.pitch }, offsets[4] = { 0 };
	struct drm_mode_map_dumb map = { .handle = create.handle };

	if (drmModeAddFB2(drm, create.width, create.height, DRM_FORMAT_RGB565, handles, pitches,
			  offsets, &fb_id, 0) < 0)
		return failed("adding the framebuffer");
	if (drmIoctl(drm, DRM_IOCTL_MODE_MAP_DUMB, &map) < 0)
		return failed("mapping the framebuffer");
	void *mapped = mmap(NULL, pixels_size, PROT_READ | PROT_WRITE, MAP_SHARED, drm,
			    (off_t)map.offset);
	if (mapped == MAP_FAILED)
		return failed("mapping the framebuffer");
	pixels = mapped;
	draw(0, 0, width, height);

	if (drmModeSetCrtc(drm, crtc, fb_id, 0, 0, &connector_id, 1, &mode) < 0)
		return failed(mode.name);
	fprintf(stderr, "wikireaderd: the panel is on %s at %s, %u Hz, scale %d\r\n", path,
		mode.name, mode.vrefresh, scale);
	return true;
}

/* Puts back the output configuration found by display_open(). */
static void display_close(void)
{
	if (drm < 0)
		return;
	if (saved_crtc && saved_crtc->mode_valid)
		drmModeSetCrtc(drm, saved_crtc->crtc_id, saved_crtc->buffer_id, saved_crtc->x,
			       saved_crtc->y, &connector_id, 1, &saved_crtc->mode);
	if (fb_id)
		drmModeRmFB(drm, fb_id);
	if (pixels)
		munmap(pixels, pixels_size);
	if (dumb_handle) {
		struct drm_mode_destroy_dumb destroy = { .handle = dumb_handle };

		drmIoctl(drm, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
	}
	close(drm);
	drm = -1;
}

#define INPUTS	16
static struct input {
	int fd;
	char path[280];
} inputs[INPUTS];
static unsigned ninputs;

#define BITS_LONG	(8 * sizeof(long))
#define BIT_SET(bits, n)	((bits)[(n) / BITS_LONG] >> ((n) % BITS_LONG) & 1)

static void open_input(const char *path)
{
	unsigned long keys[KEY_CNT / BITS_LONG + 1] = { 0 }, rel[REL_CNT / BITS_LONG + 1] = { 0 };
	int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	char name[64] = "";

	if (fd < 0)
		return;
	ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys);
	ioctl(fd, EVIOCGBIT(EV_REL, sizeof rel), rel);
	bool keyboard = BIT_SET(keys, KEY_F1) && BIT_SET(keys, KEY_S);
	bool mouse = BIT_SET(rel, REL_X) && BIT_SET(rel, REL_Y) && BIT_SET(keys, BTN_LEFT);

	if ((!keyboard && !mouse) || ioctl(fd, EVIOCGRAB, 1) < 0) {
		close(fd);
		return;
	}
	ioctl(fd, EVIOCGNAME(sizeof name), name);
	inputs[ninputs].fd = fd;
	snprintf(inputs[ninputs++].path, sizeof inputs[0].path, "%s", path);
	fprintf(stderr, "wikireaderd: using %s, %s\r\n", path, name);
}

/* Opens the devices that are not open yet, at most once a second. */
static void scan_inputs(void)
{
	static time_t last;
	time_t now = time(NULL);
	struct dirent *d;
	DIR *dir;

	if (now == last || !(dir = opendir("/dev/input")))
		return;
	last = now;
	while ((d = readdir(dir)) && ninputs < INPUTS) {
		char path[280];
		bool open_already = false;

		if (strncmp(d->d_name, "event", 5))
			continue;
		snprintf(path, sizeof path, "/dev/input/%s", d->d_name);
		for (unsigned i = 0; i < ninputs; i++)
			open_already |= !strcmp(inputs[i].path, path);
		if (!open_already)
			open_input(path);
	}
	closedir(dir);
}

static int clamp(int v, int limit)
{
	return v < 0 ? 0 : v >= limit ? limit - 1 : v;
}

/* Sends a press, a move or a release, waiting while the touch FIFO is full. */
static void touch(struct wrhost *w, bool down)
{
	unsigned x = (unsigned)clamp((pointer_x - panel_x) / scale, WR_WIDTH);
	unsigned y = (unsigned)clamp((pointer_y - panel_y) / scale, WR_HEIGHT);

	for (int i = 0; i < 100 && !wrhost_touch(w, x, y, down); i++)
		usleep(1000);
}

static void update_buttons(struct wrhost *w)
{
	unsigned now = mouse_button | held_keys, changed = now ^ sent_buttons;

	if (!changed)
		return;
	sent_buttons = now;
	wrhost_buttons(w, now);
	for (int i = 0; i < 3; i++)
		if (changed & buttons[i].mask)
			draw(buttons_x, buttons_y + i * button_step, BUTTON_WIDTH, BUTTON_HEIGHT);
}

static unsigned button_for(unsigned key)
{
	switch (key) {
	case KEY_F1: case KEY_S: return WR_BUTTON_SEARCH;
	case KEY_F2: case KEY_H: return WR_BUTTON_HISTORY;
	case KEY_F3: case KEY_R: return WR_BUTTON_RANDOM;
	default: return 0;
	}
}

static void key_event(struct wrhost *w, unsigned key, bool down)
{
	if (key == BTN_LEFT) {
		int b = button_at(pointer_x, pointer_y);

		if (down && on_panel(pointer_x, pointer_y)) {
			finger = true;
			touch(w, true);
		} else if (down && b >= 0) {
			mouse_button = buttons[b].mask;
		} else if (!down) {
			if (finger)
				touch(w, false);
			finger = false;
			mouse_button = 0;
		}
	} else if (down) {
		held_keys |= button_for(key);
	} else {
		held_keys &= ~button_for(key);
	}
	update_buttons(w);
}

static void service_inputs(struct wrhost *w, const struct pollfd *p, unsigned n)
{
	int old_x = pointer_x, old_y = pointer_y;

	for (unsigned i = n; i-- > 0;) {
		struct input_event ev[64];
		ssize_t got;

		if (!p[i].revents)
			continue;
		while ((got = read(inputs[i].fd, ev, sizeof ev)) > 0)
			for (size_t k = 0; k < (size_t)got / sizeof ev[0]; k++) {
				if (ev[k].type == EV_REL && ev[k].code == REL_X)
					pointer_x = clamp(pointer_x + ev[k].value * unit, width);
				else if (ev[k].type == EV_REL && ev[k].code == REL_Y)
					pointer_y = clamp(pointer_y + ev[k].value * unit, height);
				else if (ev[k].type == EV_KEY && ev[k].value != 2)
					key_event(w, ev[k].code, ev[k].value);
			}
		if (got < 0 && errno != EAGAIN && errno != EINTR) {
			/* Unplugged: release everything, and move the last open
			 * device into the slot. */
			close(inputs[i].fd);
			inputs[i] = inputs[--ninputs];
			held_keys = 0;
			key_event(w, BTN_LEFT, false);
		}
	}
	if (pointer_x == old_x && pointer_y == old_y)
		return;
	draw(old_x, old_y, ARROW_WIDTH, ARROW_HEIGHT);
	draw(pointer_x, pointer_y, ARROW_WIDTH, ARROW_HEIGHT);
	/* One move for each pass, because the touch line runs at 9600 baud. */
	if (finger)
		touch(w, true);
}

static void update_panel(struct wrhost *w)
{
	static uint32_t last_frame = ~0u;
	uint32_t frame = w->ops->read(w->ctx, WR_FRAMES);
	bool off = wrhost_status(w) & WR_STATUS_POWERED_OFF;

	if (frame == last_frame && off == powered_off)
		return;
	last_frame = frame;
	wrhost_image(w, words);
	for (int y = 0; y < WR_HEIGHT; y++) {
		if (off == powered_off && !memcmp(&words[y * 8], &shown[y * 8], 32))
			continue;
		memcpy(&shown[y * 8], &words[y * 8], 32);
		if (off == powered_off)
			draw(panel_x, panel_y + y * scale, WR_WIDTH * scale, scale);
	}
	if (off != powered_off) {
		powered_off = off;
		draw(panel_x, panel_y, WR_WIDTH * scale, WR_HEIGHT * scale);
	}
}

bool wr_board_run(struct wrhost *w, const char *path, atomic_bool *quit)
{
	bool ok = display_open(path);

	while (ok && !atomic_load(quit)) {
		struct pollfd p[INPUTS];
		unsigned n;

		scan_inputs();
		n = ninputs;
		for (unsigned i = 0; i < n; i++)
			p[i] = (struct pollfd){ .fd = inputs[i].fd, .events = POLLIN };
		if (poll(p, n, 10) > 0) {
			service_inputs(w, p, n);
			/* A mouse can report 1000 times a second. */
			usleep(8000);
		}
		update_panel(w);
	}
	display_close();
	while (ninputs)
		close(inputs[--ninputs].fd);
	return ok;
}
