# Forward copy, also used by memmove when the destination is lower.
# Keep r4 (the result) and the callee-saved registers out of the loop.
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
# Check both offsets at once on the aligned path.
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lunaligned
.Laligned:
	cmp	%r8,16
	jrult	.Lwords
	jrugt	.Llarge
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
# A single 16-byte copy falls through without starting a loop.
	copy_block
	ret
.Llarge:
# Amortize the loop branch over a whole 64-byte cache line.
	xcmp	%r8,64
	jrult	.Lsmall
# Keep the tail in r8 and count the bulk transfer down to zero.
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	xld.w	%r14,64
	.balign 4
1:
	.rept	4
	copy_block
	.endr
	sub	%r5,%r14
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
	jreq	.Laligned

# Different word offsets. The two source words enclosing the next
# four bytes are aligned, even at a page boundary. Carry the second
# word into the next iteration, alternating r9 and r10.
.Lshift:
	cmp	%r8,8
	jrult	.Lbytes
	sub	%r7,%r5
	ld.w	%r11,%r5
	xsll	%r11,3
	xld.w	%r12,32
	sub	%r12,%r11
	ld.w	%r9,[%r7]+
# r14 is the destination limit for whole pairs. Start halfway
# through the loop when there is an odd number of pairs.
	ld.w	%r14,%r8
	and	%r8,7
	sub	%r14,%r8
	ld.w	%r10,%r14
	add	%r14,%r6
	and	%r10,8
	jrne	2f
	.macro	copy_pair
	ld.w	%r10,[%r7]+
	srl	%r9,%r11
	ld.w	%r13,%r10
	sll	%r13,%r12
	or	%r9,%r13
	ld.w	[%r6]+,%r9
	ld.w	%r9,[%r7]+
	srl	%r10,%r11
	ld.w	%r13,%r9
	sll	%r13,%r12
	or	%r10,%r13
	ld.w	[%r6]+,%r10
	.endm
	.balign 4
1:	copy_pair
2:	copy_pair
	cmp	%r6,%r14
	jrne	1b
	sub	%r7,4
	add	%r7,%r5
	jp	.Lbytes
	.cfi_endproc
	.size memcpy,.-memcpy
	.size __c33_copy_forward,.-__c33_copy_forward
