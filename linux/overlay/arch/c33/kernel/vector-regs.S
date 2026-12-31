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

SYM_FUNC_START(c33_vector_save)
	c33_vector_on
	.irp	n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	vst.q	[%r6]+16,%v\n
	.endr
	ld.w	%psr,%r4
	ret
SYM_FUNC_END(c33_vector_save)

SYM_FUNC_START(c33_vector_load)
	c33_vector_on
	.irp	n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	vld.q	%v\n,[%r6]+16
	.endr
	ld.w	%psr,%r4
	ret
SYM_FUNC_END(c33_vector_load)
