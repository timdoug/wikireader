	.cfi_sections .debug_frame
	.text
	.global memset
	.type memset,@function
	.balign 4
memset:
	.cfi_startproc
	ld.w	%r4,%r6
	cmp	%r8,4
	jrult	.Lbytes
	ld.w	%r5,%r6
	and	%r5,3
	jrne	.Lalign
.Laligned:
# Skip replication for zero fills.
	xand	%r7,255
	jreq	.Lblocks
	ld.w	%r9,%r7
	xsll	%r9,8
	or	%r7,%r9
	ld.w	%r9,%r7
	xsll	%r9,16
	or	%r7,%r9
.Lblocks:
	xcmp	%r8,64
	jrult	.Lwords
# Keep the tail in r8 and count the bulk transfer down to zero.
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	xld.w	%r14,64
	.balign 4
1:
	.rept 16
	ld.w	[%r6]+,%r7
	.endr
	sub	%r5,%r14
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone
.Lwords:
	cmp	%r8,4
	jrult	.Lbytes
1:	ld.w	[%r6]+,%r7
	sub	%r8,4
	cmp	%r8,4
	jruge	1b
.Lbytes:
	cmp	%r8,0
	jreq	.Ldone
1:	ld.b	[%r6]+,%r7
	sub	%r8,1
	jrne	1b
.Ldone:
	ret
.Lalign:
	ld.b	[%r6]+,%r7
	sub	%r8,1
	add	%r5,1
	cmp	%r5,4
	jrne	.Lalign
	jp	.Laligned
	.cfi_endproc
	.size memset,.-memset
