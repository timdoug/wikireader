/* Measure the gaps between 10 ms wakeups while a second C33 thread
 * writes and flushes a file. Run on a writable ext4 test disk. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { ROUNDS = 8, PAGE = 4096 };
static int done[2], fd;
static unsigned char src[ROUNDS][PAGE];

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		exit(1);
	return t.tv_sec * 1000000ULL + t.tv_nsec / 1000;
}

static void *write_pages(void *unused)
{
	(void)unused;
	for (unsigned i = 0; i < ROUNDS; i++) {
		if (pwrite(fd, src[i], PAGE, i * PAGE) != PAGE || fdatasync(fd))
			exit(2);
	}
	if (write(done[1], "!", 1) != 1)
		exit(2);
	return NULL;
}

int main(void)
{
	char file[] = "c33-wake.XXXXXX";
	unsigned char page[PAGE];
	pthread_t thread;
	unsigned long long longest = 0, start, prev;
	unsigned waits = 0, over = 0;

	fd = mkstemp(file);
	if (fd < 0 || unlink(file) || pipe(done)) {
		perror("disk-wake setup");
		return 1;
	}
	for (unsigned i = 0; i < ROUNDS; i++)
		memset(src[i], 0xa5 ^ i, PAGE);

	struct pollfd p = { .fd = done[0], .events = POLLIN };
	start = prev = now();
	if (pthread_create(&thread, NULL, write_pages, NULL))
		return 1;
	for (;;) {
		int n = poll(&p, 1, 10);
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 || (n && !(p.revents & POLLIN)))
			return 2;
		unsigned long long t = now(), elapsed = t - prev;
		if (elapsed > longest)
			longest = elapsed;
		over += elapsed > 25000;
		prev = t;
		if (n)
			break;
		waits++;
	}
	if (pthread_join(thread, NULL))
		return 2;
	for (unsigned i = 0; i < ROUNDS; i++)
		if (pread(fd, page, PAGE, i * PAGE) != PAGE || memcmp(page, src[i], PAGE))
			return 3;
	printf("disk-wake %d flushes in %llu us, %u timer wakeups, "
	       "%u gaps >25 ms, longest %llu us\n",
	       ROUNDS, prev - start, waits, over, longest);
	return close(fd) != 0;
}
