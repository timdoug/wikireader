/* Called inline with r6 word-aligned, r7 unchanged and the source
 * byte offset in r5. Short copies use shifts. */
#ifdef __c33mmu__
	xcmp	%r8,64
	xjrult	.Lbaseline
/* A word-aligned destination can still need up to twelve
 * individual bytes before the first full line. */
	xcmp	%r8,128
	jruge	1f
	ld.w	%r9,%r6
	and	%r9,15
	jrne	.Lmerge
1:	xjp	.Lcopy_u
.Lmerge:
	sub	%r7,%r5

	ld.w	%r12,%r8
	and	%r8,15
	sub	%r12,%r8
#ifdef BACKWARD
	ld.w	%r10,[%r7]
	xld.w	%r14,32
	sub	%r7,16
	sub	%r6,16
#else
	ld.w	%r10,[%r7]+
#endif
	cmp	%r5,2
	jreq	.Lby2
	jrugt	.Lby3

/* Read five adjacent words with one carried between iterations. Keep
 * the next carry intact before storing any potentially overlapping
 * bytes. The backward loop reconstructs the return value from r6. */
	.macro transfer n
	.balign 4
.Lby\n:
#ifdef BACKWARD
	ld.w	%r5,%r10
	ld.w	%r10,[%r7]+
	ld.w	%r9,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r13,[%r7]+
	ld.w	%r4,%r10
#else
	ld.w	%r9,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r13,[%r7]+
	ld.w	%r5,[%r7]+
#endif
	align\n	%r10,%r9
	align\n	%r9,%r11
	align\n	%r11,%r13
	align\n	%r13,%r5
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r13
#ifdef BACKWARD
	sub	%r7,%r14
	sub	%r6,%r14
	sub	%r12,16
	jrne.d	.Lby\n
	ld.w	%r10,%r4
	add	%r7,16+\n
	add	%r6,16
	ld.w	%r4,%r6
	sub	%r4,%r8
#else
	sub	%r12,16
	jrne.d	.Lby\n
	ld.w	%r10,%r5
	sub	%r7,4-\n
#endif
	xjp	.Lbytes
	.endm
	transfer 1
	transfer 2
	transfer 3
.Lbaseline:
#endif
	sub	%r7,%r5
