/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Move the sixteen vector registers to and from the 256 bytes at %r6. VE is
 * set in the supervisor PSR for the length of the loop. An interrupt there
 * saves the PSR with VE set, runs with VE clear and restores it on return.
 */
#include <linux/linkage.h>
#include <asm/c33-mmu.h>

	.macro	c33_vector_on
	ld.w	%r4,%psr
	ld.w	%r5,%r4
	xoor	%r5,C33_PSR_VE
	ld.w	%psr,%r5
	.endm

	/* vld.q %vN,[%r6]+16 for group 8, vst.q [%r6]+16,%vN for group 12 */
	.macro	c33_vector_all group
	.set	number,0
	.rept	16
	.short	0xd010, 0xf060 | (\group << 8) | number
	.set	number,number + 1
	.endr
	.endm

SYM_FUNC_START(c33_vector_save)
	c33_vector_on
	c33_vector_all 12
	ld.w	%psr,%r4
	ret
SYM_FUNC_END(c33_vector_save)

SYM_FUNC_START(c33_vector_load)
	c33_vector_on
	c33_vector_all 8
	ld.w	%psr,%r4
	ret
SYM_FUNC_END(c33_vector_load)
