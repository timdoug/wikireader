/*
 * The C33 Linux machine's loader, shared by the ARM-side daemon
 * (kv260/arm/c33-linuxd.c) and the fabric testbench
 * (kv260/sim/linux_test.cpp): the kernel's segments, and the device tree
 * with the guest's RAM size, framebuffer location and CPU frequency.
 */
#ifndef KV260_C33LINUX_H
#define KV260_C33LINUX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define C33_GUEST_BASE		0x10000000u
#define C33_SEGMENTS_MAX	16
#define C33_RAM_MIN_MIB		16u
#define C33_RAM_MAX_MIB		3072u
#define C33_RAM_DEFAULT_MIB	2048u

/* Default XRGB8888 geometry for the emulator, simulator and board. */
#define C33_FRAMEBUFFER_SIZE	(4u << 20)
#define C33_FB_WIDTH		1024
#define C33_FB_HEIGHT		768
#define C33_FB_STRIDE		4096
#define C33_SCANOUT_SIZE	(C33_FB_HEIGHT * C33_FB_STRIDE)

struct c33_video {
	uint32_t width, height, reserved;
};

#define C33_VIDEO_XGA	{ C33_FB_WIDTH, C33_FB_HEIGHT, C33_FRAMEBUFFER_SIZE }
#define C33_VIDEO_HD	{ 1920, 1080, 8u << 20 }

/* The guest DTB and framebuffer move with the top of RAM. */
static inline uint32_t c33_framebuffer_address(uint32_t ram_size, const struct c33_video *video)
{
	return C33_GUEST_BASE + ram_size - (video ? video->reserved : C33_FRAMEBUFFER_SIZE);
}

static inline uint32_t c33_tree_address(uint32_t ram_size, const struct c33_video *video)
{
	return c33_framebuffer_address(ram_size, video) - (2u << 20);
}

/* Parse the simulated machine's -m argument. Zero indicates an error. */
unsigned int c33_parse_ram_mib(const char *s);

/* The machine's register block (kv260/rtl/kv260_c33_linux.sv). */
#define C33_REG_SIZE		0x10000u
#define C33_REG_ID		0x00
#define C33_REG_CONTROL		0x04
#define C33_REG_STATUS		0x08
#define C33_REG_ENTRY		0x0c
#define C33_REG_TREE		0x10
#define C33_REG_RAM_LOW		0x14
#define C33_REG_RAM_HIGH	0x18
#define C33_REG_LINES		0x1c
#define C33_REG_CONSOLE_OUT	0x20
#define C33_REG_CONSOLE_IN	0x24
#define C33_REG_FORWARD		0x28
#define C33_REG_FORWARD_DATA	0x2c
#define C33_REG_FORWARD_DONE	0x30
#define C33_REG_DF_PC		0x34
#define C33_REG_DF_PSR		0x38
#define C33_REG_DF_ADDRESS	0x3c
#define C33_REG_DF_CAUSE	0x40
#define C33_REG_RUN_CLOCKS	0x44
#define C33_REG_CLOCK_HZ	0x48
#define C33_REG_AXI_ERRORS	0x4c
#define C33_REG_RAM_MIB		0x50
#define C33_REG_WT_FIRST	0x54
#define C33_REG_WT_END		0x58

#define C33_ID			0x4c333343u

#define C33_CONTROL_RUN		1u
#define C33_CONTROL_EXTENDED	2u
#define C33_CONTROL_FORWARD_IRQ	4u
#define C33_CONTROL_CONSOLE_IRQ	8u
#define C33_CONTROL_STOP_IRQ	16u
#define C33_CONTROL_HOLD	32u

#define C33_STATUS_SLEEPING	1u
#define C33_STATUS_FAULT	2u
#define C33_STATUS_DOUBLE_FAULT	4u
#define C33_STATUS_CONSOLE	8u
#define C33_STATUS_FORWARD	16u
#define C33_STATUS_CONSOLE_FULL	32u
#define C33_STATUS_OVERFLOW	64u

/* Forwarded offsets from 0x00400000: five virtio-mmio slots, power and clock. */
#define C33_VIRTIO_SLOTS	5u
#define C33_VIRTIO_STRIDE	0x1000u
#define C33_POWER_OFFSET	0x10000u
#define C33_POWER_OFF		0x5555u
#define C33_POWER_RESTART	0x7777u
#define C33_RTC_OFFSET		0x11000u

struct c33_segment {
	uint32_t paddr, memsz;
	uint8_t *bytes;		/* memsz bytes, zero past the file's part */
};

struct c33_image {
	uint32_t entry;
	unsigned nsegments;
	struct c33_segment segments[C33_SEGMENTS_MAX];
	uint8_t *tree;
	size_t tree_len;
	uint32_t tree_address;
	uint32_t framebuffer;
};

/* Set /cpus/cpu@0/clock-frequency if present. A nonzero ram_size also
 * resizes /memory and moves the framebuffer to the top of guest RAM.
 * Supply video to set the visible bounds, pitch and reservation too. */
bool c33_patch_tree(uint8_t *fdt, size_t len, uint32_t ram_size, uint32_t cpu_hz,
		    const struct c33_video *video);

/*
 * Reads the kernel ELF and the device tree for ram_size bytes of guest RAM:
 * every segment must lie in it, the tree's memory node is set to it, the
 * framebuffer occupies the top of RAM, with 2 MiB for the tree below it.
 * A NULL video keeps the default geometry. On failure, err holds the reason.
 */
bool c33_image_load(struct c33_image *image, const char *kernel, const char *tree,
		    uint64_t ram_size, uint32_t cpu_hz, const struct c33_video *video,
		    char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
