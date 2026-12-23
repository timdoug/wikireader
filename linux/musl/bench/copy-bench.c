/* Measure the installed libc and kernel in one boot. Build with -fno-builtin. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned char buf[16384] __attribute__((aligned(4096)));
static int zero, channel[2];

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

enum operation { COPY, MOVE, SET, ZERO, PIPE };

static void run(const char *name, enum operation op, size_t n, unsigned offset)
{
	unsigned char *src = buf + offset, *dst = buf + 6144;
	unsigned long long best = ~0ULL;
	const unsigned reps = 131072 / n;

	if (op == PIPE) {
		dst += offset;
		for (size_t i = 0; i < n; i++) src[i] = i * 17 + (i >> 8);
		memset(dst, 0, n);
	}
	for (unsigned sample = 0; sample < 4; sample++) {
		unsigned long long start = now();
		for (unsigned i = 0; i < reps; i++) {
			switch (op) {
			case COPY: memcpy(dst, src, n); break;
			case MOVE: memmove(src + 4, src, n); break;
			case SET: memset(dst, i, n); break;
			case ZERO:
				if (read(zero, dst, n) != (ssize_t)n) exit(1);
				break;
			case PIPE:
				if (write(channel[1], src, n) != (ssize_t)n ||
				    read(channel[0], dst, n) != (ssize_t)n) exit(1);
				break;
			}
		}
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < best) best = elapsed;
	}
	if (op == PIPE && memcmp(src, dst, n)) exit(1);
	printf("copy-bench %s %u B, %u calls, %llu ns\n", name, (unsigned)n, reps, best);
}

/* Time each direction separately. File offsets determine the starting
 * position within a page of the kernel's page cache. Keep the user
 * buffers away from each other and check both ends after every batch. */
static void usercopy(int fd, size_t n, unsigned user, unsigned file)
{
	unsigned char *src = buf + 32 + user, *dst = src + 8192;
	unsigned long long best_write = ~0ULL, best_read = ~0ULL;
	unsigned reps = 32768 / n;
	for (unsigned sample = 0; sample < 4; sample++) {
		for (size_t i = 0; i < n; i++)
			src[i] = i * 17 + (i >> 8) + sample;
		memset(dst - 1, 0xa5, n + 2);
		unsigned long long start = now();
		for (unsigned i = 0; i < reps; i++)
			if (pwrite(fd, src, n, file) != (ssize_t)n) exit(1);
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < best_write) best_write = elapsed;
		start = now();
		for (unsigned i = 0; i < reps; i++)
			if (pread(fd, dst, n, file) != (ssize_t)n) exit(1);
		elapsed = now() - start;
		if (sample && elapsed < best_read) best_read = elapsed;
		if (memcmp(src, dst, n) || dst[-1] != 0xa5 || dst[n] != 0xa5) exit(1);
	}
	printf("usercopy %u B user+%u file+%u, %u calls, write %llu ns read %llu ns\n",
	       (unsigned)n, user, file, reps, best_write, best_read);
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--usercopy")) {
		char name[] = "/tmp/copy-bench-XXXXXX";
		int fd = mkstemp(name);
		if (fd < 0 || unlink(name)) return 1;
		usercopy(fd, 4096, 0, 0);
		usercopy(fd, 4096, 1, 0);
		usercopy(fd, 4096, 4, 0);
		usercopy(fd, 4096, 0, 1);
		usercopy(fd, 4096, 1, 1);
		usercopy(fd, 4096, 15, 7);
		usercopy(fd, 128, 1, 0);
		return close(fd) != 0;
	}
	if (argc == 2) {
		unsigned long long start = now();
		int status = system(argv[1]);
		printf("copy-bench command %llu ns\n", now() - start);
		return status != 0;
	}
	if (argc != 1) return 1;
	zero = open("/dev/zero", O_RDONLY);
	if (zero < 0 || pipe(channel)) return 1;
	for (unsigned i = 0; i < sizeof buf; i++) buf[i] = i;
	run("memcpy", COPY, 16, 0);
	run("memcpy", COPY, 64, 0);
	run("memcpy", COPY, 4096, 0);
	run("memcpy+1", COPY, 4096, 1);
	run("memmove+4", MOVE, 4096, 0);
	run("memset", SET, 4096, 0);
	run("zero", ZERO, 4096, 0);
	run("pipe", PIPE, 4096, 0);
	run("pipe+1", PIPE, 4096, 1);
	return 0;
}
