/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User copies on the extended core. A resolved page fault restarts the
 * instruction including its postincrement. An exception-table fixup runs
 * only on an unresolved fault, with the registers unchanged.
 */
#include <linux/linkage.h>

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
	and	%r9,3
	jrne	.Lcopy_bytes
	cmp	%r4,4
	jrult	.Lcopy_bytes
/* Keep the destination limit in %r4 and the source displacement in %r5.
 * The postincrement of %r6 counts exactly the bytes committed so far. */
	add	%r4,%r6
	ld.w	%r5,%r7
	sub	%r5,%r6
	xsrl	%r8,6
	cmp	%r8,0
	jreq	.Lcopy_tail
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
