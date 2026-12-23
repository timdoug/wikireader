/*
 * wremu-kv260: the C33 system planned for the AMD Kria KV260.
 *
 * The machine is the C33 core with the S1C33E07 blocks the kernel uses at
 * their S1C33E07 addresses (A0 RAM with IVRAM joined to area 0, the
 * interrupt controller, the 16-bit timers, the watchdog, the clock
 * management unit and serial channel 0), 2 GiB of DDR at 0x10000000, and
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
 *   0x8fc00000  device tree
 *   0x8fe00000  framebuffer, 2 MiB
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
#include "../../kv260/host/goldfish-rtc.h"
#include "../../kv260/virtio/virtio.h"

#define KV_RAM		(2u << 30)
#define KV_VIRTIO	0x00400000u
#define KV_VIRTIO_STRIDE 0x1000u
#define KV_POWER	0x00410000u
#define KV_RTC		0x00411000u
#define KV_DTB		0x8fc00000u
#define KV_DTB_MAX	0x00200000u
#define KV_FB		0x8fe00000u
#define KV_FB_WIDTH	1024
#define KV_FB_HEIGHT	768
#define KV_FB_STRIDE	2048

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

static void slirp_poll_noop(slirp_os_socket fd, void *opaque)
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
	.register_poll_socket = slirp_poll_noop,
	.unregister_poll_socket = slirp_poll_noop,
	.notify = slirp_notify,
	.timer_new_opaque = slirp_timer_new_opaque,
};

#define MAX_POLL 64
static struct pollfd pfd[MAX_POLL];
static unsigned npfd;

static int slirp_add_poll(slirp_os_socket fd, int events, void *opaque)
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

	cfg.version = 6;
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
static void boot(const char *kernel, const uint8_t *dtb, size_t dtb_len)
{
	char err[256];
	uint32_t entry;

	mem_clear_ram(&mem);
	mem_set_ivram_area0(&mem, true);
	entry = elf_load_physical(&mem, kernel, err, sizeof err);
	if (!entry) {
		fprintf(stderr, "error: %s\n", err);
		exit(1);
	}
	memcpy(mem.sdram + (KV_DTB - SDRAM_BASE), dtb, dtb_len);
	c33_reset(&cpu, entry);
	cpu.r[6] = C33_BOOT_FDT_MAGIC;
	cpu.r[7] = KV_DTB;
	fprintf(stderr, "kv260: entry 0x%08x, device tree at 0x%08x (%zu bytes)\n",
		entry, KV_DTB, dtb_len);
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

/* The framebuffer as a binary PPM, each r5g6b5 channel widened to 8 bits. */
static bool save_framebuffer(const char *path)
{
	const uint8_t *fb = mem.sdram + (KV_FB - SDRAM_BASE);
	static uint8_t row[KV_FB_WIDTH * 3];
	FILE *f = fopen(path, "wb");
	bool ok;

	if (!f)
		return false;
	fprintf(f, "P6\n%d %d\n255\n", KV_FB_WIDTH, KV_FB_HEIGHT);
	for (int y = 0; y < KV_FB_HEIGHT; y++) {
		for (int x = 0; x < KV_FB_WIDTH; x++) {
			const uint8_t *q = fb + y * KV_FB_STRIDE + x * 2;
			unsigned v = q[0] | q[1] << 8;
			unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;

			row[x * 3] = (uint8_t)(r << 3 | r >> 2);
			row[x * 3 + 1] = (uint8_t)(g << 2 | g >> 4);
			row[x * 3 + 2] = (uint8_t)(b << 3 | b >> 2);
		}
		fwrite(row, 1, sizeof row, f);
	}
	ok = !ferror(f);
	return fclose(f) == 0 && ok;
}

/*
 * The control channel (-i), a FIFO of lines:
 *
 *   k TYPE CODE VALUE   an input event from the virtio keyboard
 *   m TYPE CODE VALUE   an input event from the virtio mouse
 *   s FILE              the framebuffer saved to FILE as a PPM
 *
 * TYPE, CODE and VALUE are Linux input event numbers in decimal; a report
 * ends with the event 0 0 0 (EV_SYN). Each command is acknowledged on
 * stderr.
 */
static void control_command(const char *line)
{
	unsigned type, code;
	long value;
	char device, path[256];

	if (sscanf(line, "%c %u %u %ld", &device, &type, &code, &value) == 4 &&
	    (device == 'k' || device == 'm')) {
		virtio_input_event(device == 'k' ? &keyboard : &mouse,
				   (uint16_t)type, (uint16_t)code,
				   (uint32_t)value);
		fprintf(stderr, "kv260: control: %s\n", line);
	} else if (sscanf(line, "s %255s", path) == 1) {
		if (save_framebuffer(path))
			fprintf(stderr, "kv260: control: saved %s\n", path);
		else
			fprintf(stderr, "kv260: control: cannot save %s\n",
				path);
	} else {
		fprintf(stderr, "kv260: control: unknown command: %s\n", line);
	}
}

static void control_poll(int fd)
{
	static char line[300];
	static size_t len;
	char buf[512];
	ssize_t n;

	while ((n = read(fd, buf, sizeof buf)) > 0) {
		for (ssize_t i = 0; i < n; i++) {
			if (buf[i] == '\n') {
				line[len] = 0;
				if (len)
					control_command(line);
				len = 0;
			} else if (len < sizeof line - 1) {
				line[len++] = buf[i];
			}
		}
	}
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
		"usage: %s -k VMLINUX -d DTB [-b DISK] [-r] [-N] [-x] [-c] [-n INSNS]\n"
		"       [-i FIFO]\n"
		"  -k  kernel ELF\n"
		"  -d  flattened device tree\n"
		"  -b  disk image for the virtio block device\n"
		"  -r  open the disk read-only\n"
		"  -N  user-mode network through slirp (10.0.2.0/24)\n"
		"  -x  extended personality: MMU, privilege, ll.w/sc.w\n"
		"      (kv260/MMU.md); the default is the C33 PE\n"
		"  -c  timers count core clocks, not wall time, and an idle\n"
		"      core skips to the next timer deadline\n"
		"  -n  stop after this many instructions\n"
		"  -i  control channel: a FIFO of lines \"k|m TYPE CODE VALUE\",\n"
		"      a keyboard or mouse input event, and \"s FILE\", which\n"
		"      saves the framebuffer as a PPM\n"
		"The console is stdin and stdout; Ctrl-] ends the run.\n",
		argv0);
	exit(2);
}

int main(int argc, char **argv)
{
	const char *kernel = NULL, *dtb_path = NULL, *disk = NULL;
	const char *control_path = NULL;
	int control = -1, control_index = -1;
	bool readonly = false, network = false, extended = false;
	bool core_time = false;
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

	while ((opt = getopt(argc, argv, "k:d:b:rNxcn:i:")) != -1) {
		switch (opt) {
		case 'k': kernel = optarg; break;
		case 'd': dtb_path = optarg; break;
		case 'b': disk = optarg; break;
		case 'r': readonly = true; break;
		case 'N': network = true; break;
		case 'x': extended = true; break;
		case 'c': core_time = true; break;
		case 'n': limit = strtoull(optarg, NULL, 0); break;
		case 'i': control_path = optarg; break;
		default: usage(argv[0]);
		}
	}
	if (!kernel || !dtb_path)
		usage(argv[0]);
	dtb = read_file(dtb_path, &dtb_len, KV_DTB_MAX);
	if (!dtb) {
		fprintf(stderr, "error: cannot read %s (2 MiB at most)\n", dtb_path);
		return 1;
	}

	model_init();
	if (!mem_init_with_sdram(&mem, KV_RAM)) {
		fprintf(stderr, "error: cannot allocate guest memory\n");
		return 1;
	}
	itc_attach(&mem, &itc);
	uart_attach(&mem, &uart, stdout);
	uart.itc = &itc;
	cmu_attach(&mem, &cmu);
	cmu_reset_state();

	memset(&cpu, 0, sizeof cpu);
	/* The personality input the ARM loader sets before releasing reset. */
	cpu.extended = extended;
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
	boot(kernel, dtb, dtb_len);

	for (;;) {
		bool idle;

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
			itc_reset(&itc);
			uart_reset(&uart);
			timer_reset(&timer);
			wdt_reset(&wdt);
			boot(kernel, dtb, dtb_len);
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
		if (idle || (++iterations & 0xfff) == 0) {
			uint32_t timeout = 0;
			int wait_ms = 0;
			uint64_t t0 = 0, skip = 0;
			bool skipping = idle && core_time &&
					timer.deadline_valid;

			/*
			 * Sleep to the next timer deadline, at most 10 ms. With
			 * -c the clock moves to the deadline at once.
			 */
			if (skipping) {
				skip = timer.next_deadline > cpu.clk ?
				       timer.next_deadline - cpu.clk : 0;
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
				timeout = (uint32_t)wait_ms;
			}
			npfd = 0;
			pfd[npfd++] = (struct pollfd){ .fd = STDIN_FILENO,
						       .events = POLLIN };
			if (control >= 0) {
				control_index = (int)npfd;
				pfd[npfd++] = (struct pollfd){ .fd = control,
							       .events = POLLIN };
			}
			if (slirp)
				slirp_pollfds_fill_socket(slirp, &timeout,
							  slirp_add_poll, NULL);
			if (idle) {
				if (timeout < (uint32_t)wait_ms)
					wait_ms = (int)timeout;
				t0 = mono_ns();
			}
			if (poll(pfd, npfd, wait_ms) < 0 && errno != EINTR)
				npfd = 0;
			if (npfd && (pfd[0].revents & (POLLIN | POLLHUP)))
				stdin_ready = true;
			if (npfd && control >= 0 &&
			    (pfd[control_index].revents & POLLIN))
				control_poll(control);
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
		c33_step(&cpu);
	}

	restore_tty();
	fflush(stdout);
	fprintf(stderr, "\nkv260: stopped (%s) after %llu cycles\n", stop,
		(unsigned long long)cpu.cycles);
	return stop && !strcmp(stop, "power off") ? 0 : 1;
}
