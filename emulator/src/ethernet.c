/*
 * The Ethernet MAC of the FPGA builds; see ethernet.h. The model follows
 * rtl/wikireader_ethernet.sv: the implemented registers, the descriptor
 * rings, one buffer for each descriptor by number, the address filter, and
 * the duration of each frame on the wire at 100 Mbit/s.
 */
#include "ethernet.h"

#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#ifdef WREMU_SLIRP
#include <arpa/inet.h>
#include <libslirp.h>
#endif

#define MODER_RXEN      0x00001u
#define MODER_TXEN      0x00002u
#define MODER_BRO       0x00008u
#define MODER_PRO       0x00020u
#define INT_TXF         0x01u
#define INT_RXF         0x04u
#define INT_BUSY        0x10u
#define BD_READY        0x8000u    /* transmit: ready; receive: empty */
#define BD_IRQ          0x4000u
#define BD_WRAP         0x2000u
#define BD_PAD          0x1000u
#define BD_CRC          0x0800u
#define PORT_INPUT_1    17
#define PHY_ADDRESS     1u
/* An MDIO frame: 64 bits at the clock divided by 64. */
#define MII_CYCLES      4096u
/* The host side of the network is served this often while the CPU runs. */
#define HOST_POLL       30000u
#define CYCLES_PER_MS   60000u

/* Preamble, frame with CRC and gap: 0.6 cycles a bit at 100 Mbit/s. */
static uint64_t wire_cycles(unsigned len)
{
	return (uint64_t)(8 + len + 4 + 12) * 8 * 3 / 5;
}

static uint32_t crc32_le(const uint8_t *data, size_t len)
{
	uint32_t crc = 0xffffffffu;

	for (size_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (int bit = 0; bit < 8; bit++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
	}
	return crc;
}

/* Port input 1 is requested as a masked source becomes pending. */
static void eth_irq(struct ethernet *e)
{
	bool level = (e->int_source & e->int_mask) != 0;

	if (level && !e->level)
		itc_set_flag(e->itc, PORT_INPUT_1);
	e->level = level;
}

/* --- the network behind the PHY ------------------------------------------ */

static ethernet_frame_fn net_receive;
static void *net_ctx;
static const uint64_t *net_cycles;

#ifdef WREMU_SLIRP
static Slirp *slirp;

static slirp_ssize_t net_output(const void *buf, size_t len, void *opaque)
{
	net_receive(net_ctx, buf, len);
	return (slirp_ssize_t)len;
}

static void net_error(const char *msg, void *opaque)
{
	fprintf(stderr, "slirp: %s\n", msg);
}

/*
 * Network time is guest time, 60 cycles a microsecond. The cycle count
 * restarts at a machine reset; network time continues.
 */
static int64_t net_clock(void *opaque)
{
	static uint64_t base, last;
	uint64_t now = *net_cycles;

	if (now < last)
		base += last;
	last = now;
	return (int64_t)((base + now) * 50 / 3);
}

struct net_timer {
	SlirpTimerCb cb;
	void *cb_opaque;
	SlirpTimerId id;
	bool by_id;
	int64_t expire_ms;
	struct net_timer *next;
};
static struct net_timer *timers;

static void *net_timer_add(struct net_timer *t)
{
	if (!t)
		return NULL;
	t->expire_ms = -1;
	t->next = timers;
	timers = t;
	return t;
}

static void *net_timer_new(SlirpTimerCb cb, void *cb_opaque, void *opaque)
{
	struct net_timer *t = calloc(1, sizeof *t);

	if (t) {
		t->cb = cb;
		t->cb_opaque = cb_opaque;
	}
	return net_timer_add(t);
}

static void *net_timer_new_opaque(SlirpTimerId id, void *cb_opaque, void *opaque)
{
	struct net_timer *t = calloc(1, sizeof *t);

	if (t) {
		t->id = id;
		t->by_id = true;
		t->cb_opaque = cb_opaque;
	}
	return net_timer_add(t);
}

static void net_timer_free(void *timer, void *opaque)
{
	for (struct net_timer **p = &timers; *p; p = &(*p)->next) {
		if (*p == timer) {
			*p = (*p)->next;
			free(timer);
			return;
		}
	}
}

static void net_timer_mod(void *timer, int64_t expire_ms, void *opaque)
{
	((struct net_timer *)timer)->expire_ms = expire_ms;
}

static void net_run_timers(void)
{
	int64_t now = net_clock(NULL) / 1000000;

	for (struct net_timer *t = timers; t; t = t->next) {
		if (t->expire_ms < 0 || t->expire_ms > now)
			continue;
		t->expire_ms = -1;
		if (t->by_id)
			slirp_handle_timer(slirp, t->id, t->cb_opaque);
		else
			t->cb(t->cb_opaque);
		/* A callback may free timers; start over at the next poll. */
		break;
	}
}

static void net_poll_noop(int fd, void *opaque)
{
}

static void net_notify(void *opaque)
{
}

static const SlirpCb net_callbacks = {
	.send_packet = net_output,
	.guest_error = net_error,
	.clock_get_ns = net_clock,
	.timer_new = net_timer_new,
	.timer_free = net_timer_free,
	.timer_mod = net_timer_mod,
#if SLIRP_CONFIG_VERSION_MAX >= 6
	.register_poll_socket = net_poll_noop,
	.unregister_poll_socket = net_poll_noop,
#else
	.register_poll_fd = net_poll_noop,
	.unregister_poll_fd = net_poll_noop,
#endif
	.notify = net_notify,
	.timer_new_opaque = net_timer_new_opaque,
};

#define NET_POLL 64
static struct pollfd net_fds[NET_POLL];
static unsigned net_nfds;

static int net_add_poll(int fd, int events, void *opaque)
{
	short e = 0;

	if (net_nfds == NET_POLL)
		return -1;
	if (events & SLIRP_POLL_IN)
		e |= POLLIN;
	if (events & SLIRP_POLL_OUT)
		e |= POLLOUT;
	if (events & SLIRP_POLL_PRI)
		e |= POLLPRI;
	net_fds[net_nfds] = (struct pollfd){ .fd = fd, .events = e };
	return (int)net_nfds++;
}

static int net_get_revents(int idx, void *opaque)
{
	short r;
	int e = 0;

	if (idx < 0 || (unsigned)idx >= net_nfds)
		return 0;
	r = net_fds[idx].revents;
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

bool ethernet_net_start(ethernet_frame_fn receive, void *ctx, const uint64_t *cycles)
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
	cfg.vhostname = "wikireader";
	cfg.vdnssearch = dnssearch;
	cfg.if_mtu = 1500;
	cfg.if_mru = 1500;
	/* A write to a connection that the host side has closed fails with
	 * EPIPE, an error handled in libslirp; SIGPIPE would end the emulator. */
	signal(SIGPIPE, SIG_IGN);
	net_receive = receive;
	net_ctx = ctx;
	net_cycles = cycles;
	slirp = slirp_new(&cfg, &net_callbacks, NULL);
	return slirp != NULL;
}

void ethernet_net_poll(int wait_ms)
{
	uint32_t timeout = (uint32_t)wait_ms;
	int ready;

	if (!slirp)
		return;
	net_nfds = 0;
#if SLIRP_CONFIG_VERSION_MAX >= 6
	slirp_pollfds_fill_socket(slirp, &timeout, net_add_poll, NULL);
#else
	slirp_pollfds_fill(slirp, &timeout, net_add_poll, NULL);
#endif
	ready = poll(net_fds, net_nfds, wait_ms);
	slirp_pollfds_poll(slirp, ready < 0, net_get_revents, NULL);
	net_run_timers();
}

void ethernet_net_send(const uint8_t *frame, unsigned len)
{
	if (slirp)
		slirp_input(slirp, frame, (int)len);
}

/* A socket to a host is open: an answer may be on the way. */
static bool net_waiting(void)
{
	return net_nfds != 0;
}
#else
bool ethernet_net_start(ethernet_frame_fn receive, void *ctx, const uint64_t *cycles)
{
	net_receive = receive;
	net_ctx = ctx;
	net_cycles = cycles;
	fprintf(stderr, "warning: built without libslirp: frames are not carried on the Ethernet link\n");
	return true;
}

void ethernet_net_poll(int wait_ms)
{
}

void ethernet_net_send(const uint8_t *frame, unsigned len)
{
}

static bool net_waiting(void)
{
	return false;
}
#endif

/* --- transmit -------------------------------------------------------------- */

static unsigned tx_ring_end(const struct ethernet *e, unsigned index, uint32_t flags)
{
	return (flags & BD_WRAP) || index + 1 == (e->tx_bd_num & 0xf) ? 0 :
	       (index + 1) % ETH_DESCRIPTORS;
}

/* Start the frame of the next descriptor when it is ready. */
static void tx_start(struct ethernet *e)
{
	uint32_t bd;
	unsigned len;

	if (e->tx_busy)
		return;
	if (!(e->moder & MODER_TXEN)) {
		e->tx_index = 0;
		return;
	}
	bd = e->bd[e->tx_index];
	if (!(bd & BD_READY))
		return;
	len = bd >> 16;
	if (len > ETH_BUFFER_SIZE)
		len = ETH_BUFFER_SIZE;
	memset(e->tx_frame, 0, sizeof e->tx_frame);
	if (e->tx_index < ETH_TX_BUFFERS)
		memcpy(e->tx_frame, e->buffer + e->tx_index * ETH_BUFFER_SIZE, len);
	if ((bd & BD_PAD) && len < 60)
		len = 60;
	/* Without the CRC flag the last four bytes of the buffer are the CRC. */
	e->tx_len = (bd & BD_CRC) ? len : len < 4 ? 0 : len - 4;
	e->tx_busy = true;
	e->tx_done = *e->cycles + (len ? wire_cycles(e->tx_len) : 0);
}

static void tx_finish(struct ethernet *e)
{
	uint32_t bd = e->bd[e->tx_index];

	e->tx_busy = false;
	if (e->tx_len) {
		ethernet_net_send(e->tx_frame, e->tx_len);
		e->sent++;
	}
	if (!(e->moder & MODER_TXEN)) {
		e->tx_index = 0;
		return;
	}
	e->bd[e->tx_index] = bd & (0x0fff0000u | BD_IRQ | BD_WRAP | BD_PAD | BD_CRC);
	if (bd & BD_IRQ)
		e->int_source |= INT_TXF;
	e->tx_index = tx_ring_end(e, e->tx_index, bd);
	eth_irq(e);
}

/* --- receive --------------------------------------------------------------- */

static bool rx_armed(const struct ethernet *e)
{
	return (e->moder & MODER_RXEN) && (e->bd[e->rx_index] & BD_READY);
}

static bool rx_passes(const struct ethernet *e, const uint8_t *frame)
{
	static const uint8_t broadcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint8_t station[6] = {
		(uint8_t)(e->mac[1] >> 8), (uint8_t)e->mac[1], (uint8_t)(e->mac[0] >> 24),
		(uint8_t)(e->mac[0] >> 16), (uint8_t)(e->mac[0] >> 8), (uint8_t)e->mac[0],
	};

	if ((e->moder & MODER_PRO) || !memcmp(frame, station, 6))
		return true;
	if (!memcmp(frame, broadcast, 6))
		return !(e->moder & MODER_BRO);
	if (frame[0] & 1) {
		/* The hash bit is the first six CRC bits, the first one highest. */
		uint32_t crc = crc32_le(frame, 6);
		unsigned bit = 0;

		for (int i = 0; i < 6; i++)
			bit = bit << 1 | ((crc >> i) & 1);
		return (e->hash[bit >> 5] >> (bit & 31)) & 1;
	}
	return false;
}

/* The head frame begins to arrive at start, or as the wire becomes free. */
static void rx_schedule(struct ethernet *e, uint64_t start)
{
	const struct eth_frame *f = &e->queue[e->head];

	e->rx_start = start;
	e->rx_end = start + wire_cycles(f->len);
	e->rx_started = false;
}

static void eth_receive(void *ctx, const uint8_t *data, size_t len)
{
	struct ethernet *e = ctx;
	struct eth_frame *f;

	if (len > ETH_FRAME_MAX || len < 14 || e->count == ETH_QUEUE) {
		e->dropped++;
		return;
	}
	f = &e->queue[(e->head + e->count) % ETH_QUEUE];
	memcpy(f->data, data, len);
	if (len < 60) {
		memset(f->data + len, 0, 60 - len);
		len = 60;
	}
	f->len = (uint16_t)len;
	if (!e->count++)
		rx_schedule(e, *e->cycles > e->rx_end ? *e->cycles : e->rx_end);
}

/* The last bit of the head frame has arrived. */
static void rx_finish(struct ethernet *e)
{
	const struct eth_frame *f = &e->queue[e->head];
	uint32_t bd = e->bd[e->rx_index];

	if (!rx_passes(e, f->data)) {
		e->filtered++;
	} else if (!e->rx_armed) {
		e->missed++;
		e->int_source |= INT_BUSY;
	} else if (e->moder & MODER_RXEN) {
		bool last = (bd & BD_WRAP) || e->rx_index == ETH_BUFFERS - 1;

		if (e->rx_slot < ETH_RX_BUFFERS) {
			uint8_t *buffer = e->buffer + (ETH_TX_BUFFERS + e->rx_slot) * ETH_BUFFER_SIZE;
			uint32_t crc = ~crc32_le(f->data, f->len);

			memcpy(buffer, f->data, f->len);
			for (int i = 0; i < 4; i++)
				buffer[f->len + i] = (uint8_t)(crc >> (8 * i));
		}
		e->bd[e->rx_index] = (uint32_t)(f->len + 4) << 16 | (bd & (BD_IRQ | BD_WRAP));
		if (bd & BD_IRQ)
			e->int_source |= INT_RXF;
		e->rx_index = last ? e->tx_bd_num % ETH_DESCRIPTORS : (e->rx_index + 1) % ETH_DESCRIPTORS;
		e->rx_slot = last ? 0 : e->rx_slot + 1;
		e->received++;
	}
	e->head = (e->head + 1) % ETH_QUEUE;
	if (--e->count)
		rx_schedule(e, e->rx_end);
	eth_irq(e);
}

/* --- the PHY on the MDIO bus ----------------------------------------------- */

static void phy_reset(struct ethernet *e)
{
	memset(e->phy, 0, sizeof e->phy);
	e->phy[0] = 0x3100;    /* autonegotiation, 100 Mbit/s, full duplex */
	e->phy[1] = 0x786d;    /* link up, autonegotiation complete */
	e->phy[2] = 0x001c;    /* RTL8201F */
	e->phy[3] = 0xc816;
	e->phy[4] = 0x01e1;
	e->phy[5] = 0x45e1;    /* the partner: 10 and 100 Mbit/s, both duplex modes */
}

static void mii_command(struct ethernet *e, uint32_t command)
{
	unsigned phy = e->mii_address & 0x1f, reg = (e->mii_address >> 8) & 0x1f;

	if (*e->cycles < e->mii_done || !(command & 6))
		return;
	e->mii_done = *e->cycles + MII_CYCLES;
	if (command & 2) {
		e->mii_rx_data = phy == PHY_ADDRESS ? e->phy[reg] : 0xffff;
	} else if (phy == PHY_ADDRESS && (reg == 0 || reg > 3)) {
		uint16_t value = (uint16_t)e->mii_tx_data;

		/* The reset and restart bits read back as zero. */
		if (reg == 0 && (value & 0x8000))
			phy_reset(e);
		else
			e->phy[reg] = reg == 0 ? value & ~0x0200 : value;
	}
}

/* --- the registers and the buffers ----------------------------------------- */

static bool eth_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
		     bool is_write)
{
	struct ethernet *e = ctx;
	unsigned word = (off - ETH_BASE) / 4;

	(void)size;
	if (word >= 0x100) {
		unsigned number = (word - 0x100) / 2;

		if (word & 1) {
			if (!is_write)
				*val = REG_BASE + ETH_BUFFER_BASE + number * ETH_BUFFER_SIZE;
		} else if (is_write) {
			e->bd[number % ETH_DESCRIPTORS] = *val & 0x0fffffffu;
			tx_start(e);
		} else {
			*val = e->bd[number % ETH_DESCRIPTORS];
		}
		return true;
	}
	if (!is_write) {
		switch (word) {
		case 0:  *val = e->moder; break;
		case 1:  *val = e->int_source; break;
		case 2:  *val = e->int_mask; break;
		case 3:  *val = 0x12; break;
		case 4:  *val = 0x0c; break;
		case 5:  *val = 0x12; break;
		case 6:  *val = 0x00400600; break;
		case 7:  *val = 0x000f003f; break;
		case 8:  *val = e->tx_bd_num; break;
		case 10: *val = 0x64; break;
		case 12: *val = e->mii_address; break;
		case 13: *val = e->mii_tx_data; break;
		case 14: *val = e->mii_rx_data; break;
		case 15: *val = *e->cycles < e->mii_done ? 2 : 0; break;
		case 16: *val = e->mac[0]; break;
		case 17: *val = e->mac[1]; break;
		case 18: *val = e->hash[0]; break;
		case 19: *val = e->hash[1]; break;
		default: *val = 0; break;
		}
		return true;
	}
	switch (word) {
	case 0:
		e->moder = *val & 0x1ffff;
		if (!(e->moder & MODER_RXEN)) {
			e->rx_index = e->tx_bd_num % ETH_DESCRIPTORS;
			e->rx_slot = 0;
		}
		tx_start(e);
		break;
	case 1:
		e->int_source &= ~*val;
		e->level = false;
		eth_irq(e);
		break;
	case 2:
		e->int_mask = *val & 0x7f;
		e->level = false;
		eth_irq(e);
		break;
	case 8:
		e->tx_bd_num = *val & 0xff;
		if (!(e->moder & MODER_RXEN))
			e->rx_index = e->tx_bd_num % ETH_DESCRIPTORS;
		break;
	case 11: mii_command(e, *val); break;
	case 12: e->mii_address = *val & 0x1f1f; break;
	case 13: e->mii_tx_data = *val & 0xffff; break;
	case 16: e->mac[0] = *val; break;
	case 17: e->mac[1] = *val & 0xffff; break;
	case 18: e->hash[0] = *val; break;
	case 19: e->hash[1] = *val; break;
	default: break;
	}
	return true;
}

/* Transmit buffers are write-only and read as zero; receive buffers are
 * read-only. */
static bool eth_buffer_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
			    bool is_write)
{
	struct ethernet *e = ctx;
	uint32_t at = off - ETH_BUFFER_BASE;
	bool transmit = at < ETH_TX_BUFFERS * ETH_BUFFER_SIZE;

	if (at + size > ETH_BUFFER_LEN)
		return false;
	if (is_write) {
		if (transmit)
			for (unsigned i = 0; i < size; i++)
				e->buffer[at + i] = (uint8_t)(*val >> (8 * i));
		return true;
	}
	*val = 0;
	if (!transmit)
		for (unsigned i = 0; i < size; i++)
			*val |= (uint32_t)e->buffer[at + i] << (8 * i);
	return true;
}

void ethernet_reset(struct ethernet *e)
{
	e->moder = 0xa000;
	e->int_source = 0;
	e->int_mask = 0;
	e->tx_bd_num = 0x40;
	e->mii_address = 0;
	e->mii_tx_data = 0;
	e->mii_rx_data = 0;
	e->mii_done = 0;
	/* 02:57:52:45:54:48, the station address of the RTL at reset. */
	e->mac[0] = 0x52455448;
	e->mac[1] = 0x0257;
	e->hash[0] = 0;
	e->hash[1] = 0;
	e->level = false;
	e->tx_busy = false;
	e->tx_index = 0;
	e->rx_index = 0;
	e->rx_slot = 0;
	/* The cycle count restarts: the frames on the wire are lost. */
	e->count = 0;
	e->rx_end = 0;
	e->host_due = 0;
	phy_reset(e);
}

bool ethernet_attach(struct mem *m, struct ethernet *e, struct itc *itc,
		     struct lcd *lcd, const uint64_t *cycles)
{
	const char *wanted = getenv("WREMU_ETHERNET");

	memset(e, 0, sizeof *e);
	e->itc = itc;
	e->cycles = cycles;
	if (!wanted || !*wanted || !strcmp(wanted, "0"))
		return false;
	e->queue = calloc(ETH_QUEUE, sizeof *e->queue);
	if (!e->queue || !ethernet_net_start(eth_receive, e, cycles)) {
		fprintf(stderr, "error: cannot start the Ethernet network\n");
		exit(1);
	}
	ethernet_reset(e);
	lcd->features = ETH_FEATURES;
	mem_add_mmio(m, "ethernet", ETH_BASE, ETH_LEN, eth_mmio, e);
	mem_add_mmio(m, "ethernet-buffers", ETH_BUFFER_BASE, ETH_BUFFER_LEN, eth_buffer_mmio, e);
	return true;
}

void ethernet_poll(struct ethernet *e)
{
	uint64_t now = *e->cycles;

	if (e->tx_busy && now >= e->tx_done) {
		tx_finish(e);
		tx_start(e);
	}
	while (e->count) {
		if (!e->rx_started && now >= e->rx_start) {
			e->rx_armed = rx_armed(e);
			e->rx_started = true;
		}
		if (now < e->rx_end)
			break;
		rx_finish(e);
	}
	if (now >= e->host_due) {
		ethernet_net_poll(0);
		e->host_due = now + HOST_POLL;
	}
}

uint64_t ethernet_deadline(const struct ethernet *e)
{
	uint64_t due = e->host_due;

	if (e->tx_busy && e->tx_done < due)
		due = e->tx_done;
	if (e->count) {
		uint64_t at = e->rx_started ? e->rx_end : e->rx_start;

		if (at < due)
			due = at;
	}
	return due;
}

void ethernet_idle(struct ethernet *e, uint64_t cycles)
{
	if (!net_waiting()) {
		e->idle_debt = 0;
		return;
	}
	e->idle_debt += cycles;
	if (e->idle_debt >= CYCLES_PER_MS) {
		uint64_t ms = e->idle_debt / CYCLES_PER_MS;

		e->idle_debt -= ms * CYCLES_PER_MS;
		ethernet_net_poll(ms > 20 ? 20 : (int)ms);
	}
}

void ethernet_report(const struct ethernet *e, FILE *out)
{
	fprintf(out, "--- ethernet: %lu sent, %lu received, %lu filtered, %lu missed with the ring full, "
		"%lu dropped by the model ---\n",
		e->sent, e->received, e->filtered, e->missed, e->dropped);
}
