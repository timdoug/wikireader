// SPDX-License-Identifier: GPL-2.0
#include <string.h>
void crash_in_library(void);

__attribute__((noinline)) static void crash_in_executable(void)
{
	__asm__ volatile("ld.w %%r4,[%0]" : : "r" (0x08000001) : "r4", "memory");
}

/*
 * Point %sp past the end of SDRAM and wait: the next timer interrupt pushes
 * its frame there.  The kernel kills the process and keeps running.
 */
__attribute__((noinline)) static void wild_stack(void)
{
	__asm__ volatile("xld.w %%r4,0x13000000\n\tld.w %%sp,%%r4\n1:\tjp 1b"
			 : : : "r4", "memory");
}

int main(int argc, char **argv)
{
	if (argc > 1 && !strcmp(argv[1], "library"))
		crash_in_library();
	else if (argc > 1 && !strcmp(argv[1], "stack"))
		wild_stack();
	else
		crash_in_executable();
	return 1;
}
