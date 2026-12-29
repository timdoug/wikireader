//===-- c33/udivsi3.S - 32-bit unsigned division for the C33 --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The PE core lacks divide and count-leading-zeros instructions.  The
// divisor is aligned under the dividend in five tests, and the shift found
// is the number of quotient bits there are, so the loop runs only those; a
// small dividend over a large divisor costs the tests alone.  The loop stays
// rolled and starts a 16-byte line: its 16 bytes then fit the core's
// 27-byte loop fetch window.
//
// __udivsi3 returns the quotient in %r4 and the remainder in %r5, which
// __umodsi3 and __udivmodsi4 take.  A zero divisor gives a zero quotient and
// the dividend as remainder, the results of the C33 routine in libgcc.
//
// The extended core divides with divremu.w, which leaves the quotient in the
// register of the dividend and the remainder in %alr, with the same results
// for a zero divisor.
//
//===----------------------------------------------------------------------===//

	.text
	.p2align 4
	.globl	__udivsi3
	.type	__udivsi3,@function
__udivsi3:
#ifdef __c33mmu__
	ld.w	%r4, %r6
	ld.w	%r12, %r7		// %r12 or %r14 holds the divisor
	divremu.w	%r4, %r12
	ret.d
	ld.w	%r5, %alr
#else
	ld.w	%r5, %r6		// remainder = dividend
	ld.w	%r4, %r7
	sub	%r4, 1
	cmp	%r6, %r4		// dividend <= divisor - 1: below it, or /0
	jrule.d	.Ldone
	ld.w	%r4, 0			// quotient = 0
	ld.w	%r8, 1			// the quotient bit the divisor stands at
	ld.w	%r9, %r6
	srl	%r9, 16
	cmp	%r9, %r7
	jrult	1f
	sll	%r7, 16
	sll	%r8, 16
1:	ld.w	%r9, %r6
	srl	%r9, 8
	cmp	%r9, %r7
	jrult	2f
	sll	%r7, 8
	sll	%r8, 8
2:	ld.w	%r9, %r6
	srl	%r9, 4
	cmp	%r9, %r7
	jrult	3f
	sll	%r7, 4
	sll	%r8, 4
3:	ld.w	%r9, %r6
	srl	%r9, 2
	cmp	%r9, %r7
	jrult	4f
	sll	%r7, 2
	sll	%r8, 2
4:	ld.w	%r9, %r6
	srl	%r9, 1
	cmp	%r9, %r7
	jrult	5f
	sll	%r7, 1
	sll	%r8, 1
	// The top quotient bit is a one.
5:	ld.w	%r4, %r8
	sub	%r5, %r7
	.p2align 4
.Lstep:
	srl	%r8, 1
	jreq	.Ldone
	srl	%r7, 1
	cmp	%r5, %r7
	jrult	.Lstep
	sub	%r5, %r7
	jp.d	.Lstep
	or	%r4, %r8
.Ldone:
	ret
#endif
	.size	__udivsi3, .-__udivsi3

	.p2align 1
	.globl	__umodsi3
	.type	__umodsi3,@function
__umodsi3:
	call	__udivsi3
	ret.d
	ld.w	%r4, %r5
	.size	__umodsi3, .-__umodsi3

	.p2align 1
	.globl	__udivmodsi4
	.type	__udivmodsi4,@function
__udivmodsi4:
	ld.w	%r10, %r8
	call	__udivsi3
	ld.w	[%r10], %r5
	ret
	.size	__udivmodsi4, .-__udivmodsi4

	.section	.note.GNU-stack,"",@progbits
