/* Build with -fno-builtin. Run the same binary against each libc. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SIZE = 4096 };
static char left[SIZE + 8] __attribute__((aligned(16)));
static char right[SIZE + 8] __attribute__((aligned(16)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

enum operation { MEM, STR, COLL };

static void run(const char *name, enum operation op, int n, int offset)
{
	int count = (64 * 1024) / n;
	char *a = left, *b = right + offset;
	unsigned long long best = ~0ULL;

	memset(a, 'x', n);
	memset(b, 'x', n);
	a[n] = b[n] = 0;
	for (int sample = 0; sample < 4; sample++) {
		int diff = 0;
		unsigned long long start = now();
		switch (op) {
		case MEM:
			for (int i = 0; i < count; i++) diff |= memcmp(a, b, n);
			break;
		case STR:
			for (int i = 0; i < count; i++) diff |= strcmp(a, b);
			break;
		case COLL:
			for (int i = 0; i < count; i++) diff |= strcoll(a, b);
			break;
		}
		unsigned long long elapsed = now() - start;
		if (diff) exit(1);
		if (sample && elapsed < best) best = elapsed;
	}
	printf("compare-bench %s %d B, %d calls, %llu ns\n", name, n, count, best);
}

int main(void)
{
	for (int n = 4; n <= SIZE; n *= 32) {
		run("memcmp", MEM, n, 0);
		run("memcmp+1", MEM, n, 1);
		run("strcmp", STR, n, 1);
		run("strcoll", COLL, n, 1);
	}
	return 0;
}
