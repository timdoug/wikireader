/* Virtio block device backed by a file descriptor (virtio 1.2, 5.2). */
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "virtio.h"

#define BLK_F_SEG_MAX	(1ull << 2)
#define BLK_F_RO	(1ull << 5)
#define BLK_F_BLK_SIZE	(1ull << 6)
#define BLK_F_FLUSH	(1ull << 9)

#define BLK_T_IN	0
#define BLK_T_OUT	1
#define BLK_T_FLUSH	4
#define BLK_T_GET_ID	8

#define BLK_S_OK	0
#define BLK_S_IOERR	1
#define BLK_S_UNSUPP	2

#define SECTOR		512
/* The header and status take two of the chain's segments. */
#define SEG_MAX		(VIRTIO_CHAIN_MAX - 2)

static bool full_io(int fd, void *buf, size_t len, off_t off, bool write)
{
	while (len) {
		ssize_t n = write ? pwrite(fd, buf, len, off) :
				    pread(fd, buf, len, off);

		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 || (n == 0 && write))
			return false;
		if (n == 0) {
			/* Reading past the end of the file returns zeros. */
			memset(buf, 0, len);
			return true;
		}
		buf = (uint8_t *)buf + n;
		len -= (size_t)n;
		off += n;
	}
	return true;
}

bool virtio_blk_execute(struct virtio_blk_io *io)
{
	if (io->op == BLK_FLUSH) {
		int rc;
		do {
			rc = fsync(io->fd);
		} while (rc && errno == EINTR);
		return rc == 0;
	}
	return full_io(io->fd, io->data, io->len, (off_t)io->offset, io->op == BLK_WRITE);
}

static void finish(struct virtio_blk *b, uint8_t status, uint32_t written)
{
	if (virtio_chain_write(&b->chain, b->status_offset, &status, 1) == 1)
		virtio_push(&b->dev, 0, &b->chain, written + 1);
	else
		virtio_broken(&b->dev);
}

/* Only the thread servicing the virtqueue accesses guest memory. In
 * particular, the host worker never retains a guest pointer or uses the
 * fabric's memory window. */
static bool advance(struct virtio_blk *b, bool ok)
{
	struct virtio_blk_io *io = &b->io;
	uint32_t written = io->op == BLK_READ ? b->done : 0;

	if (!ok || (io->op == BLK_READ &&
		    virtio_chain_write(&b->chain, b->done, io->data, io->len) != io->len)) {
		finish(b, BLK_S_IOERR, written);
		return false;
	}
	b->done += io->len;
	io->offset += io->len;
	if (b->done == b->total) {
		finish(b, BLK_S_OK, io->op == BLK_READ ? b->done : 0);
		return false;
	}
	return true;
}

static void transfer(struct virtio_blk *b)
{
	struct virtio_blk_io *io = &b->io;

	do {
		io->len = b->total - b->done;
		if (io->len > sizeof io->data)
			io->len = sizeof io->data;
		if (io->op == BLK_WRITE &&
		    virtio_chain_read(&b->chain, 16u + b->done, io->data, io->len) != io->len) {
			finish(b, BLK_S_IOERR, 0);
			return;
		}
		if (b->submit && b->submit(b->submit_ctx, io)) {
			b->pending = true;
			return;
		}
	} while (advance(b, virtio_blk_execute(io)));
}

static void request(struct virtio_blk *b)
{
	struct virtio_chain *c = &b->chain;
	size_t w = virtio_chain_writable(c);
	uint8_t hdr[16];
	uint32_t type;
	uint64_t sector;
	size_t len;

	if (!w || virtio_chain_read(c, 0, hdr, sizeof hdr) != sizeof hdr) {
		virtio_push(&b->dev, 0, c, 0);
		return;
	}
	memcpy(&type, hdr, 4);
	memcpy(&sector, hdr + 8, 8);
	b->status_offset = w - 1;
	if (type == BLK_T_GET_ID) {
		static const char id[20] = "c33-virtio-blk";
		size_t n = w - 1 < sizeof id ? w - 1 : sizeof id;

		finish(b, BLK_S_OK, (uint32_t)virtio_chain_write(c, 0, id, n));
		return;
	}
	b->done = 0;
	b->io.fd = b->fd;
	if (type == BLK_T_FLUSH) {
		b->io.op = BLK_FLUSH;
		b->io.offset = 0;
		b->total = 0;
		transfer(b);
		return;
	}
	if (type != BLK_T_IN && type != BLK_T_OUT) {
		finish(b, BLK_S_UNSUPP, 0);
		return;
	}

	/* Exclude the readable header and the final writable status byte,
	 * even when either shares a descriptor with the data. */
	len = type == BLK_T_OUT ? virtio_chain_readable(c) - sizeof hdr : w - 1;
	if ((type == BLK_T_OUT && b->readonly) || len > UINT32_MAX - sizeof hdr ||
	    len % SECTOR || sector > b->sectors || len / SECTOR > b->sectors - sector) {
		finish(b, BLK_S_IOERR, 0);
		return;
	}
	if (!len) {
		finish(b, BLK_S_OK, 0);
		return;
	}
	b->io.op = type == BLK_T_OUT ? BLK_WRITE : BLK_READ;
	b->io.offset = sector * SECTOR;
	b->total = (uint32_t)len;
	transfer(b);
}

static void blk_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_blk *b = (struct virtio_blk *)d;

	while (!b->pending && virtio_pop(d, q, &b->chain))
		request(b);
}

static void blk_stop_queue(struct virtio_dev *d, unsigned q)
{
	struct virtio_blk *b = (struct virtio_blk *)d;

	(void)q;
	/* After reset the driver can immediately reuse the descriptors.
	 * Let any private file operation finish before starting new work. */
	b->discarded = b->pending;
}

void virtio_blk_complete(struct virtio_blk *b, bool ok)
{
	if (!b->pending)
		return;
	b->pending = false;
	if (!b->discarded && virtio_queue_ready(&b->dev, 0) && advance(b, ok))
		transfer(b);
	b->discarded = false;
	blk_notify(&b->dev, 0);
}

static uint32_t blk_config_read(struct virtio_dev *d, uint32_t off,
				unsigned size)
{
	struct virtio_blk *b = (struct virtio_blk *)d;
	uint8_t cfg[24] = { 0 };
	uint32_t seg_max = SEG_MAX, blk_size = SECTOR, v = 0;

	memcpy(cfg, &b->sectors, 8);
	memcpy(cfg + 12, &seg_max, 4);
	memcpy(cfg + 20, &blk_size, 4);
	if (off < sizeof cfg && size <= sizeof cfg - off)
		memcpy(&v, cfg + off, size);
	return v;
}

static const struct virtio_ops blk_ops = {
	.notify = blk_notify,
	.stop_queue = blk_stop_queue,
	.config_read = blk_config_read,
};

bool virtio_blk_init(struct virtio_blk *b, int fd, bool readonly)
{
	struct stat st;

	if (fstat(fd, &st))
		return false;
	virtio_init(&b->dev, VIRTIO_ID_BLOCK,
		    BLK_F_SEG_MAX | BLK_F_BLK_SIZE | BLK_F_FLUSH |
		    (readonly ? BLK_F_RO : 0), 1, &blk_ops);
	b->fd = fd;
	b->readonly = readonly;
	b->submit = NULL;
	b->submit_ctx = NULL;
	b->pending = b->discarded = false;
	b->sectors = (uint64_t)st.st_size / SECTOR;
	return true;
}
