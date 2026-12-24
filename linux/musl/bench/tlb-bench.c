// SPDX-License-Identifier: GPL-2.0-only
/* Compare two hot pages at controlled virtual offsets. Build with
 * -fno-builtin. Only the selected pages of the mapping are touched. */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>

enum { PAGE = 4096, SPAN = 32 * 1024 * 1024, COUNT = 16 };

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void compare(char *a, size_t offset)
{
	char *b = a + offset;
	unsigned long long best = ~0ULL;
	memset(b, 'x', PAGE);
	for (unsigned trial = 0; trial < 4; trial++) {
		int diff = 0;
		unsigned long long start = now();
		for (int i = 0; i < COUNT; i++)
			diff |= memcmp(a, b, PAGE);
		unsigned long long elapsed = now() - start;
		if (diff) exit(2);
		if (trial && elapsed < best) best = elapsed;
	}
	b[PAGE - 1] = 'y';
	if (memcmp(a, b, PAGE) >= 0 || memcmp(b, a, PAGE) <= 0) exit(3);
	printf("tlb-bench memcmp 0x%08zx, %d B, %llu ns\n",
	       offset, PAGE * COUNT, best);
}

int main(void)
{
	/* Adjacent, load micro-TLB conflict, and combinations with
	 * conflicts in the 32- and 64-entry shared page banks. */
	static const size_t off[] = {
		0x1000, 0x40000, 0x100000, 0x108000, 0x210000, 0x318000,
		0x1000000, 0x1082000
	};
	char *p = mmap(NULL, 2 * SPAN, PROT_READ | PROT_WRITE,
	               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	char *a = p + (-(uintptr_t)p & (SPAN - 1));
	memset(a, 'x', PAGE);
	for (size_t i = 0; i < sizeof(off) / sizeof(off[0]); i++)
		compare(a, off[i]);
	return munmap(p, 2 * SPAN) != 0;
}
