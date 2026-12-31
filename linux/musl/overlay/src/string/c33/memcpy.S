/* Forward copy, also used by memmove when the destination is lower.
 * Keep r4 (the result) and the callee-saved registers out of the loop. */
	.cfi_sections .debug_frame
	.text
	.global memcpy
	.global __c33_copy_forward
	.hidden __c33_copy_forward
	.type memcpy,@function
	.type __c33_copy_forward,@function
	.balign 4
memcpy:
__c33_copy_forward:
	.cfi_startproc
	ld.w	%r4,%r6
#ifdef __c33mmu__
/* Up to 64 bytes are read whole before the first store, so memmove
 * comes here with any overlap. Two accesses that overlap cover each
 * range of lengths. The line copies leave their last bytes to it. */
.Lwords:
	cmp	%r8,16
	jrugt	.Lover16
	cmp	%r8,8
	jrult	.Lunder8
	vld.d	%v0,[%r7]
	add	%r7,%r8
	vld.d	%v1,[%r7+-8]
	vst.d	[%r6],%v0
	add	%r6,%r8
	vst.d	[%r6+-8],%v1
	ret
.Lover16:
	xcmp	%r8,32
	jrugt	.Lover32
	vld.q	%v0,[%r7]
	add	%r7,%r8
	vld.q	%v1,[%r7+-16]
	vst.q	[%r6],%v0
	add	%r6,%r8
	vst.q	[%r6+-16],%v1
	ret
.Lunder8:
	cmp	%r8,4
	jrult	.Lunder4
	ld.w	%r9,[%r7]
	sub	%r8,4
	add	%r7,%r8
	ld.w	%r10,[%r7]
	ld.w	[%r6],%r9
	add	%r6,%r8
	ld.w	[%r6],%r10
	ret
.Lunder4:
	cmp	%r8,2
	jrult	1f
	ld.uh	%r9,[%r7]
	sub	%r8,2
	add	%r7,%r8
	ld.uh	%r10,[%r7]
	ld.h	[%r6],%r9
	add	%r6,%r8
	ld.h	[%r6],%r10
	ret
1:	cmp	%r8,0
	jreq	1f
	ld.ub	%r9,[%r7]
	ld.b	[%r6],%r9
1:	ret
.Lover32:
	xcmp	%r8,64
	jrugt	.Lover64
	vld.q	%v0,[%r7]
	vld.q	%v1,[%r7+16]
	add	%r7,%r8
	vld.q	%v2,[%r7+-32]
	vld.q	%v3,[%r7+-16]
	vst.q	[%r6],%v0
	vst.q	[%r6+16],%v1
	add	%r6,%r8
	vst.q	[%r6+-32],%v2
	vst.q	[%r6+-16],%v3
	ret
.Lover64:
	ld.w	%r5,%r6
	xor	%r5,%r7
	and	%r5,15
	xjreq	.Lcopy_line
/* Different offsets need enough work to cover two source lines. */
	xcmp	%r8,128
	xjruge	.Lcopy_u
/* Read the last 32 bytes before a store can reach them. */
	ld.w	%r5,%r7
	add	%r5,%r8
	vld.q	%v2,[%r5+-32]
	vld.q	%v3,[%r5+-16]
	ld.w	%r5,%r6
	add	%r5,%r8
	sub	%r8,1
	xand	%r8,-32
	add	%r8,%r6
1:	vld.q	%v0,[%r7]+16
	vld.q	%v1,[%r7]+16
	vst.q	[%r6]+16,%v0
	vst.q	[%r6]+16,%v1
	cmp	%r6,%r8
	jrne	1b
	vst.q	[%r5+-32],%v2
	vst.q	[%r5+-16],%v3
	ret
#include "copy_line.h"
#else
/* Check both offsets at once on the aligned path. */
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lunaligned
.Laligned:
	cmp	%r8,16
	jrne	.Lother
	.macro	copy_block
	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r12,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r12
	.endm
/* A single 16-byte copy falls through without starting a loop. */
	copy_block
	ret
.Lother:
	jrult	.Lwords
/* Amortize the loop branch over a whole 64-byte cache line. */
	xcmp	%r8,64
	jrult	.Lsmall
/* Keep the tail in r8 and the source limit in r5. */
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	add	%r5,%r7
	.balign 4
1:
	.rept	4
	copy_block
	.endr
	cmp	%r7,%r5
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone
.Lsmall:
	cmp	%r8,16
	jrult	.Lwords
1:	copy_block
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
.Lwords:
	cmp	%r8,4
	jrult	.Lbytes
1:	ld.w	%r9,[%r7]+
	sub	%r8,4
	ld.w	[%r6]+,%r9
	cmp	%r8,4
	jruge	1b
.Lbytes:
	cmp	%r8,0
	jreq	.Ldone
1:	ld.ub	%r9,[%r7]+
	sub	%r8,1
	ld.b	[%r6]+,%r9
	jrne	1b
.Ldone:
	ret
.Lunaligned:
	cmp	%r8,4
	jrult	.Lbytes
	ld.w	%r5,%r6
	and	%r5,3
	jreq	.Lsource
.Lalign:
	ld.ub	%r9,[%r7]+
	sub	%r8,1
	ld.b	[%r6]+,%r9
	add	%r5,1
	cmp	%r5,4
	jrne	.Lalign
.Lsource:
	ld.w	%r5,%r7
	and	%r5,3
	xjreq	.Laligned

/* Different word offsets. The two source words enclosing the next
 * four bytes are aligned, even at a page boundary. Carry the second
 * word into the next iteration in r9. */
.Lshift:
	cmp	%r8,8
	jrult	.Lbytes
	sub	%r7,%r5
	ld.w	%r11,%r5
	xsll	%r11,3
	xld.w	%r12,32
	sub	%r12,%r11
	ld.w	%r9,[%r7]+
/* Load all four words before the first store. Even a miss on the
 * next source line then leaves all four stores close enough together
 * for the write buffer to combine them on a line-aligned destination. */
	cmp	%r8,16
	jrult	.Lshift_tail
	.balign 4
1:	ld.w	%r10,[%r7]+
	srl	%r9,%r11
	ld.w	%r5,%r10
	sll	%r5,%r12
	or	%r9,%r5
	ld.w	%r13,[%r7]+
	srl	%r10,%r11
	ld.w	%r5,%r13
	sll	%r5,%r12
	or	%r10,%r5
	ld.w	%r14,[%r7]+
	srl	%r13,%r11
	ld.w	%r5,%r14
	sll	%r5,%r12
	or	%r13,%r5
	ld.w	%r5,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r13
	srl	%r14,%r11
	ld.w	%r9,%r5
	sll	%r5,%r12
	or	%r14,%r5
	ld.w	[%r6]+,%r14
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
.Lshift_tail:
	cmp	%r8,4
	jrult	2f
1:	ld.w	%r10,[%r7]+
	srl	%r9,%r11
	ld.w	%r5,%r10
	sll	%r5,%r12
	or	%r9,%r5
	ld.w	[%r6]+,%r9
	ld.w	%r9,%r10
	sub	%r8,4
	cmp	%r8,4
	jruge	1b
2:	sub	%r7,4
	xsrl	%r11,3
	add	%r7,%r11
	xjp	.Lbytes
#endif
	.cfi_endproc
	.size memcpy,.-memcpy
	.size __c33_copy_forward,.-__c33_copy_forward
