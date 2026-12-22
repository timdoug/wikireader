/*
 * The C33 Linux machine's ARM side (kv260/rtl/kv260_c33_linux.sv): loads
 * the kernel and the device tree, serves the virtio devices and the power
 * register, and makes the terminal the C33's serial console.
 *
 *   c33-linuxd [-x] [-r] [-t TAP] -k VMLINUX -d DTB [-b DISK]
 *
 *   -k  kernel ELF, each segment loaded at the segment's physical address
 *   -d  flattened device tree; the tree's memory node is set to the guest RAM
 *       size, and it is placed 4 MiB below the top of guest RAM
 *   -b  disk image for the virtio block device
 *   -r  open the disk read-only
 *   -t  connect the virtio network device to this TAP interface, which must
 *       exist (ip tuntap add TAP mode tap); without it frames are dropped
 *   -x  extended personality: the MMU kernel (kv260/MMU.md)
 *
 * The fabric must be loaded (xmutil loadapp kv260-c33-linux) and the
 * wikireader-kv260 driver bound, which provides /dev/c33-linux. Its
 * ram_mib parameter sets the guest RAM. Ctrl-] quits.
 *
 * Every access to guest RAM goes through the fabric's window and the
 * machine's caches, so the daemon and the core use one copy. The window is
 * strongly ordered device memory: each access is a whole aligned word or a
 * byte, and a barrier separates the copies from the register write that
 * completes a forwarded access.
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
#include <unistd.h>

#include "c33linux.h"
#include "virtio.h"

/* Ctrl-] on the console ends the run. */
#define CONSOLE_QUIT	0x1d

static volatile uint32_t *regs;
static volatile uint8_t *window;
static uint64_t ram_size;
static int device = -1, tap = -1;
static volatile sig_atomic_t signalled;
static struct termios saved_tty;
static bool tty_raw;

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

/* Guest RAM through the window: aligned words, and bytes at the edges. */
static bool in_ram(uint64_t addr, uint32_t len)
{
	return addr >= C33_GUEST_BASE && addr - C33_GUEST_BASE <= ram_size &&
	       len <= ram_size - (addr - C33_GUEST_BASE);
}

static void window_read(uint32_t offset, uint8_t *dst, uint32_t len)
{
	while (len && (offset & 3)) {
		*dst++ = window[offset++];
		len--;
	}
	for (; len >= 4; len -= 4, offset += 4, dst += 4) {
		uint32_t v = *(volatile uint32_t *)(window + offset);

		memcpy(dst, &v, 4);
	}
	while (len--)
		*dst++ = window[offset++];
}

static void window_write(uint32_t offset, const uint8_t *src, uint32_t len)
{
	while (len && (offset & 3)) {
		window[offset++] = *src++;
		len--;
	}
	for (; len >= 4; len -= 4, offset += 4, src += 4) {
		uint32_t v;

		memcpy(&v, src, 4);
		*(volatile uint32_t *)(window + offset) = v;
	}
	while (len--)
		window[offset++] = *src++;
}

static bool guest_read(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	(void)ctx;
	if (!in_ram(addr, len))
		return false;
	window_read((uint32_t)(addr - C33_GUEST_BASE), dst, len);
	return true;
}

static bool guest_write(void *ctx, uint64_t addr, const void *src, uint32_t len)
{
	(void)ctx;
	if (!in_ram(addr, len))
		return false;
	window_write((uint32_t)(addr - C33_GUEST_BASE), src, len);
	return true;
}

/*
 * The virtio lines into the machine's interrupt controller: port inputs
 * 0-2 and key input 1, vectors 16, 17, 18 and 21. A device's level is
 * kept in lines_wanted and written after the access that changed it.
 */
struct slot {
	struct virtio_dev *dev;
	uint32_t bit;
};
static struct slot slots[4];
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
	for (unsigned i = 0; i < image.nsegments; i++) {
		const struct c33_segment *s = &image.segments[i];

		window_write(s->paddr - C33_GUEST_BASE, s->bytes, s->memsz);
	}
	window_write(image.tree_address - C33_GUEST_BASE, image.tree, (uint32_t)image.tree_len);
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

	if (offset < 4 * C33_VIRTIO_STRIDE) {
		struct slot *s = &slots[offset >> 12];
		uint32_t off = offset & 0xfff;

		if (off >= VIRTIO_MMIO_SIZE)
			value = 0;
		else if (store)
			virtio_mmio_write(s->dev, off, size, value);
		else
			value = virtio_mmio_read(s->dev, off, size);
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

static void usage(void)
{
	fprintf(stderr, "usage: c33-linuxd [-x] [-r] [-t TAP] -k VMLINUX -d DTB [-b DISK]\n");
	exit(2);
}

int main(int argc, char **argv)
{
	const char *kernel = NULL, *dtb_path = NULL, *disk = NULL, *tap_name = NULL;
	bool readonly = false, extended = false;
	static struct virtio_blk blk;
	static struct virtio_net net;
	static struct virtio_input keyboard, mouse;
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xc3, 0x30, 0x01 };
	const char *stop = NULL;
	char err[256];
	int opt, fd;

	while ((opt = getopt(argc, argv, "k:d:b:rt:x")) != -1) {
		switch (opt) {
		case 'k': kernel = optarg; break;
		case 'd': dtb_path = optarg; break;
		case 'b': disk = optarg; break;
		case 'r': readonly = true; break;
		case 't': tap_name = optarg; break;
		case 'x': extended = true; break;
		default: usage();
		}
	}
	if (!kernel || !dtb_path || optind != argc)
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

	if (!c33_image_load(&image, kernel, dtb_path, ram_size, err, sizeof err)) {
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
	virtio_input_init(&mouse, VIRTIO_INPUT_MOUSE);
	attach(0, &blk.dev, 1);
	attach(1, &net.dev, 2);
	attach(2, &keyboard.dev, 4);
	attach(3, &mouse.dev, 16);

	if (isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_tty) == 0) {
		struct termios raw = saved_tty;

		cfmakeraw(&raw);
		raw.c_oflag |= OPOST | ONLCR;
		tty_raw = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
		atexit(restore_tty);
	}
	signal(SIGINT, note_signal);
	signal(SIGTERM, note_signal);
	fprintf(stderr, "c33-linuxd: %llu MiB of guest RAM, %u MHz; Ctrl-] quits\r\n",
		(unsigned long long)(ram_size >> 20), reg_read(C33_REG_CLOCK_HZ) / 1000000);

	const uint32_t control = C33_CONTROL_RUN | (extended ? C33_CONTROL_EXTENDED : 0) |
				 C33_CONTROL_FORWARD_IRQ | C33_CONTROL_CONSOLE_IRQ | C33_CONTROL_STOP_IRQ;
	boot(control);

	while (!stop) {
		/* The TAP is watched only while the guest has receive buffers. */
		bool rx_room = tap >= 0 && virtio_net_can_receive(&net);
		struct pollfd p[3] = {
			{ .fd = device, .events = POLLIN },
			{ .fd = STDIN_FILENO, .events = POLLIN },
			{ .fd = tap, .events = POLLIN },
		};
		uint32_t enable = 1, count;

		if (signalled) {
			stop = "signal";
			break;
		}
		if (poll(p, rx_room ? 3 : 2, 10) < 0 && errno != EINTR)
			break;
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

		/* Frames from the TAP while the guest has receive buffers. */
		if (rx_room && (p[2].revents & POLLIN)) {
			uint8_t frame[1514];
			ssize_t n;

			while (virtio_net_can_receive(&net) &&
			       (n = read(tap, frame, sizeof frame)) > 0)
				virtio_net_receive(&net, frame, (size_t)n);
		}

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
				else if (power == C33_POWER_RESTART)
					boot(control);
			}
			sync_lines();
			if (stop || !(status & (C33_STATUS_CONSOLE | C33_STATUS_FORWARD)))
				break;
		}
		if ((p[0].revents & POLLIN) && write(device, &enable, sizeof enable) != sizeof enable)
			break;
	}

	reg_write(C33_REG_CONTROL, 0);
	fprintf(stderr, "\r\nc33-linuxd: stopped (%s) after %u clocks, %u AXI errors\r\n",
		stop ? stop : "error", reg_read(C33_REG_RUN_CLOCKS), reg_read(C33_REG_AXI_ERRORS));
	return stop && !strcmp(stop, "power off") ? 0 : 1;
}
