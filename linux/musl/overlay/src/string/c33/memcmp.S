/* Compare only bytes within the two ranges, even when the operands
 * have different alignments. Return the first unsigned byte difference. */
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
#ifndef __c33mmu__
	/* The extended core loads words at any address. */
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lunaligned
#endif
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

#ifndef __c33mmu__
.Lunaligned:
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
	jp	.Lbytes
#endif
	.cfi_endproc
	.size memcmp,.-memcmp
