/*
 * wremu-kv260: the C33 system planned for the AMD Kria KV260.
 *
 * The machine is the C33 core with the S1C33E07 blocks the kernel uses at
 * their S1C33E07 addresses (A0 RAM with IVRAM joined to area 0, the
 * interrupt controller, the 16-bit timers, the watchdog, the clock
 * management unit and serial channel 0), DDR at 0x10000000, and
 * virtio-mmio devices served by kv260/virtio, the code the ARM-side daemon
 * runs on the board. Booting follows the board's loader protocol: the
 * kernel's ELF segments and a device tree go into DDR, and the core starts at
 * the entry
 * point with the FDT magic in %r6 and the tree's address in %r7
 * (Documentation/arch/c33/booting.rst). The WikiReader machine is wremu.
 *
 *   0x00400000  virtio-mmio block      port input 0, vector 16
 *   0x00401000  virtio-mmio network    port input 1, vector 17
 *   0x00402000  virtio-mmio keyboard   port input 2, vector 18
 *   0x00403000  virtio-mmio mouse      key input 1,  vector 21
 *   0x00404000  virtio-mmio RNG        port input 3, vector 19
 *   0x00410000  power register: 0x5555 powers off, 0x7777 restarts
 *   0x00c00100  CPU count, secondary boot words, IPIs and local timers (-p)
 *   top-4 MiB  device tree (top-6 MiB with -H)
 *   top-2 MiB  framebuffer (top-4 MiB with -H)
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <libslirp.h>

#include "c33.h"
#include "cmu.h"
#include "itc.h"
#include "mem.h"
#include "model.h"
#include "timer.h"
#include "uart.h"
#include "wdt.h"
#include "../../kv260/host/c33linux.h"
#include "../../kv260/host/goldfish-rtc.h"
#include "../../kv260/host/test-control.h"
#ifdef WREMU_TAP
#include "../../kv260/host/c33tap.h"
#endif
#include "../../kv260/virtio/virtio.h"
#include "../../kv260/virtio/blk-worker.h"

#define KV_VIRTIO	0x00400000u
#define KV_VIRTIO_STRIDE 0x1000u
#define KV_POWER	0x00410000u
#define KV_RTC		0x00411000u
#define KV_DTB_MAX	0x00200000u

#define POWER_OFF	0x5555u
#define POWER_RESTART	0x7777u

#define C33_BOOT_FDT_MAGIC 0xd00dfeedu

/* Ctrl-] on the console ends the run. */
#define CONSOLE_QUIT	0x1d

/* A virtio device's interrupt line into the S1C33 interrupt controller. */
struct line {
	struct mem *mem;
	struct itc *itc;
	unsigned vector;
	bool level;
};

static struct mem mem;
static struct itc itc;
static struct c33 cpu;
static struct virtio_blk blk;
static struct virtio_net net;
static struct virtio_input keyboard, mouse;
static struct virtio_dev rng;
static struct line lines[5];
static Slirp *slirp;
static volatile sig_atomic_t signalled;
static int power_request;

/* Frames from slirp held until the guest posts a receive buffer. */
#define RX_QUEUE 64
static struct {
	uint8_t data[1514];
	size_t len;
} rx_queue[RX_QUEUE];
static unsigned rx_head, rx_count;

static uint64_t mono_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

/*
 * Interleave one instruction per enabled processor. All CPUs use the same
 * physical memory and devices. This is a functional model for testing
 * Linux, not a model of the cache hierarchy or its arbitration delays.
 * Keep the legacy device clock running even when only CPU0 is asleep.
 */
static unsigned ncpus = 1;
static bool core_time;
static struct c33 secondary[3];
static struct c33 *writer;
static uint32_t entry_pc[4], pending[4];
static uint64_t deadline[4];

static struct c33 *processor(unsigned id)
{
	return id ? &secondary[id - 1] : &cpu;
}

/* Local timers share the emulator's 60 MHz time base. */
static uint64_t smp_ticks(void)
{
	return core_time ? cpu.clk : mono_ns() / 1000 * 60;
}

static bool smp_irq(void *ctx, unsigned *vector, unsigned *priority)
{
	struct c33 *c = ctx;
	unsigned id = c->sr[SR_CPUID] & 0xffff;

	if (pending[id] || (deadline[id] && smp_ticks() >= deadline[id])) {
		*vector = pending[id] ? 0xf0 : 0xf1;
		*priority = 7;
		return true;
	}
	return !id && itc_next_irq(&itc, vector, priority);
}

static void snoop(struct c33 *source, uint32_t addr, unsigned size)
{
	if (!size)
		return;
	for (unsigned i = 0; i < ncpus; ++i) {
		struct c33 *c = processor(i);

		if (c != source && c->resv_valid && c->resv_line >= (addr & ~15u) &&
		    c->resv_line < (uint64_t)addr + size)
			c->resv_valid = false;
	}
}

static void smp_write(void *ctx, uint32_t addr, unsigned size, uint32_t val)
{
	snoop(writer, addr, size);
	mem_write(ctx, addr, size, val);
}

static bool smp_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
		     bool write)
{
	unsigned id = (off >> 2) & 3;

	if (!write)
		*val = 0;
	/* Single-core FPGA builds return zero on the SMP kernel's probe. */
	if (ncpus == 1 || id >= ncpus || size != 4 || (off & 3))
		return true;
	if (off == 0 && !write)
		*val = 0x534d5000 | ncpus;
	switch (off >> 4) {
	case 1:
		if (!write) {
			*val = entry_pc[id];
		} else if (id) {
			if (!entry_pc[id] && *val) {
				struct c33 *c = processor(id);

				c33_reset(c, *val);
				c->sr[SR_CPUID] = id;
			}
			entry_pc[id] = *val;
		}
		break;
	case 2:
		if (write)
			pending[id] |= *val;
		else
			*val = pending[id];
		break;
	case 3:
		if (write)
			pending[id] &= ~*val;
		break;
	case 4: {
		uint64_t now = smp_ticks();

		if (write)
			deadline[id] = *val ? now + (uint64_t)*val * 60 : 0;
		else if (deadline[id] > now)
			*val = (deadline[id] - now + 59) / 60;
		break;
	}
	}
	return true;
}

/* RAM spans up to 3 GiB from 0x10000000. */
#define NO_RAM_BANKS	0xe001

static void smp_attach(void)
{
	mem_add_ext_mmio(&mem, "smp", 0x00c00100, 0x100, smp_mmio, NULL);
	if (ncpus == 1)
		return;
	for (unsigned i = 0; i < ncpus; ++i) {
		struct c33 *c = processor(i);

		c->extended = true;
		c->no_ram_banks = NO_RAM_BANKS;
		c->bus = cpu.bus;
		c->bus.write = smp_write;
		c->region_epoch = &mem.region_epoch;
		c->irq_enabled = NULL;
		c->irq_poll = smp_irq;
		c->irq_ctx = c;
	}
}

/* Called only when CPU0 is waiting. Include pending local interrupts
 * in the wake test and return the first deadline for the idle skip.
 */
static bool smp_idle(uint64_t *next)
{
	for (unsigned i = 0; i < ncpus; ++i) {
		unsigned vector, priority;
		struct c33 *c = processor(i);

		if (i && !entry_pc[i])
			continue;
		if (!c->sleeping || smp_irq(c, &vector, &priority))
			return false;
		if (deadline[i] && deadline[i] < *next)
			*next = deadline[i];
	}
	return true;
}

static bool smp_step(void)
{
	uint64_t before = cpu.clk;

	for (unsigned i = 0; i < ncpus; ++i) {
		struct c33 *c = processor(i);

		if (i && !entry_pc[i])
			continue;
		writer = c;
		mem.pc_src = &c->cur_pc;
		c33_step(c);
		if (c->halted) {
			fprintf(stderr, "kv260: CPU%u halted at %#x\n", i, c->cur_pc);
			return false;
		}
	}
	if (cpu.clk == before)
		++cpu.clk;
	return true;
}

/* Guest memory for the virtio devices: the DDR region, by copies. */
static uint8_t *guest(struct line *l, uint64_t addr, uint32_t len)
{
	if (addr < SDRAM_BASE || addr - SDRAM_BASE > l->mem->sdram_size ||
	    len > l->mem->sdram_size - (addr - SDRAM_BASE))
		return NULL;
	return l->mem->sdram + (addr - SDRAM_BASE);
}

static bool guest_read(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	uint8_t *p = guest(ctx, addr, len);

	if (p)
		memcpy(dst, p, len);
	return p != NULL;
}

static bool guest_write(void *ctx, uint64_t addr, const void *src,
			uint32_t len)
{
	struct line *l = ctx;
	uint8_t *p = guest(l, addr, len);

	if (!p)
		return false;
	if (ncpus > 1)
		snoop(NULL, addr, len);
	memcpy(p, src, len);
	/* The write hook of the memory is called for the copy too. */
	if (l->mem->ram_written)
		l->mem->ram_written(l->mem->ram_written_ctx,
				    (uint32_t)addr, len);
	return true;
}

/*
 * A cause flag is set on the line's rising edge. The kernel's irqchip clears
 * the flag before the handler runs, so a line held high raises one interrupt.
 */
static void set_irq(void *ctx, bool level)
{
	struct line *l = ctx;

	if (level && !l->level)
		itc_set_flag(l->itc, l->vector);
	l->level = level;
}

static bool virtio_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
			bool is_write)
{
	struct virtio_dev *d = ctx;

	if (is_write)
		virtio_mmio_write(d, off, size, *val);
	else
		*val = virtio_mmio_read(d, off, size);
	return true;
}

static bool rtc_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
		     bool is_write)
{
	if (!is_write)
		*val = goldfish_rtc_read(off);
	return true;
}

static bool power_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
		       bool is_write)
{
	if (!is_write) {
		*val = 0;
		return true;
	}
	if (off == 0 && (*val == POWER_OFF || *val == POWER_RESTART))
		power_request = (int)*val;
	return true;
}

static void attach_virtio(unsigned slot, struct virtio_dev *d, unsigned vector)
{
	struct line *l = &lines[slot];

	*l = (struct line){ &mem, &itc, vector, false };
	d->read = guest_read;
	d->write = guest_write;
	d->set_irq = set_irq;
	d->ctx = l;
	mem_add_ext_mmio(&mem, "virtio", KV_VIRTIO + slot * KV_VIRTIO_STRIDE,
			 VIRTIO_MMIO_SIZE, virtio_mmio, d);
}

/* slirp */

static slirp_ssize_t slirp_send(const void *buf, size_t len, void *opaque)
{
	if (len > sizeof rx_queue[0].data)
		return (slirp_ssize_t)len;
	if (!rx_count && virtio_net_receive(&net, buf, len))
		return (slirp_ssize_t)len;
	if (rx_count < RX_QUEUE) {
		unsigned k = (rx_head + rx_count++) % RX_QUEUE;

		memcpy(rx_queue[k].data, buf, len);
		rx_queue[k].len = len;
	}
	return (slirp_ssize_t)len;
}

static void rx_drain(void)
{
	while (rx_count && virtio_net_can_receive(&net)) {
		virtio_net_receive(&net, rx_queue[rx_head].data,
				   rx_queue[rx_head].len);
		rx_head = (rx_head + 1) % RX_QUEUE;
		rx_count--;
	}
}

static void net_send(void *ctx, const void *frame, size_t len)
{
	/* Without -N, frames are dropped. */
	if (slirp)
		slirp_input(slirp, frame, (int)len);
}

static void slirp_error(const char *msg, void *opaque)
{
	fprintf(stderr, "slirp: %s\n", msg);
}

static int64_t slirp_clock(void *opaque)
{
	return (int64_t)mono_ns();
}

struct slirp_timer {
	SlirpTimerCb cb;
	void *cb_opaque;
	SlirpTimerId id;
	bool by_id;
	int64_t expire_ms;	/* -1 when not armed */
	struct slirp_timer *next;
};
static struct slirp_timer *timers;

static void *timer_add(struct slirp_timer *t)
{
	t->expire_ms = -1;
	t->next = timers;
	timers = t;
	return t;
}

static void *slirp_timer_new(SlirpTimerCb cb, void *cb_opaque, void *opaque)
{
	struct slirp_timer *t = calloc(1, sizeof *t);

	t->cb = cb;
	t->cb_opaque = cb_opaque;
	return timer_add(t);
}

static void *slirp_timer_new_opaque(SlirpTimerId id, void *cb_opaque,
				    void *opaque)
{
	struct slirp_timer *t = calloc(1, sizeof *t);

	t->id = id;
	t->by_id = true;
	t->cb_opaque = cb_opaque;
	return timer_add(t);
}

static void slirp_timer_free(void *timer, void *opaque)
{
	for (struct slirp_timer **p = &timers; *p; p = &(*p)->next) {
		if (*p == timer) {
			*p = (*p)->next;
			free(timer);
			return;
		}
	}
}

static void slirp_timer_mod(void *timer, int64_t expire_ms, void *opaque)
{
	((struct slirp_timer *)timer)->expire_ms = expire_ms;
}

static void slirp_run_timers(void)
{
	int64_t now = (int64_t)(mono_ns() / 1000000u);

	for (struct slirp_timer *t = timers; t; t = t->next) {
		if (t->expire_ms < 0 || t->expire_ms > now)
			continue;
		t->expire_ms = -1;
		if (t->by_id)
			slirp_handle_timer(slirp, t->id, t->cb_opaque);
		else
			t->cb(t->cb_opaque);
		/* A callback may free timers; start over next time. */
		break;
	}
}

/* Both versions pass a POSIX file descriptor. libslirp added the
 * socket callbacks in version 6 of the configuration structure. */
static void slirp_poll_noop(int fd, void *opaque)
{
}

static void slirp_notify(void *opaque)
{
}

static const SlirpCb slirp_callbacks = {
	.send_packet = slirp_send,
	.guest_error = slirp_error,
	.clock_get_ns = slirp_clock,
	.timer_new = slirp_timer_new,
	.timer_free = slirp_timer_free,
	.timer_mod = slirp_timer_mod,
#if SLIRP_CONFIG_VERSION_MAX >= 6
	.register_poll_socket = slirp_poll_noop,
	.unregister_poll_socket = slirp_poll_noop,
#else
	.register_poll_fd = slirp_poll_noop,
	.unregister_poll_fd = slirp_poll_noop,
#endif
	.notify = slirp_notify,
	.timer_new_opaque = slirp_timer_new_opaque,
};

#define MAX_POLL 64
static struct pollfd pfd[MAX_POLL];
static unsigned npfd;

static int slirp_add_poll(int fd, int events, void *opaque)
{
	short e = 0;

	if (npfd == MAX_POLL)
		return -1;
	if (events & SLIRP_POLL_IN)
		e |= POLLIN;
	if (events & SLIRP_POLL_OUT)
		e |= POLLOUT;
	if (events & SLIRP_POLL_PRI)
		e |= POLLPRI;
	pfd[npfd] = (struct pollfd){ .fd = fd, .events = e };
	return (int)npfd++;
}

static int slirp_get_revents(int idx, void *opaque)
{
	short r;
	int e = 0;

	if (idx < 0 || (unsigned)idx >= npfd)
		return 0;
	r = pfd[idx].revents;
	if (r & POLLIN)
		e |= SLIRP_POLL_IN;
	if (r & POLLOUT)
		e |= SLIRP_POLL_OUT;
	if (r & POLLPRI)
		e |= SLIRP_POLL_PRI;
	if (r & POLLERR)
		e |= SLIRP_POLL_ERR;
	if (r & POLLHUP)
		e |= SLIRP_POLL_HUP;
	return e;
}

static void start_slirp(void)
{
	SlirpConfig cfg = { 0 };
	static const char *dnssearch[] = { NULL };

	cfg.version = SLIRP_CONFIG_VERSION_MAX < 6 ? SLIRP_CONFIG_VERSION_MAX : 6;
	cfg.in_enabled = true;
	inet_pton(AF_INET, "10.0.2.0", &cfg.vnetwork);
	inet_pton(AF_INET, "255.255.255.0", &cfg.vnetmask);
	inet_pton(AF_INET, "10.0.2.2", &cfg.vhost);
	inet_pton(AF_INET, "10.0.2.15", &cfg.vdhcp_start);
	inet_pton(AF_INET, "10.0.2.3", &cfg.vnameserver);
	cfg.vhostname = "c33";
	cfg.vdnssearch = dnssearch;
	cfg.if_mtu = 1500;
	cfg.if_mru = 1500;
	slirp = slirp_new(&cfg, &slirp_callbacks, NULL);
	if (!slirp) {
		fprintf(stderr, "error: cannot start slirp\n");
		exit(1);
	}
}

/* The console */

static struct termios saved_tty;
static bool tty_raw;

static void restore_tty(void)
{
	if (tty_raw)
		tcsetattr(STDIN_FILENO, TCSANOW, &saved_tty);
}

static void raw_tty(void)
{
	struct termios t;

	if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &saved_tty))
		return;
	t = saved_tty;
	cfmakeraw(&t);
	t.c_oflag |= OPOST | ONLCR;
	if (!tcsetattr(STDIN_FILENO, TCSANOW, &t)) {
		tty_raw = true;
		atexit(restore_tty);
	}
}

static void note_signal(int sig)
{
	signalled = 1;
}

/* Boot: the kernel's segments, the tree, and the registers the protocol
   names. */
static void boot(const char *kernel, const uint8_t *dtb, size_t dtb_len,
		 const struct c33_video *video)
{
	char err[256];
	uint32_t entry;
	uint32_t tree = c33_tree_address(mem.sdram_size, video);

	mem_clear_ram(&mem);
	mem_set_ivram_area0(&mem, true);
	entry = elf_load_physical(&mem, kernel, err, sizeof err);
	if (!entry) {
		fprintf(stderr, "error: %s\n", err);
		exit(1);
	}
	memcpy(mem.sdram + (tree - SDRAM_BASE), dtb, dtb_len);
	memset(entry_pc, 0, sizeof entry_pc);
	memset(pending, 0, sizeof pending);
	memset(deadline, 0, sizeof deadline);
	c33_reset(&cpu, entry);
	cpu.r[6] = C33_BOOT_FDT_MAGIC;
	cpu.r[7] = tree;
	fprintf(stderr, "kv260: entry 0x%08x, device tree at 0x%08x (%zu bytes)\n",
		entry, tree, dtb_len);
}

/*
 * The fabric's clock management unit starts at the S1C33E07's PLL setting
 * for 60 MHz: OSC3 at 48 MHz, divided by 8 and multiplied by 10.
 */
static void cmu_reset_state(void)
{
	mem_write(&mem, REG_BASE + 0x1b24, 4, 0x96);
	mem_write(&mem, REG_BASE + 0x1b0c, 4, (10u - 1) << 4 | 1u);
	mem_write(&mem, REG_BASE + 0x1b08, 4, (7u << 20) | (3u << 2) | (1u << 1));
	mem_write(&mem, REG_BASE + 0x1b24, 4, 0);
}

static const uint8_t *framebuffer(uint32_t offset)
{
	return mem.sdram + offset;
}

static uint8_t *read_file(const char *path, size_t *len, size_t max)
{
	FILE *f = fopen(path, "rb");
	uint8_t *buf;

	if (!f)
		return NULL;
	buf = malloc(max);
	*len = fread(buf, 1, max, f);
	if (!feof(f)) {
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	return buf;
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s -k VMLINUX -d DTB [-b DISK] [-r] [-B MODE] [-N] [-x] [-c] [-n INSNS]\n"
		"       [-i FIFO] [-m MIB] [-H] [-p CPUS]\n"
		"  -k  kernel ELF\n"
		"  -d  flattened device tree\n"
		"  -m  set guest RAM and resize the device tree (%u-%u MiB)\n"
		"  -H  use the board's 1920x1080 RGB565 framebuffer\n"
		"  -b  disk image for the virtio block device\n"
		"  -r  open the disk read-only\n"
		"  -B  disk I/O mode: inline (default), flush or worker\n"
		"  -N  user-mode network through slirp (10.0.2.0/24)\n"
#ifdef WREMU_TAP
		"  -t TAP  use a Linux TAP instead of slirp (-T TAP for plain frames)\n"
#endif
		"  -x  extended personality: MMU, privilege, ll.w/sc.w\n"
		"      (kv260/MMU.md); the default is the C33 PE\n"
#ifdef WREMU_RTL_CPU
		"  -p  this RTL harness supports one CPU only\n"
#else
		"  -p  1, 2 or 4 C33 processors (multiple CPUs require -x)\n"
#endif
		"  -c  timers count core clocks, not wall time, and an idle\n"
		"      core skips to the next timer deadline\n"
		"  -n  stop after this many instructions\n"
		"  -i  control channel: a FIFO of lines \"k|m TYPE CODE VALUE\",\n"
		"      a keyboard or mouse input event, \"d USEC\" to delay the\n"
		"      following commands and \"s FILE\" to save a framebuffer PPM\n"
		"The console is stdin and stdout; Ctrl-] ends the run.\n",
		argv0, C33_RAM_MIN_MIB, C33_RAM_MAX_MIB);
	exit(2);
}

int main(int argc, char **argv)
{
	const char *kernel = NULL, *dtb_path = NULL, *disk = NULL;
	const char *control_path = NULL;
	int control = -1, control_index = -1;
	unsigned int ram_mib = 0;
	static const struct c33_video hd = C33_VIDEO_HD;
	const struct c33_video *video = NULL;
	bool readonly = false, network = false, extended = false;
#ifdef WREMU_TAP
	static struct c33_tap tap;
	const char *tap_name = NULL;
	bool offload = true;
#endif
	enum virtio_blk_mode disk_mode = BLK_INLINE;
	struct virtio_blk_worker worker;
	int disk_ready = -1;
	unsigned long long limit = 0;
	uint8_t *dtb;
	size_t dtb_len;
	int opt, fd = -1;
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0xc3, 0x30, 0x01 };
	struct uart uart;
	struct cmu cmu;
	struct wdt wdt;
	struct timerblk timer;
	const char *stop = NULL;
	unsigned long iterations = 0;
	bool stdin_ready = false;
	uint64_t uart_due = 0;

	while ((opt = getopt(argc, argv, "k:d:b:rB:Nxcp:n:i:m:t:T:H")) != -1) {
		switch (opt) {
		case 'k': kernel = optarg; break;
		case 'd': dtb_path = optarg; break;
		case 'H': video = &hd; break;
		case 'b': disk = optarg; break;
		case 'r': readonly = true; break;
		case 'B':
			disk_mode = virtio_blk_parse_mode(optarg);
			if (disk_mode == BLK_INVALID)
				usage(argv[0]);
			break;
		case 'N': network = true; break;
#ifdef WREMU_TAP
		case 't': case 'T':
			tap_name = optarg;
			offload = opt == 't';
			break;
#endif
		case 'x': extended = true; break;
		case 'c': core_time = true; break;
		case 'n': limit = strtoull(optarg, NULL, 0); break;
		case 'i': control_path = optarg; break;
		case 'p':
			if (strcmp(optarg, "1") && strcmp(optarg, "2") && strcmp(optarg, "4"))
				usage(argv[0]);
			ncpus = atoi(optarg);
#ifdef WREMU_RTL_CPU
			/* rtl_cpu.cpp has one shared Verilated core. */
			if (ncpus != 1) {
				fprintf(stderr, "For %u RTL CPUs, build linux-test with LINUX_CORES=%u\n",
					ncpus, ncpus);
				return 2;
			}
#endif
			break;
		case 'm':
			ram_mib = c33_parse_ram_mib(optarg);
			if (!ram_mib)
				usage(argv[0]);
			break;
		default: usage(argv[0]);
		}
	}
	if (!kernel || !dtb_path || (ncpus > 1 && !extended))
		usage(argv[0]);
	dtb = read_file(dtb_path, &dtb_len, KV_DTB_MAX);
	if (!dtb) {
		fprintf(stderr, "error: cannot read %s (2 MiB at most)\n", dtb_path);
		return 1;
	}

	uint32_t ram_size = (ram_mib ? ram_mib : C33_RAM_DEFAULT_MIB) << 20;
	const struct kv_control ctl = { &keyboard, &mouse, framebuffer,
					c33_framebuffer_address(ram_size, video) - SDRAM_BASE, video };
	struct control_stream stream = { 0 };
	model_init();
	if (!mem_init_with_sdram(&mem, ram_size)) {
		fprintf(stderr, "error: cannot allocate guest memory\n");
		return 1;
	}
	itc_attach(&mem, &itc);
	uart_attach(&mem, &uart, stdout);
	uart.itc = &itc;
	cmu_attach(&mem, &cmu);
	cmu_reset_state();
	/* Without -m or -H keep the ranges supplied by the device tree. */
	if (!c33_patch_tree(dtb, dtb_len, ram_mib || video ? ram_size : 0, cmu_mclk_hz(&cmu), video)) {
		fprintf(stderr, "error: invalid device tree in %s\n", dtb_path);
		return 1;
	}

	memset(&cpu, 0, sizeof cpu);
	/* The personality input the ARM loader sets before releasing reset. */
	cpu.extended = extended;
	cpu.no_ram_banks = NO_RAM_BANKS;
	cpu.bus = (struct c33_bus){
		.read = mem_read,
		.write = mem_write,
		.region = (uint8_t *(*)(void *, uint32_t, uint32_t *, uint32_t *))mem_region,
		.ctx = &mem,
	};
	cpu.region_epoch = &mem.region_epoch;
	cpu.irq_enabled = (bool (*)(void *, unsigned))itc_enabled;
	cpu.irq_poll = (bool (*)(void *, unsigned *, unsigned *))itc_next_irq;
	cpu.irq_ctx = &itc;
	mem.pc_src = &cpu.cur_pc;
	if (extended)
		smp_attach();

	wdt_attach(&mem, &wdt, &cmu, &cpu.clk);
	timer_attach(&mem, &timer, &cpu.clk, &itc, &cmu);
	if (!core_time)
		timer_use_wallclock(&timer);
	uart_set_cmu(&uart, &cmu);
	uart_set_clock(&uart, &cpu.clk);

	if (disk) {
		fd = open(disk, readonly ? O_RDONLY : O_RDWR);
		if (fd < 0 || !virtio_blk_init(&blk, fd, readonly)) {
			perror(disk);
			return 1;
		}
	} else {
		/* Without a disk image the block device reports zero sectors. */
		virtio_blk_init(&blk, open("/dev/null", O_RDONLY), true);
	}
	attach_virtio(0, &blk.dev, 16);
	virtio_net_init(&net, mac);
	net.send = net_send;
#ifdef WREMU_TAP
	if (network && tap_name)
		usage(argv[0]);
	if (tap_name && c33_tap_open(&tap, &net, tap_name, offload) < 0) {
		perror(tap_name);
		return 1;
	}
#endif
	attach_virtio(1, &net.dev, 17);
	virtio_input_init(&keyboard, VIRTIO_INPUT_KEYBOARD);
	attach_virtio(2, &keyboard.dev, 18);
	virtio_input_init(&mouse, VIRTIO_INPUT_MOUSE);
	attach_virtio(3, &mouse.dev, 21);
	virtio_rng_init(&rng);
	attach_virtio(4, &rng, 19);
	mem_add_ext_mmio(&mem, "power", KV_POWER, 0x10, power_mmio, NULL);
	mem_add_ext_mmio(&mem, "rtc", KV_RTC, GOLDFISH_RTC_SIZE, rtc_mmio, NULL);
	if (network)
		start_slirp();
	/* Read and write, so the FIFO stays open between writers. */
	if (control_path) {
		control = open(control_path, O_RDWR | O_NONBLOCK);
		if (control < 0) {
			perror(control_path);
			return 1;
		}
	}

	signal(SIGTERM, note_signal);
	signal(SIGINT, note_signal);
	fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
	raw_tty();
	if (disk_mode != BLK_INLINE && disk) {
		disk_ready = virtio_blk_worker_start(&worker, &blk, disk_mode);
		if (disk_ready < 0) {
			perror("kv260: disk worker");
			return 1;
		}
	}
	boot(kernel, dtb, dtb_len, video);

	for (;;) {
		bool idle;
		uint64_t local_deadline = UINT64_MAX;

		if (signalled) {
			stop = "signal";
			break;
		}
		if (cpu.halted) {
			stop = "core halted";
			break;
		}
		if (limit && cpu.cycles >= limit) {
			stop = "instruction limit";
			break;
		}
		if (power_request == (int)POWER_OFF) {
			stop = "power off";
			break;
		}
		if (power_request == (int)POWER_RESTART) {
			power_request = 0;
			fprintf(stderr, "kv260: restart\n");
			virtio_reset(&blk.dev);
			virtio_reset(&net.dev);
			itc_reset(&itc);
			uart_reset(&uart);
			timer_reset(&timer);
			wdt_reset(&wdt);
			boot(kernel, dtb, dtb_len, video);
			continue;
		}

		uart_poll(&uart);
		timer_poll(&timer, &cpu);
		wdt_poll(&wdt);
		if (wdt.expired) {
			stop = "watchdog reset";
			break;
		}
		if (wdt.nmi_pending) {
			c33_raise_nmi(&cpu);
			wdt.nmi_pending = false;
		}

		/* A virtio line sets its cause flag; this wakes a halted core. */
		{
			unsigned vector, priority;

			if (itc_next_irq(&itc, &vector, &priority))
				c33_raise_irq(&cpu, vector, priority);
		}

		idle = cpu.sleeping && !cpu.irq_pending && !cpu.nmi_pending;
		if (idle && ncpus > 1)
			idle = smp_idle(&local_deadline);
		if (idle || (++iterations & 0xfff) == 0) {
			uint32_t timeout = 0;
			int wait_ms = 0;
			uint64_t t0 = 0, skip = 0;
			bool skipping = idle && core_time &&
					(timer.deadline_valid || stream.due_us || local_deadline != UINT64_MAX);

			/*
			 * Sleep to the next timer deadline, at most 10 ms. With
			 * -c the clock moves to the deadline at once.
			 */
			if (skipping) {
				uint64_t next = timer.deadline_valid ? timer.next_deadline : UINT64_MAX;

				if (local_deadline < next)
					next = local_deadline;
				if (stream.due_us && stream.due_us * 60 < next)
					next = stream.due_us * 60;
				skip = next > cpu.clk ? next - cpu.clk : 0;
			} else if (idle) {
				wait_ms = 10;
				if (timer.deadline_valid) {
					uint64_t now = (mono_ns() - timer.t0_ns) /
						       1000u * 60u;
					uint64_t ms = timer.next_deadline > now ?
						(timer.next_deadline - now) / 60000u : 0;

					if (ms < (uint64_t)wait_ms)
						wait_ms = (int)ms;
				}
				if (stream.due_us) {
					uint64_t now = mono_ns() / 1000;
					uint64_t ms = stream.due_us > now ?
						(stream.due_us - now) / 1000 : 0;

					if (ms < (uint64_t)wait_ms)
						wait_ms = (int)ms;
				}
				if (local_deadline != UINT64_MAX) {
					uint64_t now = smp_ticks();
					uint64_t ms = local_deadline > now ? (local_deadline - now) / 60000 : 0;

					if (ms < (uint64_t)wait_ms)
						wait_ms = (int)ms;
				}
				timeout = (uint32_t)wait_ms;
			}
			npfd = 0;
			pfd[npfd++] = (struct pollfd){ .fd = STDIN_FILENO,
						       .events = POLLIN };
			if (disk_ready >= 0)
				pfd[npfd++] = (struct pollfd){ .fd = disk_ready, .events = POLLIN };
			if (control >= 0) {
				control_index = (int)npfd;
				pfd[npfd++] = (struct pollfd){ .fd = stream.due_us ? -1 : control,
							       .events = POLLIN };
			}
#ifdef WREMU_TAP
			int tap_index = -1;
			if (tap_name && virtio_net_can_receive(&net)) {
				tap_index = (int)npfd;
				pfd[npfd++] = (struct pollfd){ .fd = tap.fd, .events = POLLIN };
			}
#endif
			if (slirp) {
#if SLIRP_CONFIG_VERSION_MAX >= 6
				slirp_pollfds_fill_socket(slirp, &timeout,
							  slirp_add_poll, NULL);
#else
				slirp_pollfds_fill(slirp, &timeout, slirp_add_poll, NULL);
#endif
			}
			if (idle) {
				if (timeout < (uint32_t)wait_ms)
					wait_ms = (int)timeout;
				t0 = mono_ns();
			}
			if (poll(pfd, npfd, wait_ms) < 0 && errno != EINTR)
				npfd = 0;
			if (npfd && (pfd[0].revents & (POLLIN | POLLHUP)))
				stdin_ready = true;
			if (npfd && disk_ready >= 0 && pfd[1].revents &&
			    (!(pfd[1].revents & POLLIN) || !virtio_blk_worker_complete(&worker))) {
				stop = "disk worker";
				break;
			}
			if (control >= 0 && (stream.due_us ||
			    (npfd && (pfd[control_index].revents & POLLIN)))) {
				uint64_t now = core_time ? cpu.clk / 60 : mono_ns() / 1000;

				if (now >= stream.due_us) {
					control_poll(&ctl, &stream, control, now);
					/* Service fresh IRQs before advancing an idle core. */
					skip = 0;
				}
			}
#ifdef WREMU_TAP
			if (npfd && tap_index >= 0 && (pfd[tap_index].revents & POLLIN))
				c33_tap_drain(&tap);
#endif
			if (slirp) {
				slirp_pollfds_poll(slirp, 0, slirp_get_revents,
						   NULL);
				slirp_run_timers();
				rx_drain();
			}
			if (idle) {
				uint64_t elapsed = skipping ? skip :
					(mono_ns() - t0) / 1000u * 60u;

				cpu.cycles += elapsed;
				cpu.clk += elapsed;
			}
		}

		/* Console input, a character at a time at the line's pace. */
		if (stdin_ready && cpu.clk >= uart_due &&
		    uart_can_receive(&uart)) {
			uint8_t c;

			if (read(STDIN_FILENO, &c, 1) != 1) {
				stdin_ready = false;
			} else {
				if (c == CONSOLE_QUIT && tty_raw) {
					stop = "console";
					break;
				}
				uart_receive(&uart, c);
				uart_due = cpu.clk + 10400;
			}
		}

		if (idle)
			continue;
		if (ncpus == 1)
			c33_step(&cpu);
		else if (!smp_step()) {
			stop = "core halted";
			break;
		}
	}

	if (disk_ready >= 0)
		virtio_blk_worker_stop(&worker);
#ifdef WREMU_TAP
	if (tap_name)
		c33_tap_close(&tap);
#endif
	restore_tty();
	fflush(stdout);
	fprintf(stderr, "\nkv260: stopped (%s) after %llu cycles\n", stop,
		(unsigned long long)cpu.cycles);
	return stop && !strcmp(stop, "power off") ? 0 : 1;
}
