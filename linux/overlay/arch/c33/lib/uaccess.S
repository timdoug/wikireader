/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User copies on the extended core. %r4 counts bytes still to store.
 * A resolved page fault restarts the faulting instruction, including its
 * postincrement. An exception-table fixup runs only on an unresolved
 * fault, with the faulting instruction's registers unchanged.
 */
#include <linux/linkage.h>

	.text

/* unsigned long __c33_copy_user(void *to, const void *from, unsigned long n) */
SYM_FUNC_START(__c33_copy_user)
	ld.w	%r4,%r8
	ld.w	%r9,%r6
	or	%r9,%r7
	and	%r9,3
	jrne	.Lcopy_bytes
	cmp	%r4,16
	jrult	.Lcopy_words
	.balign	4
.Lcopy_block:
10:	ld.w	%r9,[%r7]+
11:	ld.w	%r10,[%r7]+
12:	ld.w	%r11,[%r7]+
13:	ld.w	%r12,[%r7]+
14:	ld.w	[%r6]+,%r9
15:	ld.w	[%r6]+,%r10
16:	ld.w	[%r6]+,%r11
17:	ld.w	[%r6]+,%r12
	sub	%r4,16
	cmp	%r4,16
	jruge	.Lcopy_block
.Lcopy_words:
	cmp	%r4,4
	jrult	.Lcopy_bytes
18:	ld.w	%r9,[%r7]
19:	ld.w	[%r6]+,%r9
	add	%r7,4
	sub	%r4,4
	jp	.Lcopy_words
.Lcopy_bytes:
	cmp	%r4,0
	jreq	.Lcopy_done
20:	ld.ub	%r9,[%r7]+
21:	ld.b	[%r6]+,%r9
	sub	%r4,1
	jrne	20b
.Lcopy_done:
	ret

/* Retry from the first unstored byte. A load fault leaves the destination
 * untouched. On a store fault, account for exactly the preceding stores.
 * %r6 already points at the fault and %r7 is at the end of the block. */
.Lstored12:
	sub	%r4,12
	jp	.Lback4
.Lstored8:
	sub	%r4,8
	jp	.Lback8
.Lstored4:
	sub	%r4,4
	jp	.Lback12
.Lback16:
	sub	%r7,4
.Lback12:
	sub	%r7,4
.Lback8:
	sub	%r7,4
.Lback4:
	sub	%r7,4
	jp	.Lcopy_bytes
SYM_FUNC_END(__c33_copy_user)

/* unsigned long __c33_clear_user(void __user *to, unsigned long n) */
SYM_FUNC_START(__c33_clear_user)
	ld.w	%r4,%r7
	ld.w	%r9,0
	ld.w	%r10,%r6
	and	%r10,3
	jrne	.Lclear_bytes
	cmp	%r4,16
	jrult	.Lclear_words
	.balign	4
.Lclear_block:
30:	ld.w	[%r6]+,%r9
31:	ld.w	[%r6]+,%r9
32:	ld.w	[%r6]+,%r9
33:	ld.w	[%r6]+,%r9
	sub	%r4,16
	cmp	%r4,16
	jruge	.Lclear_block
.Lclear_words:
	cmp	%r4,4
	jrult	.Lclear_bytes
34:	ld.w	[%r6]+,%r9
	sub	%r4,4
	jp	.Lclear_words
.Lcleared12:
	sub	%r4,4
.Lcleared8:
	sub	%r4,4
.Lcleared4:
	sub	%r4,4
.Lclear_bytes:
	cmp	%r4,0
	jreq	.Lclear_done
35:	ld.b	[%r6]+,%r9
	sub	%r4,1
	jrne	35b
.Lclear_done:
	ret
SYM_FUNC_END(__c33_clear_user)

	.pushsection __ex_table,"a"
	.balign	4
	.long	10b,.Lcopy_bytes
	.long	11b,.Lback4
	.long	12b,.Lback8
	.long	13b,.Lback12
	.long	14b,.Lback16
	.long	15b,.Lstored4
	.long	16b,.Lstored8
	.long	17b,.Lstored12
	.long	18b,.Lcopy_bytes
	.long	19b,.Lcopy_bytes
	.long	20b,.Lcopy_done
	.long	21b,.Lcopy_done
	.long	30b,.Lclear_bytes
	.long	31b,.Lcleared4
	.long	32b,.Lcleared8
	.long	33b,.Lcleared12
	.long	34b,.Lclear_bytes
	.long	35b,.Lclear_done
	.popsection
