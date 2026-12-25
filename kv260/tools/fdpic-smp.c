// SPDX-License-Identifier: GPL-2.0-only
/*
 * Build this with c33-linux-musl-gcc -static -pthread. The native
 * smptest must be built with c33mmu-linux-musl-gcc and installed too.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

static __thread volatile unsigned int cookie;
static unsigned int pinned;

static void check(int ok, const char *what)
{
	if (!ok) {
		fprintf(stderr, "fdpic-smp: FAIL %s\n", what);
		_exit(1);
	}
}

static unsigned int cpu(void)
{
	unsigned int id;

	check(!syscall(SYS_getcpu, &id, NULL, NULL), "getcpu");
	return id;
}

static void *child(void *arg)
{
	(void)arg;
	cookie = 9;
	check(cpu() == pinned, "child inherited affinity");
	sched_yield();
	check(cookie == 9, "child TLS");
	return NULL;
}

int main(int argc, char **argv)
{
	cpu_set_t set;
	pthread_t thread;

	if (argc != 3 || (strcmp(argv[2], "2") && strcmp(argv[2], "4"))) {
		fprintf(stderr, "usage: fdpic-smp /path/to/native/smptest 2|4\n");
		return 2;
	}
	cookie = 7;
	pinned = cpu();
	check(!sched_getaffinity(0, sizeof set, &set), "sched_getaffinity");
	check(CPU_COUNT(&set) == 1 && CPU_ISSET(pinned, &set), "single CPU mask");
	CPU_ZERO(&set);
	CPU_SET(pinned ^ 1, &set);
	check(sched_setaffinity(0, sizeof set, &set) == -1 && errno == EINVAL,
	      "legacy thread migrated off its CPU");
	check(!pthread_create(&thread, NULL, child, NULL), "pthread_create");
	check(!pthread_join(thread, NULL), "pthread_join");
	check(cookie == 7 && cpu() == pinned, "parent TLS and affinity");

	/* Exec must restore access to the whole cluster for a native ELF. */
	printf("fdpic-smp: TLS and affinity passed on CPU%u, starting native test\n", pinned);
	fflush(stdout);
	execl(argv[1], argv[1], argv[2], (char *)NULL);
	perror("exec smptest");
	return 1;
}
