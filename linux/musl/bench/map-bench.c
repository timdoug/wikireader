/* Repeatedly fault a warm file into fresh data and executable mappings. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void die(const char *what)
{
	perror(what);
	exit(1);
}

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t))
		die("clock_gettime");
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void scan(int fd, size_t len, size_t page, unsigned stride)
{
	unsigned expected = 0;

	for (int exec = 0; exec < 2; exec++) {
		int prot = PROT_READ | (exec ? PROT_EXEC : 0);
		unsigned long long best = ~0ULL;
		long faults = 0;

		for (int n = 0; n < 4; n++) {
			struct rusage before, after;
			unsigned char *p = mmap(NULL, len, prot, MAP_PRIVATE, fd, 0);
			if (p == MAP_FAILED)
				die("mmap");

			unsigned sum = 0;
			if (getrusage(RUSAGE_SELF, &before))
				die("getrusage");
			unsigned long long start = now();
			for (size_t i = 0; i < len; i += stride * page)
				sum = sum * 33 + p[i];
			unsigned long long elapsed = now() - start;
			if (getrusage(RUSAGE_SELF, &after))
				die("getrusage");
			if (munmap(p, len))
				die("munmap");

			if (!n && !exec)
				expected = sum;
			if (sum != expected) {
				fprintf(stderr, "mapping checksum mismatch at stride %u\n", stride);
				exit(1);
			}
			if (n && elapsed < best) {
				best = elapsed;
				faults = after.ru_minflt - before.ru_minflt;
			}
		}
		printf("map %c stride %u %llu ns %ld faults %08x\n",
		       exec ? 'x' : 'r', stride, best, faults, expected);
	}
}

int main(int argc, char **argv)
{
	const char *path = argc == 2 ? argv[1] : "/usr/bin/Xorg";
	struct stat st;
	long page = sysconf(_SC_PAGESIZE);

	if (argc > 2 || page <= 0 || (size_t)page > SIZE_MAX / 16) {
		fprintf(stderr, "usage: %s [file]\n", argv[0]);
		return 1;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0 || fstat(fd, &st))
		die(path);
	if (st.st_size < 16LL * page || (uintmax_t)st.st_size > SIZE_MAX - 16UL * page) {
		fprintf(stderr, "need a mappable file at least 16 pages long\n");
		return 1;
	}
	for (unsigned stride = 1; stride <= 16; stride *= 4)
		scan(fd, st.st_size, page, stride);
	if (close(fd))
		die("close");
	return 0;
}
