// SPDX-License-Identifier: GPL-2.0-only
/*
 * Measure fixed batches of independent operations, with one worker pinned
 * to each selected CPU. Use the PNG from browser-page.py --gallery-png.
 * Build with -O2 -fno-builtin -pthread and link with -lpng.
 */
#define _GNU_SOURCE
#include <png.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 93, HEIGHT = 79, BLOCK = 4096, IMAGES = 32, COPIES = 256 };
static unsigned char image[4096];
static size_t length;
static int workers;
static pthread_barrier_t barrier;

struct timing {
	uint64_t start, stop;
};

struct worker {
	int cpu;
	struct timing png, copy;
	unsigned char rgb[WIDTH * HEIGHT * 3] __attribute__((aligned(64)));
	unsigned char dst[BLOCK] __attribute__((aligned(64)));
};
static struct worker jobs[4];

static void check(int ok, const char *what)
{
	if (!ok) {
		fprintf(stderr, "smp-bench: failed %s\n", what);
		_exit(1);
	}
}

static uint64_t now(void)
{
	struct timespec ts;

	check(!clock_gettime(CLOCK_MONOTONIC, &ts), "clock");
	return ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

static void sync_workers(void)
{
	int rc = pthread_barrier_wait(&barrier);

	check(!rc || rc == PTHREAD_BARRIER_SERIAL_THREAD, "barrier");
}

static void decode(struct worker *w)
{
	png_image png = { .version = PNG_IMAGE_VERSION };

	check(png_image_begin_read_from_memory(&png, image, length), "PNG header");
	check(png.width == WIDTH && png.height == HEIGHT, "PNG size");
	png.format = PNG_FORMAT_RGB;
	check(png_image_finish_read(&png, NULL, w->rgb, 0, NULL), "PNG decode");
	png_image_free(&png);
}

static void *run(void *arg)
{
	struct worker *w = arg;
	cpu_set_t cpus;

	CPU_ZERO(&cpus);
	CPU_SET(w->cpu, &cpus);
	check(!sched_setaffinity(0, sizeof(cpus), &cpus), "CPU affinity");
	decode(w);
	memset(w->dst, 0, BLOCK);
	sync_workers();
	w->png.start = now();
	for (int i = 0; i < IMAGES / workers; i++)
		decode(w);
	w->png.stop = now();

	sync_workers();
	w->copy.start = now();
	for (int i = 0; i < COPIES / workers; i++)
		memcpy(w->dst, w->rgb, BLOCK);
	w->copy.stop = now();
	sync_workers();

	check(!memcmp(w->dst, w->rgb, BLOCK), "copy data");
	for (int y = 0; y < HEIGHT; y++) {
		for (int x = 0; x < WIDTH; x++) {
			unsigned char *p = w->rgb + (y * WIDTH + x) * 3;

			check(p[0] == 7 + x * 2 && p[1] == y * 3 &&
			      p[2] == 245 - x * 2, "gallery pixels");
		}
	}
	return NULL;
}

/* Include any skew between workers. Never sum per-thread CPU times. */
static uint64_t elapsed(int copying)
{
	uint64_t first = UINT64_MAX, last = 0;

	for (int i = 0; i < workers; i++) {
		struct timing t = copying ? jobs[i].copy : jobs[i].png;

		check(t.stop > t.start, "monotonic time");
		if (first > t.start)
			first = t.start;
		if (last < t.stop)
			last = t.stop;
	}
	return last - first;
}

int main(int argc, char **argv)
{
	pthread_t threads[4];
	FILE *f;
	int online = sysconf(_SC_NPROCESSORS_ONLN);

	if (argc != 2) {
		fprintf(stderr, "usage: smp-bench gallery.png\n");
		return 2;
	}
	check(online == 1 || online == 2 || online == 4, "online CPU count");
	f = fopen(argv[1], "rb");
	check(f != NULL, "open gallery");
	length = fread(image, 1, sizeof image, f);
	check(feof(f) && !ferror(f) && length && !fclose(f), "read gallery");
	for (workers = 1; workers <= online; workers *= 2) {
		check(!pthread_barrier_init(&barrier, NULL, workers), "barrier init");
		for (int i = 0; i < workers; i++) {
			jobs[i].cpu = i;
			if (i)
				check(!pthread_create(&threads[i], NULL, run, &jobs[i]), "create");
		}
		run(&jobs[0]);
		for (int i = 1; i < workers; i++)
			check(!pthread_join(threads[i], NULL), "join");
		check(!pthread_barrier_destroy(&barrier), "barrier destroy");
		printf("smp-bench: %d worker%s, %d PNGs %llu ns, %d x %d B memcpy %llu ns\n",
		       workers, workers == 1 ? "" : "s", IMAGES, (unsigned long long)elapsed(0),
		       COPIES, BLOCK, (unsigned long long)elapsed(1));
	}
	return 0;
}
