/*
 * The C33 Linux machine's ARM side (kv260/rtl/kv260_c33_linux.sv): loads
 * the kernel and the device tree, serves the virtio devices and the power
 * register, and makes the terminal the C33's serial console.
 *
 *   c33-linuxd [-x] [-r] [-B MODE] [-w | -o] [-t TAP] -k VMLINUX -d DTB [-b DISK]
 *
 *   -k  kernel ELF, each segment loaded at the segment's physical address
 *   -d  flattened device tree; the tree's memory node is set to the guest RAM
 *       size, and it is placed 4 MiB below the top of guest RAM
 *   -b  disk image for the virtio block device
 *   -r  open the disk read-only
 *   -B  disk I/O mode: inline, flush (default) or worker
 *   -t  connect the virtio network device to this TAP interface, which must
 *       exist (ip tuntap add TAP mode tap); without it frames are dropped
 *   -x  extended personality: the MMU kernel (kv260/MMU.md)
 *   -w  show the framebuffer in a window; the window's keyboard and pointer
 *       are the virtio keyboard and an absolute virtio pointer
 *   -o  show the framebuffer on the board display output, scanned out of
 *       guest RAM by the PS display controller, and make the USB keyboards
 *       and mice on the board the virtio keyboard and mouse (c33-board.c)
 *
 * The fabric must be loaded (xmutil loadapp kv260-c33-linux) and the
 * wikireader-kv260 driver bound, which provides /dev/c33-linux. Its
 * ram_mib parameter sets the guest RAM. Ctrl-] quits.
 *
 * Every access to guest RAM goes through the fabric's window and the
 * machine's caches, so the daemon and the core use one copy. The window is
 * strongly ordered device memory: each transfer is naturally aligned. A barrier
 * separates the copies from the register write that completes a forwarded
 * access.
 *
 * With -w, the main loop copies the framebuffer out through the window
 * once every FRAME_PERIOD_MS, FRAME_SLICE_ROWS rows between two services
 * of the machine, and redraws the window when the copy differs from the
 * last one shown. A whole copy is 1.5 MiB of 128-bit reads
 * through the machine's caches.
 *
 * With -o, the fabric writes the framebuffer through to memory (the
 * write-through range registers), so the display controller reads every
 * store of the guest without the machine's caches.
 *
 * A forwarded load holds the machine's data port until it is answered, so
 * a window access made while one waits never completes. The virtio code
 * uses the window while it handles a forwarded store, when the slot holds
 * the store. For input, TAP frames, disk completions and the framebuffer
 * copy, set the hold bit and check for an empty slot before using the
 * window.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <SDL.h>

#include "c33-board.h"
#include "blk-worker.h"
#include "c33-window.h"
#include "wikireader-kv260.h"
#include "c33linux.h"
#include "goldfish-rtc.h"
#include "virtio.h"

/* Ctrl-] on the console ends the run. */
#define CONSOLE_QUIT	0x1d

/* The interval between the starts of two framebuffer copies. */
#define FRAME_PERIOD_MS	100
/* The rows copied between two services of the machine, 32 KiB. */
#define FRAME_SLICE_ROWS	16

/* <linux/input-event-codes.h> */
#define EV_SYN		0x00
#define EV_KEY		0x01
#define EV_REL		0x02
#define EV_ABS		0x03
#define BTN_LEFT	0x110
#define BTN_RIGHT	0x111
#define BTN_MIDDLE	0x112
#define REL_WHEEL	0x08
#define ABS_X		0x00
#define ABS_Y		0x01

static volatile uint32_t *regs;
static volatile uint8_t *window;
static uint64_t ram_size;
static int device = -1, tap = -1;
static volatile sig_atomic_t signalled;
static struct termios saved_tty;
static bool tty_raw;
/* The control register while the machine runs. */
static uint32_t run_control;

static void barrier(void)
{
#if defined(__aarch64__)
	__asm__ volatile ("dsb sy" ::: "memory");
#else
	__sync_synchronize();
#endif
}

static uint32_t reg_read(uint32_t offset)
{
	return regs[offset / 4];
}

/* Earlier window copies are complete in the fabric before the write. */
static void reg_write(uint32_t offset, uint32_t value)
{
	barrier();
	regs[offset / 4] = value;
}

/*
 * CPU clocks since the first boot. The register is 32 bits wide, wraps after
 * about 31 s at 140 MHz and is cleared while the core is in reset, so this is
 * called on each pass of the main loop and before a stop or a restart.
 */
static uint64_t run_clocks;
static uint32_t last_clocks;

static void count_clocks(void)
{
	uint32_t now = reg_read(C33_REG_RUN_CLOCKS);

	run_clocks += (uint32_t)(now - last_clocks);
	last_clocks = now;
}

/* Guest RAM through the window. */
static bool in_ram(uint64_t addr, uint32_t len)
{
	return addr >= C33_GUEST_BASE && addr - C33_GUEST_BASE <= ram_size &&
	       len <= ram_size - (addr - C33_GUEST_BASE);
}

/* A DMA burst amortizes the interrupt and syscall for large disk
 * buffers and SDL slices. Keep ring and packet accesses on the CPU.
 */
static bool read_window(uint32_t offset, void *dst, uint32_t len)
{
	static bool dma = true;

	if (dma && len >= 16384 && len <= WIKIREADER_WINDOW_MAX && !((offset | len) & 15)) {
		struct wikireader_read_window request = {
			.user = (uintptr_t)dst, .offset = offset, .size = len,
		};
		barrier();
		if (!ioctl(device, WIKIREADER_IOC_READ_WINDOW, &request))
			return true;
		if (errno != ENOTTY && errno != EOPNOTSUPP) {
			perror("c33-linuxd: window DMA");
			return false;
		}
		dma = false;
	}
	window_read(window + offset, dst, len);
	return true;
}

static bool guest_read(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	(void)ctx;
	if (!in_ram(addr, len))
		return false;
	return read_window((uint32_t)(addr - C33_GUEST_BASE), dst, len);
}

static bool guest_write(void *ctx, uint64_t addr, const void *src, uint32_t len)
{
	(void)ctx;
	if (!in_ram(addr, len))
		return false;
	window_write(window + (uint32_t)(addr - C33_GUEST_BASE), src, len);
	return true;
}

/*
 * The virtio lines into the machine's interrupt controller: port inputs
 * 0-3 and key input 1, vectors 16-19 and 21. A device's level is
 * kept in lines_wanted and written after the access that changed it.
 */
struct slot {
	struct virtio_dev *dev;
	uint32_t bit;
};
static struct slot slots[C33_VIRTIO_SLOTS];
static uint32_t lines_wanted, lines_written;

static void slot_irq(void *ctx, bool level)
{
	struct slot *s = ctx;

	lines_wanted = level ? lines_wanted | s->bit : lines_wanted & ~s->bit;
}

static void attach(unsigned index, struct virtio_dev *d, uint32_t bit)
{
	slots[index] = (struct slot){ d, bit };
	d->read = guest_read;
	d->write = guest_write;
	d->set_irq = slot_irq;
	d->ctx = &slots[index];
}

static void sync_lines(void)
{
	if (lines_wanted != lines_written) {
		lines_written = lines_wanted;
		reg_write(C33_REG_LINES, lines_written);
	}
}

/*
 * Holds new forwarded accesses. Returns true when the slot is empty, so the
 * window can be used until machine_release(); otherwise releases the hold
 * and returns false.
 */
static bool machine_hold(void)
{
	reg_write(C33_REG_CONTROL, run_control | C33_CONTROL_HOLD);
	if (reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD) {
		reg_write(C33_REG_CONTROL, run_control);
		return false;
	}
	return true;
}

static void machine_release(void)
{
	reg_write(C33_REG_CONTROL, run_control);
}

/* Whether the fabric has the hold bit; the core is held in reset after. */
static bool fabric_has_hold(void)
{
	bool has;

	reg_write(C33_REG_CONTROL, C33_CONTROL_HOLD);
	has = reg_read(C33_REG_CONTROL) & C33_CONTROL_HOLD;
	reg_write(C33_REG_CONTROL, 0);
	return has;
}

static void tap_send(void *ctx, const void *frame, size_t len)
{
	(void)ctx;
	if (tap >= 0 && write(tap, frame, len) < 0 && errno != EAGAIN)
		perror("tap");
}

static int open_tap(const char *name)
{
	struct ifreq ifr = { .ifr_flags = IFF_TAP | IFF_NO_PI };
	int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK);

	if (fd < 0)
		return -1;
	snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
	if (ioctl(fd, TUNSETIFF, &ifr) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

/* The kernel image and device tree, kept for restarts. */
static struct c33_image image;

/* The loader: hold the core, copy the kernel and tree, release the core. */
static void boot(uint32_t control)
{
	reg_write(C33_REG_CONTROL, 0);
	last_clocks = 0;
	for (unsigned i = 0; i < image.nsegments; i++) {
		const struct c33_segment *s = &image.segments[i];

		window_write(window + (s->paddr - C33_GUEST_BASE), s->bytes, s->memsz);
	}
	window_write(window + (image.tree_address - C33_GUEST_BASE), image.tree, (uint32_t)image.tree_len);
	reg_write(C33_REG_ENTRY, image.entry);
	reg_write(C33_REG_TREE, image.tree_address);
	lines_written = 0;
	reg_write(C33_REG_LINES, 0);
	reg_write(C33_REG_CONTROL, control);
	fprintf(stderr, "c33-linuxd: entry %#x, device tree at %#x\r\n", image.entry,
		image.tree_address);
}

/* One forwarded access: a virtio register or the power register. */
static uint32_t forward(void)
{
	uint32_t request = reg_read(C33_REG_FORWARD);
	bool store = request & (1u << 30);
	unsigned size = 1u << ((request >> 28) & 3);
	uint32_t offset = request & 0xfffff;
	uint32_t value = store ? reg_read(C33_REG_FORWARD_DATA) : 0, power = 0;

	if (offset < C33_VIRTIO_SLOTS * C33_VIRTIO_STRIDE) {
		struct slot *s = &slots[offset >> 12];
		uint32_t off = offset & 0xfff;

		if (off >= VIRTIO_MMIO_SIZE)
			value = 0;
		else if (store)
			virtio_mmio_write(s->dev, off, size, value);
		else
			value = virtio_mmio_read(s->dev, off, size);
	} else if (offset - C33_RTC_OFFSET < GOLDFISH_RTC_SIZE) {
		value = store ? 0 : goldfish_rtc_read(offset - C33_RTC_OFFSET);
	} else {
		if (offset == C33_POWER_OFFSET && store &&
		    (value == C33_POWER_OFF || value == C33_POWER_RESTART))
			power = value;
		value = 0;
	}
	reg_write(C33_REG_FORWARD_DONE, value);
	return power;
}

static void restore_tty(void)
{
	if (tty_raw)
		tcsetattr(STDIN_FILENO, TCSANOW, &saved_tty);
}

static void note_signal(int sig)
{
	(void)sig;
	signalled = 1;
}

#define FB_PIXELS	(C33_FB_WIDTH * C33_FB_HEIGHT)

static uint64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}

/*
 * Linux key codes for the USB HID keyboard usages 0x00-0x67, which are
 * SDL's scancodes (the table of drivers/hid/hid-input.c).
 */
static const uint8_t hid_keys[0x68] = {
	  0,   0,   0,   0,  30,  48,  46,  32,  18,  33,  34,  35,  23,  36,  37,  38,
	 50,  49,  24,  25,  16,  19,  31,  20,  22,  47,  17,  45,  21,  44,   2,   3,
	  4,   5,   6,   7,   8,   9,  10,  11,  28,   1,  14,  15,  57,  12,  13,  26,
	 27,  43,  43,  39,  40,  41,  51,  52,  53,  58,  59,  60,  61,  62,  63,  64,
	 65,  66,  67,  68,  87,  88,  99,  70, 119, 110, 102, 104, 111, 107, 109, 106,
	105, 108, 103,  69,  98,  55,  74,  78,  96,  79,  80,  81,  75,  76,  77,  71,
	 72,  73,  82,  83,  86, 127, 116, 117,
};

/* The modifiers, usages 0xe0-0xe7. */
static const uint8_t hid_modifiers[8] = { 29, 42, 56, 125, 97, 54, 100, 126 };

static unsigned linux_key(SDL_Scancode sc)
{
	if ((unsigned)sc < sizeof hid_keys)
		return hid_keys[sc];
	if (sc >= SDL_SCANCODE_LCTRL && sc <= SDL_SCANCODE_RGUI)
		return hid_modifiers[sc - SDL_SCANCODE_LCTRL];
	return 0;
}

/*
 * The window, and the framebuffer copy in progress: row is the next row
 * to copy, or C33_FB_HEIGHT between copies, and changed is set when a row
 * of the copy differs from frame, the copy shown last.
 */
struct display {
	SDL_Window *win;
	SDL_Renderer *ren;
	SDL_Texture *tex;
	uint32_t offset;
	unsigned row;
	uint64_t next_copy;
	bool changed, repaint;
	uint16_t frame[FB_PIXELS];
};

static bool display_open(struct display *d, uint32_t framebuffer)
{
	if (SDL_Init(SDL_INIT_VIDEO) != 0) {
		fprintf(stderr, "SDL: %s\n", SDL_GetError());
		return false;
	}
	d->win = SDL_CreateWindow("C33 Linux", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
				  C33_FB_WIDTH, C33_FB_HEIGHT, SDL_WINDOW_RESIZABLE);
	d->ren = d->win ? SDL_CreateRenderer(d->win, -1, 0) : NULL;
	d->tex = d->ren ? SDL_CreateTexture(d->ren, SDL_PIXELFORMAT_RGB565,
					    SDL_TEXTUREACCESS_STREAMING,
					    C33_FB_WIDTH, C33_FB_HEIGHT) : NULL;
	if (!d->tex) {
		fprintf(stderr, "SDL: %s\n", SDL_GetError());
		return false;
	}
	SDL_RenderSetLogicalSize(d->ren, C33_FB_WIDTH, C33_FB_HEIGHT);
	d->offset = framebuffer - C33_GUEST_BASE;
	d->row = C33_FB_HEIGHT;
	d->repaint = true;
	return true;
}

static void send_pointer(struct virtio_input *pointer, int x, int y)
{
	x = x < 0 ? 0 : x >= C33_FB_WIDTH ? C33_FB_WIDTH - 1 : x;
	y = y < 0 ? 0 : y >= C33_FB_HEIGHT ? C33_FB_HEIGHT - 1 : y;
	virtio_input_event(pointer, EV_ABS, ABS_X,
			   (uint32_t)(x * VIRTIO_INPUT_ABS_MAX / (C33_FB_WIDTH - 1)));
	virtio_input_event(pointer, EV_ABS, ABS_Y,
			   (uint32_t)(y * VIRTIO_INPUT_ABS_MAX / (C33_FB_HEIGHT - 1)));
}

/* The next slice of the framebuffer copy, if one is due; the machine is held. */
static void display_copy(struct display *d)
{
	static uint16_t slice[FRAME_SLICE_ROWS * C33_FB_WIDTH];

	if (d->row == C33_FB_HEIGHT) {
		if (now_ms() < d->next_copy)
			return;
		d->next_copy = now_ms() + FRAME_PERIOD_MS;
		d->row = 0;
		d->changed = false;
	}

	unsigned rows = C33_FB_HEIGHT - d->row < FRAME_SLICE_ROWS ?
			C33_FB_HEIGHT - d->row : FRAME_SLICE_ROWS;
	uint16_t *dst = d->frame + d->row * C33_FB_WIDTH;
	size_t len = (size_t)rows * C33_FB_STRIDE;

	if (!read_window(d->offset + d->row * C33_FB_STRIDE, slice, (uint32_t)len))
		return;
	if (memcmp(slice, dst, len)) {
		memcpy(dst, slice, len);
		d->changed = true;
	}
	d->row += rows;
	if (d->row == C33_FB_HEIGHT && d->changed) {
		SDL_UpdateTexture(d->tex, NULL, d->frame, C33_FB_STRIDE);
		d->repaint = true;
	}
}

/*
 * The window's events to the keyboard and pointer; the machine is held.
 * Returns false when the window is closed.
 */
static bool display_input(struct display *d, struct virtio_input *keyboard,
			  struct virtio_input *pointer)
{
	SDL_Event e;
	unsigned code;

	while (SDL_PollEvent(&e)) {
		switch (e.type) {
		case SDL_QUIT:
			return false;
		case SDL_WINDOWEVENT:
			if (e.window.event == SDL_WINDOWEVENT_EXPOSED ||
			    e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
				d->repaint = true;
			break;
		case SDL_KEYDOWN:
		case SDL_KEYUP:
			/* The guest repeats held keys itself (EV_REP). */
			if (e.key.repeat || !(code = linux_key(e.key.keysym.scancode)))
				break;
			virtio_input_event(keyboard, EV_KEY, (uint16_t)code, e.type == SDL_KEYDOWN);
			virtio_input_event(keyboard, EV_SYN, 0, 0);
			break;
		case SDL_MOUSEMOTION:
			send_pointer(pointer, e.motion.x, e.motion.y);
			virtio_input_event(pointer, EV_SYN, 0, 0);
			break;
		case SDL_MOUSEBUTTONDOWN:
		case SDL_MOUSEBUTTONUP:
			code = e.button.button == SDL_BUTTON_LEFT ? BTN_LEFT :
			       e.button.button == SDL_BUTTON_RIGHT ? BTN_RIGHT :
			       e.button.button == SDL_BUTTON_MIDDLE ? BTN_MIDDLE : 0;
			if (!code)
				break;
			send_pointer(pointer, e.button.x, e.button.y);
			virtio_input_event(pointer, EV_KEY, (uint16_t)code,
					   e.type == SDL_MOUSEBUTTONDOWN);
			virtio_input_event(pointer, EV_SYN, 0, 0);
			break;
		case SDL_MOUSEWHEEL:
			if (!e.wheel.y)
				break;
			virtio_input_event(pointer, EV_REL, REL_WHEEL, (uint32_t)e.wheel.y);
			virtio_input_event(pointer, EV_SYN, 0, 0);
			break;
		}
	}
	return true;
}

/* A redraw when a copy has changed or the window was exposed. */
static void display_draw(struct display *d)
{
	if (d->repaint) {
		SDL_RenderClear(d->ren);
		SDL_RenderCopy(d->ren, d->tex, NULL, NULL);
		SDL_RenderPresent(d->ren);
		d->repaint = false;
	}
}

static void usage(void)
{
	fprintf(stderr, "usage: c33-linuxd [-x] [-r] [-B inline|flush|worker] [-w | -o] "
			"[-t TAP] -k VMLINUX -d DTB [-b DISK]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *kernel = NULL, *dtb_path = NULL, *disk = NULL, *tap_name = NULL;
	bool readonly = false, extended = false, show = false, output = false;
	static struct virtio_blk blk;
	struct virtio_blk_worker worker;
	int ready = -1;
	enum virtio_blk_mode disk_mode = BLK_FLUSH_ONLY;
	static struct virtio_net net;
	static struct virtio_input keyboard, mouse;
	static struct virtio_dev rng;
	static struct display display;
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xc3, 0x30, 0x01 };
	const char *stop = NULL;
	char err[256];
	int opt, fd;

	while ((opt = getopt(argc, argv, "k:d:b:rB:t:wox")) != -1) {
		switch (opt) {
		case 'k': kernel = optarg; break;
		case 'd': dtb_path = optarg; break;
		case 'b': disk = optarg; break;
		case 'r': readonly = true; break;
		case 'B': disk_mode = virtio_blk_parse_mode(optarg); break;
		case 't': tap_name = optarg; break;
		case 'w': show = true; break;
		case 'o': output = true; break;
		case 'x': extended = true; break;
		default: usage();
		}
	}
	if (!kernel || !dtb_path || optind != argc || (show && output) || disk_mode == BLK_INVALID)
		usage();

	device = open("/dev/c33-linux", O_RDWR);
	if (device < 0) {
		perror("/dev/c33-linux");
		return 1;
	}
	regs = mmap(NULL, C33_REG_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, device, 0);
	if (regs == MAP_FAILED) {
		perror("mmap registers");
		return 1;
	}
	if (reg_read(C33_REG_ID) != C33_ID) {
		fprintf(stderr, "c33-linuxd: the fabric's ID register reads %#x, not C33L\n",
			reg_read(C33_REG_ID));
		return 1;
	}
	ram_size = (uint64_t)reg_read(C33_REG_RAM_MIB) << 20;
	window = mmap(NULL, ram_size, PROT_READ | PROT_WRITE, MAP_SHARED, device, C33_REG_SIZE);
	if (window == MAP_FAILED) {
		perror("mmap guest RAM window");
		return 1;
	}

	const uint32_t cpu_hz = reg_read(C33_REG_CLOCK_HZ);
	if (!c33_image_load(&image, kernel, dtb_path, ram_size, cpu_hz, err, sizeof err)) {
		fprintf(stderr, "c33-linuxd: %s\n", err);
		return 1;
	}

	fd = disk ? open(disk, readonly ? O_RDONLY : O_RDWR) : open("/dev/null", O_RDONLY);
	if (fd < 0 || !virtio_blk_init(&blk, fd, readonly || !disk)) {
		perror(disk ? disk : "/dev/null");
		return 1;
	}
	virtio_net_init(&net, mac);
	net.send = tap_send;
	if (tap_name && (tap = open_tap(tap_name)) < 0) {
		perror(tap_name);
		return 1;
	}
	virtio_input_init(&keyboard, VIRTIO_INPUT_KEYBOARD);
	virtio_input_init(&mouse, show ? VIRTIO_INPUT_TABLET : VIRTIO_INPUT_MOUSE);
	attach(0, &blk.dev, 1);
	attach(1, &net.dev, 2);
	attach(2, &keyboard.dev, 4);
	attach(3, &mouse.dev, 16);
	virtio_rng_init(&rng);
	attach(4, &rng, 8);

	if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tty) == 0) {
		struct termios raw = saved_tty;

		cfmakeraw(&raw);
		raw.c_oflag |= OPOST | ONLCR;
		tty_raw = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
		atexit(restore_tty);
	}
	if (show && !display_open(&display, image.framebuffer))
		return 1;
	if (output) {
		const uint32_t first = image.framebuffer - C33_GUEST_BASE;
		const uint32_t end = first + C33_SCANOUT_SIZE;

		/* The range is written through before the framebuffer is cleared. */
		reg_write(C33_REG_WT_FIRST, first);
		reg_write(C33_REG_WT_END, end);
		if (reg_read(C33_REG_WT_END) != end) {
			fprintf(stderr, "c33-linuxd: -o needs the write-through range registers, "
				"which this bitstream lacks\r\n");
			return 1;
		}
		reg_write(C33_REG_CONTROL, 0);
		static const uint8_t black[C33_FB_STRIDE];

		for (uint32_t row = 0; row < C33_FB_HEIGHT; row++)
			window_write(window + first + row * C33_FB_STRIDE, black, sizeof black);
		if (!board_display_open("/dev/dri/card0", device, first, end - first, err,
					sizeof err)) {
			fprintf(stderr, "c33-linuxd: %s\r\n", err);
			board_display_close();
			return 1;
		}
		atexit(board_display_close);
		board_input_scan();
	}
	signal(SIGINT, note_signal);
	signal(SIGTERM, note_signal);
	fprintf(stderr, "c33-linuxd: %llu MiB of guest RAM, %u MHz; Ctrl-] quits\r\n",
		(unsigned long long)(ram_size >> 20), cpu_hz / 1000000);

	bool can_hold = fabric_has_hold();
	if ((show || output || tap >= 0) && !can_hold) {
		fprintf(stderr, "c33-linuxd: -w, -o and -t need the hold bit of the control register, "
			"which this bitstream lacks\r\n");
		return 1;
	}
	if (disk && can_hold && disk_mode != BLK_INLINE) {
		ready = virtio_blk_worker_start(&worker, &blk, disk_mode);
		if (ready < 0)
			perror("c33-linuxd: falling back to synchronous disk I/O");
	}
	const uint32_t control = C33_CONTROL_RUN | (extended ? C33_CONTROL_EXTENDED : 0) |
				 C33_CONTROL_FORWARD_IRQ | C33_CONTROL_CONSOLE_IRQ | C33_CONTROL_STOP_IRQ;
	run_control = control;
	boot(control);

	/* The TAP is watched only while the guest has receive buffers. */
	bool rx_room = false;

	while (!stop) {
		struct pollfd p[4 + BOARD_INPUTS] = {
			{ .fd = device, .events = POLLIN },
			{ .fd = STDIN_FILENO, .events = POLLIN },
			{ .fd = rx_room ? tap : -1, .events = POLLIN },
			{ .fd = ready, .events = POLLIN },
		};
		unsigned ninputs = output ? board_input_pollfds(p + 4) : 0;
		uint32_t enable = 1, count;

		if (signalled) {
			stop = "signal";
			break;
		}
		int timeout = show && display.row < C33_FB_HEIGHT ? 0 : 10;

		if (output)
			timeout = board_input_timeout(now_ms(), timeout);
		if (poll(p, 4 + ninputs, timeout) < 0 && errno != EINTR)
			break;
		count_clocks();
		if ((p[0].revents & POLLIN) && read(device, &count, sizeof count) != sizeof count)
			break;

		/*
		 * Console input while the fabric's input FIFO has room. Each read
		 * follows a poll that reports a byte waiting, so a read from a
		 * terminal returns at once.
		 */
		if (p[1].revents & (POLLIN | POLLHUP)) {
			struct pollfd in = { .fd = STDIN_FILENO, .events = POLLIN };
			uint8_t c;

			while (!(reg_read(C33_REG_STATUS) & C33_STATUS_CONSOLE_FULL) &&
			       poll(&in, 1, 0) == 1 && read(STDIN_FILENO, &c, 1) == 1) {
				if (c == CONSOLE_QUIT && tty_raw) {
					stop = "console";
					break;
				}
				reg_write(C33_REG_CONSOLE_IN, c);
			}
		}

		/*
		 * If a forwarded access already occupies the slot, leave the
		 * completion readable and service the slot first. Otherwise
		 * prevent new forwarded accesses during the window copies.
		 */
		if (p[3].revents & (POLLERR | POLLHUP | POLLNVAL))
			stop = "disk worker";
		if ((show || output || tap >= 0 || (p[3].revents & POLLIN)) && machine_hold()) {
			if ((p[3].revents & POLLIN) && !virtio_blk_worker_complete(&worker))
				stop = "disk worker";
			if (output)
				board_input_service(p + 4, ninputs, now_ms(), &keyboard, &mouse);
			if (show && !display_input(&display, &keyboard, &mouse))
				stop = "window closed";
			if (show)
				display_copy(&display);
			if (rx_room && (p[2].revents & POLLIN)) {
				uint8_t frame[1514];
				ssize_t n;

				while (virtio_net_can_receive(&net) &&
				       (n = read(tap, frame, sizeof frame)) > 0)
					virtio_net_receive(&net, frame, (size_t)n);
			}
			rx_room = tap >= 0 && virtio_net_can_receive(&net);
			machine_release();
		}
		if (show)
			display_draw(&display);
		if (output)
			board_input_scan();
		if (stop)
			break;

		for (;;) {
			uint32_t status = reg_read(C33_REG_STATUS);

			if (status & (C33_STATUS_FAULT | C33_STATUS_DOUBLE_FAULT)) {
				if (status & C33_STATUS_DOUBLE_FAULT)
					fprintf(stderr, "\r\nc33-linuxd: double fault: pc %#x psr %#x "
						"address %#x cause %#x\r\n", reg_read(C33_REG_DF_PC),
						reg_read(C33_REG_DF_PSR), reg_read(C33_REG_DF_ADDRESS),
						reg_read(C33_REG_DF_CAUSE));
				else
					fprintf(stderr, "\r\nc33-linuxd: the core stopped on an "
						"unsupported instruction\r\n");
				stop = "core halted";
				break;
			}
			if (status & C33_STATUS_CONSOLE) {
				char out[256];
				size_t n = 0;
				uint32_t v;

				while (n < sizeof out && ((v = reg_read(C33_REG_CONSOLE_OUT)) & 0x100))
					out[n++] = (char)v;
				if (n && write(STDOUT_FILENO, out, n) < 0)
					stop = "stdout";
			}
			if (status & C33_STATUS_FORWARD) {
				uint32_t power = forward();

				if (power == C33_POWER_OFF)
					stop = "power off";
				else if (power == C33_POWER_RESTART) {
					count_clocks();
					virtio_reset(&blk.dev);
					boot(control);
				}
			}
			sync_lines();
			if (stop || !(status & (C33_STATUS_CONSOLE | C33_STATUS_FORWARD)))
				break;
		}
		if ((p[0].revents & POLLIN) && write(device, &enable, sizeof enable) != sizeof enable)
			break;
	}

	count_clocks();
	reg_write(C33_REG_CONTROL, 0);
	if (ready >= 0)
		virtio_blk_worker_stop(&worker);
	fprintf(stderr, "\r\nc33-linuxd: stopped (%s) after %llu clocks, %u AXI errors\r\n",
		stop ? stop : "error", (unsigned long long)run_clocks, reg_read(C33_REG_AXI_ERRORS));
	return stop && !strcmp(stop, "power off") ? 0 : 1;
}
