/* SPDX-License-Identifier: GPL-2.0 */
/*
 * memset, memcpy and memmove. With the MMU, the KV260 caches favor
 * groups of 32 consecutive 16-byte line operations. Without the MMU
 * the routines run from A0 RAM on the WikiReader.
 *
 * lib/string.c moves one byte per pass: four or five instructions a byte and
 * a separate SDRAM access for each.  Page clearing, copy_{to,from}_user and
 * the initramfs unpack all come through here.
 *
 * On the WikiReader, loads and stores share one SDRAM row. Alternating
 * them opens a row for every access, at about 6.6 cycles a byte on the
 * device. The aligned copy therefore moves eight words at a time,
 * eight loads, then eight stores, two row changes for 32 bytes, 4.0 cycles
 * a byte in the memory benchmark on the device.  That loop is 36 bytes,
 * longer than the fetch queue holds, so all three functions run from A0
 * RAM (asm/iram.h), where fetching costs nothing, and short calls gain as
 * well.  The exported names are stubs that jump through a pointer to them:
 * their SDRAM copies until setup_arch() has put them in A0 RAM, which it
 * does with memcpy.  The functions are position-independent: every branch
 * is PC-relative and they call nothing.
 *
 * C ABI: arguments in %r6-%r8, the result in %r4, %r4-%r14 free, and %r0-%r3
 * the callee's to save.
 */
#include <linux/export.h>
#include <linux/linkage.h>
#ifdef CONFIG_MMU
#include <asm/c33-mmu.h>
#endif

	.section .iram.text,"ax"

/* void *memset(void *s, int c, size_t n) */
SYM_FUNC_START(memset)
	ld.w	%r4,%r6
#ifdef CONFIG_MMU
	cmp	%r8,4
	jrult	.Lset_bytes
	xand	%r7,0xff
	jreq.d	.Lset_word_test
	ld.w	%r9,%r6
	xld.w	%r10,0x01010101
	mlt.w	%r7,%r10
	ld.w	%r7,%alr
.Lset_word_test:
	and	%r9,15
	jreq	.Lset_aligned
/* Peel at most three bytes and three words. The negative
 * distance reaches zero exactly at each boundary. */
	and	%r9,3
	jreq	.Lset_word
	sub	%r9,4
	add	%r8,%r9
1:	ld.b	[%r6]+,%r7
	add	%r9,1
	jrne	1b
.Lset_word:
	cmp	%r8,16
	jrult	.Lset_tail
	ld.w	%r9,%r6
	and	%r9,15
	jreq	.Lset_aligned
	sub	%r9,16
	add	%r8,%r9
1:	ld.w	[%r6]+,%r7
	add	%r9,4
	jrne	1b
.Lset_aligned:
	xcmp	%r8,32
	jrult	.Lset_small
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_FILL
	jreq	.Lset_scalar
/* %r9 starts at zero. Keep the end in %r5 and the tail in %r8. */
	ld.w	%r5,%r8
	and	%r8,15
	sub	%r5,%r8
	sub	%r9,%r5
	c33_line_entry %r9, add, %r5, %r6
1:	.rept	32
	c33_fill 6, 7
	.endr
	cmp	%r6,%r5
	jrne	1b
	cmp	%r8,0
	jrne	.Lset_tail
	ret
.Lset_small:
	cmp	%r8,16
	jrult	.Lset_tail
1:	.rept	4
	ld.w	[%r6]+,%r7
	.endr
	sub	%r8,16
	jreq	3f
	cmp	%r8,16
	jruge	1b
#else
	cmp	%r8,8
	jrult	.Lset_bytes		/* the byte store truncates c */
	xand	%r7,0xff
	ld.w	%r9,%r7			/* c in every byte of a word */
	xsll	%r9,8
	or	%r7,%r9
	ld.w	%r9,%r7
	xsll	%r9,16
	or	%r7,%r9
.Lset_align:				/* bring the destination to a word */
	ld.w	%r9,%r6
	and	%r9,3
	jreq	.Lset_aligned
	ld.b	[%r6]+,%r7
	sub	%r8,1
	jp	.Lset_align
.Lset_aligned:				/* at least five bytes are left */
	ld.w	%r5,%r8
	and	%r5,15			/* what the 16-byte blocks leave */
	sub	%r8,%r5
	jreq	.Lset_words
	add	%r8,%r6			/* end of the blocks */
1:	ld.w	[%r6]+,%r7
	ld.w	[%r6]+,%r7
	ld.w	[%r6]+,%r7
	ld.w	[%r6]+,%r7
	cmp	%r6,%r8
	jrne	1b
.Lset_words:
	ld.w	%r8,%r5
#endif
.Lset_tail:
	cmp	%r8,4
	jrult	.Lset_bytes
2:	ld.w	[%r6]+,%r7
	sub	%r8,4
	cmp	%r8,4
	jruge	2b
.Lset_bytes:
	cmp	%r8,0
	jreq	3f
4:	ld.b	[%r6]+,%r7
	sub	%r8,1
	jrne	4b
3:	ret
#ifdef CONFIG_MMU
.Lset_scalar:
	xcmp	%r8,64
	jrult	.Lset_small
	ld.w	%r5,%r8
	xand	%r8,63
	sub	%r5,%r8
	xld.w	%r14,64
	.balign	4
1:
	.rept 16
	ld.w	[%r6]+,%r7
	.endr
	sub	%r5,%r14
	jrne	1b
	cmp	%r8,0
	jreq	3b
	jp	.Lset_small
#endif
SYM_FUNC_END(memset)
EXPORT_SYMBOL(memset)

/* void *memcpy(void *dest, const void *src, size_t n) */
SYM_FUNC_START(memcpy)
	ld.w	%r4,%r6
#ifdef CONFIG_MMU
/* Batch the loads so the first store needn't wait for its data. */
	.macro	c33_copy_group
	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r12,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r12
	.endm
	ld.w	%r9,%r6
	or	%r9,%r7
	and	%r9,3
	jrne	.Lcpy_unaligned
.Lcpy_aligned:
	xcmp	%r8,64
	jruge	.Lcpy_large
/* The scalar loop and line copies also leave at most 63 bytes. */
.Lcpy_blocks:
	xcmp	%r8,32
	jrult	.Lcpy_small
	.rept	2
	c33_copy_group
	.endr
	xsub	%r8,32
	jreq	.Lshort_done
.Lcpy_small:
	cmp	%r8,16
	jrult	.Lcpy_pair
	c33_copy_group
	sub	%r8,16
	jreq	.Lshort_done
.Lcpy_pair:
	cmp	%r8,8
	jrult	.Lcpy_word
	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	sub	%r8,8
	jreq	.Lshort_done
.Lcpy_word:
	cmp	%r8,4
	jrult	.Lcpy_few
	ld.w	%r9,[%r7]+
	sub	%r8,4
	ld.w	[%r6]+,%r9
	jreq	.Lshort_done
/* At most 15 bytes. Only access bytes in the requested range. */
.Lcpy_bytes:
	cmp	%r8,4
	jrult	.Lcpy_few
1:
	ld.ub	%r9,[%r7]+
	ld.ub	%r10,[%r7]+
	ld.ub	%r11,[%r7]+
	ld.ub	%r12,[%r7]+
	ld.b	[%r6]+,%r9
	ld.b	[%r6]+,%r10
	ld.b	[%r6]+,%r11
	ld.b	[%r6]+,%r12
	sub	%r8,4
	cmp	%r8,4
	jruge	1b
.Lcpy_few:
	cmp	%r8,0
	jreq	.Lshort_done
	cmp	%r8,2
	jrult	1f
	ld.ub	%r9,[%r7]+
	ld.ub	%r10,[%r7]+
	ld.b	[%r6]+,%r9
	ld.b	[%r6]+,%r10
	jreq	.Lshort_done
1:	ld.ub	%r9,[%r7]
	ld.b	[%r6],%r9
.Lshort_done:
	ret
.Lcpy_unaligned:
	cmp	%r8,16
	jrult	.Lcpy_bytes
#endif
	ld.w	%r9,%r6
	xor	%r9,%r7
	and	%r9,3
#ifdef CONFIG_MMU
	xjrne	.Lcpy_mismatch		/* the word offsets differ */
#else
	jrne	.Lcpy_mismatch
	cmp	%r8,8
	jrult	.Lcpy_bytes
#endif
.Lcpy_align:				/* bring both to a word */
	ld.w	%r9,%r6
	and	%r9,3
	jreq	.Lcpy_aligned
	ld.ub	%r9,[%r7]+
	ld.b	[%r6]+,%r9
	sub	%r8,1
	jp	.Lcpy_align
#ifndef CONFIG_MMU
.Lcpy_aligned:				/* at least five bytes are left */
	xcmp	%r8,64
	jrult	.Lcpy_blocks		/* too short to pay for the setup */
#else
.Lcpy_large:
	ld.w	%r9,%r6
	xor	%r9,%r7
	and	%r9,15
	xjrne	.Lcpy_other_offset
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_COPY
	jreq	.Lcpy_scalar
/* Equal offsets within a line. Peel up to three words to line up
 * both pointers, including a rectangle partway across a scanline. */
	ld.w	%r9,%r6
	and	%r9,15
	jreq	.Lcpy_lines
	sub	%r9,16
	add	%r8,%r9
1:	ld.w	%r10,[%r7]+
	add	%r9,4
	ld.w	[%r6]+,%r10
	jrne	1b
.Lcpy_lines:
/* Both alignment loops leave %r9 zero. Track progress with the
 * source pointer in %r10. The destination stays a fixed distance
 * ahead or behind until we restore the pointers for the tail. */
	.macro	c33_copy_lines op
	ld.w	%r10,%r7
	sub	%r6,%r7
	ld.w	%r5,%r8
	and	%r8,15
	sub	%r5,%r8
	sub	%r9,%r5
	c33_line_entry %r9, add, %r5, %r7
1:	.rept	32
	\op	10, 6
	.endr
	cmp	%r10,%r5
	jrne	1b
	cmp	%r8,0
	jrne	2f
	ret
2:	ld.w	%r7,%r10
	add	%r6,%r10
	.endm
	c33_copy_lines c33_copy
	xjp	.Lcpy_pair
.Lcpy_scalar:
#endif
	pushn	%r1			/* %r0 and %r1 hold what the loop cannot */
	ld.w	%r0,%r4			/* the result */
	ld.w	%r1,%r8
#ifdef CONFIG_MMU
	xand	%r1,63
#else
	and	%r1,31			/* what the batches leave */
#endif
	sub	%r8,%r1
	add	%r8,%r7			/* source end of the batches */
	.balign	4
8:
#ifdef CONFIG_MMU
	.rept	2
#endif
	ld.w	%r4,[%r7]+
	ld.w	%r5,[%r7]+
	ld.w	%r9,[%r7]+
	ld.w	%r10,[%r7]+
	ld.w	%r11,[%r7]+
	ld.w	%r12,[%r7]+
	ld.w	%r13,[%r7]+
	ld.w	%r14,[%r7]+
	ld.w	[%r6]+,%r4
	ld.w	[%r6]+,%r5
	ld.w	[%r6]+,%r9
	ld.w	[%r6]+,%r10
	ld.w	[%r6]+,%r11
	ld.w	[%r6]+,%r12
	ld.w	[%r6]+,%r13
	ld.w	[%r6]+,%r14
#ifdef CONFIG_MMU
	.endr
#endif
	cmp	%r7,%r8
	jrne	8b
	ld.w	%r4,%r0
	ld.w	%r8,%r1
	popn	%r1
#ifdef CONFIG_MMU
	xjp	.Lcpy_blocks
#else
.Lcpy_blocks:				/* both aligned, %r8 bytes left */
	ld.w	%r5,%r8
	and	%r5,7			/* what the 8-byte blocks leave */
	sub	%r8,%r5
	jreq	.Lcpy_word
	add	%r8,%r6			/* destination end of the blocks */
1:	ld.w	%r9,[%r7]+
	ld.w	[%r6]+,%r9
	ld.w	%r10,[%r7]+
	ld.w	[%r6]+,%r10
	cmp	%r6,%r8
	jrne	1b
.Lcpy_word:
	ld.w	%r8,%r5
	cmp	%r8,4
	jrult	.Lcpy_bytes
	ld.w	%r9,[%r7]+
	ld.w	[%r6]+,%r9
	sub	%r8,4
.Lcpy_bytes:
	cmp	%r8,0
	jreq	3f
4:	ld.ub	%r9,[%r7]+
	ld.b	[%r6]+,%r9
	sub	%r8,1
	jrne	4b
3:	ret
#endif

.Lcpy_mismatch:
#ifdef CONFIG_MMU
	xcmp	%r8,64
	jrult	.Lcpy_shift
/* The other entry has word-aligned pointers with different line
 * offsets. Keep the fast word loop on machines without copyu.w. */
.Lcpy_other_offset:
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_COPYU
	jrne	.Lcpy_any
	and	%r9,3
	xjreq	.Lcpy_scalar
.Lcpy_shift:
#else
	cmp	%r8,16
	jrult	.Lcpy_bytes
#endif
/* Different word offsets. Align the destination and build each output
 * word from two neighbours. The final load touches the word holding
 * the last source byte needed for the final whole output word. */
5:	ld.w	%r9,%r6
	and	%r9,3
	jreq	6f
	ld.ub	%r9,[%r7]+
	ld.b	[%r6]+,%r9
	sub	%r8,1
	jp	5b
6:	ld.w	%r13,%r7
	and	%r13,3			/* 1-3: the source's offset in its word */
	sub	%r7,%r13		/* the source's word */
	ld.w	%r10,%r13
	xsll	%r10,3			/* right shift for the earlier word */
	xld.w	%r11,32
	sub	%r11,%r10		/* left shift for the later word */
	ld.w	%r14,%r8
	and	%r14,3			/* bytes after the last whole word */
	sub	%r8,%r14
	add	%r8,%r6			/* destination end of the words */
	ld.w	%r5,[%r7]+
	.balign	16
7:	ld.w	%r12,[%r7]+
	srl	%r5,%r10
	ld.w	%r9,%r12
	sll	%r9,%r11
	or	%r5,%r9
	ld.w	[%r6]+,%r5
	ld.w	%r5,%r12
	cmp	%r6,%r8
	jrne	7b
	sub	%r7,4			/* back to the word the tail starts in */
	add	%r7,%r13		/* and to its byte */
	ld.w	%r8,%r14
#ifndef CONFIG_MMU
	jp	.Lcpy_bytes
#else
	xjp	.Lcpy_few

/* Different line offsets. Advance to an aligned destination, then
 * gather both fragments of each source line before storing it. */
.Lcpy_any:
	ld.w	%r9,%r6
	and	%r9,15
	jreq	2f
	sub	%r9,16
	add	%r8,%r9
	ld.w	%r11,%r7
	or	%r11,%r6
	and	%r11,3
	jrne	1f
/* Keep word-aligned streams on word accesses at both ends. */
3:	ld.w	%r10,[%r7]+
	add	%r9,4
	ld.w	[%r6]+,%r10
	jrne	3b
	jp	2f
1:	ld.ub	%r10,[%r7]+
	add	%r9,1
	ld.b	[%r6]+,%r10
	jrne	1b
2:	c33_copy_lines c33_copyu
	ld.w	%r11,%r7
	and	%r11,3
	xjreq	.Lcpy_pair
	xjp	.Lcpy_bytes
#endif
SYM_FUNC_END(memcpy)
EXPORT_SYMBOL(memcpy)

/*
 * void *memmove(void *dest, const void *src, size_t n)
 *
 * memcpy goes forwards, reading the source bytes for each store before
 * writing them. Only an overlap from above needs to go backwards. Use
 * whole lines when available, then words or bytes.
 */
SYM_FUNC_START(memmove)
	cmp	%r6,%r7
	jrule	1f
	ld.w	%r9,%r7
	add	%r9,%r8
	cmp	%r6,%r9
	jrult	2f
1:	xjp	memcpy
2:	ld.w	%r4,%r6
	add	%r6,%r8			/* one past the end of each */
	add	%r7,%r8
#ifdef CONFIG_MMU
	xcmp	%r8,64
	jrult	.Lmove_scalar
	c33_rsr	10, C33_SREG_CPUID
	xand	%r10,C33_CPUID_COPYU
	jrne	.Lmove_any
.Lmove_scalar:
#endif
	ld.w	%r9,%r6
	xor	%r9,%r7
	and	%r9,3
	jrne	.Lmove_bytes
	cmp	%r8,8
	jrult	.Lmove_bytes
3:	ld.w	%r9,%r6			/* bring the destination end to a word */
	and	%r9,3
	jreq	4f
	sub	%r7,1
	ld.ub	%r9,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r9
	sub	%r8,1
	jp	3b
4:	ld.w	%r5,%r8
	and	%r5,3			/* bytes before the first whole word */
	sub	%r8,%r5
	ld.w	%r10,%r6
	sub	%r10,%r8		/* destination start of the words */
5:	sub	%r7,4
	ld.w	%r9,[%r7]
	sub	%r6,4
	ld.w	[%r6],%r9
	cmp	%r6,%r10
	jrne	5b
	ld.w	%r8,%r5
.Lmove_bytes:
	cmp	%r8,0
	jreq	7f
6:	sub	%r7,1
	ld.ub	%r9,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r9
	sub	%r8,1
	jrne	6b
7:	ret
#ifdef CONFIG_MMU

/* Peel from the high end. Step back two lines after each increment,
 * even for an overlap smaller than a single word. */
.Lmove_any:
	ld.w	%r9,%r6
	and	%r9,15
	jreq	2f
1:	sub	%r7,1
	ld.ub	%r10,[%r7]
	sub	%r6,1
	ld.b	[%r6],%r10
	sub	%r8,1
	sub	%r9,1
	jrne	1b
2:	ld.w	%r10,%r7
	sub	%r6,%r7
	sub	%r10,16
	xld.w	%r14,32
	.balign	4
1:	c33_copyu 10, 6
	sub	%r10,%r14
	sub	%r8,16
	cmp	%r8,16
	jruge	1b
	add	%r10,16
	ld.w	%r7,%r10
	add	%r6,%r10
	jp	.Lmove_bytes
#endif
SYM_FUNC_END(memmove)
EXPORT_SYMBOL(memmove)

#ifdef CONFIG_MMU
	.text

/* size_t strlen(const char *s)
 * Peel bytes up to the first word boundary. The load containing the
 * terminator can then never cross into an unmapped page. */
	.balign	4
SYM_FUNC_START(strlen)
	ld.w	%r4,%r6
	ld.w	%r5,%r6
	and	%r5,3
	jreq	.Llen_aligned
.Llen_head:
	ld.ub	%r9,[%r4]+
	add	%r5,1
	cmp	%r9,0
	jreq.d	.Llen_done
	cmp	%r5,4
	jrne	.Llen_head
.Llen_aligned:
	xld.w	%r7,0x01010101
	xld.w	%r8,0x80808080
	.balign	4
.Llen_words:
	ld.w	%r9,[%r4]+
	not	%r10,%r9
	sub	%r9,%r7
	and	%r9,%r8
	and	%r9,%r10
	jreq	.Llen_words
	sub	%r4,4
.Llen_last:
	ld.ub	%r5,[%r4]+
	cmp	%r5,0
	jrne	.Llen_last
.Llen_done:
	sub	%r4,1
	sub	%r4,%r6
	ret
SYM_FUNC_END(strlen)
EXPORT_SYMBOL(strlen)

/* int strcmp(const char *s1, const char *s2)
 * Compute the unsigned byte difference in the delay slot, including
 * when the first string ends. */
	.balign	4
SYM_FUNC_START(strcmp)
1:	ld.ub	%r4,[%r6]+
	ld.ub	%r5,[%r7]+
	cmp	%r4,0
	jreq.d	2f
	sub	%r4,%r5
	jreq	1b
2:	ret
SYM_FUNC_END(strcmp)
EXPORT_SYMBOL(strcmp)
#endif
