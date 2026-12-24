/* Linux TAP and virtio-net use the same header. Keep TCP in C33 Linux
 * and let the host kernel handle packet segmentation and aggregation. */
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/if_tun.h>
#include <linux/virtio_net.h>
#include <net/if.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "c33tap.h"

#define HDR sizeof(struct virtio_net_hdr_v1)
#define F(feature) (1ull << VIRTIO_NET_F_##feature)
#define TSO (F(GUEST_TSO4) | F(GUEST_TSO6) | F(HOST_TSO4) | F(HOST_TSO6))

static void tap_send(void *ctx, const void *frame, size_t len)
{
	struct c33_tap *t = ctx;
	ssize_t n = write(t->fd, frame, len);

	if (n == (ssize_t)len) {
		t->tx++;
		if (len > 1514 + HDR)
			t->large_tx++;
	} else if (n < 0 && errno != EAGAIN) {
		perror("tap");
	}
}

/* The guest supplies the header as well as the payload. Take a snapshot
 * before checking it. Only request offloads negotiated for this queue,
 * and never pass a guest's DATA_VALID assertion to the host kernel. */
static void tap_send_chain(void *ctx, const struct virtio_chain *c)
{
	struct c33_tap *t = ctx;
	struct virtio_net_hdr_v1 h;
	size_t n = virtio_chain_readable(c);
	uint64_t features = t->net->dev.driver_features;

	if (n < HDR + 14 || n > sizeof t->packet ||
	    virtio_chain_read(c, 0, t->packet, n) != n)
		return;
	memcpy(&h, t->packet, HDR);
	if (h.hdr_len > n - HDR || (h.flags & ~VIRTIO_NET_HDR_F_NEEDS_CSUM))
		return;
	if (h.flags && (!(features & F(CSUM)) ||
	    (uint32_t)h.csum_start + h.csum_offset + 2 > n - HDR))
		return;
	if (h.gso_type) {
		if (!h.flags || !h.gso_size || h.csum_offset != 16 ||
		    h.csum_start + 20u + h.gso_size > 1514 ||
		    !((h.gso_type == VIRTIO_NET_HDR_GSO_TCPV4 && (features & F(HOST_TSO4))) ||
		      (h.gso_type == VIRTIO_NET_HDR_GSO_TCPV6 && (features & F(HOST_TSO6)))))
			return;
	} else if (n > HDR + 1514) {
		return;
	}
	tap_send(t, t->packet, n);
}

static int attach(const char *name, bool vnet)
{
	struct ifreq ifr = { .ifr_flags = IFF_TAP | IFF_NO_PI };
	int size = HDR;
	int fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);

	if (fd < 0)
		return -1;
	if (vnet)
		ifr.ifr_flags |= IFF_VNET_HDR;
	snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
	if (ioctl(fd, TUNSETIFF, &ifr) < 0 ||
	    (vnet && (ioctl(fd, TUNSETVNETHDRSZ, &size) < 0 ||
		      ioctl(fd, TUNSETOFFLOAD, 0ul) < 0))) {
		int err = errno;
		close(fd);
		errno = err;
		return -1;
	}
	return fd;
}

int c33_tap_open(struct c33_tap *t, struct virtio_net *net, const char *name,
		 bool offload)
{
	memset(t, 0, sizeof *t);
	t->net = net;
	t->fd = offload ? attach(name, true) : -1;
	t->vnet = t->fd >= 0;
	if (!t->vnet) {
		t->fd = attach(name, false);
		if (t->fd < 0)
			return -1;
		if (offload)
			fprintf(stderr, "%s: falling back to ordinary TAP frames\n", name);
	}
	net->send_ctx = t;
	if (t->vnet) {
		net->dev.features |= TSO;
		net->send_chain = tap_send_chain;
	} else {
		net->send = tap_send;
	}
	return t->fd;
}

/* Don't let the host queue large packets until the guest has agreed
 * to receive them. Recheck after a reset. Plain frames always work. */
static void sync_offloads(struct c33_tap *t)
{
	uint64_t features = t->net->dev.driver_features;
	unsigned mode = 0;

	if (features & F(GUEST_CSUM)) {
		mode = TUN_F_CSUM;
		if (features & F(GUEST_TSO4))
			mode |= TUN_F_TSO4;
		if (features & F(GUEST_TSO6))
			mode |= TUN_F_TSO6;
	}
	if (mode != t->offloads) {
		if (ioctl(t->fd, TUNSETOFFLOAD, (unsigned long)mode) < 0) {
			perror("TUNSETOFFLOAD");
			t->rx_disabled = true;
			mode = 0;
			ioctl(t->fd, TUNSETOFFLOAD, 0ul);
		}
		t->offloads = mode;
	}
}

/* After renegotiation a packet queued for the old configuration can
 * carry an offload the new guest can't accept. */
static void tap_rx(struct c33_tap *t, size_t size)
{
	struct virtio_chain c;
	struct virtio_dev *d = &t->net->dev;
	struct virtio_net_hdr_v1 h;

	if (size < HDR + 14)
		return;
	memcpy(&h, t->packet, HDR);
	if (h.gso_type == VIRTIO_NET_HDR_GSO_TCPV4) {
		if (!(t->offloads & TUN_F_TSO4))
			return;
	} else if (h.gso_type == VIRTIO_NET_HDR_GSO_TCPV6) {
		if (!(t->offloads & TUN_F_TSO6))
			return;
	} else if (h.gso_type || size > HDR + 1514) {
		return;
	}
	if (!(t->offloads & TUN_F_CSUM)) {
		if (h.flags & VIRTIO_NET_HDR_F_NEEDS_CSUM)
			return;
		h.flags = 0;
	}
	h.num_buffers = 1;
	memcpy(t->packet, &h, HDR);
	if (!virtio_pop(d, 0, &c))
		return;
	if (virtio_chain_writable(&c) < size ||
	    virtio_chain_write(&c, 0, t->packet, size) != size)
		size = 0;
	virtio_push(d, 0, &c, (uint32_t)size);
}

void c33_tap_drain(struct c33_tap *t)
{
	if (t->vnet && !t->rx_disabled)
		sync_offloads(t);
	/* Bound the time spent holding the fabric window while input,
	 * the console and block completions are waiting. */
	size_t bytes = 0;
	while (bytes < 16384 && virtio_net_can_receive(t->net)) {
		ssize_t size = read(t->fd, t->packet, sizeof t->packet);

		if (size <= 0)
			break;
		bytes += (size_t)size;
		t->rx++;
		if ((size_t)size > 1514 + HDR)
			t->large_rx++;
		if (t->vnet)
			tap_rx(t, (size_t)size);
		else
			virtio_net_receive(t->net, t->packet, (size_t)size);
	}
}

void c33_tap_close(struct c33_tap *t)
{
	if (t->offloads)
		ioctl(t->fd, TUNSETOFFLOAD, 0ul);
	close(t->fd);
	fprintf(stderr, "TAP %s: RX %" PRIu64 " (%" PRIu64 " large), "
		"TX %" PRIu64 " (%" PRIu64 " large)\n",
		t->vnet ? "vnet" : "plain", t->rx, t->large_rx, t->tx, t->large_tx);
}
