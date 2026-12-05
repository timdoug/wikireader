/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User copies on the extended core. Every access has an exception-table
 * entry: a fault that handle_mm_fault() does not resolve continues at the
 * fixup, which returns the bytes not copied. A word that faults is
 * retried byte by byte, so the count stops at the first byte that cannot
 * be reached.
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
.Lcopy_words:
	cmp	%r4,4
	jrult	.Lcopy_bytes
10:	ld.w	%r9,[%r7]
11:	ld.w	[%r6],%r9
	add	%r7,4
	add	%r6,4
	sub	%r4,4
	jp	.Lcopy_words
.Lcopy_bytes:
	cmp	%r4,0
	jreq	.Lcopy_done
12:	ld.ub	%r9,[%r7]
13:	ld.b	[%r6],%r9
	add	%r7,1
	add	%r6,1
	sub	%r4,1
	jp	.Lcopy_bytes
.Lcopy_done:
	ret
SYM_FUNC_END(__c33_copy_user)

/* unsigned long __c33_clear_user(void __user *to, unsigned long n) */
SYM_FUNC_START(__c33_clear_user)
	ld.w	%r4,%r7
	ld.w	%r9,0
	ld.w	%r10,%r6
	and	%r10,3
	jrne	.Lclear_bytes
.Lclear_words:
	cmp	%r4,4
	jrult	.Lclear_bytes
20:	ld.w	[%r6],%r9
	add	%r6,4
	sub	%r4,4
	jp	.Lclear_words
.Lclear_bytes:
	cmp	%r4,0
	jreq	.Lclear_done
21:	ld.b	[%r6],%r9
	add	%r6,1
	sub	%r4,1
	jp	.Lclear_bytes
.Lclear_done:
	ret
SYM_FUNC_END(__c33_clear_user)

	.pushsection __ex_table,"a"
	.balign	4
	.long	10b,.Lcopy_bytes
	.long	11b,.Lcopy_bytes
	.long	12b,.Lcopy_done
	.long	13b,.Lcopy_done
	.long	20b,.Lclear_bytes
	.long	21b,.Lclear_done
	.popsection
