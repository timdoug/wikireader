/* Check both comparator signatures, word and byte alignment, duplicate
 * keys, and rotations that take several passes through cycle's buffer. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COUNT = 513, MAX_WIDTH = 529 };
static unsigned char arena[COUNT * MAX_WIDTH + 16] __attribute__((aligned(4)));
static int counts[256];
static int direction;

static int compare(const void *x, const void *y)
{
	return *(const unsigned char *)x - *(const unsigned char *)y;
}

static int reverse(const void *x, const void *y, void *context)
{
	if (context != &direction) abort();
	return compare(x, y) * *(int *)context;
}

static unsigned char pattern(int key, size_t pos)
{
	return key + pos * 43 + (pos >> 3);
}

static void test(size_t offset, size_t width, size_t count, int order, int desc)
{
	unsigned char *p = arena + 4 + offset;
	uint32_t seed = 0xc33;
	memset(counts, 0, sizeof counts);
	memset(p - 4, 0x5a, 4);
	memset(p + count * width, 0x5a, 4);
	for (size_t i = 0; i < count; i++) {
		seed = 1664525 * seed + 1013904223;
		int key = order == 0 ? seed >> 24 : order == 1 ? i / 3 :
			  order == 2 ? 255 - i / 3 : 42;
		counts[key]++;
		for (size_t j = 0; j < width; j++)
			p[i * width + j] = pattern(key, j);
	}
	if (desc) {
		direction = -1;
		qsort_r(p, count, width, reverse, &direction);
	} else {
		qsort(p, count, width, compare);
	}
	int previous = desc ? 255 : 0;
	for (size_t i = 0; i < count; i++) {
		int key = p[i * width];
		if (--counts[key] < 0 || (desc ? key > previous : key < previous))
			goto fail;
		previous = key;
		for (size_t j = 0; j < width; j++)
			if (p[i * width + j] != pattern(key, j)) goto fail;
	}
	for (size_t i = 0; i < 4; i++)
		if (p[-1 - (int)i] != 0x5a || p[count * width + i] != 0x5a)
			goto fail;
	return;
fail:
	fprintf(stderr, "sort failed offset=%zu width=%zu count=%zu order=%d desc=%d\n",
		offset, width, count, order, desc);
	exit(1);
}

int main(void)
{
	const size_t widths[] = { 1, 2, 3, 4, 5, 8, 12, 255, 256, 257, MAX_WIDTH };
	const size_t lengths[] = { 0, 1, 2, 3, 7, 31, COUNT };
	for (size_t w = 0; w < sizeof widths / sizeof *widths; w++)
		for (size_t n = 0; n < sizeof lengths / sizeof *lengths; n++)
			for (size_t off = 0; off < 4; off++)
				for (int order = 0; order < 4; order++)
					for (int desc = 0; desc < 2; desc++)
						test(off, widths[w], lengths[n], order, desc);
	puts("QSORT PASS");
	return 0;
}
