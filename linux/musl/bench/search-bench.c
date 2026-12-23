/* Compile with -fno-builtin. Look for the last character of each string. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static char data[4096 + 4] __attribute__((aligned(16)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

enum operation { NUL, FIND, MEM, LEN };

static void run(const char *name, enum operation op, int n, int offset)
{
	char *p = data + offset;
	int count = (32 * 1024) / n;
	unsigned long long best = ~0ULL;
	memset(p, 'x', n);
	p[n - 1] = 'y';
	p[n] = 0;
	for (int sample = 0; sample < 4; sample++) {
		int fail = 0;
		unsigned long long start = now();
		switch (op) {
		case NUL:
			for (int i = 0; i < count; i++)
				fail |= strchrnul(p, 'y') != p + n - 1;
			break;
		case FIND:
			for (int i = 0; i < count; i++)
				fail |= strchr(p, 'y') != p + n - 1;
			break;
		case MEM:
			for (int i = 0; i < count; i++)
				fail |= memchr(p, 'y', n) != p + n - 1;
			break;
		case LEN:
			for (int i = 0; i < count; i++)
				fail |= strlen(p) != (size_t)n;
			break;
		}
		unsigned long long elapsed = now() - start;
		if (fail) exit(1);
		if (sample && elapsed < best) best = elapsed;
	}
	printf("search-bench %s %d B, %d calls, %llu ns\n", name, n, count, best);
}

int main(void)
{
	for (int n = 8; n <= 4096; n *= 8) {
		run("strchrnul", NUL, n, 1);
		run("strchr", FIND, n, 1);
		run("memchr", MEM, n, 1);
		run("strlen", LEN, n, 1);
	}
	return 0;
}
