/*
 * The ARM side of the KV260 WikiReader: serves the SD card's blocks from
 * an image file and moves console bytes, touches and buttons through the
 * fabric's registers (kv260/rtl/kv260_wikireader.sv).
 *
 * The register accessors are supplied by the caller, so the board daemon
 * (mapped registers) and the Verilator test (simulated AXI-Lite) run this
 * same code.
 */
#ifndef WRHOST_H
#define WRHOST_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WR_ID            0x0000
#define WR_CONTROL        0x0004
#define WR_STATUS         0x0008
#define WR_BUTTONS        0x000c
#define WR_RAM_LOW        0x0010
#define WR_RAM_HIGH       0x0014
#define WR_FRAMES         0x0018
#define WR_CLOCKS         0x001c
#define WR_CONSOLE_OUT    0x0020
#define WR_CONSOLE_IN     0x0024
#define WR_TOUCH_IN       0x0028
#define WR_AXI_ERRORS     0x002c
#define WR_SD_BLOCKS      0x0030
#define WR_SD_FLAGS       0x0034
#define WR_SD_REQUEST     0x0038
#define WR_SD_BLOCK       0x003c
#define WR_SD_DONE        0x0040
#define WR_SD_READS       0x0044
#define WR_SD_WRITES      0x0048
#define WR_SD_LAST_CYCLES 0x004c
#define WR_FABRIC_HZ      0x0050
#define WR_SD_BUFFERS     0x0800
#define WR_IMAGE          0x2000

#define WR_ID_VALUE       0x57524b56u

#define WR_CONTROL_RUN        (1u << 0)
#define WR_CONTROL_SD_IRQ     (1u << 1)
#define WR_CONTROL_CONSOLE_IRQ (1u << 2)

#define WR_STATUS_SLEEPING    (1u << 0)
#define WR_STATUS_FAULT       (1u << 1)
#define WR_STATUS_CONSOLE     (1u << 2)
#define WR_STATUS_SD          (1u << 3)
#define WR_STATUS_TOUCH_FULL  (1u << 4)
#define WR_STATUS_INPUT_FULL  (1u << 5)
#define WR_STATUS_POWERED_OFF (1u << 7)

#define WR_BUTTON_RANDOM  (1u << 0)
#define WR_BUTTON_SEARCH  (1u << 1)
#define WR_BUTTON_HISTORY (1u << 2)

#define WR_WIDTH          240
#define WR_HEIGHT         208
#define WR_IMAGE_WORDS    (WR_HEIGHT * 8)
/* Guest RAM is 32 MiB at 0x10000000 in the guest's address space. */
#define WR_RAM_SIZE       (32u << 20)

struct wrhost_ops {
	uint32_t (*read)(void *ctx, uint32_t offset);
	void (*write)(void *ctx, uint32_t offset, uint32_t value);
};

enum wrhost_card_mode {
	WR_CARD_READ_ONLY,   /* writes fail with the card's write error */
	WR_CARD_WRITE,       /* writes go to the image file */
	WR_CARD_VOLATILE,    /* writes are kept in memory and dropped on exit */
};

struct wrhost_overlay;
struct wrhost_sd_latency {
	uint64_t count, cycles;
	uint32_t maximum;
};

struct wrhost {
	const struct wrhost_ops *ops;
	void *ctx;
	int card_fd;
	uint64_t card_blocks;
	enum wrhost_card_mode mode;
	struct wrhost_overlay *overlay;
	uint64_t fills, stores;
	uint32_t timing_hz;
	struct wrhost_sd_latency read_latency, write_latency;
};

void wrhost_init(struct wrhost *w, const struct wrhost_ops *ops, void *ctx);
/* Checks the fabric's ID register. */
bool wrhost_present(struct wrhost *w);
bool wrhost_open_card(struct wrhost *w, const char *path, enum wrhost_card_mode mode);
void wrhost_close_card(struct wrhost *w);
/* Holds the CPU in reset, points the fabric at the guest RAM and starts it. */
void wrhost_start(struct wrhost *w, uint64_t ram_physical, bool interrupts);
void wrhost_stop(struct wrhost *w);
/* Serves a waiting SD request. Returns true if one was served. */
bool wrhost_service_sd(struct wrhost *w);
bool wrhost_enable_sd_timing(struct wrhost *w);
void wrhost_report_sd_timing(const struct wrhost *w);
/* A console byte from the guest, or -1. */
int wrhost_console_read(struct wrhost *w);
bool wrhost_console_write(struct wrhost *w, uint8_t byte);
/* A touch at guest coordinates, or its release. */
bool wrhost_touch(struct wrhost *w, unsigned x, unsigned y, bool down);
void wrhost_buttons(struct wrhost *w, unsigned mask);
/* The panel image, WR_IMAGE_WORDS words: row y in words 8y to 8y+7, bit x%32
   of word x/32 set for a black pixel. */
void wrhost_image(struct wrhost *w, uint32_t *words);
/* The image as 8-bit grey, 0 black and 255 white. */
void wrhost_image_grey(const uint32_t *words, uint8_t *pixels);
uint32_t wrhost_status(struct wrhost *w);

#ifdef __cplusplus
}
#endif

#endif
