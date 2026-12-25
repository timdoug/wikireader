/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User copies on the extended core. A resolved page fault restarts the
 * instruction including its postincrement. An exception-table fixup runs
 * only on an unresolved fault, with the registers unchanged.
 */
#include <linux/linkage.h>
#include <asm/c33-mmu.h>

	.text
	.macro USER fixup, op, dst, src
99:	\op	\dst,\src
	.pushsection __ex_table,"a"
	.balign	4
	.long	99b,\fixup
	.popsection
	.endm

	.macro COPY16
	USER	.Lretry, ld.w, %r9,[%r7]+
	USER	.Lretry, ld.w, %r10,[%r7]+
	USER	.Lretry, ld.w, %r11,[%r7]+
	USER	.Lretry, ld.w, %r12,[%r7]+
	USER	.Lretry, ld.w, [%r6]+,%r9
	USER	.Lretry, ld.w, [%r6]+,%r10
	USER	.Lretry, ld.w, [%r6]+,%r11
	USER	.Lretry, ld.w, [%r6]+,%r12
	.endm

/* unsigned long __c33_copy_user(void *to, const void *from, unsigned long n) */
SYM_FUNC_START(__c33_copy_user)
	ld.w	%r4,%r8
	ld.w	%r9,%r6
	or	%r9,%r7
	and	%r9,15
	jreq	.Lcopy_both
	xcmp	%r4,64
	jrult	.Lcopy_test_word
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_COPYU
	xjrne	.Lcopy_any
.Lcopy_test_word:
	and	%r9,3
	xjrne	.Lcopy_unaligned
.Lcopy_both:
	cmp	%r4,4
	xjrult	.Lcopy_bytes
.Lcopy_aligned:
/* Keep the destination limit in %r4 and the source displacement in %r5.
 * The postincrement of %r6 counts exactly the bytes committed so far. */
	add	%r4,%r6
	ld.w	%r5,%r7
	sub	%r5,%r6
	xsrl	%r8,6
	cmp	%r8,0
	jreq	.Lcopy_tail
	ld.w	%r9,%r6
	or	%r9,%r7
	and	%r9,15
	jrne	.Lcopy_bulk
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_COPY
	jreq	.Lcopy_bulk
/* %r4 is the byte limit and %r6 is line aligned. Form
 * -bulk in %r8 and the end of the source lines in %r9.
 * The delay slot changes %r6 into the fixed displacement. */
	.macro	USER_LINES op, fixup
	ld.w	%r10,%r7
	ld.w	%r8,%r4
	and	%r8,15
	add	%r8,%r6
	sub	%r8,%r4
	ld.w	%r9,%r7
	sub	%r9,%r8
	c33_line_entry %r8, sub, %r6, %r7
1:	.rept	32
	USER	\fixup, \op, 10, 6
	.endr
	cmp	%r10,%r9
	jrne	1b
	.endm
	USER_LINES c33_copy, .Lline_fault
	ld.w	%r7,%r10
	add	%r6,%r10
	jp	.Lcopy_tail
/* Both addresses are line aligned. A fault can only stop a copy at
 * the first byte of a line. %r10 still names that line and %r6 holds
 * the displacement, so the uncopied count is exact. */
.Lline_fault:
	add	%r6,%r10
	sub	%r4,%r6
	ret
	.balign	4
.Lcopy_bulk:
	.rept 4
	COPY16
	.endr
	sub	%r8,1
	jrne	.Lcopy_bulk
.Lcopy_tail:
	ld.w	%r8,%r4
	sub	%r8,%r6
	cmp	%r8,16
	jrult	.Lcopy_words
.Lcopy_block:
	COPY16
	sub	%r8,16
	cmp	%r8,16
	jruge	.Lcopy_block
.Lcopy_words:
	cmp	%r8,4
	jrult	.Lcopy_rest
	USER	.Lretry, ld.w, %r9,[%r7]+
	USER	.Lretry, ld.w, [%r6]+,%r9
	sub	%r8,4
	jp	.Lcopy_words
/* Rewind any speculative loads and copy up to the first inaccessible
 * byte. A load can fault with earlier words still in registers. */
.Lretry:
	ld.w	%r7,%r6
	add	%r7,%r5
.Lcopy_rest:
	sub	%r4,%r6
.Lcopy_bytes:
	cmp	%r4,0
	jreq	.Lcopy_done
.Lcopy_byte:
	USER	.Lcopy_done, ld.ub, %r9,[%r7]+
	USER	.Lcopy_done, ld.b, [%r6]+,%r9
	sub	%r4,1
	jrne	.Lcopy_byte
.Lcopy_done:
	ret

/* Align the destination. If the source is then aligned too, reuse
 * the ordinary word path. Leave small transfers to the byte loop. */
.Lcopy_unaligned:
	cmp	%r4,27
	jrult	.Lcopy_bytes
	ld.w	%r9,%r6
	and	%r9,3
	jreq	.Lcopy_source
.Lcopy_align:
	USER	.Lcopy_done, ld.ub, %r10,[%r7]+
	USER	.Lcopy_done, ld.b, [%r6]+,%r10
	sub	%r4,1
	add	%r9,1
	cmp	%r9,4
	jrne	.Lcopy_align
.Lcopy_source:
	ld.w	%r8,%r4
	ld.w	%r9,%r7
	and	%r9,3
	xjreq	.Lcopy_aligned

/* Different offsets. Peel four more bytes so rounding the source down
 * can't read before the requested range. The initial 27 bytes cover at
 * most three alignment bytes, this peel, and five aligned word loads.
 * Preserve the original displacement in %r5 for the byte fixup. */
	.rept 4
	USER	.Lcopy_done, ld.ub, %r10,[%r7]+
	USER	.Lcopy_done, ld.b, [%r6]+,%r10
	sub	%r4,1
	.endr
	ld.w	%r5,%r7
	sub	%r5,%r6
	sub	%r7,%r9
/* Require at least 20 bytes left for a batch. Even the last aligned
 * load then stays inside the range. %r4 holds the biased limit. */
	add	%r4,%r6
	sub	%r4,19
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_ALIGN
	jreq	.Lshifts
	USER	.Lshift_rest, ld.w, %r10,[%r7]+
	cmp	%r9,2
	jreq	.Lby2
	jrugt	.Lby3

/* align1..3 merge the low word with the next word in an odd register.
 * Preserve %r5 for the fixup. As in the shift loop, issue all four
 * reads before the first store, keeping the new carry in %r9. */
	.macro	ALIGNED_BATCH offset, opcode
	.balign	4
.Lby\offset:
	USER	.Lshift_rest, ld.w, %r9,[%r7]+
	USER	.Lshift_rest, ld.w, %r11,[%r7]+
	USER	.Lshift_rest, ld.w, %r13,[%r7]+
	.short	\opcode | 0x9a	/* alignN %r10,%r9 */
	ld.w	%r8,%r9
	USER	.Lshift_rest, ld.w, %r9,[%r7]+
	.short	\opcode | 0xb8	/* alignN %r8,%r11 */
	.short	\opcode | 0xdb	/* alignN %r11,%r13 */
	.short	\opcode | 0x9d	/* alignN %r13,%r9 */
	USER	.Lshift_rest, ld.w, [%r6]+,%r10
	USER	.Lshift_rest, ld.w, [%r6]+,%r8
	USER	.Lshift_rest, ld.w, [%r6]+,%r11
	USER	.Lshift_rest, ld.w, [%r6]+,%r13
	cmp	%r6,%r4
	jrult.d	.Lby\offset
	ld.w	%r10,%r9
	jp	.Lshift_rest
	.endm
	ALIGNED_BATCH 1, 0x0400
	ALIGNED_BATCH 2, 0x0600
	ALIGNED_BATCH 3, 0x0700
.Lshifts:
	ld.w	%r11,%r9
	xsll	%r11,3
	xld.w	%r12,32
	sub	%r12,%r11
	USER	.Lshift_rest, ld.w, %r9,[%r7]+
	.balign	4
.Lshift:
	USER	.Lshift_rest, ld.w, %r10,[%r7]+
	srl	%r9,%r11
	ld.w	%r8,%r10
	sll	%r8,%r12
	or	%r9,%r8
	USER	.Lshift_rest, ld.w, %r13,[%r7]+
	srl	%r10,%r11
	ld.w	%r8,%r13
	sll	%r8,%r12
	or	%r10,%r8
	USER	.Lshift_rest, ld.w, %r14,[%r7]+
	srl	%r13,%r11
	ld.w	%r8,%r14
	sll	%r8,%r12
	or	%r13,%r8
	USER	.Lshift_rest, ld.w, %r8,[%r7]+
	USER	.Lshift_rest, ld.w, [%r6]+,%r9
	USER	.Lshift_rest, ld.w, [%r6]+,%r10
	USER	.Lshift_rest, ld.w, [%r6]+,%r13
	srl	%r14,%r11
	ld.w	%r9,%r8
	sll	%r8,%r12
	or	%r14,%r8
	USER	.Lshift_rest, ld.w, [%r6]+,%r14
	cmp	%r6,%r4
	jrult	.Lshift
.Lshift_rest:
	add	%r4,19
	xjp	.Lretry

/* Align only the destination. A copyu.w can gather bytes from two
 * different pages, including when the user pointer is the source. */
.Lcopy_any:
	ld.w	%r9,%r6
	and	%r9,15
	jreq	2f
1:	USER	.Lcopy_done, ld.ub, %r10,[%r7]+
	USER	.Lcopy_done, ld.b, [%r6]+,%r10
	sub	%r4,1
	add	%r9,1
	cmp	%r9,16
	jrne	1b
2:	add	%r4,%r6
	USER_LINES c33_copyu, .Lany_rest
/* The source base advances only for complete lines. If the second
 * page was inaccessible, retry from the first byte of this line so
 * the caller gets the whole accessible prefix and an exact residual. */
.Lany_rest:
	ld.w	%r7,%r10
	add	%r6,%r10
	xjp	.Lcopy_rest
SYM_FUNC_END(__c33_copy_user)

/* unsigned long __c33_clear_user(void __user *to, unsigned long n) */
SYM_FUNC_START(__c33_clear_user)
	ld.w	%r4,%r7
	ld.w	%r9,0
	cmp	%r4,4
	jrult	.Lclear_bytes
	ld.w	%r10,%r6
	and	%r10,3
	jreq	.Lclear_aligned
.Lclear_align:
	USER	.Lclear_done, ld.b, [%r6]+,%r9
	sub	%r4,1
	add	%r10,1
	cmp	%r10,4
	jrne	.Lclear_align
.Lclear_aligned:
	ld.w	%r7,%r4
	add	%r4,%r6
	xsrl	%r7,6
	cmp	%r7,0
	jreq	.Lclear_tail
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_FILL
	jreq	.Lclear_bulk
	ld.w	%r10,%r6
	and	%r10,15
	jreq	.Lclear_lines
	sub	%r10,16
1:	USER	.Lclear_rest, ld.w, [%r6]+,%r9
	add	%r10,4
	jrne	1b
/* %r10 starts at zero. Subtract the negative byte count to
 * find the end of the whole lines. A failed fill leaves %r6 at
 * the first uncleared byte for the common fixup. */
.Lclear_lines:
	ld.w	%r7,%r4
	and	%r7,15
	add	%r7,%r6
	sub	%r7,%r4
	sub	%r10,%r7
	c33_line_entry %r7, add, %r10, %r6
1:	.rept	32
	USER	.Lclear_rest, c33_fill, 6, 9
	.endr
	cmp	%r6,%r10
	jrne	1b
	cmp	%r6,%r4
	jrne	.Lclear_tail
	ld.w	%r4,0
	ret
	.balign	4
.Lclear_bulk:
	.rept 16
	USER	.Lclear_rest, ld.w, [%r6]+,%r9
	.endr
	sub	%r7,1
	jrne	.Lclear_bulk
.Lclear_tail:
	ld.w	%r7,%r4
	sub	%r7,%r6
	cmp	%r7,16
	jrult	.Lclear_words
.Lclear_block:
	.rept 4
	USER	.Lclear_rest, ld.w, [%r6]+,%r9
	.endr
	sub	%r7,16
	cmp	%r7,16
	jruge	.Lclear_block
.Lclear_words:
	cmp	%r7,4
	jrult	.Lclear_rest
	USER	.Lclear_rest, ld.w, [%r6]+,%r9
	sub	%r7,4
	jp	.Lclear_words
.Lclear_rest:
	sub	%r4,%r6
.Lclear_bytes:
	cmp	%r4,0
	jreq	.Lclear_done
.Lclear_byte:
	USER	.Lclear_done, ld.b, [%r6]+,%r9
	sub	%r4,1
	jrne	.Lclear_byte
.Lclear_done:
	ret
SYM_FUNC_END(__c33_clear_user)
