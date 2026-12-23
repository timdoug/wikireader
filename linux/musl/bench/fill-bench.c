/* Compare short, unaligned and streaming memset calls with identical inputs. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned char data[(1 << 20) + 8192] __attribute__((aligned(4096)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void run(size_t n, unsigned off)
{
	unsigned char *p = data + 4096 + off;
	unsigned calls = n < 131072 ? 131072 / n : 1;
	unsigned long long best = ~0ULL;
	p[-1] = p[n] = 0x71;
	for (int sample = 0; sample < 4; sample++) {
		unsigned long long start = now();
		for (unsigned i = 0; i < calls; i++) {
			if (memset(p, 0x1a5, n) != p)
				exit(2);
		}
		unsigned long long elapsed = now() - start;
		if (sample && best > elapsed)
			best = elapsed;
	}
	if (p[-1] != 0x71 || p[n] != 0x71)
		exit(3);
	for (size_t i = 0; i < n; i++)
		if (p[i] != 0xa5)
			exit(4);
	printf("fill-bench %zu B +%u, %u calls, %llu ns\n", n, off, calls, best);
}

int main(void)
{
	for (unsigned i = 0; i < sizeof data; i++)
		data[i] = i + (i >> 8);
	for (unsigned i = 0; i < 2; i++) {
		run(64, i);
		run(128, i);
		run(256, i);
		run(4096, i);
	}
	run(1 << 20, 0);
	return 0;
}
