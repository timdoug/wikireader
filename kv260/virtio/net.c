/* Virtio network device (virtio 1.2, 5.1), one receive and one send queue. */
#include <string.h>

#include "virtio.h"

#define NET_F_CSUM		(1ull << 0)
#define NET_F_GUEST_CSUM	(1ull << 1)
#define NET_F_MAC		(1ull << 5)
#define NEEDS_CSUM	1
#define DATA_VALID	2

#define RXQ		0
#define TXQ		1

/* struct virtio_net_hdr_v1: the header length with VIRTIO_F_VERSION_1. */
#define NET_HDR		12
/* A full Ethernet frame without the frame check sequence. */
#define FRAME_MAX	1514

static uint16_t be16(const uint8_t *p)
{
	return (uint16_t)p[0] << 8 | p[1];
}

/* At most one Ethernet frame and a pseudo-header. */
static uint32_t sum16(const uint8_t *p, size_t len)
{
	uint32_t sum = 0;

	for (; len >= 2; len -= 2, p += 2)
		sum += be16(p);
	return len ? sum + ((unsigned)*p << 8) : sum;
}

static uint16_t checksum(uint32_t sum)
{
	sum = (sum & 0xffff) + (sum >> 16);
	sum = (sum & 0xffff) + (sum >> 16);
	return (uint16_t)~sum;
}

/* The guest has included the pseudo-header sum in the checksum field.
 * Finish the checksum in our copy, leaving guest buffers untouched. */
static bool finish_tx(const struct virtio_dev *d, const uint8_t *hdr,
		      uint8_t *frame, size_t len)
{
	if (hdr[1])	/* GSO isn't offered. */
		return false;
	if (!hdr[0])
		return true;
	if (hdr[0] != NEEDS_CSUM || !(d->driver_features & NET_F_CSUM))
		return false;
	size_t start = hdr[6] | (hdr[7] << 8);
	size_t field = start + (hdr[8] | (hdr[9] << 8));

	if (field + 2 > len)
		return false;
	uint16_t csum = checksum(sum16(frame + start, len - start));
	if (!csum)	/* Zero on the wire would disable UDP checksums. */
		csum = 0xffff;
	frame[field] = csum >> 8;
	frame[field + 1] = (uint8_t)csum;
	return true;
}

/* Only vouch for complete, ordinary TCP and UDP datagrams. Leave
 * fragments, IP options, extension headers and failures to C33 Linux.
 * Use the IP length so Ethernet padding stays outside the sum. */
static bool valid_rx(const uint8_t *frame, size_t len)
{
	if (len < 14)
		return false;
	const uint8_t *ip = frame + 14, *data;
	size_t size;
	uint32_t sum;
	uint8_t proto;

	len -= 14;
	switch (be16(frame + 12)) {
	case 0x0800:
		if (len < 20 || ip[0] != 0x45 || (be16(ip + 6) & 0x3fff))
			return false;
		size = be16(ip + 2);
		if (size < 20 || size > len || checksum(sum16(ip, 20)))
			return false;
		size -= 20;
		data = ip + 20;
		proto = ip[9];
		sum = sum16(ip + 12, 8);
		break;
	case 0x86dd:
		if (len < 40 || (ip[0] >> 4) != 6)
			return false;
		size = be16(ip + 4);
		if (size > len - 40)
			return false;
		data = ip + 40;
		proto = ip[6];
		sum = sum16(ip + 8, 32);
		break;
	default:
		return false;
	}
	if (proto == 6) {
		if (size < 20 || (data[12] >> 4) < 5 || (data[12] >> 4) * 4u > size)
			return false;
	} else if (proto == 17) {
		if (size < 8 || be16(data + 4) != size || !be16(data + 6))
			return false;
	} else {
		return false;
	}
	return checksum(sum + proto + (uint32_t)size + sum16(data, size)) == 0;
}

static void net_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_net *n = (struct virtio_net *)d;
	struct virtio_chain c;

	if (q != TXQ)
		return;
	while (virtio_pop(d, TXQ, &c)) {
		uint8_t frame[NET_HDR + FRAME_MAX];
		size_t len = virtio_chain_readable(&c);

		if (n->send_chain)
			n->send_chain(n->send_ctx, &c);
		else if (len > NET_HDR && len <= sizeof frame && n->send &&
			 virtio_chain_read(&c, 0, frame, len) == len &&
			 finish_tx(d, frame, frame + NET_HDR, len - NET_HDR))
			n->send(n->send_ctx, frame + NET_HDR, len - NET_HDR);
		virtio_push(d, TXQ, &c, 0);
	}
}

static uint32_t net_config_read(struct virtio_dev *d, uint32_t off,
				unsigned size)
{
	struct virtio_net *n = (struct virtio_net *)d;
	uint8_t cfg[8] = { 0 };
	uint32_t v = 0;

	memcpy(cfg, n->mac, 6);
	if (off < sizeof cfg && size <= sizeof cfg - off)
		memcpy(&v, cfg + off, size);
	return v;
}

static const struct virtio_ops net_ops = {
	.notify = net_notify,
	.config_read = net_config_read,
};

void virtio_net_init(struct virtio_net *n, const uint8_t mac[6])
{
	virtio_init(&n->dev, VIRTIO_ID_NET,
		    NET_F_MAC | NET_F_CSUM | NET_F_GUEST_CSUM, 2, &net_ops);
	memcpy(n->mac, mac, 6);
}

bool virtio_net_can_receive(struct virtio_net *n)
{
	return virtio_available(&n->dev, RXQ);
}

bool virtio_net_receive(struct virtio_net *n, const void *frame, size_t len)
{
	/* num_buffers is 1: each frame fills one buffer. */
	uint8_t hdr[NET_HDR] = { [10] = 1 };
	struct virtio_chain c;

	if (len > FRAME_MAX || !virtio_pop(&n->dev, RXQ, &c))
		return false;
	if (virtio_chain_writable(&c) < NET_HDR + len) {
		virtio_push(&n->dev, RXQ, &c, 0);
		return true;
	}
	if ((n->dev.driver_features & NET_F_GUEST_CSUM) && valid_rx(frame, len))
		hdr[0] = DATA_VALID;
	bool complete = virtio_chain_write(&c, NET_HDR, frame, len) == len &&
			virtio_chain_write(&c, 0, hdr, NET_HDR) == NET_HDR;
	virtio_push(&n->dev, RXQ, &c, complete ? (uint32_t)(NET_HDR + len) : 0);
	return true;
}
