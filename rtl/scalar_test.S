/* Exercise every register combination in the unprefixed F0-FA groups.
 * mmu_lockstep compares the GPRs, special registers and memory with the
 * emulator, including when the base is also the displacement or value. */
#include "mmu_test.h"

	.section .ktext,"ax"
	/* Keep the unrolled program above the stack and result area. */
	.org 0xf000
	.global _start
_start:
	xld.w	%r4,KSTACK
	ld.w	%sp,%r4
	ld.w	%r4,0
	ld.w	%ttbr,%r4
	ld.w	%r4,12
	xld.w	%r5,undefined
	ld.w	[%r4],%r5
	ld.w	%r0,0

	/* Count the vacated encodings in supervisor mode. */
	.irp	base,0x0060,0x0160,0x0260,0x0360,0x01e0,0x0380,0x03a0,0xbf60,0xbfa0
	.irp	reg,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.short	\base + \reg, \base + 16 + \reg
	.endr
	.endr
	.irp	base,0x03d0,0x03f0,0x07c0,0x07e0
	.irp	reg,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.short	\base + \reg
	.endr
	.endr
	xcmp	%r0,352
	jrne	fail
	xld.w	%r5,fail
	ld.w	[%r4],%r5
	jp	begin
undefined:
	add	%r0,1
	reti
fail:
	jp	fail

begin:
	.irp	rs,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.irp	rd,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	xld.w	%r\rd,0x8af3c162
	xld.w	%r\rs,0x2304fa91
	mul8x4	%r\rd,%r\rs
	addsat.b %r\rd,%r\rs
	crc32.w	%r\rd,%r\rs
	xld.w	%r\rs,73
	divremu.w %r\rd,%r\rs
	xld.w	%r\rd,0x40400000
	xld.w	%r\rs,0x40000000
	fadd.s	%r\rd,%r\rs
	fsub.s	%r\rd,%r\rs
	fmul.s	%r\rd,%r\rs
	fdiv.s	%r\rd,%r\rs

	/* Store the result, then copy at offsets 0 and 8.
	 * With aliased operands doubling either base is line aligned. */
	xld.w	%r\rs,0x40000
	fill.w	[%r\rs]+,%r\rd
	.if	\rd != \rs
	xld.w	%r\rd,0x10000
	.endif
	sub	%r\rs,16
	copy.w	[%r\rs]+,%r\rd
	.if	\rd != \rs
	xld.w	%r\rd,0x10008
	.endif
	sub	%r\rs,8
	copyu.w	[%r\rs]+,%r\rd
	.endr
	.endr

	xld.w	%r4,FINISH
	xld.w	%r5,0x600dc0de
	ld.w	[%r4],%r5
1:	jp	1b
