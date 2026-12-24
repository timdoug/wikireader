/* Drive the same split ring in the simulator, with delayed completions
 * and on the board daemon's file worker. */
#include <assert.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "blk-worker.h"

enum { NEXT = 1, WRITE = 2, LEN = 2 * 65536 + 512 };
struct descriptor {
	uint64_t addr;
	uint32_t len;
	uint16_t flags, next;
};
struct header {
	uint32_t type, reserved;
	uint64_t sector;
};
struct guest {
	struct descriptor desc[16];
	uint16_t avail_flags, avail_index, heads[16];
	uint16_t used_flags, used_index;
	struct { uint32_t id, len; } used[16];
	struct header write, flush, read;
	uint8_t src[LEN], dst[LEN];
	uint8_t status[3];
};
static struct guest mem;
static struct virtio_blk blk;
static struct virtio_blk_io *job;
static bool irq;
static pthread_t owner;

static bool get(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	assert(ctx == &mem && pthread_equal(pthread_self(), owner));
	if (addr > sizeof mem || len > sizeof mem - addr)
		return false;
	memcpy(dst, (uint8_t *)ctx + addr, len);
	return true;
}

static bool put(void *ctx, uint64_t addr, const void *src, uint32_t len)
{
	assert(ctx == &mem && pthread_equal(pthread_self(), owner));
	if (addr > sizeof mem || len > sizeof mem - addr)
		return false;
	memcpy((uint8_t *)ctx + addr, src, len);
	return true;
}

static void interrupt(void *ctx, bool level)
{
	assert(ctx == &mem && pthread_equal(pthread_self(), owner));
	irq = level;
}

static bool defer(void *ctx, struct virtio_blk_io *io)
{
	assert(!ctx && !job && pthread_equal(pthread_self(), owner));
	job = io;
	return true;
}

static void release_job(bool ok)
{
	assert(job && blk.pending);
	job = NULL;
	virtio_blk_complete(&blk, ok);
}

static void kick(void)
{
	virtio_mmio_write(&blk.dev, 0x50, 4, 0);
}

#define OFF(field) offsetof(struct guest, field)

static void prepare(void)
{
	memset(&mem, 0, sizeof mem);
	blk.dev.q[0] = (struct virtio_queue){
		.num = 16, .ready = true, .desc = OFF(desc),
		.avail = OFF(avail_flags), .used = OFF(used_flags),
	};
	mem.write = (struct header){ .type = 1, .sector = 1 };
	mem.flush.type = 4;
	mem.read.sector = 1;
	memset(mem.status, 0xfe, sizeof mem.status);
	for (unsigned i = 0; i < LEN; i++)
		mem.src[i] = (uint8_t)(i * 11 + i / 257);

	/* Split the header and cross a chunk boundary mid-descriptor. */
	mem.desc[0] = (struct descriptor){ OFF(write), 7, NEXT, 1 };
	mem.desc[1] = (struct descriptor){ OFF(write) + 7, 9, NEXT, 2 };
	mem.desc[2] = (struct descriptor){ OFF(src), 513, NEXT, 3 };
	mem.desc[3] = (struct descriptor){ OFF(src) + 513, LEN - 513, NEXT, 4 };
	mem.desc[4] = (struct descriptor){ OFF(status), 1, WRITE, 0 };
	mem.desc[5] = (struct descriptor){ OFF(flush), 16, NEXT, 6 };
	mem.desc[6] = (struct descriptor){ OFF(status) + 1, 1, WRITE, 0 };
	mem.desc[7] = (struct descriptor){ OFF(read), 16, NEXT, 8 };
	mem.desc[8] = (struct descriptor){ OFF(dst), 65551, WRITE | NEXT, 9 };
	mem.desc[9] = (struct descriptor){ OFF(dst) + 65551, LEN - 65551, WRITE | NEXT, 10 };
	mem.desc[10] = (struct descriptor){ OFF(status) + 2, 1, WRITE, 0 };
	mem.heads[0] = 0;
	mem.heads[1] = 5;
	mem.heads[2] = 7;
	mem.avail_index = 3;
}

static void round_trip(int ready, bool flush_only)
{
	virtio_reset(&blk.dev);
	prepare();
	kick();
	assert(blk.pending == (blk.submit != NULL));
	for (unsigned i = 0; blk.pending; i++) {
		assert(i < 7);
		unsigned done = flush_only ? 1 : i < 3 ? 0 : i == 3 ? 1 : 2;
		if (flush_only)
			assert(!i && blk.io.op == BLK_FLUSH);
		assert(mem.used_index == done && mem.status[done] == 0xfe);
		assert(irq == (done != 0));
		kick(); /* A second notification can't overtake a flush. */
		assert(mem.used_index == done);
		if (ready < 0) {
			assert(job && job->op == (i < 3 ? BLK_WRITE : i == 3 ? BLK_FLUSH : BLK_READ));
			release_job(virtio_blk_execute(job));
		} else {
			struct pollfd p = { .fd = ready, .events = POLLIN };
			assert(poll(&p, 1, 5000) == 1 && (p.revents & POLLIN));
			assert(virtio_blk_worker_complete(blk.submit_ctx));
		}
	}
	assert(irq && mem.used_index == 3);
	for (unsigned i = 0; i < 3; i++) {
		assert(mem.status[i] == 0);
		assert(mem.used[i].id == mem.heads[i]);
		assert(mem.used[i].len == (i == 2 ? LEN + 1 : 1));
	}
	assert(!memcmp(mem.src, mem.dst, LEN));
}

static void cancel(bool reset)
{
	virtio_reset(&blk.dev);
	prepare();
	mem.heads[0] = 7;
	mem.avail_index = 1;
	kick();
	assert(job && job->op == BLK_READ && virtio_blk_execute(job));
	virtio_mmio_write(&blk.dev, reset ? 0x70 : 0x44, 4, 0);
	prepare();
	mem.heads[0] = 5;
	mem.avail_index = 1;
	kick();
	assert(job->op == BLK_READ && !irq);
	release_job(true);
	assert(job && job->op == BLK_FLUSH && !mem.used_index && !irq);
	assert(mem.status[2] == 0xfe);
	for (unsigned i = 0; i < LEN; i++)
		assert(!mem.dst[i]);
	release_job(false);
	assert(!job && irq && mem.used_index == 1 && mem.status[1] == 1);
}

int main(void)
{
	FILE *f = tmpfile();
	assert(f && !ftruncate(fileno(f), LEN + 512));
	owner = pthread_self();
	assert(virtio_blk_init(&blk, fileno(f), false));
	blk.dev.read = get;
	blk.dev.write = put;
	blk.dev.ctx = &mem;
	blk.dev.set_irq = interrupt;

	round_trip(-1, false);
	blk.submit = defer;
	round_trip(-1, false);
	cancel(false);
	cancel(true);

	virtio_reset(&blk.dev);
	prepare();
	mem.avail_index = 1;
	blk.readonly = true;
	kick();
	assert(!job && irq && mem.status[0] == 1);
	blk.readonly = false;
	virtio_reset(&blk.dev);
	prepare();
	mem.avail_index = 1;
	mem.write.sector++;
	kick();
	assert(!job && irq && mem.status[0] == 1);

	assert(virtio_blk_parse_mode("inline") == BLK_INLINE);
	assert(virtio_blk_parse_mode("invalid") == BLK_INVALID);
	for (int flush_only = 0; flush_only <= 1; flush_only++) {
		struct virtio_blk_worker worker;
		enum virtio_blk_mode mode = virtio_blk_parse_mode(flush_only ? "flush" : "worker");
		int ready = virtio_blk_worker_start(&worker, &blk, mode);
		assert(ready >= 0);
		for (unsigned i = 0; i < 8; i++)
			round_trip(ready, flush_only);
		virtio_blk_worker_stop(&worker);
	}
	fclose(f);
	puts("virtio-blk PASS: inline, deferred, threaded, ordering, queue reset and errors");
	return 0;
}
