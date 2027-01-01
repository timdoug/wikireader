/* Run the freestanding C33ext ABI test on the MMU lockstep model. */
#include "mmu_test.h"
	.text
	.global _start
_start:
	/* Vector spills require the RAM mirror. See mmu_test.h. */
	xld.w	%r4,0x10000000+KSTACK
	ld.w	%sp,%r4
	xld.w	%r4,PSR_VE
	ld.w	%psr,%r4
	xcall	main
	cmp	%r4,0
	jrne	stop
	xld.w	%r4,FINISH
	xld.w	%r5,0x600dc0de
	ld.w	[%r4],%r5
stop:
	jp	stop
