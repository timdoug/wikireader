/*
 * Virtio-mmio devices for the C33 on the KV260, shared by the wremu machine
 * model, the RTL testbench and the ARM-side daemon.
 *
 * The register block follows the virtio 1.2 MMIO transport, version 2, with
 * split virtqueues. Guest memory is reached through copy callbacks, so the
 * same code runs against an emulator's RAM array, a testbench's bus model
 * and the daemon's window into the fabric, which passes the copies through
 * the C33's caches. Both sides are little-endian.
 */
#ifndef KV260_VIRTIO_H
#define KV260_VIRTIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VIRTIO_MMIO_SIZE	0x200u
#define VIRTIO_MAX_QUEUES	2
#define VIRTIO_QUEUE_MAX	256

/* Device IDs. */
#define VIRTIO_ID_NET		1
#define VIRTIO_ID_BLOCK		2
#define VIRTIO_ID_RNG		4
#define VIRTIO_ID_INPUT		18

struct virtio_dev;

struct virtio_queue {
	uint32_t num;
	bool ready;
	uint64_t desc, avail, used;
	uint16_t last_avail;
};

struct virtio_ops {
	/* The driver wrote QueueNotify for queue q. */
	void (*notify)(struct virtio_dev *d, unsigned q);
	/* Configuration space reads and writes, at offset off from 0x100. */
	uint32_t (*config_read)(struct virtio_dev *d, uint32_t off, unsigned size);
	void (*config_write)(struct virtio_dev *d, uint32_t off, unsigned size,
			     uint32_t val);
	/* The driver reset the device by writing 0 to Status. */
	void (*reset)(struct virtio_dev *d);
	/* The driver disabled a queue, including during device reset. */
	void (*stop_queue)(struct virtio_dev *d, unsigned q);
};

struct virtio_dev {
	uint32_t device_id;
	uint64_t features;		/* offered */
	uint64_t driver_features;	/* accepted */
	uint32_t features_sel, driver_features_sel;
	uint32_t queue_sel;
	uint32_t status;
	uint32_t interrupt_status;
	uint32_t config_generation;
	unsigned nqueues;
	struct virtio_queue q[VIRTIO_MAX_QUEUES];
	const struct virtio_ops *ops;

	/*
	 * Copies between guest-physical memory and the host: false when the
	 * len bytes at addr are outside guest memory.
	 */
	bool (*read)(void *ctx, uint64_t addr, void *dst, uint32_t len);
	bool (*write)(void *ctx, uint64_t addr, const void *src, uint32_t len);
	/* Interrupt line level: InterruptStatus != 0. */
	void (*set_irq)(void *ctx, bool level);
	void *ctx;
};

/* A descriptor chain taken from a queue's available ring. */
#define VIRTIO_CHAIN_MAX 64
struct virtio_chain {
	struct virtio_dev *dev;
	uint16_t head;
	unsigned n;
	struct {
		uint64_t addr;		/* guest-physical */
		uint32_t len;
		bool write;		/* device writes this buffer */
	} seg[VIRTIO_CHAIN_MAX];
};

void virtio_init(struct virtio_dev *d, uint32_t device_id, uint64_t features,
		 unsigned nqueues, const struct virtio_ops *ops);
void virtio_reset(struct virtio_dev *d);
/* A register access at offset off in the device's 0x200-byte window. */
uint32_t virtio_mmio_read(struct virtio_dev *d, uint32_t off, unsigned size);
void virtio_mmio_write(struct virtio_dev *d, uint32_t off, unsigned size,
		       uint32_t val);

bool virtio_queue_ready(const struct virtio_dev *d, unsigned q);
/*
 * Take the next available chain, or return false when the ring is empty.
 * A malformed chain sets NEEDS_RESET in the device status, and the call
 * returns false.
 */
bool virtio_pop(struct virtio_dev *d, unsigned q, struct virtio_chain *c);
/* True when the available ring holds a chain that virtio_pop would take. */
bool virtio_available(struct virtio_dev *d, unsigned q);
/* Return a chain to the used ring with written bytes, and interrupt. */
void virtio_push(struct virtio_dev *d, unsigned q,
		 const struct virtio_chain *c, uint32_t written);
/* Set DEVICE_NEEDS_RESET and raise a configuration interrupt. */
bool virtio_broken(struct virtio_dev *d);
/* Raise a configuration-change interrupt. */
void virtio_config_changed(struct virtio_dev *d);

/* Copy between a chain's device-readable or device-writable segments. */
size_t virtio_chain_read(const struct virtio_chain *c, size_t off, void *dst,
			 size_t len);
size_t virtio_chain_write(const struct virtio_chain *c, size_t off,
			  const void *src, size_t len);
size_t virtio_chain_readable(const struct virtio_chain *c);
size_t virtio_chain_writable(const struct virtio_chain *c);

/* Entropy supplied by the host OS. */
void virtio_rng_init(struct virtio_dev *d);

/* The file operation is independent of the guest and its virtqueue.
 * One chunk at a time keeps writes and flushes in submission order. */
struct virtio_blk_io {
	enum { BLK_READ, BLK_WRITE, BLK_FLUSH } op;
	int fd;
	uint64_t offset;
	uint32_t len;
	uint8_t data[64 * 1024];
};
bool virtio_blk_execute(struct virtio_blk_io *io);

/* Block device backed by a file descriptor. */
struct virtio_blk {
	struct virtio_dev dev;
	int fd;
	uint64_t sectors;
	bool readonly;

	/* Optional host worker. If submit returns true, the caller must
	 * eventually report the result on the virtio thread, even on reset.
	 * Otherwise the access runs inline, as it does in simulation. */
	bool (*submit)(void *ctx, struct virtio_blk_io *io);
	void *submit_ctx;
	struct virtio_blk_io io;
	struct virtio_chain chain;
	uint32_t total, done;
	size_t status_offset;
	bool pending, discarded;
};
bool virtio_blk_init(struct virtio_blk *b, int fd, bool readonly);
void virtio_blk_complete(struct virtio_blk *b, bool ok);

/*
 * Network device. Frames from the guest go to send(); frames for the
 * guest arrive through virtio_net_receive(), which returns false while the
 * receive queue is empty.
 */
struct virtio_net {
	struct virtio_dev dev;
	uint8_t mac[6];
	void (*send)(void *ctx, const void *frame, size_t len);
	/* A TAP with virtio headers consumes the whole chain instead. */
	void (*send_chain)(void *ctx, const struct virtio_chain *c);
	void *send_ctx;
};
void virtio_net_init(struct virtio_net *n, const uint8_t mac[6]);
bool virtio_net_receive(struct virtio_net *n, const void *frame, size_t len);
bool virtio_net_can_receive(struct virtio_net *n);

/*
 * Input device: a keyboard, a relative pointer, or an absolute pointer
 * whose ABS_X and ABS_Y run from 0 to VIRTIO_INPUT_ABS_MAX across the
 * screen. Events are the type, code and value of struct input_event,
 * followed by an EV_SYN from the caller.
 */
enum virtio_input_kind {
	VIRTIO_INPUT_KEYBOARD,
	VIRTIO_INPUT_MOUSE,
	VIRTIO_INPUT_TABLET,
};
#define VIRTIO_INPUT_ABS_MAX	32767
struct virtio_input {
	struct virtio_dev dev;
	enum virtio_input_kind kind;
	uint8_t select, subsel;
	/* Events held until the guest posts a buffer. */
	struct { uint16_t type, code; uint32_t value; } pending[128];
	unsigned npending;
};
void virtio_input_init(struct virtio_input *in, enum virtio_input_kind kind);
void virtio_input_event(struct virtio_input *in, uint16_t type, uint16_t code,
			uint32_t value);

#endif
