#include "hwcap_asm.h"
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
/* Replicate the low byte with one multiply. For a zero fill we
 * only need to save the destination for the alignment check. */
	xand	%r7,255
	jreq.d	.Lblocks
	ld.w	%r10,%r6
	xld.w	%r9,0x01010101
	mlt.w	%r7,%r9
	ld.w	%r7,%alr
.Lblocks:
	xcmp	%r8,64
	jrult	.Lquad
	/* Avoid consulting the loader for a single block. */
	jreq	.Lexact

#ifdef __c33mmu__
	test_hwcap	HWCAP_C33_FILL
	jreq.d	.Lscalar
	and	%r10,15		/* delay slot, also sets Z for .Llines */
	jreq.d	.Llines
	ld.w	%r5,%r8
/* Peel up to three words. Count up from the negative distance
 * to the line boundary, leaving r10 zero on either path. */
	sub	%r10,16
	add	%r8,%r10
1:	ld.w	[%r6]+,%r7
	add	%r10,4
	jrne	1b
	jp.d	.Llines
	ld.w	%r5,%r8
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
	.balign 4
.Lexact:
	.rept 16
	ld.w	[%r6]+,%r7
	.endr
	ret
.Lalign:
/* The low two address bits are in r5. Peel one to three bytes. */
	sub	%r5,4
	add	%r8,%r5
1:	ld.b	[%r6]+,%r7
	add	%r5,1
	jrne	1b
	jp	.Laligned
#ifdef __c33mmu__
/* At least three aligned lines remain, even after the peel.
 * Leave the tail in r8. Each two-byte fill advances r6 by 16.
 * Start (-bulk_bytes / 8) & 62 bytes into the loop so that the
 * first pass leaves whole 512-byte groups. jpr.d is relative
 * to its own address, four bytes before .Lbulk. Its delay slot
 * turns r5 from the bulk length into the end pointer. */
.Llines:
	and	%r8,15
	sub	%r5,%r8
	sub	%r10,%r5
	xsrl	%r10,3
	xand	%r10,62
	add	%r10,4
	jpr.d	%r10
	add	%r5,%r6
.Lbulk:
	.rept 32
	.short	0xbf67		/* fill.w [%r6]+,%r7 */
	.endr
	cmp	%r6,%r5
	jrne	.Lbulk
	cmp	%r8,0
	jrne	.Lwords
	ret
#endif
	.cfi_endproc
	.size memset,.-memset
