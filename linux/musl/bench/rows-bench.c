/* Build with -fno-builtin. Model RGB565 scanlines in ordinary C33 RAM. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { WIDTH = 940, HEIGHT = 620, FRAME = WIDTH + 2, SCREEN = 1024, RUNS = 7 };
static uint16_t client[HEIGHT][WIDTH] __attribute__((aligned(4096)));
static uint16_t frame[HEIGHT][FRAME] __attribute__((aligned(4096)));
static uint16_t screen[HEIGHT][SCREEN] __attribute__((aligned(4096)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static unsigned long long median(unsigned long long *samples)
{
	for (int i = 1; i < RUNS; ++i) {
		unsigned long long t = samples[i];
		int j = i;
		while (j && samples[j - 1] > t) {
			samples[j] = samples[j - 1];
			--j;
		}
		samples[j] = t;
	}
	return samples[RUNS / 2];
}

int main(void)
{
	unsigned long long first[RUNS], second[RUNS], both[RUNS];
	memset(frame, 0x55, sizeof frame);
	memset(screen, 0xaa, sizeof screen);
	for (int y = 0; y < HEIGHT; ++y)
		for (int x = 0; x < WIDTH; ++x)
			client[y][x] = 17 * x + 193 * y;
	for (int n = -1; n < RUNS; ++n) {
		/* Change one pixel so a missing transfer can't pass as a repeat. */
		client[HEIGHT - 1][WIDTH - 1]++;
		unsigned long long a = now();
		for (int y = 0; y < HEIGHT; ++y)
			memcpy(&frame[y][1], client[y], sizeof client[y]);
		unsigned long long b = now();
		for (int y = 0; y < HEIGHT; ++y)
			memcpy(&screen[y][41], &frame[y][1], sizeof client[y]);
		unsigned long long c = now();
		if (n >= 0) {
			first[n] = b - a;
			second[n] = c - b;
			both[n] = c - a;
		}
		if (screen[HEIGHT - 1][WIDTH + 40] != client[HEIGHT - 1][WIDTH - 1])
			return 1;
	}
	for (int y = 0; y < HEIGHT; ++y) {
		if (memcmp(&frame[y][1], client[y], sizeof client[y]) ||
		    memcmp(&screen[y][41], client[y], sizeof client[y]) ||
		    frame[y][0] != 0x5555 || frame[y][FRAME - 1] != 0x5555)
			return 1;
		for (int x = 0; x < SCREEN; ++x)
			if ((x < 41 || x >= WIDTH + 41) && screen[y][x] != 0xaaaa)
				return 1;
	}
	printf("rows-bench %dx%d, median of %d, client %llu ns, frame %llu ns, both %llu ns\n",
	       WIDTH, HEIGHT, RUNS, median(first), median(second), median(both));
	return 0;
}
