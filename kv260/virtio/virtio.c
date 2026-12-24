/* Virtio-mmio transport and split virtqueues (virtio 1.2, sections 2 and 4.2). */
#include <string.h>

#include "virtio.h"

#define MMIO_MAGIC		0x000
#define MMIO_VERSION		0x004
#define MMIO_DEVICE_ID		0x008
#define MMIO_VENDOR_ID		0x00c
#define MMIO_DEVICE_FEATURES	0x010
#define MMIO_DEVICE_FEATURES_SEL 0x014
#define MMIO_DRIVER_FEATURES	0x020
#define MMIO_DRIVER_FEATURES_SEL 0x024
#define MMIO_QUEUE_SEL		0x030
#define MMIO_QUEUE_NUM_MAX	0x034
#define MMIO_QUEUE_NUM		0x038
#define MMIO_QUEUE_READY	0x044
#define MMIO_QUEUE_NOTIFY	0x050
#define MMIO_INTERRUPT_STATUS	0x060
#define MMIO_INTERRUPT_ACK	0x064
#define MMIO_STATUS		0x070
#define MMIO_QUEUE_DESC_LOW	0x080
#define MMIO_QUEUE_DESC_HIGH	0x084
#define MMIO_QUEUE_DRIVER_LOW	0x090
#define MMIO_QUEUE_DRIVER_HIGH	0x094
#define MMIO_QUEUE_DEVICE_LOW	0x0a0
#define MMIO_QUEUE_DEVICE_HIGH	0x0a4
#define MMIO_CONFIG_GENERATION	0x0fc
#define MMIO_CONFIG		0x100

#define STATUS_NEEDS_RESET	64

#define INT_USED_BUFFER		1
#define INT_CONFIG_CHANGE	2

#define DESC_F_NEXT		1
#define DESC_F_WRITE		2
#define DESC_F_INDIRECT		4

/* "virt" */
#define VIRTIO_MMIO_MAGIC	0x74726976u
/* The vendor ID is free-form; this one reads "C33" in ASCII. */
#define VIRTIO_VENDOR_C33	0x00433333u

#define VIRTIO_F_VERSION_1	(1ull << 32)

/*
 * Ring fields are shared with the guest. Under the daemon the guest runs on
 * another CPU, so ring reads and writes are ordered with fences; under the
 * emulator the guest runs on the same thread, and the fences cost little.
 */
#define acquire()	__atomic_thread_fence(__ATOMIC_ACQUIRE)
#define release()	__atomic_thread_fence(__ATOMIC_RELEASE)

static uint16_t ld16(const void *p)
{
	uint16_t v;

	memcpy(&v, p, 2);
	return v;
}

static uint32_t ld32(const void *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

static uint64_t ld64(const void *p)
{
	uint64_t v;

	memcpy(&v, p, 8);
	return v;
}

static void st16(void *p, uint16_t v)
{
	memcpy(p, &v, 2);
}

static void st32(void *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

static void update_irq(struct virtio_dev *d)
{
	if (d->set_irq)
		d->set_irq(d->ctx, d->interrupt_status != 0);
}

static void stop_queue(struct virtio_dev *d, unsigned i)
{
	if (d->q[i].ready && d->ops->stop_queue)
		d->ops->stop_queue(d, i);
	d->q[i].ready = false;
}

void virtio_reset(struct virtio_dev *d)
{
	for (unsigned i = 0; i < d->nqueues; i++)
		stop_queue(d, i);
	d->driver_features = 0;
	d->features_sel = d->driver_features_sel = 0;
	d->queue_sel = 0;
	d->status = 0;
	d->interrupt_status = 0;
	memset(d->q, 0, sizeof d->q);
	if (d->ops->reset)
		d->ops->reset(d);
	update_irq(d);
}

void virtio_init(struct virtio_dev *d, uint32_t device_id, uint64_t features,
		 unsigned nqueues, const struct virtio_ops *ops)
{
	bool (*read)(void *, uint64_t, void *, uint32_t) = d->read;
	bool (*write)(void *, uint64_t, const void *, uint32_t) = d->write;
	void (*set_irq)(void *, bool) = d->set_irq;
	void *ctx = d->ctx;

	memset(d, 0, sizeof *d);
	d->read = read;
	d->write = write;
	d->set_irq = set_irq;
	d->ctx = ctx;
	d->device_id = device_id;
	d->features = features | VIRTIO_F_VERSION_1;
	d->nqueues = nqueues;
	d->ops = ops;
}

static struct virtio_queue *selected(struct virtio_dev *d)
{
	return d->queue_sel < d->nqueues ? &d->q[d->queue_sel] : NULL;
}

static void set_half(uint64_t *v, bool high, uint32_t val)
{
	if (high)
		*v = (*v & 0xffffffffull) | (uint64_t)val << 32;
	else
		*v = (*v & ~0xffffffffull) | val;
}

uint32_t virtio_mmio_read(struct virtio_dev *d, uint32_t off, unsigned size)
{
	struct virtio_queue *q = selected(d);

	if (off >= MMIO_CONFIG)
		return d->ops->config_read ?
			d->ops->config_read(d, off - MMIO_CONFIG, size) : 0;
	if (size != 4)
		return 0;
	switch (off) {
	case MMIO_MAGIC:
		return VIRTIO_MMIO_MAGIC;
	case MMIO_VERSION:
		return 2;
	case MMIO_DEVICE_ID:
		return d->device_id;
	case MMIO_VENDOR_ID:
		return VIRTIO_VENDOR_C33;
	case MMIO_DEVICE_FEATURES:
		return d->features_sel < 2 ?
			(uint32_t)(d->features >> (32 * d->features_sel)) : 0;
	case MMIO_QUEUE_NUM_MAX:
		return q ? VIRTIO_QUEUE_MAX : 0;
	case MMIO_QUEUE_READY:
		return q && q->ready;
	case MMIO_INTERRUPT_STATUS:
		return d->interrupt_status;
	case MMIO_STATUS:
		return d->status;
	case MMIO_CONFIG_GENERATION:
		return d->config_generation;
	}
	return 0;
}

void virtio_mmio_write(struct virtio_dev *d, uint32_t off, unsigned size,
		       uint32_t val)
{
	struct virtio_queue *q = selected(d);

	if (off >= MMIO_CONFIG) {
		if (d->ops->config_write)
			d->ops->config_write(d, off - MMIO_CONFIG, size, val);
		return;
	}
	if (size != 4)
		return;
	switch (off) {
	case MMIO_DEVICE_FEATURES_SEL:
		d->features_sel = val;
		break;
	case MMIO_DRIVER_FEATURES:
		if (d->driver_features_sel < 2) {
			set_half(&d->driver_features, d->driver_features_sel, val);
			d->driver_features &= d->features;
		}
		break;
	case MMIO_DRIVER_FEATURES_SEL:
		d->driver_features_sel = val;
		break;
	case MMIO_QUEUE_SEL:
		d->queue_sel = val;
		break;
	case MMIO_QUEUE_NUM:
		if (q && val && val <= VIRTIO_QUEUE_MAX && !(val & (val - 1)))
			q->num = val;
		break;
	case MMIO_QUEUE_READY:
		if (q) {
			stop_queue(d, d->queue_sel);
			q->ready = val & 1;
			if (q->ready)
				q->last_avail = 0;
		}
		break;
	case MMIO_QUEUE_NOTIFY:
		if (val < d->nqueues && d->q[val].ready && d->ops->notify)
			d->ops->notify(d, val);
		break;
	case MMIO_INTERRUPT_ACK:
		d->interrupt_status &= ~val;
		update_irq(d);
		break;
	case MMIO_STATUS:
		if (!val)
			virtio_reset(d);
		else
			d->status = val;
		break;
	case MMIO_QUEUE_DESC_LOW:
	case MMIO_QUEUE_DESC_HIGH:
		if (q)
			set_half(&q->desc, off == MMIO_QUEUE_DESC_HIGH, val);
		break;
	case MMIO_QUEUE_DRIVER_LOW:
	case MMIO_QUEUE_DRIVER_HIGH:
		if (q)
			set_half(&q->avail, off == MMIO_QUEUE_DRIVER_HIGH, val);
		break;
	case MMIO_QUEUE_DEVICE_LOW:
	case MMIO_QUEUE_DEVICE_HIGH:
		if (q)
			set_half(&q->used, off == MMIO_QUEUE_DEVICE_HIGH, val);
		break;
	}
}

bool virtio_queue_ready(const struct virtio_dev *d, unsigned q)
{
	return q < d->nqueues && d->q[q].ready && d->q[q].num &&
	       !(d->status & STATUS_NEEDS_RESET);
}

static bool get(struct virtio_dev *d, uint64_t addr, void *dst, uint32_t len)
{
	return d->read(d->ctx, addr, dst, len);
}

static bool put(struct virtio_dev *d, uint64_t addr, const void *src,
		uint32_t len)
{
	return d->write(d->ctx, addr, src, len);
}

bool virtio_broken(struct virtio_dev *d)
{
	d->status |= STATUS_NEEDS_RESET;
	d->interrupt_status |= INT_CONFIG_CHANGE;
	update_irq(d);
	return false;
}

static bool add_segment(struct virtio_chain *c,
			const uint8_t *desc, bool *seen_write)
{
	uint64_t addr = ld64(desc);
	uint32_t len = ld32(desc + 8);
	bool write = ld16(desc + 12) & DESC_F_WRITE;

	/*
	 * Device-readable buffers come before device-writable ones (2.7.4.2).
	 * A buffer outside guest memory shows as a short copy.
	 */
	if (c->n == VIRTIO_CHAIN_MAX || (*seen_write && !write))
		return false;
	*seen_write |= write;
	c->seg[c->n].addr = addr;
	c->seg[c->n].len = len;
	c->seg[c->n].write = write;
	c->n++;
	return true;
}

bool virtio_pop(struct virtio_dev *d, unsigned qi, struct virtio_chain *c)
{
	struct virtio_queue *q = &d->q[qi];
	uint8_t idx_bytes[2], head_bytes[2], desc[16];
	uint16_t idx, head, i;
	bool seen_write = false;
	unsigned steps = 0;

	if (!virtio_queue_ready(d, qi))
		return false;
	if (!get(d, q->avail + 2, idx_bytes, 2))
		return virtio_broken(d);
	idx = ld16(idx_bytes);
	acquire();
	if (idx == q->last_avail)
		return false;
	if (!get(d, q->avail + 4 + 2 * (q->last_avail % q->num), head_bytes, 2))
		return virtio_broken(d);
	head = ld16(head_bytes);
	q->last_avail++;
	if (head >= q->num)
		return virtio_broken(d);

	c->dev = d;
	c->head = head;
	c->n = 0;
	for (i = head;; i = ld16(desc + 14)) {
		uint16_t flags;

		if (i >= q->num || ++steps > q->num ||
		    !get(d, q->desc + 16u * i, desc, sizeof desc))
			return virtio_broken(d);
		flags = ld16(desc + 12);
		if (flags & DESC_F_INDIRECT) {
			uint64_t table = ld64(desc);
			uint32_t len = ld32(desc + 8), n = len / 16, k = 0;
			uint32_t taken = 0;
			uint8_t e[16];

			if (!n || len % 16 || (flags & DESC_F_NEXT))
				return virtio_broken(d);
			for (;;) {
				if (!get(d, table + 16u * k, e, sizeof e) ||
				    !add_segment(c, e, &seen_write))
					return virtio_broken(d);
				if (!(ld16(e + 12) & DESC_F_NEXT))
					break;
				k = ld16(e + 14);
				if (k >= n || ++taken >= n)
					return virtio_broken(d);
			}
			break;
		}
		if (!add_segment(c, desc, &seen_write))
			return virtio_broken(d);
		if (!(flags & DESC_F_NEXT))
			break;
	}
	return true;
}

bool virtio_available(struct virtio_dev *d, unsigned qi)
{
	struct virtio_queue *q = &d->q[qi];
	uint8_t idx[2];

	if (!virtio_queue_ready(d, qi))
		return false;
	return get(d, q->avail + 2, idx, 2) && ld16(idx) != q->last_avail;
}

void virtio_push(struct virtio_dev *d, unsigned qi,
		 const struct virtio_chain *c, uint32_t written)
{
	struct virtio_queue *q = &d->q[qi];
	uint8_t idx_bytes[2], elem[8];
	uint16_t idx;

	/* The device alone writes the used index, so it is read back. */
	if (!get(d, q->used + 2, idx_bytes, 2)) {
		virtio_broken(d);
		return;
	}
	idx = ld16(idx_bytes);
	st32(elem, c->head);
	st32(elem + 4, written);
	if (!put(d, q->used + 4 + 8u * (idx % q->num), elem, sizeof elem)) {
		virtio_broken(d);
		return;
	}
	release();
	st16(idx_bytes, idx + 1);
	put(d, q->used + 2, idx_bytes, 2);
	release();
	d->interrupt_status |= INT_USED_BUFFER;
	update_irq(d);
}

void virtio_config_changed(struct virtio_dev *d)
{
	d->config_generation++;
	d->interrupt_status |= INT_CONFIG_CHANGE;
	update_irq(d);
}

static size_t chain_copy(const struct virtio_chain *c, bool write, size_t off,
			 void *buf, size_t len, bool to_chain)
{
	size_t done = 0;

	for (unsigned k = 0; k < c->n && done < len; k++) {
		size_t n;

		if (c->seg[k].write != write)
			continue;
		if (off >= c->seg[k].len) {
			off -= c->seg[k].len;
			continue;
		}
		n = c->seg[k].len - off;
		if (n > len - done)
			n = len - done;
		if (to_chain ? !put(c->dev, c->seg[k].addr + off,
				    (const uint8_t *)buf + done, (uint32_t)n) :
			       !get(c->dev, c->seg[k].addr + off,
				    (uint8_t *)buf + done, (uint32_t)n))
			break;
		done += n;
		off = 0;
	}
	return done;
}

size_t virtio_chain_read(const struct virtio_chain *c, size_t off, void *dst,
			 size_t len)
{
	return chain_copy(c, false, off, dst, len, false);
}

size_t virtio_chain_write(const struct virtio_chain *c, size_t off,
			  const void *src, size_t len)
{
	return chain_copy(c, true, off, (void *)src, len, true);
}

static size_t chain_size(const struct virtio_chain *c, bool write)
{
	size_t n = 0;

	for (unsigned k = 0; k < c->n; k++)
		if (c->seg[k].write == write)
			n += c->seg[k].len;
	return n;
}

size_t virtio_chain_readable(const struct virtio_chain *c)
{
	return chain_size(c, false);
}

size_t virtio_chain_writable(const struct virtio_chain *c)
{
	return chain_size(c, true);
}
