/* longjmp for C33.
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
#include <jmpbuf-offsets.h>

/* void __longjmp (__jmp_buf env, int val): return VAL, or 1 for 0, from
   the setjmp that filled ENV.  */
ENTRY (__longjmp)
	ld.w	%r4,%r7
	cmp	%r4,0
	jrne	1f
	ld.w	%r4,1
1:	ld.w	%r0,[%r6]
	xld.w	%r1,[%r6+JB_R1*4]
	xld.w	%r2,[%r6+JB_R2*4]
	xld.w	%r3,[%r6+JB_R3*4]
	vld.q	%v8,[%r6+JB_V8*4]
	vld.q	%v9,[%r6+JB_V9*4]
	vld.q	%v10,[%r6+JB_V10*4]
	vld.q	%v11,[%r6+JB_V11*4]
	xld.w	%r5,[%r6+JB_PC*4]
	xld.w	%r7,[%r6+JB_SP*4]
	ld.w	%sp,%r7
	/* setjmp's return: its CFA is the stack pointer it saved, and the
	   return address is in %r5.  */
	cfi_def_cfa (%sp, 0)
	cfi_register (C33_RA_COLUMN, %r5)
	jp	%r5
END (__longjmp)
