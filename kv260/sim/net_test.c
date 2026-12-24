/* Exercise the virtio-net header and split-ring copies together. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "virtio.h"

enum { CSUM = 1, GUEST_CSUM = 2, RX = 0, TX = 1, HDR = 12 };

struct descriptor {
	uint64_t addr;
	uint32_t len;
	uint16_t flags, next;
};

struct ring {
	struct descriptor desc[2];
	uint16_t avail_flags, avail_index, head[2];
	uint16_t used_flags, used_index;
	struct { uint32_t id, len; } used[2];
	uint8_t data[HDR + 1515];
};

static struct ring ram;
static struct virtio_net net;
static uint8_t sent[1514];
static size_t sent_len;

static bool read_mem(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	if (addr > sizeof ram || len > sizeof ram - addr)
		return false;
	memcpy(dst, (uint8_t *)ctx + addr, len);
	return true;
}

static bool write_mem(void *ctx, uint64_t addr, const void *src, uint32_t len)
{
	if (addr > sizeof ram || len > sizeof ram - addr)
		return false;
	memcpy((uint8_t *)ctx + addr, src, len);
	return true;
}

static void send_frame(void *ctx, const void *frame, size_t len)
{
	assert(ctx == &ram && !sent_len && len <= sizeof sent);
	memcpy(sent, frame, len);
	sent_len = len;
}

/* Split the header between two descriptors. */
static void setup(unsigned q, unsigned features, size_t len)
{
	unsigned data = offsetof(struct ring, data);
	unsigned flags = q == RX ? 2 : 0;
	struct virtio_dev *d = &net.dev;

	virtio_reset(d);
	virtio_mmio_write(d, 0x20, 4, features);
	memset(&ram, 0, sizeof ram);
	sent_len = 0;
	d->q[q] = (struct virtio_queue){
		.num = 2, .ready = true,
		.desc = offsetof(struct ring, desc),
		.avail = offsetof(struct ring, avail_flags),
		.used = offsetof(struct ring, used_flags),
	};
	ram.desc[0] = (struct descriptor){ data, 7, flags | 1, 1 };
	ram.desc[1] = (struct descriptor){ data + 7, len - 7, flags, 0 };
	ram.avail_index = 1;
}

/* IPv4 TCP with an odd payload, IPv6 UDP with an even payload. */
static const uint8_t tcp[] = {
	[12] = 8, 0, 0x45, 0, 0, 45, 0, 0x33, 0x40, 0, 64, 6, 0xb5, 0xa6,
	192, 0, 2, 1, 192, 0, 2, 240,
	0x4e, 0x20, 0, 80, 0, 0, 0, 10, 0, 0, 0, 2, 0x50, 0x18, 0x10, 0,
	0x88, 0x87, 0, 0, 'h', 'e', 'l', 'l', 'o',
};
static const uint8_t udp[] = {
	[12] = 0x86, 0xdd, 0x60, 0, 0, 0, 0, 12, 17, 64,
	0x20, 1, 0x0d, 0xb8, [37] = 1, 0x20, 1, 0x0d, 0xb8, [53] = 2,
	0x4e, 0x20, 0, 53, 0, 12, 0x6e, 0x32, 't', 'e', 's', 't',
};

static void receive(const uint8_t *frame, size_t len, unsigned features, bool valid)
{
	uint8_t hdr[HDR] = { valid ? 2 : 0, [10] = 1 };

	setup(RX, features, HDR + len);
	assert(virtio_net_receive(&net, frame, len));
	assert(ram.used_index == 1 && ram.used[0].len == HDR + len);
	assert(!memcmp(ram.data, hdr, HDR) && !memcmp(ram.data + HDR, frame, len));
}

static void transmit(const uint8_t *frame, size_t len)
{
	virtio_mmio_write(&net.dev, 0x50, 4, TX);
	assert(ram.used_index == 1 && !ram.used[0].len);
	assert(sent_len == len && (!len || !memcmp(frame, sent, len)));
}

static void check(const uint8_t *frame, size_t len, unsigned start, unsigned off,
		  uint16_t partial)
{
	receive(frame, len, GUEST_CSUM, true);
	receive(frame, len, CSUM, false);
	for (size_t i = 0; i < len; i++)
		receive(frame, i, GUEST_CSUM, false);

	uint8_t copy[128];
	memcpy(copy, frame, len);
	for (size_t i = 12; i < len; i++) {
		copy[i] ^= 1;
		/* Traffic class, flow label and hop limit aren't checksummed. */
		bool valid = frame == udp && ((i >= 14 && i <= 17) || i == 21);
		receive(copy, len, GUEST_CSUM, valid);
		copy[i] ^= 1;
	}
	copy[len] = 0x55;
	receive(copy, len + 1, GUEST_CSUM, true);

	setup(TX, 0, HDR + len);
	memcpy(ram.data + HDR, frame, len);
	transmit(frame, len);

	for (unsigned features = 0; features <= CSUM; features++) {
		setup(TX, features, HDR + len);
		ram.data[0] = 1;
		ram.data[6] = start;
		ram.data[8] = off;
		memcpy(ram.data + HDR, frame, len);
		uint8_t *field = ram.data + HDR + start + off;
		field[0] = partial >> 8;
		field[1] = (uint8_t)partial;
		transmit(frame, features ? len : 0);
		assert(field[0] == partial >> 8 && field[1] == (uint8_t)partial);
	}
}

int main(void)
{
	net.dev = (struct virtio_dev){ .ctx = &ram, .read = read_mem, .write = write_mem };
	virtio_net_init(&net, (const uint8_t[6]){ 0 });
	net.send = send_frame;
	net.send_ctx = &ram;
	assert((virtio_mmio_read(&net.dev, 0x10, 4) & 3) == 3);
	check(tcp, sizeof tcp, 34, 16, 0x8511);
	check(udp, sizeof udp, 54, 6, 0x5b92);

	/* Fragment with a valid IPv4 header. */
	uint8_t fragment[sizeof tcp];
	memcpy(fragment, tcp, sizeof tcp);
	fragment[20] = 0x20;
	fragment[24] = 0xd5;
	receive(fragment, sizeof fragment, GUEST_CSUM, false);

	setup(RX, GUEST_CSUM, HDR + sizeof tcp);
	ram.desc[1].addr = sizeof ram;
	assert(virtio_net_receive(&net, tcp, sizeof tcp));
	assert(ram.used_index == 1 && !ram.used[0].len);

	setup(TX, CSUM, HDR + 2);
	ram.data[0] = 1;
	ram.data[HDR] = ram.data[HDR + 1] = 0xff;
	transmit((const uint8_t[]){ 0xff, 0xff }, 2);
	for (int byte = 1; byte <= 9; byte++) {
		if (byte > 1 && byte < 6)
			continue;
		setup(TX, CSUM, HDR + 2);
		ram.data[0] = 1;
		ram.data[byte] = 1;
		transmit(NULL, 0);
	}
	setup(TX, CSUM, HDR + 1515);
	transmit(NULL, 0);
	puts("virtio-net checksum tests passed");
	return 0;
}
