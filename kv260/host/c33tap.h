/* Linux TAP backend shared by wremu-kv260 and c33-linuxd. */
#ifndef C33_TAP_H
#define C33_TAP_H

#include "../virtio/virtio.h"

struct c33_tap {
	struct virtio_net *net;
	int fd;
	bool vnet, rx_disabled;
	unsigned offloads;
	uint64_t tx, large_tx, rx, large_rx;
	/* A virtio header, Ethernet header and a 64 KiB IP packet. */
	uint8_t packet[12 + 14 + 65536];
};

int c33_tap_open(struct c33_tap *tap, struct virtio_net *net, const char *name,
		 bool offload);
void c33_tap_drain(struct c33_tap *tap);
void c33_tap_close(struct c33_tap *tap);
#endif
