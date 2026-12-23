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
/* Skip replication for zero fills. */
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
	jrult	.Lquad
	/* Avoid consulting the loader for a single block. */
	jreq	.Lexact

#ifdef __c33mmu__
#include <bits/hwcap.h>
	.hidden __hwcap
/* An older core and the early loader both see a clear feature bit. */
	.balign 4
	jp.d	1f
	ld.w	%r12,%pc
	.long	__hwcap-.
1:	ld.w	%r14,[%r12]
	add	%r12,%r14
	ld.w	%r12,[%r12]
	and	%r12,HWCAP_C33_FILL
	jreq	.Lscalar

/* The destination is word aligned. Peel up to three words. */
	ld.w	%r10,%r6
	and	%r10,15
	jreq	.Llines
1:	ld.w	[%r6]+,%r7
	sub	%r8,4
	add	%r10,4
	cmp	%r10,16
	jrne	1b
	xcmp	%r8,64
	jrult	.Lline_tail
.Llines:
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	add	%r5,%r6
	.balign 4
1:
	.rept 4
	.short	0xbf67		/* fill.w [%r6]+,%r7 */
	.endr
	cmp	%r6,%r5
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone
.Lline_tail:
	cmp	%r8,16
	jrult	.Lwords
1:	.short	0xbf67
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
	jp	.Lwords
#endif
.Lscalar:
/* Keep the tail in r8 and the end of the bulk transfer in r5. */
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	add	%r5,%r6
	.balign 4
1:
	.rept 16
	ld.w	[%r6]+,%r7
	.endr
	cmp	%r6,%r5
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone
.Lquad:
	cmp	%r8,16
	jrult	.Lwords
1:	.rept 4
	ld.w	[%r6]+,%r7
	.endr
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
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
.Lexact:
	.rept 16
	ld.w	[%r6]+,%r7
	.endr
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
