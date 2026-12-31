/*
 * mmutest: the guest side of kv260/tools/mmu-test.py, for the MMU kernel on
 * the extended core (kv260/MMU.md, sections 9.2 to 9.4).
 *
 *   mmutest [SCRATCH-FILE]
 *
 * Each check prints a line; the last line holds the totals. The exit status is
 * 0 when every check passed. Built by c33-linux-musl-gcc, the program is an
 * ordinary FDPIC binary, so it also runs on the no-MMU kernel, where the MMU
 * checks fail. Built by c33mmu-linux-musl-gcc, it is a program of the C33
 * Linux ELF ABI, and the atomic checks test for faults at ll.w and sc.w.
 */
#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <pthread.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <asm/ptrace.h>

#define PSR_IE		(1u << 4)
#define PSR_IL		(0xfu << 8)
#define PSR_U		(1u << 12)
#define PAGE		4096
#define TLS_SLOT	((volatile unsigned long *)0x1fbc)
#define NR_C33_SET_TLS	244
#define PSRCLR_IE	0xbf84
#define KERNEL_ADDRESS	0x80001000UL

#ifndef SYS_futex
#define SYS_futex SYS_futex_time64
#endif

static int passed, failed;

static void check(const char *what, int ok)
{
	printf("mmutest: %-60s %s\n", what, ok ? "ok" : "FAIL");
	fflush(stdout);
	if (ok)
		passed++;
	else
		failed++;
}

static unsigned long read_psr(void)
{
	unsigned long psr;

	__asm__ volatile ("ld.w %0,%%psr" : "=r" (psr));
	return psr;
}

static int user_psr(unsigned long psr)
{
	return (psr & PSR_U) && (psr & PSR_IE) && !(psr & PSR_IL);
}

/* Keep libc out of the interval where the thread pointer is invalid
 * or the caller-saved vectors hold a test pattern. Even the stack
 * arguments to syscall() can use a vector store. */
static inline long raw_syscall(long nr, long a, long b, long c)
{
	register long r4 __asm__("r4") = nr;
	register long r6 __asm__("r6") = a;
	register long r7 __asm__("r7") = b;
	register long r8 __asm__("r8") = c;
	register long r9 __asm__("r9") = 0;
	register long r10 __asm__("r10") = 0;

	__asm__ volatile ("int 0" : "+r" (r4)
			  : "r" (r6), "r" (r7), "r" (r8), "r" (r9), "r" (r10)
			  : "memory");
	return r4;
}

/* A process without libc's fork(): the child only makes system calls. */
static pid_t child(void)
{
	return raw_syscall(SYS_clone, SIGCHLD, 0, 0);
}

static int child_status(pid_t pid)
{
	int status;

	if (waitpid(pid, &status, 0) != pid)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static void *map(size_t len, int prot)
{
	void *p = mmap(NULL, len, prot, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	if (p == MAP_FAILED) {
		perror("mmutest: mmap");
		exit(2);
	}
	return p;
}

/* ---- signals ---------------------------------------------------------- */

static sigjmp_buf recover;
static volatile int signals, sig_code;
static volatile unsigned long sig_addr, sig_pc, sig_psr, sig_r[16];
static volatile int fix_on_signal;
static void *volatile fix_page;

static void on_fault(int sig, siginfo_t *si, void *ucv)
{
	ucontext_t *uc = ucv;

	signals++;
	sig_code = si->si_code;
	sig_addr = (unsigned long)si->si_addr;
	sig_pc = uc->uc_mcontext.pc;
	sig_psr = uc->uc_mcontext.psr;
	memcpy((void *)sig_r, uc->uc_mcontext.r, sizeof sig_r);
	if (fix_on_signal) {
		mprotect(fix_page, PAGE, PROT_READ | PROT_WRITE);
		return;
	}
	siglongjmp(recover, sig);
}

static void catch(int sig)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_fault;
	sa.sa_flags = SA_SIGINFO | SA_NODEFER;
	sigaction(sig, &sa, NULL);
}

/* ---- 9.2: kernel state, user copies ----------------------------------- */

static void forge_psr(int sig, siginfo_t *si, void *ucv)
{
	ucontext_t *uc = ucv;

	(void)sig;
	(void)si;
	uc->uc_mcontext.psr = 0;	/* U = 0, IE = 0 */
}

static void test_sigreturn_psr(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = forge_psr;
	sa.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &sa, NULL);
	raise(SIGUSR1);
	check("signal return with a forged PSR stays in user mode, IE on",
	      user_psr(read_psr()));
}

static void test_ptrace_psr(void)
{
	struct user_pt_regs regs;
	struct iovec iov = { &regs, sizeof regs };
	pid_t pid = child();
	int status;

	if (pid == 0) {
		syscall(SYS_ptrace, PTRACE_TRACEME, 0, 0, 0);
		syscall(SYS_kill, syscall(SYS_getpid), SIGSTOP);
		syscall(SYS_exit, user_psr(read_psr()) ? 0 : 1);
	}
	waitpid(pid, &status, 0);
	ptrace(PTRACE_GETREGSET, pid, (void *)NT_PRSTATUS, &iov);
	regs.psr = 0;			/* U = 0, IE = 0 */
	ptrace(PTRACE_SETREGSET, pid, (void *)NT_PRSTATUS, &iov);
	ptrace(PTRACE_CONT, pid, 0, 0);
	check("ptrace writing PSR leaves the tracee in user mode, IE on",
	      child_status(pid) == 0);
}

static unsigned char pattern(size_t i)
{
	return (unsigned char)(i * 7 + 3);
}

static int is_pattern(const unsigned char *p, size_t len, size_t from)
{
	for (size_t i = 0; i < len; i++)
		if (p[i] != pattern(from + i))
			return 0;
	return 1;
}

/* Cross the guard page in each word of a 64-byte batch, in later
 * batches, in the scalar tail and with misaligned addresses. */
static void test_short_copies(int fd, unsigned char *end)
{
	enum { MAX_PREFIX = 2 * 64 + 4 };
	unsigned char data[MAX_PREFIX];
	int zero = open("/dev/zero", O_RDONLY);
	int reads = 1, writes = 1, clears = zero >= 0;

	for (int n = 1; n <= MAX_PREFIX; n += n < 32 ? 1 : 4) {
		unsigned char *p = end - n;
		int count = n < 16 ? n + 4 : n < 32 ? 64 : n + 64;

		memset(p - 1, 0x55, n + 1);
		reads &= pread(fd, p, count, 0) == n &&
			 is_pattern(p, n, 0) && p[-1] == 0x55;
		for (int i = 0; i < n; i++)
			p[i] = pattern(n + i);
		writes &= pwrite(fd, p, count, PAGE) == n &&
			  pread(fd, data, n, PAGE) == n && is_pattern(data, n, n);
		memset(p, 0xaa, n);
		clears &= read(zero, p, count) == n && p[-1] == 0x55;
		for (int i = 0; i < n; i++)
			clears &= p[i] == 0;
	}
	check("short reads at each offset before an unmapped page", reads);
	check("short writes at each offset before an unmapped page", writes);
	check("short /dev/zero reads at each offset before an unmapped page", clears);
	if (zero >= 0)
		close(zero);

	/* Vary the offset in the page cache independently of the user
	 * pointer. Fault in the middle of a shifted batch and check both
	 * sides of the completed prefix, including the file's next byte. */
	reads = writes = 1;
	for (int off = 0; off < 4; off++) {
		for (int n = 51; n < 71; n++) {
			unsigned char *p = end - n;

			memset(p - 1, 0x55, n + 1);
			reads &= pread(fd, p, n + 32, off) == n &&
				 is_pattern(p, n, off) && p[-1] == 0x55;
			memset(data, 0xaa, n + 2);
			writes &= pwrite(fd, data, n + 2, PAGE + 3 + off) == n + 2 &&
				  pwrite(fd, p, n + 32, PAGE + 4 + off) == n &&
				  pread(fd, data, n + 2, PAGE + 3 + off) == n + 2 &&
				  is_pattern(data + 1, n, off) &&
				  data[0] == 0xaa && data[n + 1] == 0xaa;
		}
	}
	check("short reads with independent file and user offsets", reads);
	check("short writes with independent file and user offsets", writes);
}

/* The kernel jumps into a group of 32 line operations based on the
 * length. Vary the inaccessible suffix so each instruction in the
 * group faults once. Offset 1 also puts the source of a copyu.w
 * across the guard page when writing the file. */
static void test_line_faults(int fd, unsigned char *end)
{
	enum { LINE = 16, GROUP = 32 * LINE, PREFIX = GROUP + 2 * LINE };
	unsigned char data[PREFIX + 2], *p = end - PREFIX;
	int zero = open("/dev/zero", O_RDONLY);
	int reads = 1, writes = 1, clears = zero >= 0;

	for (int extra = LINE; extra <= GROUP; extra += LINE) {
		for (int off = 0; off <= 1; off++) {
			off_t pos = PAGE + LINE + off;

			memset(p - 1, 0x55, PREFIX + 1);
			reads &= pread(fd, p, PREFIX + extra, off) == PREFIX &&
				 is_pattern(p, PREFIX, off) && p[-1] == 0x55;

			memset(data, 0xaa, sizeof(data));
			writes &= pwrite(fd, data, sizeof(data), pos - 1) == sizeof(data) &&
				  pwrite(fd, p, PREFIX + extra, pos) == PREFIX &&
				  pread(fd, data, sizeof(data), pos - 1) == sizeof(data) &&
				  is_pattern(data + 1, PREFIX, off) &&
				  data[0] == 0xaa && data[PREFIX + 1] == 0xaa;
		}
		memset(p, 0xaa, PREFIX);
		clears &= read(zero, p, PREFIX + extra) == PREFIX && p[-1] == 0x55;
		for (int i = 0; i < PREFIX; i++)
			clears &= p[i] == 0;
	}
	check("reads faulting at every line of a copy group", reads);
	check("writes faulting at every line of a copy group", writes);
	check("/dev/zero reads faulting at every line of a fill group", clears);
	if (zero >= 0)
		close(zero);
}

static void test_user_copies(int fd)
{
	unsigned char *fresh, *cow, *edge;
	pid_t pid;

	fresh = map(2 * PAGE, PROT_READ | PROT_WRITE);
	check("read() into an untouched anonymous mapping",
	      pread(fd, fresh, 2 * PAGE, 0) == 2 * PAGE &&
	      is_pattern(fresh, 2 * PAGE, 0));

	cow = map(PAGE, PROT_READ | PROT_WRITE);
	memset(cow, 0xaa, PAGE);
	pid = child();
	if (pid == 0) {
		ssize_t n = syscall(SYS_pread64, fd, cow, PAGE, 0, 0);

		syscall(SYS_exit, n == PAGE && is_pattern(cow, PAGE, 0) ? 0 : 1);
	}
	check("read() after fork into a copy-on-write page",
	      child_status(pid) == 0);
	check("the parent's copy of that page is unchanged",
	      cow[0] == 0xaa && cow[PAGE - 1] == 0xaa);

	edge = map(2 * PAGE, PROT_READ | PROT_WRITE);
	munmap(edge + PAGE, PAGE);
	memset(edge, 0x55, PAGE);
	check("read() running into an unmapped page returns the part copied",
	      pread(fd, edge + PAGE - 100, 300, 0) == 100 &&
	      is_pattern(edge + PAGE - 100, 100, 0));
	memcpy(edge + PAGE - 100, fresh + PAGE, 100);
	check("write() running into an unmapped page returns the part copied",
	      pwrite(fd, edge + PAGE - 100, 300, PAGE) == 100);
	errno = 0;
	check("read() into an unmapped page fails with EFAULT",
	      pread(fd, edge + PAGE, 100, 0) == -1 && errno == EFAULT);
	errno = 0;
	check("futex() on an unmapped address fails with EFAULT",
	      syscall(SYS_futex, edge + PAGE, FUTEX_WAIT, 0, NULL, NULL, 0) == -1 &&
	      errno == EFAULT);
	test_short_copies(fd, edge + PAGE);
	test_line_faults(fd, edge + PAGE);
	munmap(edge, PAGE);
	munmap(cow, PAGE);
	munmap(fresh, 2 * PAGE);
}

static void test_protection(void)
{
	volatile int *ro = map(PAGE, PROT_READ);
	volatile int *gone = map(PAGE, PROT_READ | PROT_WRITE);

	munmap((void *)gone, PAGE);
	catch(SIGSEGV);
	catch(SIGILL);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		*ro = 1;
	check("a store to a read-only page raises SIGSEGV, SEGV_ACCERR",
	      signals == 1 && sig_code == SEGV_ACCERR &&
	      sig_addr == (unsigned long)ro);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		(void)*gone;
	check("a load from an unmapped page raises SIGSEGV, SEGV_MAPERR",
	      signals == 1 && sig_code == SEGV_MAPERR &&
	      sig_addr == (unsigned long)gone);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		(void)*(volatile int *)KERNEL_ADDRESS;
	check("a load from the kernel's half raises SIGSEGV",
	      signals == 1 && sig_addr == KERNEL_ADDRESS);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		__asm__ volatile ("psrset 4");
	check("psrset 4 in user mode raises SIGILL, ILL_PRVOPC",
	      signals == 1 && sig_code == ILL_PRVOPC);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		__asm__ volatile ("psrclr 4\n\tnop\n\tnop");
	check("psrclr 4 outside an atomic sequence raises SIGILL",
	      signals == 1 && sig_code == ILL_PRVOPC);
	munmap((void *)ro, PAGE);
}

static void test_demand_paging(void)
{
	size_t pages = 512;
	unsigned char *p = map(pages * PAGE, PROT_READ | PROT_WRITE);
	unsigned long sum = 0;
	pid_t pid;

	for (size_t i = 0; i < pages; i++)
		p[i * PAGE + i % PAGE] = (unsigned char)i;
	for (size_t i = 0; i < pages; i++)
		sum += p[i * PAGE + i % PAGE];
	check("2 MiB of anonymous memory is paged in on demand",
	      sum == (pages / 256) * (255 * 256 / 2));

	pid = child();
	if (pid == 0) {
		for (size_t i = 0; i < pages; i++)
			p[i * PAGE + i % PAGE] = 0;
		syscall(SYS_exit, 0);
	}
	check("a child's stores to inherited pages leave the parent's alone",
	      child_status(pid) == 0 && p[PAGE + 1] == 1 &&
	      p[300 * PAGE + 300] == (unsigned char)300);
	munmap(p, pages * PAGE);
}

/* ---- 9.3: the legacy thread pointer ----------------------------------- */

static void test_tls(void)
{
	unsigned long old, seen, kept;
	pid_t pid;

	/* Only FDPIC serializes threads on one CPU. The shared slot can
	 * still hold a different thread's pointer after a join on SMP.
	 * The compiler treats __builtin_thread_pointer() as invariant,
	 * so order the actual read before changing the register. */
#ifdef __FDPIC__
	old = *TLS_SLOT;
#else
	__asm__ volatile ("ld.w %0,%%tp" : "=r" (old) : : "memory");
#endif

	/* Read the slot immediately, then restore this thread's pointer. */
	raw_syscall(NR_C33_SET_TLS, 0x12345678UL, 0, 0);
	seen = *TLS_SLOT;
	raw_syscall(NR_C33_SET_TLS, old, 0, 0);
	check("c33_set_tls shows at 0x1fbc before the call returns",
	      seen == 0x12345678UL);

	pid = child();
	if (pid == 0) {
		raw_syscall(NR_C33_SET_TLS, 0xabcdef00UL, 0, 0);
		seen = *TLS_SLOT;
		raw_syscall(NR_C33_SET_TLS, old, 0, 0);
		syscall(SYS_exit, seen == 0xabcdef00UL ? 0 : 1);
	}
	check("a child sets its own pointer", child_status(pid) == 0);
	kept = *TLS_SLOT;
	check("the parent's pointer is unchanged by the child's",
	      kept == old && old != 0);
}

/* ---- 9.4: legacy atomics ---------------------------------------------- */

#define CAS(p, e, n) __atomic_compare_exchange_n((p), (e), (n), 0, \
		__ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)
#define XCHG(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)

static void test_atomic_sizes(void)
{
	static volatile uint8_t b[4] = { 1, 2, 3, 4 };
	static volatile uint16_t h[2] = { 0x1111, 0x2222 };
	static volatile uint32_t w = 0x11111111;
	uint8_t eb;
	uint16_t eh;
	uint32_t ew;
	int ok;

	eb = 3;
	ok = CAS(&b[2], &eb, 0x99);
	check("byte compare-and-swap, matching",
	      ok && b[0] == 1 && b[1] == 2 && b[2] == 0x99 && b[3] == 4);
	eb = 7;
	ok = CAS(&b[1], &eb, 0x55);
	check("byte compare-and-swap, not matching",
	      !ok && eb == 2 && b[1] == 2);
	check("byte exchange", XCHG(&b[3], 0x44) == 4 && b[3] == 0x44 &&
	      b[2] == 0x99);

	eh = 0x2222;
	ok = CAS(&h[1], &eh, 0xbeef);
	check("halfword compare-and-swap, matching",
	      ok && h[1] == 0xbeef && h[0] == 0x1111);
	eh = 0x1234;
	ok = CAS(&h[0], &eh, 0xbeef);
	check("halfword compare-and-swap, not matching",
	      !ok && eh == 0x1111 && h[0] == 0x1111);
	check("halfword exchange", XCHG(&h[0], 0xf00d) == 0x1111 &&
	      h[0] == 0xf00d && h[1] == 0xbeef);

	ew = 0x11111111;
	ok = CAS(&w, &ew, 0xcafef00d);
	check("word compare-and-swap, matching", ok && w == 0xcafef00d);
	ew = 0;
	ok = CAS(&w, &ew, 1);
	check("word compare-and-swap, not matching",
	      !ok && ew == 0xcafef00d && w == 0xcafef00d);
	check("word exchange", XCHG(&w, 5) == 0xcafef00d && w == 5);
}

/*
 * Atomics of 8 bytes: ll.d and sc.d, or in an FDPIC program the sequences
 * that LLVM emits for the PE core. Only the PE sequences need fixed
 * registers for the kernel to recognize them.
 */
static uint64_t load64(volatile uint64_t *p)
{
#ifdef __FDPIC__
	register uint64_t old __asm__("r4");
	register volatile uint64_t *a __asm__("r6") = p;

	__asm__ volatile ("ld.w %%r13,%%psr\n psrclr 4\n"
			  "ld.w %%r4,[%%r6]\n ext 4\n ld.w %%r5,[%%r6]\n"
			  "ld.w %%psr,%%r13"
			  : "=&r" (old) : "r" (a) : "r13", "memory", "cc");
#else
	uint64_t old;
	__asm__ volatile ("ll.d %0,[%1]" : "=&r" (old) : "r" (p) : "memory");
#endif
	return old;
}

static uint64_t xchg64(volatile uint64_t *p, uint64_t v)
{
#ifdef __FDPIC__
	register uint64_t old __asm__("r4");
	register volatile uint64_t *a __asm__("r6") = p;
	register uint64_t new __asm__("r8") = v;

	__asm__ volatile ("ld.w %%r13,%%psr\n psrclr 4\n"
			  "ld.w %%r4,[%%r6]\n ext 4\n ld.w %%r5,[%%r6]\n"
			  "ld.w [%%r6],%%r8\n ext 4\n ld.w [%%r6],%%r9\n"
			  "ld.w %%psr,%%r13"
			  : "=&r" (old) : "r" (a), "r" (new)
			  : "r13", "memory", "cc");
#else
	uint64_t old;
	__asm__ volatile ("1: ll.d %0,[%1]\n sc.d %2,[%1]\n jrne 1b"
			  : "=&r" (old) : "r" (p), "r" (v) : "memory", "cc");
#endif
	return old;
}

static int cas64(volatile uint64_t *p, uint64_t *e, uint64_t v)
{
	int ok;
#ifdef __FDPIC__
	register uint64_t old __asm__("r4");
	register volatile uint64_t *a __asm__("r6") = p;
	register uint64_t new __asm__("r8") = v;
	register uint64_t want __asm__("r10") = *e;

	__asm__ volatile ("ld.w %%r13,%%psr\n psrclr 4\n"
			  "ld.w %%r4,[%%r6]\n ext 4\n ld.w %%r5,[%%r6]\n"
			  "cmp %%r4,%%r10\n jrne 1f\n"
			  "cmp %%r5,%%r11\n jrne 1f\n"
			  "ld.w [%%r6],%%r8\n ext 4\n ld.w [%%r6],%%r9\n"
			  "1: ld.w %%psr,%%r13"
			  : "=&r" (old) : "r" (a), "r" (new), "r" (want)
			  : "r13", "memory", "cc");
#else
	uint64_t old;
	__asm__ volatile ("1: ll.d %0,[%1]\n"
			  "cmp %0,%3\n jrne 2f\n"
			  "cmp %R0,%R3\n jrne 2f\n"
			  "sc.d %2,[%1]\n jrne 1b\n"
			  "2:"
			  : "=&r" (old) : "r" (p), "r" (v), "r" (*e)
			  : "memory", "cc");
#endif
	ok = old == *e;
	*e = old;
	return ok;
}

static void test_atomic64(void)
{
	static volatile uint64_t d[2] __attribute__((aligned(8)));
	uint64_t e;
	int ok;

	d[0] = 0x1111111122222222;
	d[1] = 0x3333333344444444;
	check("doubleword load", load64(&d[0]) == 0x1111111122222222);
	check("doubleword exchange",
	      xchg64(&d[0], 0x5555555566666666) == 0x1111111122222222 &&
	      d[0] == 0x5555555566666666 && d[1] == 0x3333333344444444);
	e = 0x5555555566666666;
	ok = cas64(&d[0], &e, 0x7777777788888888);
	check("doubleword compare-and-swap, matching",
	      ok && d[0] == 0x7777777788888888 && d[1] == 0x3333333344444444);
	e = 0x7777777788888889;
	ok = cas64(&d[0], &e, 1);
	check("doubleword compare-and-swap, low word not matching",
	      !ok && e == 0x7777777788888888 && d[0] == e);
	e = 0x7777777688888888;
	ok = cas64(&d[0], &e, 1);
	check("doubleword compare-and-swap, high word not matching",
	      !ok && e == 0x7777777788888888 && d[0] == e);
}

/* ---- 11.2: threads, TLS and atomics under contention ------------------ */

#define THREADS		4
#define ROUNDS		20000

static __thread int thread_index = -1;
static volatile uint32_t shared_word;
static volatile uint16_t shared_half;
static volatile uint64_t shared_double __attribute__((aligned(8)));
static unsigned long locked_count;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static volatile uint32_t retries;

static void *worker(void *arg)
{
	int index = (int)(intptr_t)arg;

	thread_index = index;
	for (int i = 0; i < ROUNDS; i++) {
		uint32_t seen = shared_word;
		uint64_t pair = load64(&shared_double);

		while (!CAS(&shared_word, &seen, seen + 1))
			__atomic_fetch_add(&retries, 1, __ATOMIC_RELAXED);
		__atomic_fetch_add(&shared_half, 1, __ATOMIC_SEQ_CST);
		while (!cas64(&shared_double, &pair, pair + 0x100000001))
			;
		if ((uint32_t)pair != pair >> 32)
			return (void *)1;
		pthread_mutex_lock(&lock);
		locked_count++;
		pthread_mutex_unlock(&lock);
		if (thread_index != index)
			return (void *)1;
		if ((i & 1023) == 0)
			sched_yield();
	}
	return (void *)(intptr_t)(thread_index != index);
}

static void test_threads(void)
{
	pthread_t t[THREADS];
	int started = 0, bad = 0;
	char what[64];

	thread_index = THREADS;
	for (int i = 0; i < THREADS; i++)
		if (pthread_create(&t[i], NULL, worker, (void *)(intptr_t)i) == 0)
			started++;
	for (int i = 0; i < started; i++) {
		void *r;

		pthread_join(t[i], &r);
		bad += r != NULL;
	}
	check("four threads start and are joined", started == THREADS);
	check("each thread's __thread variable holds its own value",
	      bad == 0 && thread_index == THREADS);
	check("contended word compare-and-swap loses no increment",
	      shared_word == THREADS * ROUNDS);
	check("contended halfword fetch_add loses no increment",
	      shared_half == (uint16_t)(THREADS * ROUNDS));
	check("contended doubleword compare-and-swap loses no increment",
	      shared_double == THREADS * ROUNDS * 0x100000001ULL);
	check("a contended mutex loses no increment",
	      locked_count == THREADS * ROUNDS);
	snprintf(what, sizeof what, "  (%u compare-and-swap retries)",
		 (unsigned)retries);
	printf("mmutest: %s\n", what);
}

/*
 * Where an atomic's fault is reported. FDPIC programs run the legacy
 * sequences of section 9.4, which fault at their psrclr 4. Programs of the
 * C33 Linux ELF ABI use ll.w and sc.w (section 8): a fault on the load is
 * reported at the ll.w and a fault on the store at the sc.w. The same holds
 * for ll.d and sc.d.
 */
#define LL_W		0xaf00
#define SC_W		0x0500
#define LL_D		0xee00
#define SC_D		0xef00

static int insn_at(unsigned long pc, uint16_t insn, uint16_t mask)
{
	return (*(volatile uint16_t *)pc & mask) == insn;
}

#ifdef __FDPIC__
#define LOAD_FAULT_AT(pc)	insn_at(pc, PSRCLR_IE, 0xffff)
#define STORE_FAULT_AT(pc)	insn_at(pc, PSRCLR_IE, 0xffff)
#define LOAD64_FAULT_AT(pc)	LOAD_FAULT_AT(pc)
#define STORE64_FAULT_AT(pc)	STORE_FAULT_AT(pc)
#define LOAD_INSN		"the psrclr 4"
#define STORE_INSN		"the psrclr 4"
#else
#define LOAD_FAULT_AT(pc)	insn_at(pc, LL_W, 0xff00)
#define STORE_FAULT_AT(pc)	insn_at(pc, SC_W, 0xff00)
#define LOAD64_FAULT_AT(pc)	insn_at(pc, LL_D, 0xff00)
#define STORE64_FAULT_AT(pc)	insn_at(pc, SC_D, 0xff00)
#define LOAD_INSN		"the ll.w"
#define STORE_INSN		"the sc.w"
#endif

/* The pages of test_atomic_faults(), at an offset it does not use. */
static void test_atomic64_faults(uint32_t *fresh, uint32_t *cow, uint32_t *ro)
{
	volatile uint64_t *p;
	uint64_t e;
	pid_t pid;
	int ok;

	munmap(fresh, PAGE);
	fresh = mmap(fresh, PAGE, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	p = (void *)(fresh + 2);
	check("doubleword exchange on an untouched page",
	      xchg64(p, 0x700000008) == 0 && *p == 0x700000008);

	p = (void *)(cow + 2);
	*p = 0xa0000000b;
	pid = child();
	if (pid == 0) {
		uint64_t was = xchg64(p, 0x1400000015);

		syscall(SYS_exit, was == 0xa0000000b && *p == 0x1400000015 ? 0 : 1);
	}
	check("doubleword exchange on a copy-on-write page after fork",
	      child_status(pid) == 0 && *p == 0xa0000000b);

	signals = 0;
	if (!sigsetjmp(recover, 1))
		xchg64((volatile uint64_t *)(cow + 3), 1);
	check("doubleword exchange at a multiple of 4 raises SIGBUS at the load",
	      signals == 1 && sig_code == BUS_ADRALN && LOAD64_FAULT_AT(sig_pc));

	signals = 0;
	if (!sigsetjmp(recover, 1))
		load64((uint64_t *)KERNEL_ADDRESS);
	check("doubleword load at a kernel address raises SIGSEGV",
	      signals == 1 && sig_addr == KERNEL_ADDRESS &&
	      LOAD64_FAULT_AT(sig_pc));

	p = (void *)(ro + 2);
	mprotect(ro, PAGE, PROT_READ | PROT_WRITE);
	*p = 0x700000008;
	mprotect(ro, PAGE, PROT_READ);
	signals = 0;
	check("doubleword load of a read-only page: no signal",
	      load64(p) == 0x700000008 && signals == 0);
	e = 0x600000008;
	ok = cas64(p, &e, 9);
	check("non-matching doubleword compare-and-swap there: no signal",
	      !ok && e == 0x700000008 && signals == 0);
	fix_on_signal = 1;
	fix_page = ro;
	ok = cas64(p, &e, 0x900000001);
	fix_on_signal = 0;
	check("matching doubleword compare-and-swap there: one SIGSEGV",
	      signals == 1 && sig_code == SEGV_ACCERR &&
	      sig_addr == (unsigned long)p && STORE64_FAULT_AT(sig_pc));
	check("  and completed after the handler made the page writable",
	      ok && *p == 0x900000001);
}

static void test_atomic_faults(void)
{
	static uint8_t buf[8] __attribute__((aligned(4)));
	uint32_t *fresh = map(PAGE, PROT_READ | PROT_WRITE);
	uint32_t *cow = map(PAGE, PROT_READ | PROT_WRITE);
	uint32_t *ro = map(PAGE, PROT_READ | PROT_WRITE);
	volatile uint16_t *odd = (volatile uint16_t *)(buf + 1);
	uint32_t e;
	int ok;
	pid_t pid;

	catch(SIGSEGV);
	catch(SIGBUS);

	check("exchange on an untouched page",
	      XCHG(fresh, 7) == 0 && *fresh == 7);

	*cow = 10;
	pid = child();
	if (pid == 0) {
		uint32_t was = XCHG(cow, 20);

		syscall(SYS_exit, was == 10 && *cow == 20 ? 0 : 1);
	}
	check("exchange on a copy-on-write page after fork",
	      child_status(pid) == 0 && *cow == 10);

	/*
	 * The ELF ABI's halfword atomics run ll.w and sc.w on the aligned
	 * word that holds the halfword, so a misaligned word is the access
	 * that faults there.
	 */
	signals = 0;
#ifdef __FDPIC__
	if (!sigsetjmp(recover, 1))
		XCHG(odd, 1);
	check("misaligned halfword exchange raises SIGBUS at the psrclr 4",
	      signals == 1 && sig_code == BUS_ADRALN && LOAD_FAULT_AT(sig_pc));
#else
	if (!sigsetjmp(recover, 1))
		XCHG((volatile uint32_t *)odd, 1);
	check("misaligned word exchange raises SIGBUS at the ll.w",
	      signals == 1 && sig_code == BUS_ADRALN && LOAD_FAULT_AT(sig_pc));
#endif

	signals = 0;
	if (!sigsetjmp(recover, 1)) {
		e = 0;
		CAS((uint32_t *)KERNEL_ADDRESS, &e, 1);
	}
	check("compare-and-swap at a kernel address raises SIGSEGV at "
	      LOAD_INSN, signals == 1 && sig_addr == KERNEL_ADDRESS &&
	      LOAD_FAULT_AT(sig_pc));

	*ro = 7;
	mprotect(ro, PAGE, PROT_READ);
	signals = 0;
	e = 5;
	ok = CAS(ro, &e, 8);
	check("non-matching compare-and-swap on a read-only page: no signal",
	      !ok && e == 7 && signals == 0);

	signals = 0;
	fix_on_signal = 1;
	fix_page = ro;
	e = 7;
	ok = CAS(ro, &e, 8);
	fix_on_signal = 0;
	check("matching compare-and-swap on a read-only page: one SIGSEGV",
	      signals == 1 && sig_code == SEGV_ACCERR &&
	      sig_addr == (unsigned long)ro);
	check("  reported at " STORE_INSN ", in user mode, IE on",
	      STORE_FAULT_AT(sig_pc) && user_psr(sig_psr));
	check("  and completed after the handler made the page writable",
	      ok && *ro == 8);

	test_atomic64_faults(fresh, cow, ro);
	munmap(ro, PAGE);
	munmap(cow, PAGE);
	munmap(fresh, PAGE);
}

#ifndef __FDPIC__
/* Store and load the halfwords and words at each address from FIRST to
 * LAST, and compare every byte near them. */
static int unaligned_range(uint8_t *first, uint8_t *last)
{
	int ok = 1;

	for (uint8_t *p = first; p <= last; p++) {
		uint32_t v = 0x91b2c3d4 ^ (uintptr_t)p * 0x01010101, w, u;
		int32_t h;

		for (int i = -4; i < 8; i++)
			p[i] = 0x5a;
		__asm__ volatile ("ld.w [%1],%2\n\tld.w %0,[%1]"
				  : "=&r" (w) : "r" (p), "r" (v) : "memory");
		ok &= w == v && !(p[-1] ^ 0x5a) && !(p[4] ^ 0x5a);
		for (int i = 0; i < 4; i++)
			ok &= p[i] == (uint8_t)(v >> 8 * i);
		__asm__ volatile ("ld.h [%2],%3\n\tld.h %0,[%2]\n\tld.uh %1,[%2]"
				  : "=&r" (h), "=&r" (u)
				  : "r" (p), "r" (~v) : "memory");
		ok &= h == (int16_t)~v && u == (uint16_t)~v &&
		      p[2] == (uint8_t)(v >> 16);
	}
	return ok;
}

static void test_unaligned(void)
{
	uint8_t *p = map(2 * PAGE, PROT_READ | PROT_WRITE);
	uint8_t *end;
	uint32_t v;
	int pipes[2], n;

	check("halfwords and words at every address of two lines",
	      unaligned_range(p + 16, p + 47));
	munmap(p, 2 * PAGE);

	p = map(2 * PAGE, PROT_READ | PROT_WRITE);
	end = p + PAGE;
	*(volatile uint32_t *)(end - 4) = 0x44332211;
	__asm__ volatile ("ld.w %0,[%1]" : "=r" (v) : "r" (end - 2));
	check("a word across a page boundary, the second page untouched",
	      v == 0x4433 && unaligned_range(end - 4, end));

	catch(SIGSEGV);
	memset(end - 4, 0x11, 8);
	mprotect(end, PAGE, PROT_READ);
	signals = 0;
	if (!sigsetjmp(recover, 1))
		__asm__ volatile ("ld.w [%0],%1" : : "r" (end - 3),
				  "r" (0x22222222) : "memory");
	check("a store whose second page is read-only: SIGSEGV at that page",
	      signals == 1 && sig_code == SEGV_ACCERR &&
	      sig_addr == (unsigned long)end);
	check("  and the first page is unchanged",
	      *(uint32_t *)(end - 4) == 0x11111111);

	/* The kernel stores the byte count of a pipe with put_user(). */
	mprotect(end, PAGE, PROT_READ | PROT_WRITE);
	if (pipe(pipes) || write(pipes[1], "abc", 3) != 3) {
		check("a pipe with three bytes", 0);
		return;
	}
	check("put_user() of a word across two pages",
	      ioctl(pipes[0], FIONREAD, end - 3) == 0 &&
	      memcpy(&n, end - 3, 4) && n == 3);
	munmap(end, PAGE);
	check("  and EFAULT when the second page is unmapped",
	      ioctl(pipes[0], FIONREAD, end - 3) == -1 && errno == EFAULT);
	close(pipes[0]);
	close(pipes[1]);
	munmap(p, PAGE);
}

static void test_pixels(void)
{
	/* Every pair of byte values, with unrelated sums across lanes. */
	int ok = 1;
	for (unsigned i = 0; i < 65536; i += 4) {
		uint32_t x = (i & 255) * 0x01010101 + 0x03020100;
		uint32_t y = (i >> 8) * 0x01010101 ^ 0x5afe008f;
		uint32_t expected = 0;
		for (unsigned j = 0; j < 32; j += 8) {
			unsigned v = ((x >> j) & 255) + ((y >> j) & 255);
			expected |= (v < 255 ? v : 255) << j;
		}
		__asm__ volatile ("addsat.b %0,%1" : "+r" (x) : "r" (y));
		ok &= x == expected;
	}
	check("addsat.b saturates each byte independently", ok);

	ok = 1;
	uint32_t seed = 123;
	for (unsigned i = 0; i < 65536; i++) {
		seed = seed * 1664525 + 1013904223;
		/* The upper bytes of the alpha register have no effect. */
		uint32_t alpha = (i & 255) | (seed & 0xffffff00);
		uint32_t x = (i >> 8) * 0x01010101 ^ 0x5afe008f;
		uint32_t expected = 0;
		for (unsigned j = 0; j < 32; j += 8)
			expected |= (((x >> j) & 255) * (i & 255) + 127) / 255 << j;
		__asm__ volatile ("mul8x4 %0,%1" : "+r" (x) : "r" (alpha));
		ok &= x == expected;
	}
	check("mul8x4 rounds each byte times alpha", ok);
}

static void test_zcount(void)
{
	int ok = 1;
	for (unsigned i = 0; i <= 32; ++i) {
		uint32_t left = i == 32 ? 0 : UINT32_MAX >> i;
		uint32_t right = i == 32 ? 0 : UINT32_MAX << i;
		__asm__ volatile ("clz.w %0\n\tctz.w %1" : "+r" (left), "+r" (right));
		ok &= left == i && right == i;
	}
	check("clz.w and ctz.w count through zero", ok);
}

static uint32_t crc32_word(uint32_t initial, uint32_t data)
{
	__asm__ volatile ("crc32.w %0,%1" : "+r" (initial) : "r" (data));
	return initial;
}

static void test_crc32(void)
{
	/* The gzip CRC of "12345678" is 0x9ae0daaf. Exercise every
	 * input bit individually, then stream pseudorandom data. */
	uint32_t crc = crc32_word(~0u, 0x34333231);
	int ok = ~crc32_word(crc, 0x38373635) == 0x9ae0daaf;
	uint32_t seed = 41, expected = 0;
	crc = 0;
	for (unsigned i = 0; i < 2048; i++) {
		seed = seed * 1664525 + 1013904223;
		uint32_t word = i < 32 ? 1u << i : seed;
		if (i < 32)
			crc = expected = 0;
		crc = crc32_word(crc, word);
		expected ^= word;
		for (int j = 0; j < 32; j++)
			expected = (expected >> 1) ^ ((expected & 1) ? 0xedb88320u : 0);
		ok &= crc == expected;
	}
	check("crc32.w matches gzip and chains little-endian words", ok);
}

static void test_divrem(void)
{
	/* Check the division identity without relying on a library divide.
	 * Vary the operand sizes to cover long and short quotient paths. */
	int ok = 1;
	uint32_t seed = 0xfad821d5;
	for (unsigned i = 0; i < 16384; ++i) {
		seed = seed * 1664525 + 1013904223;
		uint32_t n = i == 0 ? UINT32_MAX : seed;
		seed = seed * 1664525 + 1013904223;
		uint32_t d = i == 0 ? 1 : seed >> (i & 31);
		uint32_t q = n, r;
		__asm__ volatile ("divremu.w %0,%2\n\tld.w %1,%%alr"
				  : "+r" (q), "=r" (r) : "r" (d) : "alr");
		ok &= d ? r < d && (uint64_t)q * d + r == n : q == 0 && r == n;
	}
	check("divremu.w returns the unsigned quotient and the remainder in ALR", ok);
}

static void test_scalar_fp(void)
{
	/* Compare the bits directly. A floating-point reference compiled
	 * here might use the same instructions as the operation under test. */
	static const struct {
		uint32_t x, y, sum, diff, product, quotient;
	} pairs[] = {
		{0x40400000, 0x40000000, 0x40a00000, 0x3f800000, 0x40c00000, 0x3fc00000},
		{0x3f800000, 0x40400000, 0x40800000, 0xc0000000, 0x40400000, 0x3eaaaaab},
		{0x80000000, 0, 0, 0x80000000, 0x80000000, 0x7fc00000},
		{0x800000, 0x40000000, 0x40000000, 0xc0000000, 0x1000000, 0x400000},
		{1, 1, 2, 0, 0, 0x3f800000},
		{0x3f800001, 0x33800000, 0x3f800002, 0x3f800000, 0x33800001, 0x4b800001},
		{0x7fc00001, 0xff800002, 0xffc00002, 0xffc00002, 0xffc00002, 0xffc00002},
	};
	typedef union { uint32_t bits; float value; } single;
#define BINARY32(op, field) do { \
		single a = {.bits = pairs[i].x}, b = {.bits = pairs[i].y}; \
		__asm__ volatile (op " %0,%1" : "+f" (a.value) : "f" (b.value)); \
		ok &= a.bits == pairs[i].field; \
	} while (0)
	int ok = 1;
	for (unsigned i = 0; i < sizeof pairs / sizeof *pairs; ++i) {
		BINARY32("fadd.s", sum);
		BINARY32("fsub.s", diff);
		BINARY32("fmul.s", product);
		BINARY32("fdiv.s", quotient);
	}
#undef BINARY32
	check("binary32 arithmetic rounds, preserves subnormals and quiets NaNs", ok);

	static const struct {
		uint32_t integer, real, truncated;
	} conversions[] = {
		{0x01000001, 0x4b800000, 0x01000000},
		{0x01000003, 0x4b800002, 0x01000004},
		{0x80000000, 0xcf000000, 0x80000000},
		{0x7fffffff, 0x4f000000, 0x7fffffff},
		{-17u, 0xc1880000, -17u},
	};
	ok = 1;
	for (unsigned i = 0; i < sizeof conversions / sizeof *conversions; ++i) {
		uint32_t a = conversions[i].integer;
		single x;
		__asm__ volatile ("itof.s %0,%1" : "=f" (x.value) : "r" (a));
		ok &= x.bits == conversions[i].real;
		__asm__ volatile ("ftoi.s %0,%1" : "=r" (a) : "f" (x.value));
		ok &= a == conversions[i].truncated;
	}
	check("binary32 signed integer conversions round and saturate", ok);

	/* The last register is usable at all three widths. Each scalar write
	 * clears the lanes above it, including after a full-width load. */
	uint32_t words[4] = {0, 0x3ff80000, ~0u, ~0u};
	double addend = 0.75;
	__asm__ volatile ("vld.q %%v15,[%0]\n\t"
			  "fadd.d %%d15,%1\n\t"
			  "vst.q [%0],%%v15"
			  : : "r" (words), "f" (addend) : "v15", "memory");
	ok = words[0] == 0 && words[1] == 0x40020000 && !words[2] && !words[3];
	__asm__ volatile ("vld.q %%v15,[%0]\n\t"
			  "fcvt.s.d %%s15,%%d15\n\t"
			  "vst.q [%0],%%v15"
			  : : "r" (words) : "v15", "memory");
	check("scalar writes share v15 and clear higher lanes",
	      ok && words[0] == 0x40100000 && !words[1] && !words[2] && !words[3]);
}

/* Recover both operands from the faulting instruction. The compiler
 * chooses the registers, and a fault must preserve their old values. */
static int line_fault(unsigned op, const void *base, unsigned long value)
{
	uint16_t insn = *(volatile uint16_t *)sig_pc;

	return (insn >> 8) == op && sig_r[(insn >> 4) & 15] == (unsigned long)base &&
	       sig_r[insn & 15] == value;
}

static uint32_t *fill_line(uint32_t *base, uint32_t value)
{
	__asm__ volatile ("fill.w [%0]+,%1" : "+r" (base) : "r" (value) : "memory");
	return base;
}

static void test_fill(void)
{
	uint32_t *p = map(2 * PAGE, PROT_READ | PROT_WRITE);
	uint32_t *last = p + PAGE / 4 - 4;
	const uint32_t word = 0x39a8f24e;
	catch(SIGBUS);
	catch(SIGSEGV);
	mprotect(last + 4, PAGE, PROT_NONE);
	last[-1] = 0xa55aa55a;
	mprotect(p, PAGE, PROT_READ);
	signals = 0;
	fix_page = p;
	fix_on_signal = 1;
	uint32_t *end = fill_line(last, word);
	fix_on_signal = 0;
	check("fill.w faults before incrementing its base",
	      signals == 1 && sig_code == SEGV_ACCERR && sig_addr == (unsigned long)last &&
	      line_fault(0xf8, last, word));
	check("fill.w restarts at page end and writes exactly four words",
	      end == last + 4 && last[-1] == 0xa55aa55a &&
	      last[0] == word && last[1] == word && last[2] == word && last[3] == word);
	signals = 0;
	int sig = sigsetjmp(recover, 1);
	if (!sig)
		fill_line(p + 1, word);
	check("a word-aligned fill.w off a line boundary raises SIGBUS",
	      sig == SIGBUS && signals == 1 && p[1] == 0 &&
	      line_fault(0xf8, p + 1, word));
	munmap(p, 2 * PAGE);
}

static const uint32_t *copy_line(uint32_t *dst, const uint32_t *src)
{
	unsigned long delta = (unsigned long)dst - (unsigned long)src;

	__asm__ volatile ("copy.w [%0]+,%1" : "+r" (src) : "r" (delta) : "memory");
	return src;
}

static void test_copy_line(void)
{
	uint32_t *p = map(4 * PAGE, PROT_READ | PROT_WRITE);
	uint32_t *src = p + PAGE / 4 - 4;
	uint32_t *dst = src + 2 * PAGE / 4;
	catch(SIGBUS);
	catch(SIGSEGV);
	mprotect(src + 4, PAGE, PROT_NONE);
	mprotect(dst + 4, PAGE, PROT_NONE);
	dst[-1] = 0x98765432;
	for (int i = 0; i < 4; i++)
		src[i] = 0x125379bd + i;
	mprotect(dst + 4 - PAGE / 4, PAGE, PROT_READ);
	signals = 0;
	fix_page = dst + 4 - PAGE / 4;
	fix_on_signal = 1;
	const uint32_t *end = copy_line(dst, src);
	fix_on_signal = 0;
	check("copy.w faults on the destination before advancing the source",
	      signals == 1 && sig_code == SEGV_ACCERR && sig_addr == (unsigned long)dst &&
	      line_fault(0xf9, src, 2 * PAGE));
	check("copy.w restarts and copies exactly one line at both page ends",
	      end == src + 4 && dst[-1] == 0x98765432 && !memcmp(src, dst, 16));

	src[2] = 0x33334444;
	mprotect(p, PAGE, PROT_NONE);
	signals = 0;
	fix_page = p;
	fix_on_signal = 1;
	end = copy_line(dst, src);
	fix_on_signal = 0;
	check("copy.w restarts from the original source after a load fault",
	      signals == 1 && sig_addr == (unsigned long)src &&
	      line_fault(0xf9, src, 2 * PAGE) && end == src + 4 && dst[2] == 0x33334444);

	signals = 0;
	int sig = sigsetjmp(recover, 1);
	if (!sig)
		copy_line(dst + 4, src + 4);
	check("copy.w reports the source first when both pages are inaccessible",
	      sig == SIGSEGV && signals == 1 && sig_addr == (unsigned long)(src + 4));
	signals = 0;
	sig = sigsetjmp(recover, 1);
	if (!sig)
		copy_line(dst - 1, src + 4);
	check("copy.w checks destination alignment before reading an inaccessible source",
	      sig == SIGBUS && signals == 1 && dst[-1] == 0x98765432);
	signals = 0;
	sig = sigsetjmp(recover, 1);
	if (!sig)
		copy_line(dst - 1, src - 1);
	check("copy.w rejects an unaligned source with an aligned displacement",
	      sig == SIGBUS && signals == 1 && dst[-1] == 0x98765432);
	munmap(p, 4 * PAGE);
}

static const unsigned char *copy_unaligned(unsigned char *dst, const unsigned char *src)
{
	unsigned long delta = (unsigned long)dst - (unsigned long)src;

	__asm__ volatile ("copyu.w [%0]+,%1" : "+r" (src) : "r" (delta) : "memory");
	return src;
}

static int copy_fault(unsigned char *dst, const unsigned char *src)
{
	signals = 0;
	int sig = sigsetjmp(recover, 1);
	if (!sig)
		copy_unaligned(dst, src);
	return sig;
}

static void test_copy_unaligned(void)
{
	unsigned char *p = map(4 * PAGE, PROT_READ | PROT_WRITE);
	unsigned char *edge = p + PAGE;
	unsigned char *dst = p + 3 * PAGE - 16;
	int ok = 1;

	catch(SIGBUS);
	catch(SIGSEGV);
	mprotect(dst + 16, PAGE, PROT_NONE);
	dst[-1] = 0x55;
	for (int i = -16; i < 16; i++)
		edge[i] = pattern(i + 16);
	for (int i = 0; i < 16; i++) {
		unsigned char *src = edge - 16 + i;
		ok &= copy_unaligned(dst, src) == src + 16 && dst[-1] == 0x55 &&
		      is_pattern(dst, 16, i);
	}
	check("copyu.w handles every source offset at a page boundary", ok);

	ok = 1;
	for (int offset = -15; offset <= 15; offset++) {
		for (int i = 0; i < 48; i++)
			p[i] = pattern(i);
		unsigned char *src = p + 16 + offset;
		ok &= copy_unaligned(p + 16, src) == src + 16 &&
		      is_pattern(p, 16, 0) && is_pattern(p + 16, 16, 16 + offset) &&
		      is_pattern(p + 32, 16, 32);
	}
	check("copyu.w reads the entire source before an overlapping write", ok);

	unsigned char *src = edge - 7;
	mprotect(edge, PAGE, PROT_NONE);
	memset(dst, 0xaa, 16);
	unsigned char saved[16];
	memset(saved, 0xaa, 16);
	check("copyu.w faults on the last byte without a partial store",
	      copy_fault(dst, src) == SIGSEGV && signals == 1 && sig_code == SEGV_ACCERR &&
	      sig_addr == (unsigned long)(src + 15) &&
	      line_fault(0xfa, src, dst - src) &&
	      !memcmp(dst, saved, 16));
	check("copyu.w checks both source pages before an inaccessible destination",
	      copy_fault(dst + 16, src) == SIGSEGV && signals == 1 &&
	      sig_addr == (unsigned long)(src + 15));
	check("copyu.w reports the first source byte when its page is denied",
	      copy_fault(dst, edge + 1) == SIGSEGV && signals == 1 &&
	      sig_addr == (unsigned long)(edge + 1));
	check("copyu.w checks destination alignment before reading the source",
	      copy_fault(dst - 1, edge + 1) == SIGBUS && signals == 1 &&
	      sig_code == BUS_ADRALN && dst[-1] == 0x55);

	signals = 0;
	fix_page = edge;
	fix_on_signal = 1;
	const unsigned char *end = copy_unaligned(dst, src);
	fix_on_signal = 0;
	check("copyu.w restarts after a second-page read fault",
	      signals == 1 && sig_addr == (unsigned long)(src + 15) &&
	      line_fault(0xfa, src, dst - src) && end == src + 16 &&
	      is_pattern(dst, 16, 9) && dst[-1] == 0x55);

	mprotect(p + 2 * PAGE, PAGE, PROT_READ);
	signals = 0;
	fix_page = p + 2 * PAGE;
	fix_on_signal = 1;
	end = copy_unaligned(dst, src + 1);
	fix_on_signal = 0;
	check("copyu.w restarts after a destination write fault",
	      signals == 1 && sig_code == SEGV_ACCERR && sig_addr == (unsigned long)dst &&
	      line_fault(0xfa, src + 1, dst - (src + 1)) && end == src + 17 &&
	      is_pattern(dst, 16, 10) && dst[-1] == 0x55);
	munmap(p, 4 * PAGE);
}

/* ---- 8.12: vector registers ------------------------------------------- */

#define UC_C33_VECTOR 1
/* The registers in a signal frame, from the start of the ucontext. */
#define SIGNAL_VECTORS (offsetof(ucontext_t, uc_sigmask) + 8 + 8)

typedef uint32_t vectors[16][4];

/* Expand the list before the compiler sizes branches. An assembler
 * loop would hide most of the 64 bytes of inline instructions. */
#define ALL_VECTORS(op) \
	op(0) op(1) op(2) op(3) op(4) op(5) op(6) op(7) \
	op(8) op(9) op(10) op(11) op(12) op(13) op(14) op(15)
#define LOAD_VECTOR(n) "vld.q %%v" #n ",[%0]+16\n\t"
#define STORE_VECTOR(n) "vst.q [%0]+16,%%v" #n "\n\t"

/* The caller must observe the writes directly. An out-of-line helper
 * would restore %v8-%v11 on its own return. */
static inline __attribute__((always_inline)) void load_vectors(const vectors v)
{
	const void *p = v;

	__asm__ volatile (ALL_VECTORS(LOAD_VECTOR)
			  : "+r" (p) : : "memory", "v0", "v1", "v2", "v3",
			  "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11",
			  "v12", "v13", "v14", "v15");
}

static void store_vectors(vectors v)
{
	void *p = v;

	__asm__ volatile (ALL_VECTORS(STORE_VECTOR)
			  : "+r" (p) : : "memory");
}

static void vector_pattern(vectors v, uint32_t seed)
{
	for (int i = 0; i < 64; i++)
		v[i / 4][i % 4] = seed = seed * 1664525 + 1013904223;
}

static int vectors_are(uint32_t seed)
{
	vectors v, expected;

	store_vectors(v);
	vector_pattern(expected, seed);
	return !memcmp(v, expected, sizeof v);
}

static inline __attribute__((always_inline)) void set_vectors(uint32_t seed)
{
	vectors v;

	vector_pattern(v, seed);
	load_vectors(v);
}

static int saved_vectors_after_jump(void)
{
	sigjmp_buf env;
	vectors v, expected;

	set_vectors(11);
	if (!sigsetjmp(env, 1)) {
		set_vectors(12);
		siglongjmp(env, 1);
	}
	store_vectors(v);
	vector_pattern(expected, 11);
	return !memcmp(&v[8], &expected[8], 4 * sizeof v[0]);
}

static volatile int vector_frame;

static void on_vector_signal(int sig, siginfo_t *si, void *ucv)
{
	ucontext_t *uc = ucv;
	uint32_t (*saved)[4] = (void *)((char *)ucv + SIGNAL_VECTORS);
	vectors expected;

	(void)sig;
	(void)si;
	vector_pattern(expected, 5);
	vector_frame = (uc->uc_flags & UC_C33_VECTOR) &&
		       !memcmp(saved, expected, sizeof expected);
	vector_pattern(expected, 6);
	memcpy(saved, expected, sizeof expected);
	set_vectors(99);
}

static void *vector_worker(void *arg)
{
	uint32_t seed = (uintptr_t)arg;

	set_vectors(seed);
	for (int i = 0; i < 300; i++) {
		raw_syscall(SYS_sched_yield, 0, 0, 0);
		if (!vectors_are(seed))
			return (void *)1;
		set_vectors(seed += 16);
	}
	return NULL;
}

/* The dynamic linker and libc can use vectors before main. Stop a new
 * image at exec, then run one instruction that only reads a vector. */
static int first_vectors_zero(void)
{
	static const vectors zero;
	struct user_pt_regs regs;
	vectors v;
	struct iovec general = { &regs, sizeof regs }, vec = { v, sizeof v };
	int status, ok = 0;
	pid_t pid = child();

	if (pid < 0)
		return 0;
	if (pid == 0) {
		char *args[] = { "mmutest", NULL };

		if (!ptrace(PTRACE_TRACEME, 0, 0, 0))
			execve("/proc/self/exe", args, args + 1);
		_exit(1);
	}
	if (waitpid(pid, &status, 0) != pid || !WIFSTOPPED(status))
		return 0;
	if (WSTOPSIG(status) != SIGTRAP ||
	    ptrace(PTRACE_GETREGSET, pid, (void *)NT_C33_VECTOR, &vec) != -1 ||
	    errno != ENODATA)
		goto out;
	/* vmsk.b %r7,%v1 followed by int 3 at the entry PC. */
	if (ptrace(PTRACE_GETREGSET, pid, (void *)NT_PRSTATUS, &general) ||
	    ptrace(PTRACE_POKETEXT, pid, regs.pc, 0xf317c060UL) ||
	    ptrace(PTRACE_POKETEXT, pid, regs.pc + 4, 0x0483UL) ||
	    ptrace(PTRACE_CONT, pid, 0, 0))
		goto out;
	if (waitpid(pid, &status, 0) != pid || !WIFSTOPPED(status))
		return 0;
	vec.iov_len = sizeof v;
	ok = WSTOPSIG(status) == SIGTRAP &&
	     !ptrace(PTRACE_GETREGSET, pid, (void *)NT_C33_VECTOR, &vec) &&
	     vec.iov_len == sizeof v && !memcmp(v, zero, sizeof v);
out:
	kill(pid, SIGKILL);
	waitpid(pid, &status, 0);
	return ok;
}

static void test_vector_ptrace(void)
{
	vectors v, expected;
	struct iovec iov = { v, sizeof v };
	pid_t pid = child();
	int status, ok;

	if (pid == 0) {
		syscall(SYS_ptrace, PTRACE_TRACEME, 0, 0, 0);
		pid_t self = getpid();
		set_vectors(7);
		raw_syscall(SYS_kill, self, SIGSTOP, 0);
		syscall(SYS_exit, vectors_are(8) ? 0 : 1);
	}
	waitpid(pid, &status, 0);
	ok = !ptrace(PTRACE_GETREGSET, pid, (void *)NT_C33_VECTOR, &iov);
	vector_pattern(expected, 7);
	ok = ok && !memcmp(v, expected, sizeof v);
	vector_pattern(v, 8);
	ok &= !ptrace(PTRACE_SETREGSET, pid, (void *)NT_C33_VECTOR, &iov);
	ptrace(PTRACE_CONT, pid, 0, 0);
	status = child_status(pid);
	check("ptrace reads and writes the vector registers",
	      ok && status == 0);
}

static void test_vectors(void)
{
	static const struct timespec delay = { .tv_nsec = 20000000 };
	struct sigaction sa;
	pthread_t thread[8];
	vectors v;
	pid_t pid;
	int ok;

	check("the vector registers are zero at the first use", first_vectors_zero());
	test_vector_ptrace();
	check("siglongjmp restores all lanes of the four saved registers",
	      saved_vectors_after_jump());

	set_vectors(3);
	ok = !raw_syscall(SYS_clock_nanosleep_time64, CLOCK_MONOTONIC, 0,
			     (long)&delay);
	check("system calls and sleep preserve the vector registers",
	      ok && vectors_are(3));

	set_vectors(3);
	pid = child();
	if (pid == 0) {
		ok = vectors_are(3);
		set_vectors(4);
		syscall(SYS_exit, ok ? 0 : 1);
	}
	ok = vectors_are(3);
	ok &= pid > 0 && child_status(pid) == 0;
	check("fork copies the vector registers", ok);

	memset(&sa, 0, sizeof sa);
	sa.sa_sigaction = on_vector_signal;
	sa.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR2, &sa, NULL);
	pid = getpid();
	set_vectors(5);
	raw_syscall(SYS_kill, pid, SIGUSR2, 0);
	ok = vectors_are(6);
	check("a signal frame holds the vector registers", vector_frame);
	check("signal return loads the vector registers from the frame", ok);

	ok = 1;
	for (uintptr_t i = 0; i < 8; i++)
		ok &= !pthread_create(&thread[i], NULL, vector_worker,
				      (void *)(i + 1));
	for (int i = 0; i < 8; i++) {
		void *bad = NULL;

		pthread_join(thread[i], &bad);
		ok &= !bad;
	}
	check("eight threads keep separate vector registers", ok);

	/* A store across two pages: both are new, then the second is denied. */
	unsigned char *p = map(2 * PAGE, PROT_READ | PROT_WRITE);
	void *at;

	set_vectors(9);
	at = p + PAGE - 5;
	__asm__ volatile ("vst.q [%0],%%v3" : : "r" (at) : "memory");
	vector_pattern(v, 9);
	check("vst.q across two new pages", !memcmp(p + PAGE - 5, v[3], 16));
	mprotect(p + PAGE, PAGE, PROT_READ);
	memset(p, 0, PAGE);
	catch(SIGSEGV);
	signals = 0;
	if (!sigsetjmp(recover, 1)) {
		at = p + PAGE - 5;
		__asm__ volatile ("vst.q [%0],%%v3" : : "r" (at) : "memory");
	}
	ok = signals == 1 && sig_addr == (unsigned long)(p + PAGE);
	for (int i = 0; i < PAGE; i++)
		ok &= !p[i];
	check("vst.q into a read-only page faults without a partial store", ok);
	munmap(p, 2 * PAGE);
}
#endif

int main(int argc, char **argv)
{
	const char *scratch = argc > 1 ? argv[1] : "/tmp/mmutest.dat";
	unsigned char block[2 * PAGE];
	int fd;

	setvbuf(stdout, NULL, _IOLBF, 0);
	fd = open(scratch, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) {
		perror(scratch);
		return 2;
	}
	for (size_t i = 0; i < sizeof block; i++)
		block[i] = pattern(i);
	if (write(fd, block, sizeof block) != sizeof block) {
		perror("mmutest: write");
		return 2;
	}

	check("running in user mode with interrupts on", user_psr(read_psr()));
#ifndef __FDPIC__
	test_unaligned();
	test_vectors();
	test_pixels();
	test_divrem();
	test_scalar_fp();
	test_crc32();
	test_zcount();
	test_fill();
	test_copy_line();
	test_copy_unaligned();
#endif
	test_tls();
	test_sigreturn_psr();
	test_ptrace_psr();
	test_user_copies(fd);
	test_protection();
	test_demand_paging();
	test_atomic_sizes();
	test_atomic64();
	test_atomic_faults();
	test_threads();

	close(fd);
	unlink(scratch);
	printf("mmutest: %d passed, %d failed\n", passed, failed);
	return failed ? 1 : 0;
}
