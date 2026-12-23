/* Build with -fno-builtin. Time matching and mismatched addresses,
 * including overlaps exactly one 16-byte line apart. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned char src[(1 << 20) + 8192] __attribute__((aligned(4096)));
static unsigned char dst[sizeof src] __attribute__((aligned(4096)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void run(size_t n, unsigned off, unsigned gap, int move)
{
	unsigned char *d = dst + 4096 + off;
	unsigned char *s = move ? d - gap : src + 4096 + off + gap;
	unsigned calls = n < 131072 ? 131072 / n : 1;
	unsigned long long best = ~0ULL;
	if (move)
		memcpy(s, src, n + gap);
	else
		d[-1] = 0x71;
	d[n] = 0x71;
	for (unsigned sample = 0; sample < 4; sample++) {
		unsigned long long start = now();
		for (unsigned i = 0; i < calls; i++) {
			void *p = move ? memmove(d, s, n) : memcpy(d, s, n);
			if (p != d) exit(2);
		}
		unsigned long long elapsed = now() - start;
		if (sample && best > elapsed)
			best = elapsed;
	}
	if (d[n] != 0x71) exit(3);
	if (move) {
		/* Each move advances the original contents by gap bytes.
		 * The unmodified prefix repeats behind them. */
		size_t shift = (4 * calls - 1) * gap;
		if (memcmp(s, src, gap)) exit(4);
		for (size_t i = 0; i < n && i < shift; i++)
			if (d[i] != src[i % gap]) exit(5);
		if (shift < n && memcmp(d + shift, src, n - shift)) exit(6);
	} else if (d[-1] != 0x71 || memcmp(d, s, n)) {
		exit(7);
	}
	printf("line-bench %s %zu B off %u gap %u, %u calls, %llu ns\n",
	       move ? "memmove" : "memcpy", n, off, gap, calls, best);
}

int main(void)
{
	for (size_t i = 0; i < sizeof src; i++) src[i] = i * 17 + (i >> 8);
	memset(dst, 0x59, sizeof dst);
	run(16, 0, 0, 0);
	for (unsigned move = 0; move <= 1; move++) {
		unsigned gap = move ? 16 : 0;
		run(64, 0, gap, move);
		run(128, 0, gap, move);
		run(256, 0, gap, move);
		run(4096, 0, gap, move);
		run(4096, 4, gap, move);
		run(4096, 1, gap, move);
		run(4096, 0, 4, move);
		run(4096, 0, 1, move);
		run(1048576, 0, gap, move);
	}
	return 0;
}
