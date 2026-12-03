/* Bound test startup and execution on no-MMU Linux. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

int main(int argc, char **argv)
{
	posix_spawnattr_t attr;
	struct timespec timeout = {0};
	struct pollfd child = {.events = POLLIN};
	char *end;
	long long seconds;
	pid_t pid, waited;
	int error, ready = -1, status;

	if (argc < 3)
		return 125;
	errno = 0;
	seconds = strtoll(argv[1], &end, 10);
	if (errno || *end || seconds <= 0)
		return 125;
	timeout.tv_sec = seconds;

	posix_spawnattr_init(&attr);
	posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
	posix_spawnattr_setpgroup(&attr, 0);
	error = posix_spawn(&pid, argv[2], NULL, &attr, argv + 2, environ);
	posix_spawnattr_destroy(&attr);
	if (error) {
		fprintf(stderr, "spawn test: %s\n", strerror(error));
		return 125;
	}

	child.fd = syscall(SYS_pidfd_open, pid, 0);
	if (child.fd < 0) {
		perror("open test pidfd");
	} else {
		ready = ppoll(&child, 1, &timeout, NULL);
		if (ready < 0)
			perror("poll test pidfd");
		close(child.fd);
	}
	if (ready <= 0) {
		kill(-pid, SIGKILL);
		kill(pid, SIGKILL);
	}

	do {
		waited = waitpid(pid, &status, 0);
	} while (waited < 0 && errno == EINTR);
	if (waited < 0) {
		perror("wait for test");
		return 125;
	}
	if (ready == 0) {
		fputs("GOTEST-WATCHDOG\n", stderr);
		return 124;
	}
	if (ready < 0)
		return 125;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
