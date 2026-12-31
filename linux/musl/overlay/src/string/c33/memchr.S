#ifdef __c33mmu__
#include "vector.h"
#endif
	.cfi_sections .debug_frame
	.text
	.global memchr
	.type memchr,@function
	.balign 4
memchr:
	.cfi_startproc
	ld.ub	%r7,%r7
	cmp	%r8,0
	jreq	.Lnone
	ld.w	%r4,%r6
#ifdef __c33mmu__
/* Aligned loads stay in the pages of the range. A match past the end
 * of the range is dropped by comparing with the end, which is clamped
 * to the top of the address space. */
	ld.w	%r5,%r6
	add	%r8,%r6
	jruge	1f
	ld.w	%r8,-1
1:	and	%r5,15
	sub	%r6,%r5
	vdup.b	2,7
	vld.q.inc 1,6
	vceq.b	1,1,2
	vmsk.b	4,1
	srl	%r4,%r5
	sll	%r4,%r5
	cmp	%r4,0
	jrne	3f
	.balign 4
2:	cmp	%r6,%r8
	jruge	.Lnone
	vld.q.inc 1,6
	vceq.b	1,1,2
	vmsk.b	4,1
	cmp	%r4,0
	jreq	2b
3:	ctz.w	%r4
	sub	%r6,16
	add	%r4,%r6
	cmp	%r4,%r8
	jruge	.Lnone
	ret
.Lnone:
	ld.w	%r4,0
	ret
#else
/* Below twelve bytes, skip alignment and the multiply. Otherwise
 * at least two complete words remain after the leading bytes. */
	cmp	%r8,12
	jrult	.Ltail
	ld.w	%r5,%r4
	and	%r5,3
	jreq	.Laligned
.Lhead:
	ld.ub	%r9,[%r4]+
	sub	%r8,1
	cmp	%r9,%r7
	jreq.d	.Lfound
	add	%r5,1
	cmp	%r5,4
	jrne	.Lhead
.Laligned:
	xld.w	%r9,0x01010101
	mlt.w	%r7,%r9
	xld.w	%r12,0x80808080
	ld.w	%r10,%alr
	.balign 4
.Lwords:
/* An equal byte becomes zero after XOR. Check for a high bit in
 * (x - 0x01010101) & ~x, then examine the hit word in byte order. */
	ld.w	%r5,[%r4]+
	sub	%r8,4
	xor	%r5,%r10
	not	%r11,%r5
	sub	%r5,%r9
	and	%r5,%r12
	and	%r5,%r11
	jrne.d	.Lmatch
	cmp	%r8,4
	jruge	.Lwords
	cmp	%r8,0
	jreq	.Lnone
.Ltail:
	ld.ub	%r5,[%r4]+
	cmp	%r5,%r7
	jreq.d	.Lfound
	sub	%r8,1
	jrne	.Ltail
.Lnone:
	ld.w	%r4,0
	ret
.Lmatch:
	sub	%r4,4
	ld.w	%r8,4
	jp	.Ltail
.Lfound:
	sub	%r4,1
	ret
#endif
	.cfi_endproc
	.size memchr,.-memchr
