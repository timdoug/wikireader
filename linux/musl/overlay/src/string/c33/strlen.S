#ifdef __c33mmu__
#include "vector.h"
#endif
	.cfi_sections .debug_frame
	.text
	.global strlen
	.type strlen,@function
	.balign 4
strlen:
	.cfi_startproc
#ifdef __c33mmu__
/* Aligned loads stay in the page of the string. */
	ld.w	%r5,%r6
	ld.w	%r4,%r6
	and	%r5,15
	sub	%r4,%r5
	vxor	0,0,0
	vld.q.inc 1,4
	vceq.b	1,1,0
	vmsk.b	7,1
	srl	%r7,%r5
	cmp	%r7,0
	jreq	1f
	ld.w	%r4,%r7
	ctz.w	%r4
	ret
	.balign 4
1:	vld.q.inc 1,4
	vceq.b	1,1,0
	vmsk.b	7,1
	cmp	%r7,0
	jreq	1b
	ctz.w	%r7
	sub	%r4,16
	sub	%r4,%r6
	add	%r4,%r7
	ret
#else
	ld.w	%r4,%r6
	ld.w	%r5,%r6
	and	%r5,3
	jreq	.Laligned
.Lhead:
	ld.ub	%r9,[%r4]+
	add	%r5,1
	cmp	%r9,0
	jreq.d	.Ldone
	cmp	%r5,4
	jrne	.Lhead
.Laligned:
/* Only read words after alignment, so even the load that contains
 * the terminator stays on the current page. */
	xld.w	%r7,0x01010101
	xld.w	%r8,0x80808080
	.balign 4
.Lwords:
	ld.w	%r9,[%r4]+
	not	%r10,%r9
	sub	%r9,%r7
	and	%r9,%r8
	and	%r9,%r10
	jreq	.Lwords
	sub	%r4,4
.Llast:
	ld.ub	%r5,[%r4]+
	cmp	%r5,0
	jrne	.Llast
.Ldone:
	sub	%r4,1
	sub	%r4,%r6
	ret
#endif
	.cfi_endproc
	.size strlen,.-strlen
