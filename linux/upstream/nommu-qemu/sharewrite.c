/*
 * Maps the two pages of /scattered shared and writable, writes 'S' to the
 * first byte through the mapping, and exits.
 */
#include "sys.h"

#ifdef __m68k__
#define PAGE_BYTES 8192UL
#else
#define PAGE_BYTES 4096UL
#endif

void start_main(long *sp)
{
	long fd = sys_open("/scattered", O_RDWR);
	long p = sys_mmap(0, 2 * PAGE_BYTES, PROT_READ | PROT_WRITE,
			  MAP_SHARED, fd, 0);

	(void)sp;
	put("/sharewrite: mmap(/scattered, MAP_SHARED, PROT_WRITE): ");
	put_result(p);
	put("\n");
	if (!is_err(p)) {
		((char *)p)[0] = 'S';
		put("/sharewrite: wrote 'S' through the shared mapping\n");
	}
	sys_exit(0);
}
