/*
 * 64 times: maps 16 anonymous pages at q, calls munmap(q, -q), whose
 * range ends at the top of the address space, then munmap(q, 16 pages).
 * Each result is checked: munmap(q, -q) must fail with EINVAL and the
 * mapping must then unmap. Then exits, so that exit_mmap() releases
 * whatever those calls left behind.
 */
#include "sys.h"

#ifdef __m68k__
#define PAGE_BYTES 8192UL
#else
#define PAGE_BYTES 4096UL
#endif

#define EINVAL 22

void start_main(long *sp)
{
	long q = 0, top = 0, len = 0;
	int i, good = 0, bad = 0;

	(void)sp;
	for (i = 0; i < 64; i++) {
		q = sys_mmap(0, 16 * PAGE_BYTES, PROT_READ | PROT_WRITE,
			     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (is_err(q))
			break;
		top = sys(__NR_munmap, q, -q, 0, 0, 0, 0);
		len = sys(__NR_munmap, q, 16 * PAGE_BYTES, 0, 0, 0, 0);
		if (top == -EINVAL && len == 0) {
			good++;
		} else if (!bad++) {
			put("/munmaptop: iteration ");
			put_dec(i);
			put(": q ");
			put_hex(q);
			put(", munmap(q, -q) ");
			put_result(top);
			put(", munmap(q, 16 pages) ");
			put_result(len);
			put("\n");
		}
	}
	put("/munmaptop: munmap(q, -q) EINVAL and munmap(q, 16 pages) 0 in ");
	put_dec(good);
	put(" of 64 iterations");
	if (is_err(q)) {
		put("; mmap ");
		put_result(q);
	}
	put("\n/munmaptop: exiting\n");
	sys_exit(good == 64 ? 0 : 1);
}
