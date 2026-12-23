/* Direct file I/O crosses the ARM window through the virtio block device.
 * Run from a writable ext4 directory on a disposable guest disk. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { SIZE = 1 << 20 };
static unsigned char src[SIZE] __attribute__((aligned(4096)));
static unsigned char dst[SIZE] __attribute__((aligned(4096)));

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static unsigned long long transfer(int fd, unsigned block, int wr)
{
	unsigned long long start = now();
	for (unsigned pos = 0; pos < SIZE; pos += block) {
		ssize_t bytes = wr ? pwrite(fd, src + pos, block, pos) :
				     pread(fd, dst + pos, block, pos);
		if (bytes != (ssize_t)block) {
			if (bytes < 0)
				perror(wr ? "pwrite" : "pread");
			else
				fprintf(stderr, "short transfer at %u\n", pos);
			exit(2);
		}
	}
	return now() - start;
}

int main(void)
{
	char file[] = "c33-io.XXXXXX";
	int fd = mkostemp(file, O_DIRECT);
	if (fd < 0 || unlink(file)) {
		perror(file);
		return 1;
	}
	for (unsigned i = 0; i < SIZE; i++)
		src[i] = (unsigned char)((i * 29) ^ (i >> 8) ^ (i >> 13));

	for (unsigned block = 65536; block >= 4096; block /= 16) {
		unsigned long long write_best = ~0ULL, read_best = ~0ULL;
		for (unsigned run = 0; run < 4; run++) {
			for (unsigned i = 0; i < SIZE; i += 4096)
				src[i] ^= (unsigned char)(run + 1);
			memset(dst, 0, SIZE);
			unsigned long long w = transfer(fd, block, 1);
			unsigned long long r = transfer(fd, block, 0);
			if (memcmp(dst, src, SIZE)) {
				fprintf(stderr, "readback failed\n");
				return 3;
			}
			if (run && w < write_best) write_best = w;
			if (run && r < read_best) read_best = r;
		}
		printf("disk-bench 1 MiB, %u B calls, write %llu ns, read %llu ns\n",
		       block, write_best, read_best);
	}
	return close(fd) != 0;
}
