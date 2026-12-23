/* Virtio RNG through the same split-ring transport the guest uses. */
#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "virtio.h"

struct descriptor {
	uint64_t addr;
	uint32_t len;
	uint16_t flags, next;
};

struct guest_ram {
	struct descriptor desc[4];
	uint16_t avail_flags, avail_index, head[4];
	uint16_t used_flags, used_index;
	struct { uint32_t id, len; } used[4];
	uint8_t data[512];
};
static struct guest_ram ram;

static bool interrupt;
static unsigned char written[sizeof ram];

static bool read_ram(void *ctx, uint64_t addr, void *dst, uint32_t len)
{
	if (addr > sizeof ram || len > sizeof ram - addr)
		return false;
	memcpy(dst, (uint8_t *)ctx + addr, len);
	return true;
}

static bool write_ram(void *ctx, uint64_t addr, const void *src, uint32_t len)
{
	if (addr > sizeof ram || len > sizeof ram - addr)
		return false;
	memcpy((uint8_t *)ctx + addr, src, len);
	memset(written + addr, 1, len);
	return true;
}

static void irq(void *ctx, bool level)
{
	assert(ctx == &ram);
	interrupt = level;
}

static void prepare(struct virtio_dev *d)
{
	virtio_mmio_write(d, 0x70, 4, 0);
	assert(!interrupt);
	memset(&ram, 0, sizeof ram);
	memset(written, 0, sizeof written);
	d->q[0] = (struct virtio_queue) {
		.num = 4, .ready = true,
		.desc = offsetof(struct guest_ram, desc),
		.avail = offsetof(struct guest_ram, avail_flags),
		.used = offsetof(struct guest_ram, used_flags),
	};
}

int main(void)
{
	struct virtio_dev d = { .ctx = &ram, .read = read_ram, .write = write_ram, .set_irq = irq };
	const unsigned data = offsetof(struct guest_ram, data);

	virtio_rng_init(&d);
	assert(virtio_mmio_read(&d, 8, 4) == VIRTIO_ID_RNG);
	prepare(&d);
	/* One split buffer and one request larger than the host's limit. */
	ram.desc[0] = (struct descriptor){ data + 1, 17, 3, 1 };
	ram.desc[1] = (struct descriptor){ data + 32, 15, 2, 0 };
	ram.desc[2] = (struct descriptor){ data + 64, 384, 2, 0 };
	ram.head[1] = 2;
	ram.avail_index = 2;
	virtio_mmio_write(&d, 0x50, 4, 0);
	assert(interrupt && ram.used_index == 2);
	assert(ram.used[0].id == 0 && ram.used[0].len == 32);
	assert(ram.used[1].id == 2 && ram.used[1].len == 256);
	for (unsigned i = 0; i < sizeof ram.data; i++)
		assert(written[data + i] == ((i >= 1 && i < 18) ||
		       (i >= 32 && i < 47) || (i >= 64 && i < 320)));
	virtio_mmio_write(&d, 0x64, 4, 1);
	assert(!interrupt);

	/* A read-only descriptor, an empty buffer and a failed guest
	 * copy must never be reported as successful random input. */
	const struct descriptor bad[] = {
		{ data, 8, 0, 0 }, { data, 0, 2, 0 }, { sizeof ram, 4, 2, 0 },
	};
	for (unsigned i = 0; i < sizeof bad / sizeof *bad; i++) {
		prepare(&d);
		ram.desc[0] = bad[i];
		ram.avail_index = 1;
		virtio_mmio_write(&d, 0x50, 4, 0);
		assert(interrupt && (d.status & 64) && ram.used_index == 0);
	}
	puts("virtio RNG tests passed");
	return 0;
}
