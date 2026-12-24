/* Measure complete process startup, including exec, relocation and exit.
 * Pass each loader explicitly so the test programs stay identical. */
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <time.h>

extern char **environ;

static const struct {
	char *path, *arg;
} programs[] = {
	{ "/bin/busybox", "true" },
	{ "/usr/bin/as", "--version" },
	{ "/usr/bin/fc-list", "--version" },
	/* The wrapper in /usr/bin would exec the installed loader. */
	{ "/usr/libexec/xterm", "-version" },
	{ "/usr/bin/fluxbox", "-version" },
	{ "/usr/bin/Xorg", "-version" },
	{ "/usr/bin/dillo", "--version" },
};

static unsigned long long now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) exit(1);
	return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void run(posix_spawn_file_actions_t *actions, char *loader,
                char *program, char *arg, long count)
{
	char *args[] = { loader, program, arg, NULL };
	unsigned long long start = 0;
	for (long i = 0; i <= count; i++) {
		pid_t pid;
		int status;
		if (i == 1) start = now();
		int error = posix_spawn(&pid, loader, actions, NULL, args, environ);
		if (error || waitpid(pid, &status, 0) != pid || status) {
			fprintf(stderr, "failed to run %s %s %s\n", loader, program, arg);
			exit(1);
		}
	}
	printf("exec %s %s %llu ns\n", loader, program, (now() - start) / count);
}

int main(int argc, char **argv)
{
	char *end;
	long count = argc > 1 ? strtol(argv[1], &end, 10) : 0;
	if (argc < 3 || count < 1 || count > 1000 || *end) {
		fprintf(stderr, "usage: %s COUNT LOADER...\n", argv[0]);
		return 2;
	}
	posix_spawn_file_actions_t actions;
	if (posix_spawn_file_actions_init(&actions) ||
	    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0) ||
	    posix_spawn_file_actions_adddup2(&actions, 1, 2))
		return 1;
	for (int a = 2; a < argc; a++) {
		printf("exec start %s\n", argv[a]);
		for (size_t i = 0; i < sizeof programs / sizeof *programs; i++)
			run(&actions, argv[a], programs[i].path, programs[i].arg, count);
	}
	posix_spawn_file_actions_destroy(&actions);
	return 0;
}
