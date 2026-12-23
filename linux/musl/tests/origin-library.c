// SPDX-License-Identifier: GPL-2.0-only
#include <unistd.h>

int origin_value(void)
{
	return 42;
}

#ifdef __c33mmu__
/* Include both a resolved import and an absent weak jump slot. */
extern int optional_function(void) __attribute__((weak));

int origin_pid(int optional)
{
	int pid = getpid();
	return optional ? optional_function() : pid;
}
#endif
