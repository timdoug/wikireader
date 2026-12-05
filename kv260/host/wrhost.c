#define _FILE_OFFSET_BITS 64
#include "wrhost.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BLOCK 512
#define OVERLAY_BUCKETS 4096

struct overlay_block {
	struct overlay_block *next;
	uint64_t block;
	uint8_t data[BLOCK];
};

struct wrhost_overlay {
	struct overlay_block *bucket[OVERLAY_BUCKETS];
};

static uint32_t rd(struct wrhost *w, uint32_t offset)
{
	return w->ops->read(w->ctx, offset);
}

static void wr(struct wrhost *w, uint32_t offset, uint32_t value)
{
	w->ops->write(w->ctx, offset, value);
}

void wrhost_init(struct wrhost *w, const struct wrhost_ops *ops, void *ctx)
{
	memset(w, 0, sizeof *w);
	w->ops = ops;
	w->ctx = ctx;
	w->card_fd = -1;
}

bool wrhost_present(struct wrhost *w)
{
	return rd(w, WR_ID) == WR_ID_VALUE;
}

static struct overlay_block **overlay_slot(struct wrhost *w, uint64_t block)
{
	struct overlay_block **at = &w->overlay->bucket[block % OVERLAY_BUCKETS];

	while (*at && (*at)->block != block)
		at = &(*at)->next;
	return at;
}

bool wrhost_open_card(struct wrhost *w, const char *path, enum wrhost_card_mode mode)
{
	struct stat st;

	w->card_fd = open(path, mode == WR_CARD_WRITE ? O_RDWR : O_RDONLY);
	if (w->card_fd < 0 || fstat(w->card_fd, &st) != 0) {
		fprintf(stderr, "%s: %s\n", path, strerror(errno));
		return false;
	}
	w->card_blocks = (uint64_t)st.st_size / BLOCK;
	if (S_ISBLK(st.st_mode)) {
		off_t end = lseek(w->card_fd, 0, SEEK_END);
		w->card_blocks = end > 0 ? (uint64_t)end / BLOCK : 0;
	}
	w->mode = mode;
	if (mode == WR_CARD_VOLATILE) {
		w->overlay = (struct wrhost_overlay *)calloc(1, sizeof *w->overlay);
		if (!w->overlay)
			return false;
	}
	return true;
}

void wrhost_close_card(struct wrhost *w)
{
	if (w->overlay) {
		for (unsigned i = 0; i < OVERLAY_BUCKETS; i++)
			for (struct overlay_block *b = w->overlay->bucket[i], *n; b; b = n) {
				n = b->next;
				free(b);
			}
		free(w->overlay);
		w->overlay = NULL;
	}
	if (w->card_fd >= 0)
		close(w->card_fd);
	w->card_fd = -1;
}

void wrhost_start(struct wrhost *w, uint64_t ram_physical, bool interrupts)
{
	wr(w, WR_CONTROL, 0);
	wr(w, WR_RAM_LOW, (uint32_t)ram_physical);
	wr(w, WR_RAM_HIGH, (uint32_t)(ram_physical >> 32));
	wr(w, WR_SD_BLOCKS, (uint32_t)(w->card_blocks > 0xffffffffu ? 0xffffffffu : w->card_blocks));
	wr(w, WR_SD_FLAGS, w->mode != WR_CARD_READ_ONLY);
	wr(w, WR_BUTTONS, 0);
	wr(w, WR_CONTROL, WR_CONTROL_RUN |
	   (interrupts ? WR_CONTROL_SD_IRQ | WR_CONTROL_CONSOLE_IRQ : 0));
}

void wrhost_stop(struct wrhost *w)
{
	wr(w, WR_CONTROL, 0);
}

static void read_block(struct wrhost *w, uint64_t block, uint8_t *data)
{
	if (w->overlay) {
		struct overlay_block *b = *overlay_slot(w, block);
		if (b) {
			memcpy(data, b->data, BLOCK);
			return;
		}
	}
	memset(data, 0, BLOCK);
	if (block < w->card_blocks &&
	    pread(w->card_fd, data, BLOCK, (off_t)(block * BLOCK)) < 0)
		fprintf(stderr, "card read %llu: %s\n", (unsigned long long)block, strerror(errno));
}

static void write_block(struct wrhost *w, uint64_t block, const uint8_t *data)
{
	if (w->overlay) {
		struct overlay_block **at = overlay_slot(w, block);
		if (!*at) {
			*at = (struct overlay_block *)calloc(1, sizeof **at);
			if (!*at)
				return;
			(*at)->block = block;
		}
		memcpy((*at)->data, data, BLOCK);
	} else if (w->mode == WR_CARD_WRITE &&
		   pwrite(w->card_fd, data, BLOCK, (off_t)(block * BLOCK)) != BLOCK) {
		fprintf(stderr, "card write %llu: %s\n", (unsigned long long)block, strerror(errno));
	}
}

bool wrhost_service_sd(struct wrhost *w)
{
	uint32_t request = rd(w, WR_SD_REQUEST);
	uint8_t data[BLOCK];

	if (!(request & 0x80000000u))
		return false;
	uint64_t block = rd(w, WR_SD_BLOCK);
	uint32_t base = WR_SD_BUFFERS + (request & 3) * BLOCK;
	if (request & 0x40000000u) {
		for (unsigned i = 0; i < BLOCK; i += 4) {
			uint32_t v = rd(w, base + i);
			memcpy(data + i, &v, 4);
		}
		write_block(w, block, data);
		w->stores++;
	} else {
		read_block(w, block, data);
		for (unsigned i = 0; i < BLOCK; i += 4) {
			uint32_t v;
			memcpy(&v, data + i, 4);
			wr(w, base + i, v);
		}
		w->fills++;
	}
	wr(w, WR_SD_DONE, 1);
	if (w->timing_hz) {
		uint32_t cycles = rd(w, WR_SD_LAST_CYCLES);
		struct wrhost_sd_latency *latency = request & 0x40000000u ?
			&w->write_latency : &w->read_latency;
		latency->count++;
		latency->cycles += cycles;
		if (cycles > latency->maximum)
			latency->maximum = cycles;
	}
	return true;
}

bool wrhost_enable_sd_timing(struct wrhost *w)
{
	w->timing_hz = rd(w, WR_FABRIC_HZ);
	return w->timing_hz != 0;
}

void wrhost_report_sd_timing(const struct wrhost *w)
{
	if (!w->timing_hz)
		return;
	double us = 1e6 / w->timing_hz;
	for (unsigned i = 0; i < 2; i++) {
		const struct wrhost_sd_latency *l = i ? &w->write_latency : &w->read_latency;
		if (l->count)
			fprintf(stderr, "SD %s: %llu blocks, mean %.2f us, max %.2f us\n",
				i ? "write" : "read", (unsigned long long)l->count,
				(double)l->cycles / l->count * us, l->maximum * us);
	}
}

int wrhost_console_read(struct wrhost *w)
{
	uint32_t v = rd(w, WR_CONSOLE_OUT);
	return v & 0x100 ? (int)(v & 0xff) : -1;
}

bool wrhost_console_write(struct wrhost *w, uint8_t byte)
{
	if (rd(w, WR_STATUS) & WR_STATUS_INPUT_FULL)
		return false;
	wr(w, WR_CONSOLE_IN, byte);
	return true;
}

bool wrhost_touch(struct wrhost *w, unsigned x, unsigned y, bool down)
{
	/* The panel reports twice the guest coordinates, seven bits a byte. */
	unsigned tx = 2 * (x < WR_WIDTH ? x : WR_WIDTH - 1);
	unsigned ty = 2 * (y < WR_HEIGHT ? y : WR_HEIGHT - 1);
	uint8_t packet[6] = {
		0xaa, (tx >> 7) & 0x7f, tx & 0x7f, (ty >> 7) & 0x7f, ty & 0x7f, down,
	};

	if (rd(w, WR_STATUS) & WR_STATUS_TOUCH_FULL)
		return false;
	for (unsigned i = 0; i < sizeof packet; i++)
		wr(w, WR_TOUCH_IN, packet[i]);
	return true;
}

void wrhost_buttons(struct wrhost *w, unsigned mask)
{
	wr(w, WR_BUTTONS, mask & 7);
}

void wrhost_image(struct wrhost *w, uint32_t *words)
{
	for (unsigned i = 0; i < WR_IMAGE_WORDS; i++)
		words[i] = (i & 7) == 7 ? rd(w, WR_IMAGE + 4 * i) & 0xffff
					: rd(w, WR_IMAGE + 4 * i);
}

void wrhost_image_grey(const uint32_t *words, uint8_t *pixels)
{
	for (unsigned y = 0; y < WR_HEIGHT; y++)
		for (unsigned x = 0; x < WR_WIDTH; x++)
			pixels[y * WR_WIDTH + x] =
				(words[y * 8 + x / 32] >> (x % 32)) & 1 ? 0 : 255;
}

uint32_t wrhost_status(struct wrhost *w)
{
	return rd(w, WR_STATUS);
}
