	.cfi_sections .debug_frame
	.text
	.global memmove
	.hidden __c33_copy_forward
	.type memmove,@function
	.balign 4
memmove:
	.cfi_startproc
/* Only a destination inside the source and above it needs to go backwards. */
	ld.w	%r4,%r6
	ld.w	%r5,%r6
	sub	%r5,%r7
	jreq	.Ldone
	cmp	%r5,%r8
	jruge	.Lforward
	add	%r6,%r8
	add	%r7,%r8
	cmp	%r8,4
	jrult	.Lbytes
	ld.w	%r5,%r6
	and	%r5,3
	jrne	.Lalign
.Laligned:
	ld.w	%r5,%r7
	and	%r5,3
	jrne	.Lshift
/* Keep the tail in r8. Step back two blocks after each forward
 * transfer so the pointers land at the start of the preceding block. */
	ld.w	%r5,%r8
	and	%r8,15
	sub	%r5,%r8
	jreq	.Lwords
	sub	%r7,16
	sub	%r6,16
	xld.w	%r14,32
/* Load the whole group before any store, even for a one-word overlap. */
	.balign 4
1:	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r12,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r12
	sub	%r7,%r14
	sub	%r6,%r14
	sub	%r5,16
	jrne	1b
	add	%r7,16
	add	%r6,16
.Lwords:
	cmp	%r8,4
	jrult	.Lbytes
1:	sub	%r7,4
	ld.w	%r9,[%r7]
	sub	%r6,4
	ld.w	[%r6],%r9
	sub	%r8,4
	cmp	%r8,4
	jruge	1b
.Lbytes:
	cmp	%r8,0
	jreq	.Ldone
1:	sub	%r7,1
	ld.ub	%r9,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r9
	sub	%r8,1
	jrne	1b
.Ldone:
	ret
.Lalign:
	sub	%r7,1
	ld.ub	%r9,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r9
	sub	%r8,1
	sub	%r5,1
	jrne	.Lalign
	jp	.Laligned
.Lforward:
	xjp	__c33_copy_forward

/* The source ends partway through an aligned word. Keep that word
 * until the next lower word arrives, then merge their adjacent bytes.
 * Each aligned load touches the source range, even at a guard page. */
.Lshift:
	cmp	%r8,8
	jrult	.Lbytes
	sub	%r7,%r5
#define BACKWARD
#include "copy_shift.h"
	ld.w	%r11,%r5
	xsll	%r11,3
	xld.w	%r12,32
	sub	%r12,%r11
	ld.w	%r9,[%r7]
/* Move four words at a time. Read the complete group before overwriting
 * any source bytes. r9 carries the high word into the next lower group.
 * r4 can serve as a temporary because r6 - r8 is the return value. */
	cmp	%r8,16
	jrult	.Lshift_tail
	.balign 4
1:	sub	%r7,16
	sub	%r6,16
	ld.w	%r10,[%r7]+
	ld.w	%r13,[%r7]+
	ld.w	%r14,[%r7]+
	ld.w	%r5,[%r7]+
	sll	%r9,%r12
	ld.w	%r4,%r5
	srl	%r4,%r11
	or	%r9,%r4
	sll	%r5,%r12
	ld.w	%r4,%r14
	srl	%r4,%r11
	or	%r5,%r4
	sll	%r14,%r12
	ld.w	%r4,%r13
	srl	%r4,%r11
	or	%r14,%r4
	sll	%r13,%r12
	ld.w	%r4,%r10
	srl	%r4,%r11
	or	%r13,%r4
	ld.w	[%r6]+,%r13
	ld.w	[%r6]+,%r14
	ld.w	[%r6]+,%r5
	ld.w	[%r6]+,%r9
	ld.w	%r9,%r10
	sub	%r7,16
	sub	%r6,16
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
	ld.w	%r4,%r6
	sub	%r4,%r8
.Lshift_tail:
	cmp	%r8,4
	jrult	2f
1:	sub	%r7,4
	ld.w	%r10,[%r7]
	sll	%r9,%r12
	ld.w	%r13,%r10
	srl	%r13,%r11
	or	%r9,%r13
	sub	%r6,4
	ld.w	[%r6],%r9
	ld.w	%r9,%r10
	sub	%r8,4
	cmp	%r8,4
	jruge	1b
2:	ld.w	%r5,%r11
	xsrl	%r5,3
	add	%r7,%r5
	xjp	.Lbytes
	.cfi_endproc
	.size memmove,.-memmove
