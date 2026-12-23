/* copy.w and copyu.w both use [%r10]+,%r6. Keep the encodings here
 * so older assemblers can build the runtime feature dispatch. */
	.macro	copy_line opcode
	.short	\opcode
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

	.macro	align_words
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
	.endm

/* Move four bytes at a time in the unaligned prefix and tail.
 * Read the whole group before writing an overlapping destination. */
	.macro	copy_bytes
#ifdef BACKWARD
	sub	%r7,4
	sub	%r6,4
#endif
	ld.ub	%r9,[%r7]+
	ld.ub	%r10,[%r7]+
	ld.ub	%r11,[%r7]+
	ld.ub	%r12,[%r7]+
	ld.b	[%r6]+,%r9
	ld.b	[%r6]+,%r10
	ld.b	[%r6]+,%r11
	ld.b	[%r6]+,%r12
	sub	%r8,4
#ifdef BACKWARD
	sub	%r7,4
	sub	%r6,4
#endif
	.endm

/* Enter with word-aligned pointers at the same offset modulo 16,
 * and at least 64 bytes left. Peel up to three words to line up
 * both ends. Keep older cores on the ordinary word loop. */
.Ltry_line:
	test_hwcap	HWCAP_C33_COPY
	xjreq	.Lscalar
	ld.w	%r5,%r6
	and	%r5,15
	jreq	.Llines
	align_words
.Llines:
	copy_lines 0xbfa6, .Lwords

/* Word-aligned destination, at least 64 bytes, different line
 * offsets. A copyu.w reads both source fragments before storing. */
.Ltry_u:
	test_hwcap	HWCAP_C33_COPYU
	jrne	1f
/* From the word loop r5 is the XOR of the low nibbles. From
 * the shift loop it is the source byte offset. */
	and	%r5,3
	xjreq	.Lscalar
	xjp	.Lalign_compat
1:	ld.w	%r5,%r6
	and	%r5,15
	jreq	.Lu_lines
	ld.w	%r9,%r7
	and	%r9,3
	jrne	.Lu_bytes
	align_words
	jp	.Lu_lines
.Lu_bytes:
1:	copy_bytes
#ifdef BACKWARD
	sub	%r5,4
#else
	add	%r5,4
	cmp	%r5,16
#endif
	jrne	1b
.Lu_lines:
	copy_lines 0x03a6, .Lu_tail
.Lu_tail:
	and	%r10,3
	xjreq	.Lwords
	cmp	%r8,4
	xjrult	.Lbytes
1:	copy_bytes
	cmp	%r8,4
	jruge	1b
	xjp	.Lbytes
