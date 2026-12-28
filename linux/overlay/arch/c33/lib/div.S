/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The C33 PE divides in software. Keep these routines position-independent
 * so the A0 RAM benchmark can also run copies from SDRAM (asm/iram.h).
 * The MMU kernel links this section in ordinary kernel text.
 *
 * C ABI arguments in %r6-%r7, result in %r4, %r4-%r14 free.
 */
#include <linux/export.h>
#include <linux/linkage.h>

	.section .iram.text,"ax"

#ifdef CONFIG_C33_MMU
/*
 * The extended core divides in hardware. A zero divisor gives a zero
 * quotient and the dividend as the remainder, the results of the loops
 * below. __div64_32 calls .Ldivide for the quotient in %r4 and the
 * remainder in %r6, and only %r12 is changed besides.
 *
 * u32 __udivsi3(u32 n, u32 d)
 */
SYM_FUNC_START(__udivsi3)
.Ldivide:
	ld.w	%r12,%r7
	ld.w	%r4,%r6
	.short	0x07c4			/* divremu.w %r4,%r12 */
	ld.w	%r6,%alr
	ret
SYM_FUNC_END(__udivsi3)
EXPORT_SYMBOL(__udivsi3)

/* u32 __umodsi3(u32 n, u32 d) */
SYM_FUNC_START(__umodsi3)
	ld.w	%r12,%r7
	.short	0x07c6			/* divremu.w %r6,%r12 */
	ld.w	%r4,%alr
	ret
SYM_FUNC_END(__umodsi3)
EXPORT_SYMBOL(__umodsi3)
#else
/*
 * Append an inverted quotient bit. cmp sets carry when n < d, which is
 * exactly the case where we skip the subtraction. The branch samples
 * carry before the adc in its delay slot consumes it.
 */
.macro	div_bit	n, d, q
	srl	\d,1
	cmp	\n,\d
	jrult.d	1f
	adc	\q,\q
	sub	\n,\d
1:
.endm

/* Take the leading one and enter the loop with shift bits left in
 * this group. Compare n >> shift to d so the test can't overflow. */
.macro	div_top	n, d, t, shift, target
	srl	\t,\shift
	cmp	\t,\d
	jrult.d	1f
	ld.w	\t,\n
	sll	\d,\shift
	jp.d	\target
	sub	\n,\d
1:
.endm

/*
 * u32 __udivsi3(u32 n, u32 d)
 *
 * The other entry points call .Ldivide for both the quotient in %r4
 * and the remainder in %r6. It restores the divisor in %r7 and uses
 * only %r8 and %r9 as scratch. In particular %r10 holds the low word
 * across the call from __div64_32.
 *
 * Find the largest multiple of four by which d can shift left and
 * still fit in n, then handle the zero to three extra bits up front.
 * Each pass through the loop restores four bits of the original d.
 */
SYM_FUNC_START(__udivsi3)
.Ldivide:
	cmp	%r7,0
	jreq	.Lzero
	ld.w	%r4,0
	cmp	%r6,%r7
	jrult.d	.Ldone
	ld.w	%r9,%r7
	ld.w	%r8,%r6
	.irp	shift,16,8,4
	srl	%r8,\shift
	cmp	%r8,%r7
	jrult.d	1f
	ld.w	%r8,%r6
	sll	%r7,\shift
1:
	.endr
	ld.w	%r4,1
	not	%r4,%r4			/* the top bit always fits */
	div_top	%r6,%r7,%r8,3,.Lthree
	div_top	%r6,%r7,%r8,2,.Ltwo
	div_top	%r6,%r7,%r8,1,.Lone
	jp.d	.Ltest
	sub	%r6,%r7
.Lfour:
	div_bit	%r6,%r7,%r4
.Lthree:
	div_bit	%r6,%r7,%r4
.Ltwo:
	div_bit	%r6,%r7,%r4
.Lone:
	div_bit	%r6,%r7,%r4
.Ltest:
	cmp	%r7,%r9
	jrne	.Lfour
	not	%r4,%r4
.Ldone:
	ret
.Lzero:
	ld.w	%r4,0
	ret
SYM_FUNC_END(__udivsi3)
EXPORT_SYMBOL(__udivsi3)

/* u32 __umodsi3(u32 n, u32 d) */
SYM_FUNC_START(__umodsi3)
	/* For powers of two the remainder is n & (d - 1). This also
	 * preserves the old result n when d is zero. */
	ld.w	%r9,%r7
	sub	%r9,1
	ld.w	%r10,%r9
	and	%r10,%r7
	jreq	.Lmask
	call	.Ldivide
	ret.d
	ld.w	%r4,%r6
.Lmask:
	and	%r6,%r9
	ret.d
	ld.w	%r4,%r6
SYM_FUNC_END(__umodsi3)
EXPORT_SYMBOL(__umodsi3)
#endif

/*
 * Shift one dividend bit into the remainder and replace it with a
 * quotient bit. Only a divisor above 2^31 can let a remainder reach
 * 2^31 before the shift. A carry then guarantees a subtraction.
 */
.macro	div_low	check_carry
	add	%r10,%r10
	adc	%r11,%r11
	.if	\check_carry
	jrult	1f
	.endif
	cmp	%r11,%r7
	jrult	2f
1:	sub	%r11,%r7
	or	%r10,1
2:
.endm

/* u32 __div64_32(u64 *n, u32 base) updates *n and returns the remainder. */
SYM_FUNC_START(__div64_32)
	ld.w	%r10,[%r6]		/* low word */
	xld.w	%r11,[%r6+4]		/* high word */
	ld.w	%r12,0			/* high word of the quotient */
	cmp	%r7,0
	jreq	.Lstore
	cmp	%r11,%r7
	jrult	.Llow
	ld.w	%r14,%r6		/* save the pointer */
	ld.w	%r6,%r11
	call	.Ldivide
	ld.w	%r11,%r6
	ld.w	%r6,%r14
	ld.w	%r12,%r4
.Llow:
	cmp	%r7,0
	jrlt	.Llarge
	ld.w	%r13,4
.Lsmall_loop:
	.rept	8
	div_low	0
	.endr
	sub	%r13,1
	jrne	.Lsmall_loop
	jp	.Lstore
.Llarge:
	xld.w	%r13,16
.Llarge_loop:
	.rept	2
	div_low	1
	.endr
	sub	%r13,1
	jrne	.Llarge_loop
.Lstore:
	ld.w	[%r6],%r10
	xld.w	[%r6+4],%r12
	ret.d
	ld.w	%r4,%r11
SYM_FUNC_END(__div64_32)
EXPORT_SYMBOL(__div64_32)
