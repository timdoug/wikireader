/*
 * C33 Linux SMP regression. Run as smptest 2 or smptest 4 on a machine
 * with that many online CPUs. Build with c33mmu-linux-musl-gcc -O2 -pthread.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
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
/* Both words of PAIR always hold the same value. */
static _Atomic uint64_t pair;
#define ONE_EACH ((uint64_t)1 << 32 | 1)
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

/* Exercise the kernel's faultable LL/SC path. The first futex never has
 * waiters, so a successful operation on the second must return zero.
 */
static int wake_op(const volatile void *word, unsigned op, unsigned arg)
{
	static unsigned first;

	return syscall(SYS_futex, &first, FUTEX_WAKE_OP_PRIVATE, 1, 1, word,
		       FUTEX_OP(op, arg, FUTEX_OP_CMP_EQ, 0));
}

static void futex_test(void)
{
	volatile unsigned *word = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
				       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (word == MAP_FAILED)
		die("futex page");
	/* Reading first maps the zero page. A write needs a private copy. */
	require(*word == 0, "initial futex page");
	require(!wake_op(word, FUTEX_OP_SET, 0x135) && *word == 0x135, "futex SET");
	require(!wake_op(word, FUTEX_OP_OR, 0x0c0) && *word == 0x1f5, "futex OR");
	require(!wake_op(word, FUTEX_OP_ANDN, 0x034) && *word == 0x1c1, "futex ANDN");
	require(!wake_op(word, FUTEX_OP_XOR, 0x0f0) && *word == 0x131, "futex XOR");
	if (mprotect((void *)word, PAGE, PROT_READ))
		die("protect futex page");
	require(wake_op(word, FUTEX_OP_ADD, 1) == -1 && errno == EFAULT &&
		*word == 0x131, "read-only futex store");
	if (munmap((void *)word, PAGE))
		die("unmap futex page");
	require(wake_op(word, FUTEX_OP_SET, 0) == -1 && errno == EFAULT,
		"unmapped futex load");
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
		/* Mix kernel and userspace updates to the same word. */
		if (id == 0 && !(i & 7))
			require(!wake_op(&counter, FUTEX_OP_ADD, 1), "futex ADD");
		else
			atomic_fetch_add(&counter, 1);
		atomic_fetch_add(&lanes[id], id + 1);
		uint64_t seen = atomic_fetch_add(&pair, ONE_EACH);
		require((uint32_t)seen == seen >> 32, "torn fetch_add");
		seen = atomic_load(&pair);
		require((uint32_t)seen == seen >> 32, "torn load");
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
	futex_test();
	puts("smptest: futex operations and fault handling passed");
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
	require(atomic_load(&pair) == ncpu * ROUNDS * ONE_EACH,
		"doubleword LL/SC");
	require(atomic_is_lock_free(&pair), "lock-free doubleword");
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
