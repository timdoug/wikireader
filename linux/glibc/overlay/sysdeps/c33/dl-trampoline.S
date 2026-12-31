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
   %r6-%r12, the low halves of %v0-%v7 and on the stack from [%sp+4].
   %r13-%r15 are free.  */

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

/* Each FP slot is either a double or a single in its low word.  */
	.macro	save_fp_args base, off
	.irp	i,0,1,2,3,4,5,6,7
	vst.d	[\base+\off+8*\i],%v\i
	.endr
	.endm
	.macro	load_fp_args base, off
	.irp	i,0,1,2,3,4,5,6,7
	vld.d	%v\i,[\base+\off+8*\i]
	.endr
	.endm

/* Preserve both argument banks across lazy resolution.  The 64 bytes
   of FP slots and seven GPRs align the call to _dl_fixup to 16 bytes.  */
ENTRY (_dl_runtime_resolve)
	sub	%sp,23
	cfi_adjust_cfa_offset (92)
	save_fp_args %sp,0
	.irp	i,6,7,8,9,10,11,12
	xld.w	[%sp+64+4*(\i-6)],%r\i
	.endr

	xld.w	%r6,[%r13+4]
	RELOC_OFFSET
	xcall	_dl_fixup

	ld.w	%r13,%r4
	load_fp_args %sp,0
	.irp	i,6,7,8,9,10,11,12
	xld.w	%r\i,[%sp+64+4*(\i-6)]
	.endr
	add	%sp,23
	cfi_adjust_cfa_offset (-92)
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
# define FR_REGS	16	/* La_c33_regs starts at %r6 */
# define FR_SP		44
# define FR_FP		48
# define FR_FRAMESIZE	112
# define FR_MAP		116
# define FR_RELOC	120
# define FR_TARGET	124
# define FR_RETVAL	128	/* La_c33_retval holds %r4, %r5 and %d0 */
# define FR_SIZE	148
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
	.irp	i,6,7,8,9,10,11,12
	xld.w	[%r1+FR_REGS+4*(\i-6)],%r\i
	.endr
	ld.w	%r14,%r1
	xadd	%r14,FR_ARGS
	xld.w	[%r1+FR_SP],%r14
	save_fp_args %r1,FR_FP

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
	load_fp_args %r1,FR_FP
	.irp	i,6,7,8,9,10,11,12
	xld.w	%r\i,[%r1+FR_REGS+4*(\i-6)]
	.endr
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
	load_fp_args %r1,FR_FP
	.irp	i,6,7,8,9,10,11,12
	xld.w	%r\i,[%r1+FR_REGS+4*(\i-6)]
	.endr
	xld.w	%r13,[%r1+FR_TARGET]
	call	%r13
	xld.w	[%r1+FR_RETVAL],%r4
	xld.w	[%r1+FR_RETVAL+4],%r5
	vst.d	[%r1+FR_RETVAL+8],%v0

	/* _dl_audit_pltexit (map, reloc, &regs, &retval).  */
	ld.w	%sp,%r1
	xld.w	%r6,[%r1+FR_MAP]
	xld.w	%r7,[%r1+FR_RELOC]
	ld.w	%r8,%r1
	xadd	%r8,FR_REGS
	ld.w	%r9,%r1
	xadd	%r9,FR_RETVAL
	xcall	_dl_audit_pltexit

	vld.d	%v0,[%r1+FR_RETVAL+8]
	xld.w	%r4,[%r1+FR_RETVAL]
	xld.w	%r5,[%r1+FR_RETVAL+4]
	add	%sp,FR_SIZE/4
	popn	%r1
	ret
END (_dl_runtime_profile)
#endif
