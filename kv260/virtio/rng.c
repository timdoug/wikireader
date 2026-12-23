/* Virtio entropy device (virtio 1.2, 5.4). */
#include <sys/random.h>
#include <unistd.h>

#include "virtio.h"

static void rng_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_chain chain;
	unsigned char bytes[256];

	while (virtio_pop(d, q, &chain)) {
		/* The device may complete part of a request. Bound both the
		 * host call and the copies through the ARM window. */
		size_t n = virtio_chain_writable(&chain);

		if (n > sizeof bytes)
			n = sizeof bytes;
		if (!n || virtio_chain_readable(&chain) || getentropy(bytes, n)) {
			virtio_broken(d);
			return;
		}
		size_t copied = virtio_chain_write(&chain, 0, bytes, n);
		for (size_t i = 0; i < n; ++i)
			((volatile unsigned char *)bytes)[i] = 0;
		if (copied != n) {
			virtio_broken(d);
			return;
		}
		virtio_push(d, q, &chain, (uint32_t)n);
	}
}

void virtio_rng_init(struct virtio_dev *d)
{
	static const struct virtio_ops ops = { .notify = rng_notify };

	virtio_init(d, VIRTIO_ID_RNG, 0, 1, &ops);
}
