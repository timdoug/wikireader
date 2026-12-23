/* Exercise the kernel's page clear and copy paths through real faults. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

int main(void)
{
	enum { SIZE = 1 << 20 };
	size_t step = sysconf(_SC_PAGESIZE);
	unsigned long long first = ~0ULL, copied = ~0ULL;
	if (step < 2 || SIZE % step) return 1;

	for (unsigned sample = 0; sample < 4; sample++) {
		unsigned char *p = mmap(NULL, SIZE, PROT_READ | PROT_WRITE,
					MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (p == MAP_FAILED) return 1;
		unsigned long long start = now();
		for (size_t i = 0; i < SIZE; i += step) p[i] = 1;
		unsigned long long elapsed = now() - start;
		if (sample && elapsed < first) first = elapsed;

		/* Keep a different byte at the far end of each page. The
		 * child checks it after its write has forced a copy. */
		for (size_t i = step - 1; i < SIZE; i += step) {
			if (p[i]) return 1;
			p[i] = i / step;
		}
		int fds[2], status;
		if (pipe(fds)) return 1;
		pid_t pid = fork();
		if (pid < 0) return 1;
		if (!pid) {
			close(fds[0]);
			start = now();
			for (size_t i = 0; i < SIZE; i += step) p[i] = 2;
			elapsed = now() - start;
			for (size_t i = 0; i < SIZE; i += step)
				if (p[i] != 2 || p[i + step - 1] != (unsigned char)(i / step))
					_exit(1);
			_exit(write(fds[1], &elapsed, sizeof elapsed) != sizeof elapsed);
		}
		close(fds[1]);
		if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) ||
		    WEXITSTATUS(status) || read(fds[0], &elapsed, sizeof elapsed) != sizeof elapsed)
			return 1;
		close(fds[0]);
		if (sample && elapsed < copied) copied = elapsed;
		for (size_t i = 0; i < SIZE; i += step)
			if (p[i] != 1) return 1;
		if (munmap(p, SIZE)) return 1;
	}
	printf("vm-bench first write %u B, %llu ns\n", SIZE, first);
	printf("vm-bench copy on write %u B, %llu ns\n", SIZE, copied);
	return 0;
}
