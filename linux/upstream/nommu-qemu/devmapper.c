/*
 * Reads an address and a length from fd 3, maps that range of /dev/mem,
 * writes the mmap() result to fd 4, and exits after a byte arrives on
 * fd 3.
 */
#include "sys.h"

void start_main(long *sp)
{
	unsigned long addr, len;
	long fd, p;
	char c;

	(void)sp;
	if (sys(__NR_read, 3, &addr, sizeof(addr), 0, 0, 0) != sizeof(addr) ||
	    sys(__NR_read, 3, &len, sizeof(len), 0, 0, 0) != sizeof(len))
		sys_exit(1);
	fd = sys_open("/dev/mem", O_RDONLY | O_SYNC);
	p = sys_mmap(0, len, PROT_READ, MAP_SHARED, fd, addr);
	sys(__NR_write, 4, &p, sizeof(p), 0, 0, 0);
	sys(__NR_read, 3, &c, 1, 0, 0, 0);
	sys_exit(0);
}
