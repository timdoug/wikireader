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
#ifndef __c33mmu__
/* Check both offsets at once on the aligned path. The extended core
 * loads and stores words at any address. */
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lunaligned
.Laligned:
#endif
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
#ifdef __c33mmu__
	jreq	.Lexact64
	ld.w	%r5,%r6
	xor	%r5,%r7
	and	%r5,15
	xjreq	.Lcopy_line
/* Different offsets need enough work to cover two source lines. */
	xcmp	%r8,128
	xjruge	.Lcopy_u
.Lscalar:
#endif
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
#ifndef __c33mmu__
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
#else
/* For 64 bytes a straight copy beats the line setup. */
.Lexact64:
	.rept	4
	copy_block
	.endr
	ret
#include "copy_line.h"
#endif
	.cfi_endproc
	.size memcpy,.-memcpy
	.size __c33_copy_forward,.-__c33_copy_forward
