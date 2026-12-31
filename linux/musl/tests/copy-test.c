/* Build with -fno-builtin. Exercise the actual libc entry points, including
 * overlapping moves and buffers ending just before an inaccessible page. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static unsigned char pattern(size_t i)
{
	return i * 17 + i / 7;
}

static void check(unsigned char *base, size_t size, size_t dst, size_t src,
		  size_t n, int fill)
{
	void *ret;
	const char *name;

	for (size_t i = 0; i < size; i++) base[i] = pattern(i);
	if (fill) {
		name = "memset";
		ret = memset(base + dst, fill, n);
	} else if (dst + n <= src || src + n <= dst) {
		name = "memcpy";
		ret = memcpy(base + dst, base + src, n);
	} else {
		name = "memmove";
		ret = memmove(base + dst, base + src, n);
	}
	if (ret != base + dst) goto fail;
	for (size_t i = 0; i < size; i++) {
		unsigned char expected = pattern(i);
		if (i >= dst && i < dst + n)
			expected = fill ? fill : pattern(src + i - dst);
		if (base[i] != expected) goto fail;
	}
	return;
fail:
	fprintf(stderr, "%s failed dst=%zu src=%zu n=%zu fill=%d\n",
		name, dst, src, n, fill);
	exit(1);
}

int main(void)
{
	unsigned char data[320] __attribute__((aligned(4)));
	size_t page = sysconf(_SC_PAGESIZE);
	unsigned char *p = mmap(NULL, 3 * page, PROT_NONE,
				MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED || mprotect(p + page, page, PROT_READ | PROT_WRITE))
		return 1;
	p += page;

	for (size_t n = 0; n <= 131; n++) {
		for (size_t a = 0; a < 16; a += 1 + a / 4) {
			for (size_t b = 0; b < 4; b++)
				check(data, sizeof data, 160 + a, 4 + b, n, 0);
			for (int d = -8; d <= 8; d++)
				check(data, sizeof data, 32 + a + d, 32 + a, n, 0);
			check(data, sizeof data, 4 + a, 0, n, 0x100);
			check(data, sizeof data, 4 + a, 0, n, -37);
		}
		check(p, page, 0, page - n, n, 0);
		check(p, page, page - n, 0, n, 0);
		check(p, page, page - n, 0, n, 0x1a5);
	}
	/* Exercise each position within a cache line at both sides of the
	 * bulk-loop cutoff. A fill up to the guard must stop at its first byte. */
	for (size_t a = 0; a < 16; a++) {
		for (size_t block = 64; block <= 1024; block *= 2) {
			for (size_t n = block - 1; n <= block + 1; n++) {
				check(p, block + 32, a, 0, n, 0x1a5);
				check(p, block + 32, a, 0, n, 0x100);
				check(p, block + 32, a + 16, a, n, 0);
				check(p, block + 32, a, a + 16, n, 0);
			}
		}
		check(p, page, a, 0, page - a, -37);
		/* Match the source and destination offsets. Check large
		 * copies in both directions with a partial final block. */
		for (size_t n = 255; n <= 257; n++) {
			check(p, 1024, 512 + a, a, n, 0);
			check(p, 1024, a, 512 + a, n, 0);
		}
		/* Cross every source and destination line offset at the
		 * unaligned dispatch and unroll thresholds. Vary the tail
		 * independently of the destination peel. */
		for (size_t b = 0; b < 16; b++) {
			size_t n = 127 + b;
			check(p, 320, a, 160 + b, n, 0);
			check(p, 320, 16 + a, b, n + 128, 0);
			check(p, 320, a, 16 + b, n + 128, 0);
		}
		check(p, page, a, page / 2 + a, page / 2 - a, 0);
		check(p, page, page / 2 + a, a, page / 2 - a, 0);
	}
	/* Visit every entry in the unrolled fill loop. Vary the peel
	 * and tail, then end exactly at the guard after a whole group. */
	for (size_t i = 0; i < 64; i++) {
		size_t lines = 1024 + 16 * i;
		size_t peel = i & 15, tail = (i * 7) & 15;
		check(p, lines + 48, 16 - peel, 0, peel + lines + tail, -37);
		check(p + page - lines - 16, lines + 16, 16, 0, lines, 0x100);
	}
	/* Put overlapping moves between two guards. Vary both the distance
	 * and the end alignment, including an exact fit against each guard. */
	for (size_t d = 1; d <= 17; d++) {
		for (size_t a = 0; a < 16; a += 1 + a / 4) {
			check(p, page, d, 0, page - d - a, 0);
			check(p, page, 0, d, page - d - a, 0);
			check(p, page, d + a, a, page - d - a, 0);
			check(p, page, a, d + a, page - d - a, 0);
		}
	}
	check(p, page, 0, 0, page, 0x100);
	puts("COPY PASS");
	return 0;
}
