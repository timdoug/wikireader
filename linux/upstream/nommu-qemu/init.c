/*
 * /init for the no-MMU reproducers. The kernel command line names one test
 * after "--"; init runs it, prints TEST-DONE and powers off.
 *
 *   bigmap        8 MiB private anonymous mmap (fixes/0045)
 *   traced-map    read-only private mmap of a ramfs file under ptrace (0042)
 *   bigenv        exec with a 112 KiB environment into an 8 KiB stack (0031)
 *   smallenv      exec with a 12 KB environment into an 8 KiB stack (0031)
 *   sweep         execs across stack sizes and argument layouts (0031)
 *   stack         smallenv, sweep and bigenv in one boot (0031)
 *   devmem        /dev/mem mmap of the kernel image's first page (0032)
 *   devmem-alias  /dev/mem mmap at the start of another process's anonymous
 *                 mapping (0033)
 *   shm           System V shared memory attached with shmat() (0021)
 *   corepipe      a core dump piped to /corecat (0022)
 *   munmap-hole   munmap of a range with no mapping in it (0024)
 *   zero-private  private mmap of /dev/zero (0023)
 *   alias         the same shared file mapping twice, unmapped once (0029)
 *   selfmap       private mmap of part of the running executable (0046)
 *   devmem-self   /dev/mem mmap of a page of this process's own mapping
 *                 (mm-nommu patch 2: fails with EEXIST, original intact)
 *   devmem-self-shared  the same, after another process has mapped that
 *                 page of /dev/mem, so the mapping shares its region
 *   devmem-span   a shared /dev/mem mapping whose range holds a VMA of the
 *                 shared region and then this process's own page
 *   mm            bigmap, traced-map, devmem, devmem-alias, devmem-self,
 *                 devmem-self-shared, devmem-span, zero-private and
 *                 munmap-hole in one boot, for ColdFire, which is built for
 *                 one test at a time
 */
#include "sys.h"

extern long spawn(int (*fn)(void), void *stack_top);

static char child_stack[16384] __attribute__((aligned(16)));
#define CHILD_STACK (child_stack + sizeof(child_stack))

static int str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static int mem_eq(const char *a, const char *b, unsigned long n)
{
	while (n--)
		if (*a++ != *b++)
			return 0;
	return 1;
}

static long wait_child(long pid)
{
	int status = 0;
	long r = sys(__NR_wait4, pid, &status, 0, 0, 0, 0);

	put("child ");
	put_dec(pid);
	put(" wait4 ");
	put_result(r);
	put(", status ");
	put_hex(status);
	put("\n");
	return status;
}

/*
 * fixes/0045: twice the largest block of the page allocator, order 10 in
 * both defconfigs: 8 MiB with riscv64's 4 KiB pages, 16 MiB with
 * ColdFire's 8 KiB pages.
 */
#ifdef __m68k__
#define PAGE_BYTES 8192UL
#else
#define PAGE_BYTES 4096UL
#endif
#define BIGMAP_BYTES (PAGE_BYTES << 11)

static void test_bigmap(void)
{
	long p = sys_mmap(0, BIGMAP_BYTES, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	put("mmap(");
	put_dec(BIGMAP_BYTES >> 20);
	put(" MiB, MAP_PRIVATE | MAP_ANONYMOUS): ");
	put_result(p);
	put("\n");
}

/* fixes/0042 */
static int traced_map_child(void)
{
	long fd, p, r;

	r = sys(__NR_ptrace, PTRACE_TRACEME, 0, 0, 0, 0, 0);
	put("ptrace(PTRACE_TRACEME): ");
	put_result(r);
	put("\n");
	fd = sys_open("/data", O_RDONLY);
	p = sys_mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	put("mmap(/data, PROT_READ, MAP_PRIVATE) while traced: ");
	put_result(p);
	put("\n");
	if (!is_err(p)) {
		put(mem_eq((const char *)p, "ramfs data", 10) ?
		    "mapping matches the file\n" :
		    "mapping does NOT match the file\n");
		sys(__NR_munmap, p, 4096, 0, 0, 0, 0);
	}
	return 0;
}

static void test_traced_map(void)
{
	wait_child(spawn(traced_map_child, CHILD_STACK));
}

/*
 * fixes/0031. An exec's argv and envp point at one argument string and one
 * environment string, repeated: the kernel copies each element on its own,
 * so the copies count in full against the argument limit and the stack
 * image, and the arrays alone reach several hundred KiB.
 */
#define MAX_VEC 65536
#define MAX_STRING 32768
static char arg_string[MAX_STRING + 1], env_string[MAX_STRING + 1];
static char *exec_argv[MAX_VEC + 3], *exec_envp[MAX_VEC + 1];
static const char *exec_path;
static char size_arg[12];

static void fill(char *buf, int len, char first)
{
	int i;

	for (i = 0; i < len - 1; i++)
		buf[i] = i == 0 ? first : i == 1 && len > 2 ? '=' : 'x';
	buf[len > 0 ? len - 1 : 0] = 0;
}

/*
 * Lay out an exec of exec_path: argv[0], then size_arg if with_size, then
 * nargs copies of an arglen-byte string; envp holds nenv copies of an
 * envlen-byte string. Lengths count the terminating NUL.
 */
static void layout(int with_size, int nargs, int arglen, int nenv,
		   int envlen)
{
	int i, n = 0;

	fill(arg_string, arglen, 'a');
	fill(env_string, envlen, 'E');
	exec_argv[n++] = (char *)exec_path;
	if (with_size)
		exec_argv[n++] = size_arg;
	for (i = 0; i < nargs; i++)
		exec_argv[n++] = arg_string;
	exec_argv[n] = 0;
	for (i = 0; i < nenv; i++)
		exec_envp[i] = env_string;
	exec_envp[nenv] = 0;
}

/* Returns 64 + errno when execve fails. */
static int exec_child(void)
{
	long r = sys(__NR_execve, exec_path, exec_argv, exec_envp, 0, 0, 0);

	return 64 + (int)-r;
}

static void test_env(int strings, int len)
{
	exec_path = "/stack-victim";
	layout(0, 0, 0, strings, len);
	put("execve(/stack-victim) with ");
	put_dec(strings);
	put(" environment strings of ");
	put_dec(len);
	put(" bytes\n");
	wait_child(spawn(exec_child, CHILD_STACK));
}

static void set_size_arg(unsigned long v)
{
	char tmp[12];
	int i = 0, j = 0;

	do {
		tmp[i++] = '0' + v % 10;
		v /= 10;
	} while (v);
	while (i)
		size_arg[j++] = tmp[--i];
	size_arg[j] = 0;
}

static int sweep_ok, sweep_e2big, sweep_failed;

static void sweep_case(unsigned long size, int nargs, int arglen, int nenv,
		       int envlen)
{
	int status = 0;
	long pid, code;

	layout(1, nargs, arglen, nenv, envlen);
	pid = spawn(exec_child, CHILD_STACK);
	sys(__NR_wait4, pid, &status, 0, 0, 0, 0);
	put("sweep stack ");
	put_dec(size);
	put(" args ");
	put_dec(nargs);
	put("x");
	put_dec(arglen);
	put(" env ");
	put_dec(nenv);
	put("x");
	put_dec(envlen);
	put(": ");
	if (status & 0x7f) {
		put("killed by signal ");
		put_dec(status & 0x7f);
		sweep_failed++;
	} else {
		code = (status >> 8) & 0xff;
		if (code == 0) {
			put("ok");
			sweep_ok++;
		} else if (code == 64 + 7) {
			put("E2BIG");
			sweep_e2big++;
		} else {
			put(code == 1 ? "FAIL: sp below the stack mapping" :
			    code == 2 ? "FAIL: strings outside every mapping" :
			    code == 3 ? "FAIL: less room than promised" :
			    "FAIL: exit status ");
			if (code > 3)
				put_dec(code);
			sweep_failed++;
		}
	}
	put("\n");
}

static void test_sweep(void)
{
	int v, c;

	for (v = 0; v < 3; v++) {
		unsigned long size;

		if (v == 0) {
			exec_path = "/stack-victim";
			size = 8192;
		} else if (v == 1) {
			exec_path = "/stack-victim-64k";
			size = 65536;
		} else {
			exec_path = "/stack-victim-default";
			size = 0;
		}
		set_size_arg(size);
		/* Environment strings of growing size, up to the 128 KiB limit. */
		for (c = 0; c < 12; c++) {
			int n = c < 6 ? 1 : 4;
			int len = c == 0 ? 2 : c == 1 ? 1000 : c == 2 ? 2000 :
				  c == 3 ? 4000 : c == 4 ? 8000 : c == 5 ? 16000 :
				  c == 6 ? 8000 : c == 7 ? 16000 : c == 8 ? 24000 :
				  c == 9 ? 30000 : c == 10 ? 32700 : 32760;

			sweep_case(size, 0, 0, n, len);
		}
		/* Many small strings: the argv and envp arrays dominate. */
		for (c = 0; c < 4; c++) {
			int n = c == 0 ? 1000 : c == 1 ? 4000 : c == 2 ? 16000 :
				60000;

			sweep_case(size, 0, 0, n, 2);
			sweep_case(size, n, 2, 0, 0);
		}
	}
	put("SWEEP-SUMMARY: ");
	put_dec(sweep_ok);
	put(" ok, ");
	put_dec(sweep_e2big);
	put(" E2BIG, ");
	put_dec(sweep_failed);
	put(" failed\n");
}

#ifndef __m68k__
/* fixes/0032: the RISC-V kernel Image header contains "RISCV" at offset 0x30. */
static void test_devmem(void)
{
	long fd = sys_open("/dev/mem", O_RDONLY | O_SYNC);
	long p;

	put("open(/dev/mem): ");
	put_result(fd);
	put("\n");
	p = sys_mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0x80000000UL);
	put("mmap(/dev/mem, 4096, offset 0x80000000): ");
	put_result(p);
	put("\n");
	if (!is_err(p))
		put(mem_eq((const char *)p + 0x30, "RISCV", 5) ?
		    "mapping matches the kernel Image header\n" :
		    "mapping does NOT match the kernel Image header\n");
}
#endif

/* fixes/0033 */
static long to_parent[2], from_parent[2];

static int holder_child(void)
{
	char *argv[2];
	char *envp[1];

	sys(__NR_dup3, to_parent[1], 4, 0, 0, 0, 0);
	sys(__NR_dup3, from_parent[0], 3, 0, 0, 0, 0);
	argv[0] = (char *)"/holder";
	argv[1] = 0;
	envp[0] = 0;
	sys(__NR_execve, argv[0], argv, envp, 0, 0, 0);
	return 1;
}

/* Start /holder; returns its pid, with the address of its first page. */
static long start_holder(unsigned long *addr)
{
	int fds[2];
	long pid, r;

	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	to_parent[0] = fds[0];
	to_parent[1] = fds[1];
	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	from_parent[0] = fds[0];
	from_parent[1] = fds[1];
	pid = spawn(holder_child, CHILD_STACK);
	r = sys(__NR_read, to_parent[0], addr, sizeof(*addr), 0, 0, 0);
	if (r != sizeof(*addr)) {
		put("reading /holder's address failed\n");
		return -1;
	}
	put("/holder's anonymous pages are at ");
	put_hex(*addr);
	put("\n");
	return pid;
}

static void stop_holder(long pid)
{
	sys(__NR_write, from_parent[1], "x", 1, 0, 0, 0);
	wait_child(pid);
}

#ifdef __m68k__
/*
 * fixes/0032 on ColdFire, where the RISC-V Image header is not there to
 * read: map, through /dev/mem, the second page of /holder's two. The
 * region starts one page into /holder's, so their starts differ (that
 * case is devmem-alias).
 */
static void test_devmem(void)
{
	unsigned long addr = 0;
	long pid = start_holder(&addr);
	long fd = sys_open("/dev/mem", O_RDONLY | O_SYNC);
	long p;

	if (pid < 0)
		return;
	p = sys_mmap(0, PAGE_BYTES, PROT_READ, MAP_SHARED, fd, addr + PAGE_BYTES);
	put("mmap(/dev/mem, one page, offset of /holder's second page): ");
	put_result(p);
	put("\n");
	if (!is_err(p))
		put(mem_eq((const char *)p, "SECOND", 6) ?
		    "mapping matches /holder's second page\n" :
		    "mapping does NOT match /holder's second page\n");
	if (!is_err(p))
		sys(__NR_munmap, p, PAGE_BYTES, 0, 0, 0, 0);
	stop_holder(pid);
}
#endif

/*
 * mm-nommu patch 2: a /dev/mem mapping of a page this process has mapped
 * itself would replace that mapping's VMA. It fails with EEXIST, and the
 * original mapping stays usable and can be unmapped.
 */
static void test_devmem_self(void)
{
	long fd = sys_open("/dev/mem", O_RDWR | O_SYNC);
	long a, p;

	a = sys_mmap(0, PAGE_BYTES, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (is_err(a))
		return;
	((char *)a)[0] = 'O';
	((char *)a)[1] = 'W';
	((char *)a)[2] = 'N';
	p = sys_mmap(0, PAGE_BYTES, PROT_READ, MAP_SHARED, fd, a);
	put("mmap(/dev/mem, offset of this process's own page): ");
	put_result(p);
	put("\n");
	put(mem_eq((const char *)a, "OWN", 3) ?
	    "own page still holds its data\n" :
	    "own page does NOT hold its data\n");
	put("munmap(own page): ");
	put_result(sys(__NR_munmap, a, PAGE_BYTES, 0, 0, 0, 0));
	put("\n");
}

static int devmapper_child(void)
{
	char *argv[2];
	char *envp[1];

	sys(__NR_dup3, to_parent[1], 4, 0, 0, 0, 0);
	sys(__NR_dup3, from_parent[0], 3, 0, 0, 0, 0);
	argv[0] = (char *)"/devmapper";
	argv[1] = 0;
	envp[0] = 0;
	sys(__NR_execve, argv[0], argv, envp, 0, 0, 0);
	return 1;
}

/*
 * mm-nommu patch 2 on the path that shares a region: /devmapper maps this
 * process's own page of /dev/mem first, so this process's /dev/mem mapping
 * of the page shares that region, and must still fail with EEXIST.
 */
static void test_devmem_self_shared(void)
{
	int fds[2];
	long a, pid, p, fd = sys_open("/dev/mem", O_RDONLY | O_SYNC);
	long child_map = 0, len;

	a = sys_mmap(0, PAGE_BYTES, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (is_err(a))
		return;
	((char *)a)[0] = 'O';
	((char *)a)[1] = 'W';
	((char *)a)[2] = 'N';
	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	to_parent[0] = fds[0];
	to_parent[1] = fds[1];
	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	from_parent[0] = fds[0];
	from_parent[1] = fds[1];
	pid = spawn(devmapper_child, CHILD_STACK);
	len = 4096;
	sys(__NR_write, from_parent[1], &a, sizeof(a), 0, 0, 0);
	sys(__NR_write, from_parent[1], &len, sizeof(len), 0, 0, 0);
	sys(__NR_read, to_parent[0], &child_map, sizeof(child_map), 0, 0, 0);
	put("/devmapper's mmap(/dev/mem, offset of this process's page): ");
	put_result(child_map);
	put("\n");
	p = sys_mmap(0, 4096, PROT_READ, MAP_SHARED, fd, a);
	put("mmap(/dev/mem, offset of this process's own page), shared region: ");
	put_result(p);
	put("\n");
	put(mem_eq((const char *)a, "OWN", 3) ?
	    "own page still holds its data\n" :
	    "own page does NOT hold its data\n");
	put("munmap(own page): ");
	put_result(sys(__NR_munmap, a, PAGE_BYTES, 0, 0, 0, 0));
	put("\n");
	sys(__NR_write, from_parent[1], "x", 1, 0, 0, 0);
	wait_child(pid);
}

/*
 * mm-nommu patch 2 with two VMAs in the range. Of two anonymous pages, the
 * first is unmapped, so this process's own page follows a page it does not
 * map. /devmapper maps both pages of /dev/mem; this process maps the first,
 * sharing /devmapper's region, then asks for both. The first VMA in that
 * range shares the region and the second is the process's own page, so
 * the request must fail with EEXIST.
 */
static void test_devmem_span(void)
{
	int fds[2];
	long b, own, pid, p1, p2, fd = sys_open("/dev/mem", O_RDONLY | O_SYNC);
	long child_map = 0, len = 2 * PAGE_BYTES;

	b = sys_mmap(0, 2 * PAGE_BYTES, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (is_err(b))
		return;
	own = b + PAGE_BYTES;
	put("munmap(first of two anonymous pages): ");
	put_result(sys(__NR_munmap, b, PAGE_BYTES, 0, 0, 0, 0));
	put("\n");
	((char *)own)[0] = 'O';
	((char *)own)[1] = 'W';
	((char *)own)[2] = 'N';
	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	to_parent[0] = fds[0];
	to_parent[1] = fds[1];
	sys(__NR_pipe2, fds, 0, 0, 0, 0, 0);
	from_parent[0] = fds[0];
	from_parent[1] = fds[1];
	pid = spawn(devmapper_child, CHILD_STACK);
	sys(__NR_write, from_parent[1], &b, sizeof(b), 0, 0, 0);
	sys(__NR_write, from_parent[1], &len, sizeof(len), 0, 0, 0);
	sys(__NR_read, to_parent[0], &child_map, sizeof(child_map), 0, 0, 0);
	put("/devmapper's mmap(/dev/mem, both pages): ");
	put_result(child_map);
	put("\n");
	p1 = sys_mmap(0, PAGE_BYTES, PROT_READ, MAP_SHARED, fd, b);
	put("mmap(/dev/mem, first page), shares /devmapper's region: ");
	put_result(p1);
	put("\n");
	p2 = sys_mmap(0, 2 * PAGE_BYTES, PROT_READ, MAP_SHARED, fd, b);
	put("mmap(/dev/mem, both pages, the second this process's own): ");
	put_result(p2);
	put("\n");
	put(mem_eq((const char *)own, "OWN", 3) ?
	    "own page still holds its data\n" :
	    "own page does NOT hold its data\n");
	put("munmap(own page): ");
	put_result(sys(__NR_munmap, own, PAGE_BYTES, 0, 0, 0, 0));
	put("\n");
	if (!is_err(p1))
		sys(__NR_munmap, p1, PAGE_BYTES, 0, 0, 0, 0);
	sys(__NR_write, from_parent[1], "x", 1, 0, 0, 0);
	wait_child(pid);
}

static void test_devmem_alias(void)
{
	unsigned long addr = 0;
	long pid, fd, p;

	pid = start_holder(&addr);
	if (pid < 0)
		return;

	fd = sys_open("/dev/mem", O_RDWR | O_SYNC);
	p = sys_mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, addr);
	put("mmap(/dev/mem, 4096, offset of that page): ");
	put_result(p);
	put("\n");
	if (!is_err(p))
		put(mem_eq((const char *)p, "HOLDER", 6) ?
		    "mapping matches /holder's data\n" :
		    "mapping does NOT match /holder's data\n");
	if (!is_err(p))
		sys(__NR_munmap, p, 4096, 0, 0, 0, 0);
	stop_holder(pid);
}

static void cat_file(const char *path)
{
	static char buf[2048];
	long fd = sys_open(path, O_RDONLY), n;

	if (fd < 0)
		return;
	while ((n = sys(__NR_read, fd, buf, sizeof(buf), 0, 0, 0)) > 0)
		sys(__NR_write, 1, buf, n, 0, 0, 0);
	sys(__NR_close, fd, 0, 0, 0, 0, 0);
}

static void write_file(const char *path, const char *text)
{
	long fd = sys_open(path, O_WRONLY);

	put("write ");
	put(path);
	put(": ");
	put_result(fd < 0 ? fd : sys(__NR_write, fd, text, str_len(text),
				      0, 0, 0));
	put("\n");
	if (fd >= 0)
		sys(__NR_close, fd, 0, 0, 0, 0, 0);
}

/* fixes/0021 */
static void test_shm(void)
{
	long id = sys(__NR_shmget, IPC_PRIVATE, 4096, IPC_CREAT | 0600, 0, 0, 0);
	long p;

	put("shmget(IPC_PRIVATE, 4096): ");
	put_result(id);
	put("\n");
	if (is_err(id))
		return;
	p = sys(__NR_shmat, id, 0, 0, 0, 0, 0);
	put("shmat: ");
	put_result(p);
	put("\n");
	if (!is_err(p)) {
		((char *)p)[0] = 'S';
		((char *)p)[1] = 'H';
		((char *)p)[2] = 'M';
		put(mem_eq((const char *)p, "SHM", 3) ?
		    "segment holds what was written\n" :
		    "segment does NOT hold what was written\n");
		sys(__NR_shmdt, p, 0, 0, 0, 0, 0);
	}
	sys(__NR_shmctl, id, IPC_RMID, 0, 0, 0, 0);
}

/* fixes/0022 */
static int corepipe_child(void)
{
	sys(__NR_kill, sys(__NR_getpid, 0, 0, 0, 0, 0, 0), SIGQUIT, 0, 0, 0, 0);
	return 0;
}

static void test_corepipe(void)
{
	write_file("/proc/sys/kernel/core_pattern", "|/corecat");
	/* Reap the dumping task only after /corecat has read it all. */
	write_file("/proc/sys/kernel/core_pipe_limit", "1");
	wait_child(spawn(corepipe_child, CHILD_STACK));
}

/* fixes/0024 */
static void test_munmap_hole(void)
{
	long p = sys_mmap(0, 8192, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	put("mmap(8 KiB anonymous): ");
	put_result(p);
	put("\n");
	if (is_err(p))
		return;
	put("munmap(mapping): ");
	put_result(sys(__NR_munmap, p, 8192, 0, 0, 0, 0));
	put("\nmunmap(same range again): ");
	put_result(sys(__NR_munmap, p, 8192, 0, 0, 0, 0));
	put("\nmunmap(same range + 1, unaligned): ");
	put_result(sys(__NR_munmap, p + 1, 4096, 0, 0, 0, 0));
	put("\nmunmap(range wrapping past the top): ");
	put_result(sys(__NR_munmap, -8192L, 16384, 0, 0, 0, 0));
	put("\n");
}

/* fixes/0023 */
static void test_zero_private(void)
{
	long fd = sys_open("/dev/zero", O_RDWR), p;
	long i, zero = 1;

	put("open(/dev/zero): ");
	put_result(fd);
	put("\n");
	p = sys_mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	put("mmap(/dev/zero, 8 KiB, MAP_PRIVATE): ");
	put_result(p);
	put("\n");
	if (is_err(p))
		return;
	for (i = 0; i < 8192; i++)
		zero &= ((char *)p)[i] == 0;
	put(zero ? "mapping is all zeros\n" : "mapping is NOT all zeros\n");
	for (i = 0; i < 8192; i++)
		((char *)p)[i] = 0x5a;
	sys(__NR_munmap, p, 8192, 0, 0, 0, 0);

	/*
	 * The memory just released is the next allocation of this size. An
	 * anonymous MAP_UNINITIALIZED mapping shows it is not cleared, which
	 * confirms CONFIG_MMAP_ALLOW_UNINITIALIZED; /dev/zero must still be
	 * zeros with the flag.
	 */
	p = sys_mmap(0, 8192, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_ANONYMOUS | MAP_UNINITIALIZED, -1, 0);
	if (!is_err(p)) {
		put(((char *)p)[100] == 0x5a ?
		    "anonymous MAP_UNINITIALIZED mapping keeps the old data\n" :
		    "anonymous MAP_UNINITIALIZED mapping is cleared\n");
		for (i = 0; i < 8192; i++)
			((char *)p)[i] = 0x5a;
		sys(__NR_munmap, p, 8192, 0, 0, 0, 0);
	}
	p = sys_mmap(0, 8192, PROT_READ | PROT_WRITE,
		     MAP_PRIVATE | MAP_UNINITIALIZED, fd, 0);
	put("mmap(/dev/zero, 8 KiB, MAP_PRIVATE | MAP_UNINITIALIZED): ");
	put_result(p);
	put("\n");
	if (is_err(p))
		return;
	for (i = 0, zero = 1; i < 8192; i++)
		zero &= ((char *)p)[i] == 0;
	put(zero ? "mapping is all zeros\n" : "mapping is NOT all zeros\n");
	sys(__NR_munmap, p, 8192, 0, 0, 0, 0);
}

/* fixes/0029 */
static void test_alias(void)
{
	long fd = sys_open("/data", O_RDONLY), p1, p2;

	p1 = sys_mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
	p2 = sys_mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0);
	put("mmap(/data, MAP_SHARED) twice: ");
	put_result(p1);
	put(", ");
	put_result(p2);
	put("\nmunmap(second): ");
	put_result(sys(__NR_munmap, p2, 4096, 0, 0, 0, 0));
	put("\n/proc/self/maps after one munmap:\n");
	cat_file("/proc/self/maps");
	put("munmap(first): ");
	put_result(sys(__NR_munmap, p1, 4096, 0, 0, 0, 0));
	put("\n");
}

/* fixes/0046 */
static void test_selfmap(void)
{
	long fd = sys_open("/init", O_RDONLY), p;

	put("/proc/self/maps before:\n");
	cat_file("/proc/self/maps");
	p = sys_mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	put("mmap(/init, 4096, PROT_READ, MAP_PRIVATE): ");
	put_result(p);
	put("\n");
	if (!is_err(p)) {
		put(mem_eq((const char *)p, "\177ELF", 4) ?
		    "mapping starts with the ELF header\n" :
		    "mapping does NOT start with the ELF header\n");
		put("munmap: ");
		put_result(sys(__NR_munmap, p, 4096, 0, 0, 0, 0));
		put("\n");
	}
}

void start_main(long *sp)
{
	long argc = sp[0];
	char **argv = (char **)(sp + 1);
	const char *test = argc > 1 ? argv[1] : "";

	sys(__NR_mount, "proc", "/proc", "proc", 0, 0, 0);
	put("TEST-START ");
	put(test);
	put("\n");
	if (str_eq(test, "bigmap"))
		test_bigmap();
	else if (str_eq(test, "traced-map"))
		test_traced_map();
	else if (str_eq(test, "bigenv"))
		test_env(4, 28000);
	else if (str_eq(test, "smallenv"))
		test_env(1, 12000);
	else if (str_eq(test, "sweep"))
		test_sweep();
	else if (str_eq(test, "stack")) {
		test_env(1, 12000);
		test_sweep();
		test_env(4, 28000);
	}
	else if (str_eq(test, "devmem"))
		test_devmem();
	else if (str_eq(test, "devmem-alias"))
		test_devmem_alias();
	else if (str_eq(test, "shm"))
		test_shm();
	else if (str_eq(test, "corepipe"))
		test_corepipe();
	else if (str_eq(test, "munmap-hole"))
		test_munmap_hole();
	else if (str_eq(test, "zero-private"))
		test_zero_private();
	else if (str_eq(test, "alias"))
		test_alias();
	else if (str_eq(test, "selfmap"))
		test_selfmap();
	else if (str_eq(test, "devmem-self"))
		test_devmem_self();
	else if (str_eq(test, "devmem-self-shared"))
		test_devmem_self_shared();
	else if (str_eq(test, "devmem-span"))
		test_devmem_span();
	else if (str_eq(test, "mm")) {
		test_bigmap();
		test_traced_map();
		test_devmem();
		test_devmem_alias();
		test_devmem_self();
		test_devmem_self_shared();
		test_devmem_span();
		test_zero_private();
		test_munmap_hole();
	}
	else
		put("unknown test\n");
	put("TEST-DONE\n");
	/*
	 * LINUX_REBOOT_CMD_POWER_OFF, then LINUX_REBOOT_CMD_RESTART, which
	 * QEMU's -no-reboot turns into an exit. The ColdFire power-off path
	 * spins, so m68k restarts directly.
	 */
#ifndef __m68k__
	sys(__NR_reboot, 0xfee1dead, 672274793, 0x4321fedc, 0, 0, 0);
#endif
	sys(__NR_reboot, 0xfee1dead, 672274793, 0x01234567, 0, 0, 0);
	for (;;)
		;
}
