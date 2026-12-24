/* Compare only bytes within the two ranges, even when the operands
 * have different alignments. Return the first unsigned byte difference. */
#include "hwcap_asm.h"
	.cfi_sections .debug_frame
	.text
	.global memcmp
	.type memcmp,@function
	.balign 4
memcmp:
	.cfi_startproc
	ld.w	%r4,0
	cmp	%r8,4
	jrult	.Lsmall
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lunaligned
.Laligned:
	cmp	%r8,16
	jruge	.Lwide
	.balign 4
.Lwords:
	ld.w	%r9,[%r6]+
	ld.w	%r10,[%r7]+
	sub	%r8,4
	cmp	%r9,%r10
	jrne	.Lmismatch
	cmp	%r8,4
	jruge	.Lwords
.Lsmall:
	cmp	%r8,0
	jreq	.Ldone
.Lbytes:
	ld.ub	%r4,[%r6]+
	ld.ub	%r5,[%r7]+
	sub	%r8,1
	jreq.d	.Ldone
	sub	%r4,%r5
	jreq	.Lbytes
.Ldone:
	ret

/* Keep independent loads between a load and its comparison. */
	.balign 4
.Lwide:
	.rept	2
	ld.w	%r9,[%r6]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r6]+
	ld.w	%r12,[%r7]+
	cmp	%r9,%r10
	jrne	.Lfirst
	cmp	%r11,%r12
	jrne	.Lmismatch
	.endr
	sub	%r8,16
	cmp	%r8,16
	jruge	.Lwide
	cmp	%r8,4
	jruge	.Lwords
	jp	.Lsmall

.Lfirst:
	sub	%r6,4
	sub	%r7,4
.Lmismatch:
	/* Inspect the mismatching little-endian word in address order. */
	sub	%r6,4
	sub	%r7,4
	ld.w	%r8,4
	jp	.Lbytes

.Lunaligned:
	/* Compare four bytes before rounding down either pointer. */
	.rept	2
	ld.ub	%r4,[%r6]+
	ld.ub	%r5,[%r7]+
	ld.ub	%r9,[%r6]+
	ld.ub	%r10,[%r7]+
	sub	%r4,%r5
	jrne	.Ldone
	ld.w	%r4,%r9
	sub	%r4,%r10
	jrne	.Ldone
	.endr
	sub	%r8,4
	jreq	.Ldone
#ifdef __c33mmu__
	cmp	%r8,28
	jrult	.Lbytes
	/* Reach a word boundary in the first range. */
	not	%r9,%r6
	add	%r9,1
	and	%r9,3
	jreq	.Lphase
	sub	%r8,%r9
1:	ld.ub	%r4,[%r6]+
	ld.ub	%r5,[%r7]+
	sub	%r9,1
	sub	%r4,%r5
	jrne	.Ldone
	cmp	%r9,0
	jrne	1b
.Lphase:
	ld.w	%r5,%r7
	and	%r5,3
	jreq	.Laligned
	test_hwcap	HWCAP_C33_ALIGN
	jreq	.Lbytes
	sub	%r7,%r5
	ld.w	%r9,[%r7]+
	cmp	%r5,2
	jreq	.Lby2
	jrugt	.Lby3

	/* The earlier word in r9 supplies the low bytes of the next
	 * group. Twelve bytes left guarantee both aligned loads from
	 * the second range are within bounds, including the carry. */
	.macro	group n,opcode
	.balign 4
.Lby\n:
	ld.w	%r11,[%r7]+
	ld.w	%r10,[%r6]+
	ld.w	%r13,[%r7]+
	.short	\opcode | 0xb9
	ld.w	%r12,[%r6]+
	cmp	%r9,%r10
	jrne	.Lfirst_shifted
	.short	\opcode | 0xdb
	ld.w	%r9,%r13
	cmp	%r11,%r12
	jrne	.Lsecond_shifted
	sub	%r8,8
	cmp	%r8,12
	jruge	.Lby\n
	jp	.Lshort
	.endm
	group	1,0x0400
	group	2,0x0600
	group	3,0x0700
.Lshort:
	sub	%r7,4
	add	%r7,%r5
	xjp	.Lbytes
.Lfirst_shifted:
	sub	%r6,4
	sub	%r7,4
.Lsecond_shifted:
	sub	%r7,4
	add	%r7,%r5
	jp	.Lmismatch
#else
	jp	.Lbytes
#endif
	.cfi_endproc
	.size memcmp,.-memcmp
