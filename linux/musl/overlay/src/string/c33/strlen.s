	.cfi_sections .debug_frame
	.text
	.global strlen
	.type strlen,@function
	.balign 4
strlen:
	.cfi_startproc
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
# Only read words after alignment, so even the load that contains
# the terminator stays on the current page.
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
	.cfi_endproc
	.size strlen,.-strlen
