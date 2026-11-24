/*
 * Maps two anonymous pages, fills the first with "HOLDER" and the second
 * with "SECOND", writes the first page's address to fd 4, and exits after
 * a byte arrives on fd 3.
 */
#include "sys.h"

#ifdef __m68k__
#define PAGE_BYTES 8192UL
#else
#define PAGE_BYTES 4096UL
#endif

static void fill(char *p, const char *text)
{
	while (*text)
		*p++ = *text++;
}

void start_main(long *sp)
{
	long p = sys_mmap(0, 2 * PAGE_BYTES, PROT_READ | PROT_WRITE,
			  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	char c;

	(void)sp;
	if (is_err(p))
		sys_exit(1);
	fill((char *)p, "HOLDER");
	fill((char *)p + PAGE_BYTES, "SECOND");
	sys(__NR_write, 4, &p, sizeof(p), 0, 0, 0);
	sys(__NR_read, 3, &c, 1, 0, 0, 0);
	sys_exit(0);
}
