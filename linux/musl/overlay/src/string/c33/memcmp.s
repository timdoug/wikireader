	.cfi_sections .debug_frame
	.text
	.global memcmp
	.type memcmp,@function
	.balign 4
memcmp:
	.cfi_startproc
	ld.w	%r4,0
	cmp	%r8,0
	jreq	.Ldone
	ld.w	%r5,%r6
	or	%r5,%r7
	and	%r5,3
	jrne	.Lbytes
	cmp	%r8,4
	jrult	.Lbytes
# Compare aligned words up to the last complete word. Only bytes
# within the requested ranges are loaded.
	.balign 4
.Lwords:
	ld.w	%r9,[%r6]+
	ld.w	%r10,[%r7]+
	sub	%r8,4
	cmp	%r9,%r10
	jrne	.Lmismatch
	cmp	%r8,4
	jruge	.Lwords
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
.Lmismatch:
# C33 words are little-endian. Inspect this word in address order.
	sub	%r6,4
	sub	%r7,4
	ld.w	%r8,4
	jp	.Lbytes
	.cfi_endproc
	.size memcmp,.-memcmp
