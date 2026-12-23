	.cfi_sections .debug_frame
	.text
	.global memmove
	.hidden __c33_copy_forward
	.type memmove,@function
	.balign 4
memmove:
	.cfi_startproc
# Only a destination inside the source and above it needs to go backwards.
	ld.w	%r4,%r6
	ld.w	%r5,%r6
	sub	%r5,%r7
	jreq	.Ldone
	cmp	%r5,%r8
	jruge	.Lforward
	add	%r6,%r8
	add	%r7,%r8
	and	%r5,3
	jrne	.Lbytes
	cmp	%r8,4
	jrult	.Lbytes
	ld.w	%r5,%r6
	and	%r5,3
	jrne	.Lalign
.Laligned:
	cmp	%r8,16
	jrult	.Lwords
# Load the whole group before any store, even for a one-word overlap.
	.balign 4
1:	sub	%r7,16
	sub	%r6,16
	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r12,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r12
	sub	%r7,16
	sub	%r6,16
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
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
	.cfi_endproc
	.size memmove,.-memmove
