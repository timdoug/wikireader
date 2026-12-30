/* copy.w and copyu.w both use [%r10]+,%r6. */
	.macro	copy_line opcode
	\opcode	[%r10]+,%r6
#ifdef BACKWARD
	sub	%r10,%r14
#endif
	.endm

	.macro	copy_lines opcode, tail
/* r10 walks the source, r6 holds the fixed destination displacement.
 * Each opcode transfers a complete line before advancing r10 by 16. Work
 * back from the end for a higher, overlapping destination. */
	ld.w	%r10,%r7
	sub	%r6,%r7
#ifdef BACKWARD
	sub	%r10,16
	xld.w	%r14,32
#endif

/* Use r7 as the loop limit. Keep the remaining count in r8 for
 * groups of four, single lines and the scalar tail. */
	xcmp	%r8,256
	jrult	.Lleft\@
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
	copy_line \opcode
	.endr
	cmp	%r10,%r7
	jrne	1b
	cmp	%r8,0
	jreq	.Ldone\@
.Lleft\@:
	xcmp	%r8,64
	jrult	3f
1:	.rept	4
	copy_line \opcode
	.endr
	xsub	%r8,64
	jreq	.Ldone\@
	xcmp	%r8,64
	jruge	1b
3:	cmp	%r8,16
	jrult	2f
1:	copy_line \opcode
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
	xjp	\tail
.Ldone\@:
	ret
	.endm

/* Move bytes up to a word boundary of the destination and then words
 * up to a line boundary. The source can have any address. */
	.macro	align_line
	ld.w	%r5,%r6
	and	%r5,15
	jreq	3f
	ld.w	%r9,%r5
	and	%r9,3
	jreq	2f
#ifdef BACKWARD
1:	sub	%r7,1
	ld.ub	%r10,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r10
	sub	%r8,1
	sub	%r5,1
	sub	%r9,1
	jrne	1b
	cmp	%r5,0
	jreq	3f
2:	sub	%r7,4
	ld.w	%r9,[%r7]
	sub	%r6,4
	ld.w	[%r6],%r9
	sub	%r8,4
	sub	%r5,4
	jrne	2b
#else
1:	ld.ub	%r10,[%r7]+
	sub	%r8,1
	ld.b	[%r6]+,%r10
	add	%r5,1
	add	%r9,1
	cmp	%r9,4
	jrne	1b
	cmp	%r5,16
	jreq	3f
2:	ld.w	%r9,[%r7]+
	sub	%r8,4
	ld.w	[%r6]+,%r9
	add	%r5,4
	cmp	%r5,16
	jrne	2b
#endif
3:
	.endm

/* Enter with pointers at the same offset modulo 16 and at least 64
 * bytes left. */
.Lcopy_line:
	align_line
	copy_lines copy.w, .Lwords

/* At least 128 bytes with different line offsets. A copyu.w reads both
 * source fragments before storing. */
.Lcopy_u:
	align_line
	copy_lines copyu.w, .Lwords
