/* PLT trampolines. C33 version.
   Copyright (C) 2026 Free Software Foundation, Inc.
   This file is part of the GNU C Library.

   The GNU C Library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   The GNU C Library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with the GNU C Library.  If not, see
   <https://www.gnu.org/licenses/>.  */

#include <sysdep.h>

/* The head of a module's .plt (ld's c33linux_write_plt_header) enters
   these with the module's .got.plt in %r13, the offset in it of the word
   the .plt entry jumped through in %r15, and the caller's return address
   at [%sp]. .got.plt starts with three words, the second the module's
   link map, and the words of the .plt entries follow in the order of
   their relocations, which are 12 bytes each. The arguments are in
   %r6-%r12 and on the stack from [%sp+4]; %r13-%r15 are free.  */

#define GOT_HEADER	12

/* The relocation's offset in .rela.plt: (%r15 - GOT_HEADER) / 4 * 12,
   into %r7, with %r8 as scratch.  */
#define RELOC_OFFSET					\
	ld.w	%r7,%r15			ASM_LINE_SEP	\
	sub	%r7,GOT_HEADER			ASM_LINE_SEP	\
	ld.w	%r8,%r7				ASM_LINE_SEP	\
	add	%r7,%r7				ASM_LINE_SEP	\
	add	%r7,%r8

	.text

/* Resolve the symbol, write the address into the .got.plt word and jump
   to it with the arguments as they were. A callee enters at 12 modulo 16,
   so the seven saved registers leave the call to _dl_fixup at 0.  */
ENTRY (_dl_runtime_resolve)
	sub	%sp,7
	cfi_adjust_cfa_offset (28)
	ld.w	%r14,%sp
	ld.w	[%r14],%r6
	xld.w	[%r14+4],%r7
	xld.w	[%r14+8],%r8
	xld.w	[%r14+12],%r9
	xld.w	[%r14+16],%r10
	xld.w	[%r14+20],%r11
	xld.w	[%r14+24],%r12

	xld.w	%r6,[%r13+4]
	RELOC_OFFSET
	xcall	_dl_fixup

	ld.w	%r13,%r4
	ld.w	%r14,%sp
	ld.w	%r6,[%r14]
	xld.w	%r7,[%r14+4]
	xld.w	%r8,[%r14+8]
	xld.w	%r9,[%r14+12]
	xld.w	%r10,[%r14+16]
	xld.w	%r11,[%r14+20]
	xld.w	%r12,[%r14+24]
	add	%sp,7
	cfi_adjust_cfa_offset (-28)
	jp	%r13
END (_dl_runtime_resolve)

#ifdef SHARED
/* For auditing and profiling: _dl_profile_fixup resolves the symbol and
   calls la_pltenter. A frame size of zero or more from la_pltenter, the
   bytes of stack arguments to pass on, selects la_pltexit: the function
   is called from here, with that many bytes copied from the caller's
   stack, and the return value goes through _dl_audit_pltexit. Otherwise
   the function is entered as from _dl_runtime_resolve.

   %r1 is the frame, at 0 modulo 16 after %r0 and %r1 are pushed:  */
# define FR_ARG5	0	/* the fifth argument of a call */
# define FR_REGS	16	/* La_c33_regs: %r6-%r9, %sp */
# define FR_R10		36	/* %r10-%r12 */
# define FR_FRAMESIZE	48
# define FR_MAP		52
# define FR_RELOC	56
# define FR_TARGET	60
# define FR_RETVAL	64	/* La_c33_retval: %r4, %r5 */
# define FR_SIZE	84
/* The return address and the caller's stack, past the pushed %r0 and
   %r1.  */
# define FR_RA		(FR_SIZE + 8)
# define FR_ARGS	(FR_SIZE + 12)

ENTRY (_dl_runtime_profile)
	pushn	%r1
	cfi_adjust_cfa_offset (8)
	cfi_rel_offset (%r1, 4)
	cfi_rel_offset (%r0, 0)
	sub	%sp,FR_SIZE/4
	cfi_adjust_cfa_offset (FR_SIZE)
	ld.w	%r1,%sp
	xld.w	[%r1+FR_REGS],%r6
	xld.w	[%r1+FR_REGS+4],%r7
	xld.w	[%r1+FR_REGS+8],%r8
	xld.w	[%r1+FR_REGS+12],%r9
	ld.w	%r14,%r1
	xadd	%r14,FR_ARGS
	xld.w	[%r1+FR_REGS+16],%r14
	xld.w	[%r1+FR_R10],%r10
	xld.w	[%r1+FR_R10+4],%r11
	xld.w	[%r1+FR_R10+8],%r12

	/* _dl_profile_fixup (map, reloc, return address, &regs,
	   &framesize).  */
	xld.w	%r6,[%r13+4]
	xld.w	[%r1+FR_MAP],%r6
	RELOC_OFFSET
	xld.w	[%r1+FR_RELOC],%r7
	xld.w	%r8,[%r1+FR_RA]
	ld.w	%r9,%r1
	xadd	%r9,FR_REGS
	ld.w	%r10,%r1
	xadd	%r10,FR_FRAMESIZE
	xld.w	[%r1+FR_ARG5],%r10
	xcall	_dl_profile_fixup
	xld.w	[%r1+FR_TARGET],%r4

	xld.w	%r10,[%r1+FR_FRAMESIZE]
	cmp	%r10,0
	jrge	L(pltexit)

	ld.w	%r13,%r4
	xld.w	%r6,[%r1+FR_REGS]
	xld.w	%r7,[%r1+FR_REGS+4]
	xld.w	%r8,[%r1+FR_REGS+8]
	xld.w	%r9,[%r1+FR_REGS+12]
	xld.w	%r10,[%r1+FR_R10]
	xld.w	%r11,[%r1+FR_R10+4]
	xld.w	%r12,[%r1+FR_R10+8]
	add	%sp,FR_SIZE/4
	popn	%r1
	jp	%r13

L(pltexit):
	/* Below the frame, a copy of the caller's first FRAMESIZE bytes of
	   stack arguments, rounded up to keep %sp at 0 modulo 16.  */
	xadd	%r10,15
	and	%r10,-16
	ld.w	%r14,%r1
	sub	%r14,%r10
	ld.w	%sp,%r14
	ld.w	%r4,%r1
	xadd	%r4,FR_ARGS
L(copy):
	cmp	%r10,0
	jreq	L(call)
	ld.w	%r5,[%r4]+
	ld.w	[%r14]+,%r5
	jp.d	L(copy)
	sub	%r10,4

L(call):
	xld.w	%r6,[%r1+FR_REGS]
	xld.w	%r7,[%r1+FR_REGS+4]
	xld.w	%r8,[%r1+FR_REGS+8]
	xld.w	%r9,[%r1+FR_REGS+12]
	xld.w	%r10,[%r1+FR_R10]
	xld.w	%r11,[%r1+FR_R10+4]
	xld.w	%r12,[%r1+FR_R10+8]
	xld.w	%r13,[%r1+FR_TARGET]
	call	%r13
	xld.w	[%r1+FR_RETVAL],%r4
	xld.w	[%r1+FR_RETVAL+4],%r5

	/* _dl_audit_pltexit (map, reloc, &regs, &retval).  */
	ld.w	%sp,%r1
	xld.w	%r6,[%r1+FR_MAP]
	xld.w	%r7,[%r1+FR_RELOC]
	ld.w	%r8,%r1
	xadd	%r8,FR_REGS
	ld.w	%r9,%r1
	xadd	%r9,FR_RETVAL
	xcall	_dl_audit_pltexit

	xld.w	%r4,[%r1+FR_RETVAL]
	xld.w	%r5,[%r1+FR_RETVAL+4]
	add	%sp,FR_SIZE/4
	popn	%r1
	ret
END (_dl_runtime_profile)
#endif
