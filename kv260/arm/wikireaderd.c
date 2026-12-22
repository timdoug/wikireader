/*
 * The KV260 WikiReader's ARM side: serves the card image to the fabric,
 * shows the panel in a window, and turns the mouse into the touch panel.
 *
 *   wikireaderd [-r | -w] [-s SCALE] [-n | -o] [-p] card.img
 *
 *   -r  read-only card: guest writes fail (default: kept in memory)
 *   -w  write guest writes to the image
 *   -p  report SD request latency on exit
 *   -s  window scale, 3 by default
 *   -n  no window: console only, for a board without a display
 *   -o  show the panel on the board display output, with the USB mouse as the
 *       finger (wr-board.c)
 *
 * Keys in the window: F1 or S is the search button, F2 or H history, F3 or
 * R random. The terminal is the WikiReader's serial console; Ctrl-] quits.
 * Grifo powers the WikiReader off after two idle minutes; the window then
 * goes blank, and a click in it is the power switch.
 * The fabric must be loaded (xmutil loadapp kv260-wikireader) and the
 * wikireader-kv260 driver bound, which provides /dev/wikireader.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <termios.h>
#include <unistd.h>

#include <SDL.h>

#include "wr-board.h"
#include "wrhost.h"

#define REG_SIZE 0x10000

static volatile uint32_t *regs;
static int device = -1;
static atomic_bool quit;
static struct termios saved_tty;
static bool tty_raw;
static bool console_only;

static uint32_t reg_read(void *ctx, uint32_t offset)
{
	(void)ctx;
	return regs[offset / 4];
}

static void reg_write(void *ctx, uint32_t offset, uint32_t value)
{
	(void)ctx;
	regs[offset / 4] = value;
}

static const struct wrhost_ops ops = { reg_read, reg_write };

/* SD requests and console output, woken by the fabric's interrupt. */
static void *service(void *arg)
{
	struct wrhost *w = arg;

	while (!atomic_load(&quit)) {
		struct pollfd p = { .fd = device, .events = POLLIN };
		uint32_t count, enable = 1;

		if (poll(&p, 1, 100) < 0 && errno != EINTR)
			break;
		if (p.revents & POLLIN) {
			if (read(device, &count, sizeof count) != sizeof count)
				break;
		}
		for (;;) {
			bool busy = wrhost_service_sd(w);
			int c;
			char out[256];
			size_t n = 0;

			while (n < sizeof out && (c = wrhost_console_read(w)) >= 0)
				out[n++] = (char)c;
			if (n) {
				if (write(STDOUT_FILENO, out, n) < 0)
					break;
				busy = true;
			}
			if (!busy)
				break;
		}
		if (write(device, &enable, sizeof enable) != sizeof enable)
			break;
	}
	atomic_store(&quit, true);
	return NULL;
}

/* The terminal is the serial console. */
static void *keyboard(void *arg)
{
	struct wrhost *w = arg;
	unsigned char c;

	while (!atomic_load(&quit)) {
		struct pollfd p = { .fd = STDIN_FILENO, .events = POLLIN };

		if (poll(&p, 1, 100) <= 0)
			continue;
		ssize_t got = read(STDIN_FILENO, &c, 1);
		/* With a display, the end of the input leaves the reader running,
		 * for a start from a service or a script. */
		if (got == 0 && !console_only)
			return NULL;
		if (got != 1 || c == 0x1d)
			break;
		while (!wrhost_console_write(w, c) && !atomic_load(&quit))
			usleep(1000);
		/* The guest's UART overruns on back-to-back characters, which
		 * a paste would send, so input is spaced 3.3 ms apart. */
		usleep(3300);
	}
	atomic_store(&quit, true);
	return NULL;
}

static void restore_tty(void)
{
	if (tty_raw)
		tcsetattr(STDIN_FILENO, TCSANOW, &saved_tty);
}

static void stop(int sig)
{
	(void)sig;
	atomic_store(&quit, true);
}

static unsigned button_for(SDL_Keycode key)
{
	switch (key) {
	case SDLK_F1: case SDLK_s: return WR_BUTTON_SEARCH;
	case SDLK_F2: case SDLK_h: return WR_BUTTON_HISTORY;
	case SDLK_F3: case SDLK_r: return WR_BUTTON_RANDOM;
	default: return 0;
	}
}

static int show(struct wrhost *w, int scale)
{
	static uint32_t words[WR_IMAGE_WORDS], shown[WR_IMAGE_WORDS];
	static uint8_t grey[WR_WIDTH * WR_HEIGHT];
	static uint32_t argb[WR_WIDTH * WR_HEIGHT];
	unsigned buttons = 0;
	bool pressed = false, repaint = true;
	uint32_t last_frame = ~0u, last_off = ~0u;

	if (SDL_Init(SDL_INIT_VIDEO) != 0) {
		fprintf(stderr, "SDL: %s\n", SDL_GetError());
		return 1;
	}
	SDL_Window *win = SDL_CreateWindow("WikiReader", SDL_WINDOWPOS_CENTERED,
					   SDL_WINDOWPOS_CENTERED, WR_WIDTH * scale,
					   WR_HEIGHT * scale, 0);
	SDL_Renderer *ren = win ? SDL_CreateRenderer(win, -1, 0) : NULL;
	SDL_Texture *tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
						   SDL_TEXTUREACCESS_STREAMING,
						   WR_WIDTH, WR_HEIGHT) : NULL;
	if (!tex) {
		fprintf(stderr, "SDL: %s\n", SDL_GetError());
		return 1;
	}
	SDL_RenderSetLogicalSize(ren, WR_WIDTH, WR_HEIGHT);

	while (!atomic_load(&quit)) {
		SDL_Event e;

		while (SDL_PollEvent(&e)) {
			int x, y;

			switch (e.type) {
			case SDL_QUIT:
				atomic_store(&quit, true);
				break;
			case SDL_WINDOWEVENT:
				if (e.window.event == SDL_WINDOWEVENT_EXPOSED ||
				    e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
					repaint = true;
				break;
			case SDL_MOUSEBUTTONDOWN:
			case SDL_MOUSEBUTTONUP:
			case SDL_MOUSEMOTION:
				if (e.type == SDL_MOUSEMOTION && !pressed)
					break;
				x = e.type == SDL_MOUSEMOTION ? e.motion.x : e.button.x;
				y = e.type == SDL_MOUSEMOTION ? e.motion.y : e.button.y;
				pressed = e.type != SDL_MOUSEBUTTONUP;
				if (x >= 0 && y >= 0 && x < WR_WIDTH && y < WR_HEIGHT)
					wrhost_touch(w, (unsigned)x, (unsigned)y, pressed);
				break;
			case SDL_KEYDOWN:
			case SDL_KEYUP:
				if (button_for(e.key.keysym.sym)) {
					if (e.type == SDL_KEYDOWN)
						buttons |= button_for(e.key.keysym.sym);
					else
						buttons &= ~button_for(e.key.keysym.sym);
					wrhost_buttons(w, buttons);
				}
				break;
			}
		}
		/* The panel refreshes about 70 times a second whether or not the
		 * picture changes, and over ssh -X the whole window is sent for
		 * every redraw, so only a changed picture is drawn. The frame count
		 * stops while the guest is powered off, and the image reads
		 * blank. */
		uint32_t frame = reg_read(NULL, WR_FRAMES);
		uint32_t off = wrhost_status(w) & WR_STATUS_POWERED_OFF;
		if (frame != last_frame || off != last_off || repaint) {
			last_frame = frame;
			last_off = off;
			wrhost_image(w, words);
		}
		if (repaint || memcmp(words, shown, sizeof words) != 0) {
			repaint = false;
			memcpy(shown, words, sizeof words);
			wrhost_image_grey(words, grey);
			for (unsigned i = 0; i < WR_WIDTH * WR_HEIGHT; i++)
				argb[i] = 0xff000000u | grey[i] * 0x010101u;
			SDL_UpdateTexture(tex, NULL, argb, WR_WIDTH * 4);
			SDL_RenderClear(ren);
			SDL_RenderCopy(ren, tex, NULL, NULL);
			SDL_RenderPresent(ren);
		}
		SDL_Delay(15);
	}
	SDL_Quit();
	return 0;
}

int main(int argc, char **argv)
{
	enum wrhost_card_mode mode = WR_CARD_VOLATILE;
	int scale = 3, opt;
	bool window = true, output = false, profile = false;

	while ((opt = getopt(argc, argv, "rws:nop")) != -1) {
		switch (opt) {
		case 'r': mode = WR_CARD_READ_ONLY; break;
		case 'w': mode = WR_CARD_WRITE; break;
		case 's': scale = atoi(optarg) > 0 ? atoi(optarg) : 3; break;
		case 'n': window = false; break;
		case 'o': output = true; window = false; break;
		case 'p': profile = true; break;
		default: goto usage;
		}
	}
	if (optind != argc - 1) {
usage:
		fprintf(stderr, "usage: wikireaderd [-r | -w] [-s SCALE] [-n | -o] [-p] card.img\n");
		return 2;
	}

	device = open("/dev/wikireader", O_RDWR);
	if (device < 0) {
		perror("/dev/wikireader");
		return 1;
	}
	regs = mmap(NULL, REG_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, device, 0);
	if (regs == MAP_FAILED) {
		perror("mmap");
		return 1;
	}

	struct wrhost host;
	wrhost_init(&host, &ops, NULL);
	if (!wrhost_present(&host)) {
		fprintf(stderr, "The fabric's ID register doesn't read WRKV\n");
		return 1;
	}
	if (!wrhost_open_card(&host, argv[optind], mode))
		return 1;
	/* The driver wrote the guest RAM's address into the fabric. */
	uint64_t ram = reg_read(NULL, WR_RAM_LOW) | (uint64_t)reg_read(NULL, WR_RAM_HIGH) << 32;
	fprintf(stderr, "wikireaderd: card %s, %llu blocks, RAM at %#llx; Ctrl-] quits\n",
		argv[optind], (unsigned long long)host.card_blocks, (unsigned long long)ram);

	if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tty) == 0) {
		struct termios raw = saved_tty;
		cfmakeraw(&raw);
		raw.c_oflag |= OPOST | ONLCR;
		tty_raw = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
		atexit(restore_tty);
	}
	console_only = !window && !output;
	signal(SIGINT, stop);
	signal(SIGTERM, stop);

	if (profile && !wrhost_enable_sd_timing(&host))
		fprintf(stderr, "This bitstream lacks SD timing counters\n");
	wrhost_start(&host, ram, true);
	pthread_t service_thread, keyboard_thread;
	pthread_create(&service_thread, NULL, service, &host);
	pthread_create(&keyboard_thread, NULL, keyboard, &host);
	int result = 0;
	if (window)
		result = show(&host, scale);
	if (output && !wr_board_run(&host, "/dev/dri/card0", &quit)) {
		atomic_store(&quit, true);
		result = 1;
	}
	while (!atomic_load(&quit))
		usleep(100000);
	pthread_join(service_thread, NULL);
	pthread_join(keyboard_thread, NULL);
	wrhost_report_sd_timing(&host);
	wrhost_stop(&host);
	wrhost_close_card(&host);
	return result;
}
