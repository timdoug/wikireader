/*
 * C33 Linux SMP regression. Run as smptest 2 or smptest 4 on a machine
 * with that many online CPUs. Build with c33mmu-linux-musl-gcc -O2 -pthread.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { MAX_CPUS = 4, ROUNDS = 509, REMAPS = 16, PAGE = 4096 };
static _Thread_local volatile unsigned cookie;
static pthread_barrier_t barrier;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_uint counter;
static _Atomic unsigned char lanes[MAX_CPUS];
static unsigned locked;
static int fd, ncpu;
static volatile unsigned *alias;
static atomic_uint arrived, generation;

static void die(const char *what)
{
	fprintf(stderr, "smptest: %s (%s)\n", what, strerror(errno));
	_exit(1);
}

static void require(int ok, const char *what)
{
	if (!ok) {
		fprintf(stderr, "smptest: FAIL %s\n", what);
		_exit(1);
	}
}

static int cpu(void)
{
	unsigned id;

	if (syscall(SYS_getcpu, &id, NULL, NULL))
		die("getcpu");
	return id;
}

static void pin(int id)
{
	cpu_set_t set;

	CPU_ZERO(&set);
	CPU_SET(id, &set);
	if (sched_setaffinity(0, sizeof set, &set))
		die("sched_setaffinity");
	require(cpu() == id, "CPU affinity");
}

static void join_barrier(void)
{
	int err = pthread_barrier_wait(&barrier);

	require(!err || err == PTHREAD_BARRIER_SERIAL_THREAD, "pthread barrier");
}

/* Keep both file pages resident. While the other CPUs spin on a flag
 * with a hot translation, CPU0 replaces the mapping at the same VA.
 * A missing remote shootdown can expose the old page after publication.
 */
static void remap_test(int id)
{
	for (unsigned round = 0; round < REMAPS; round++) {
		require(*alias == (round & 1), "old alias value");
		atomic_fetch_add(&arrived, 1);
		if (id == 0) {
			while (atomic_load(&arrived) != (round + 1) * ncpu)
				;
			if (mmap((void *)alias, PAGE, PROT_READ, MAP_FIXED | MAP_SHARED,
				 fd, ((round + 1) & 1) * PAGE) == MAP_FAILED)
				die("replace mapping");
			atomic_store(&generation, round + 1);
		} else {
			while (atomic_load(&generation) <= round)
				;
		}
		require(*alias == ((round + 1) & 1), "stale TLB translation");
	}
}

static void *worker(void *arg)
{
	int id = (int)(intptr_t)arg;

	pin(id);
	cookie = 0xc3300000u + id;
	join_barrier();
	for (unsigned i = 0; i < ROUNDS; i++) {
		atomic_fetch_add(&counter, 1);
		atomic_fetch_add(&lanes[id], id + 1);
		require(!pthread_mutex_lock(&lock), "lock");
		locked++;
		require(!pthread_mutex_unlock(&lock), "unlock");
		require(cookie == 0xc3300000u + id, "native TLS");
	}
	join_barrier();
	require(cpu() == id, "migration while pinned");
	remap_test(id);
	return NULL;
}

int main(int argc, char **argv)
{
	pthread_t threads[MAX_CPUS];
	unsigned *pages;

	if (argc != 2 || (strcmp(argv[1], "1") && strcmp(argv[1], "2") &&
			  strcmp(argv[1], "4"))) {
		fprintf(stderr, "usage: smptest 1|2|4\n");
		return 2;
	}
	ncpu = atoi(argv[1]);
	require(sysconf(_SC_NPROCESSORS_ONLN) == ncpu, "online CPU count");
	fd = syscall(SYS_memfd_create, "tlb", 0);
	if (fd < 0 || ftruncate(fd, 2 * PAGE))
		die("memfd");
	pages = mmap(NULL, 2 * PAGE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	alias = mmap(NULL, PAGE, PROT_READ, MAP_SHARED, fd, 0);
	if (pages == MAP_FAILED || alias == MAP_FAILED)
		die("mmap");
	pages[0] = 0;
	pages[PAGE / sizeof(*pages)] = 1;
	printf("smptest: starting %d CPUs\n", ncpu);
	fflush(stdout);
	require(!pthread_barrier_init(&barrier, NULL, ncpu), "barrier init");
	for (int i = 1; i < ncpu; i++)
		require(!pthread_create(&threads[i], NULL, worker, (void *)(intptr_t)i),
			"pthread_create");
	worker(NULL);
	for (int i = 1; i < ncpu; i++)
		require(!pthread_join(threads[i], NULL), "pthread_join");
	require(atomic_load(&counter) == (unsigned)(ncpu * ROUNDS), "word LL/SC");
	require(locked == (unsigned)(ncpu * ROUNDS), "mutex exclusion");
	for (int i = 0; i < ncpu; i++) {
		require(atomic_load(&lanes[i]) == (unsigned char)((i + 1) * ROUNDS),
			"byte LL/SC");
		pin(i);
		require(cookie == 0xc3300000u, "TLS after migration");
	}
	printf("smptest: PASS %d CPUs, %u increments, %d remaps, TLS and migration\n",
	       ncpu, locked, REMAPS);
	return 0;
}
