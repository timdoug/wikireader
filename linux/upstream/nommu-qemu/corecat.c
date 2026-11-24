/*
 * The core_pattern pipe helper for the corepipe test: reads the core dump
 * from stdin to the end and reports its size on the console.
 */
#include "sys.h"

static char buf[4096];

void start_main(long *sp)
{
	long fd, n, total = 0;

	(void)sp;
	while ((n = sys(__NR_read, 0, buf, sizeof(buf), 0, 0, 0)) > 0)
		total += n;
	fd = sys_open("/dev/console", O_WRONLY);
	if (fd >= 0) {
		sys(__NR_dup3, fd, 1, 0, 0, 0, 0);
		put("corecat: read ");
		put_dec(total);
		put(" bytes of core dump\n");
	}
	sys_exit(0);
}
