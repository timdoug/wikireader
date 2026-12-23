/* Build with -fno-builtin. Exercise transfers beyond the KV260 L1 and L2. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { PAGE = 4096, MAX = 1 << 20 };
static unsigned char src[MAX + PAGE] __attribute__((aligned(PAGE)));
static unsigned char dst[MAX + PAGE] __attribute__((aligned(PAGE)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

enum operation { COPY, SHIFT, MOVE, SET };

static void run(const char *name, enum operation op, size_t n)
{
	unsigned long long best = ~0ULL;
	for (int sample = 0; sample < 4; sample++) {
		if (op == MOVE) memcpy(dst, src, n);
		unsigned long long start = now();
		switch (op) {
		case COPY: memcpy(dst, src, n); break;
		case SHIFT: memcpy(dst, src + 1, n); break;
		case MOVE: memmove(dst + 1, dst, n); break;
		case SET: memset(dst, 0, n); break;
		}
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < best) best = elapsed;
	}
	if (op == SET) {
		for (size_t i = 0; i < n; i++) if (dst[i]) exit(1);
	} else if (memcmp(dst + (op == MOVE), src + (op == SHIFT), n)) {
		exit(1);
	}
	printf("stream-bench %s %zu B, %llu ns\n", name, n, best);
}

int main(void)
{
	for (size_t i = 0; i < sizeof src; i++) src[i] = i * 17 + (i >> 8);
	memset(dst, 0, sizeof dst);
	for (size_t n = 128 << 10; n <= MAX; n *= 8) {
		run("memcpy", COPY, n);
		run("memcpy+1", SHIFT, n);
		run("memmove+1", MOVE, n);
		run("memset", SET, n);
	}
	return 0;
}
