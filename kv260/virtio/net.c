/* Virtio network device (virtio 1.2, 5.1), one receive and one send queue. */
#include <string.h>

#include "virtio.h"

#define NET_F_MAC	(1ull << 5)

#define RXQ		0
#define TXQ		1

/* struct virtio_net_hdr_v1: the header length with VIRTIO_F_VERSION_1. */
#define NET_HDR		12
/* A full Ethernet frame without the frame check sequence. */
#define FRAME_MAX	1514

static void net_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_net *n = (struct virtio_net *)d;
	struct virtio_chain c;

	if (q != TXQ)
		return;
	while (virtio_pop(d, TXQ, &c)) {
		uint8_t frame[NET_HDR + FRAME_MAX];
		size_t len = virtio_chain_read(&c, 0, frame, sizeof frame);

		if (len > NET_HDR && virtio_chain_readable(&c) <= sizeof frame &&
		    n->send)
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
	virtio_init(&n->dev, VIRTIO_ID_NET, NET_F_MAC, 2, &net_ops);
	memcpy(n->mac, mac, 6);
}

bool virtio_net_can_receive(struct virtio_net *n)
{
	return virtio_available(&n->dev, RXQ);
}

bool virtio_net_receive(struct virtio_net *n, const void *frame, size_t len)
{
	/* num_buffers is 1: each frame fills one buffer. */
	static const uint8_t hdr[NET_HDR] = { [10] = 1 };
	struct virtio_chain c;

	if (len > FRAME_MAX || !virtio_pop(&n->dev, RXQ, &c))
		return false;
	if (virtio_chain_writable(&c) < NET_HDR + len) {
		virtio_push(&n->dev, RXQ, &c, 0);
		return true;
	}
	virtio_chain_write(&c, 0, hdr, NET_HDR);
	virtio_chain_write(&c, NET_HDR, frame, len);
	virtio_push(&n->dev, RXQ, &c, (uint32_t)(NET_HDR + len));
	return true;
}
