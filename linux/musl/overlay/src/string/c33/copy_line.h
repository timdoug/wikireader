/* Enter with word-aligned pointers at the same offset modulo 16,
 * and at least 64 bytes left. Peel up to three words to line up
 * both ends. Keep older cores on the ordinary word loop. */
.Ltry_line:
	test_hwcap	HWCAP_C33_COPY
	jreq	.Lscalar
	ld.w	%r5,%r6
	and	%r5,15
	jreq	.Llines
#ifdef BACKWARD
1:	sub	%r7,4
	ld.w	%r9,[%r7]
	sub	%r6,4
	ld.w	[%r6],%r9
	sub	%r8,4
	sub	%r5,4
	jrne	1b
#else
1:	ld.w	%r9,[%r7]+
	sub	%r8,4
	ld.w	[%r6]+,%r9
	add	%r5,4
	cmp	%r5,16
	jrne	1b
#endif
.Llines:
/* r10 walks the source, r6 holds the fixed destination displacement.
 * copy.w transfers a complete line before advancing r10 by 16. Work
 * back from the end for a higher, overlapping destination. */
	ld.w	%r10,%r7
	sub	%r6,%r7
#ifdef BACKWARD
	sub	%r10,16
	xld.w	%r14,32
#endif
	.macro	copy_line
	.short	0xbfa6		/* copy.w [%r10]+,%r6 */
#ifdef BACKWARD
	sub	%r10,%r14
#endif
	.endm

/* Use r7 as the loop limit. Keep the remaining count in r8 for
 * groups of four, single lines and the scalar tail. */
	xcmp	%r8,256
	jrult	.Llines_left
	ld.w	%r5,%r8
	xand	%r8,255
	sub	%r5,%r8
#ifdef BACKWARD
	sub	%r7,%r5
	sub	%r7,16
#else
	add	%r7,%r5
#endif

	.balign 4
1:	.rept	16
	copy_line
	.endr
	cmp	%r10,%r7
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone
.Llines_left:
	xcmp	%r8,64
	jrult	3f
1:	.rept	4
	copy_line
	.endr
	xsub	%r8,64
	jreq	.Ldone
	xcmp	%r8,64
	jruge	1b
3:	cmp	%r8,16
	jrult	2f
1:	copy_line
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
2:
/* Resume the scalar loop at the unconsumed bytes. */
#ifdef BACKWARD
	add	%r10,16
#endif
	ld.w	%r7,%r10
	add	%r6,%r7
	jp	.Lwords
