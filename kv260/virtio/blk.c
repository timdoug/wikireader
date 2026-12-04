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

/*
 * Data segments lie between the 16-byte header, read by the device, and
 * the status byte, written by the device: device-readable data for OUT,
 * device-writable for IN.
 */
static uint8_t request(struct virtio_blk *b, const struct virtio_chain *c,
		       uint32_t type, uint64_t sector, uint32_t *written)
{
	size_t skip = 16, left;
	off_t off = (off_t)(sector * SECTOR);
	bool write = type == BLK_T_OUT;

	if (type == BLK_T_FLUSH)
		return fsync(b->fd) ? BLK_S_IOERR : BLK_S_OK;
	if (type == BLK_T_GET_ID) {
		static const char id[20] = "c33-virtio-blk";

		*written += (uint32_t)virtio_chain_write(c, 0, id, sizeof id);
		return BLK_S_OK;
	}
	if (type != BLK_T_IN && type != BLK_T_OUT)
		return BLK_S_UNSUPP;
	if (write && b->readonly)
		return BLK_S_IOERR;

	left = write ? virtio_chain_readable(c) - 16 :
		       virtio_chain_writable(c) - 1;
	if (left % SECTOR || sector > b->sectors ||
	    left / SECTOR > b->sectors - sector)
		return BLK_S_IOERR;

	for (unsigned k = 0; k < c->n && left; k++) {
		size_t n;

		if (c->seg[k].write != !write)
			continue;
		n = c->seg[k].len;
		if (write && skip) {
			size_t s = n < skip ? n : skip;

			skip -= s;
			if (n == s)
				continue;
			if (!full_io(b->fd, (uint8_t *)c->seg[k].p + s,
				     n - s > left ? left : n - s, off, true))
				return BLK_S_IOERR;
			off += (off_t)(n - s);
			left -= n - s > left ? left : n - s;
			continue;
		}
		if (n > left)
			n = left;
		if (!full_io(b->fd, c->seg[k].p, n, off, write))
			return BLK_S_IOERR;
		if (!write)
			*written += (uint32_t)n;
		off += (off_t)n;
		left -= n;
	}
	return BLK_S_OK;
}

static void blk_notify(struct virtio_dev *d, unsigned q)
{
	struct virtio_blk *b = (struct virtio_blk *)d;
	struct virtio_chain c;

	while (virtio_pop(d, q, &c)) {
		uint8_t hdr[16], status;
		uint32_t type, written = 0;
		uint64_t sector;
		size_t w = virtio_chain_writable(&c);

		if (virtio_chain_read(&c, 0, hdr, sizeof hdr) != sizeof hdr ||
		    !w) {
			virtio_push(d, q, &c, 0);
			continue;
		}
		memcpy(&type, hdr, 4);
		memcpy(&sector, hdr + 8, 8);
		status = request(b, &c, type, sector, &written);
		virtio_chain_write(&c, w - 1, &status, 1);
		virtio_push(d, q, &c, written + 1);
	}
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
	b->sectors = (uint64_t)st.st_size / SECTOR;
	return true;
}
