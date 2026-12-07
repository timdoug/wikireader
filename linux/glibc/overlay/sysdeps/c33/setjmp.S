/* setjmp for C33.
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

/* int setjmp (jmp_buf env): __sigsetjmp (env, 1).  */
ENTRY (setjmp)
	ld.w	%r7,1
	xjp	HIDDEN_JUMPTARGET (__sigsetjmp)
END (setjmp)

/* int _setjmp (jmp_buf env): __sigsetjmp (env, 0).  */
ENTRY (_setjmp)
	ld.w	%r7,0
	xjp	HIDDEN_JUMPTARGET (__sigsetjmp)
END (_setjmp)
libc_hidden_def (_setjmp)

/* int __sigsetjmp (jmp_buf env, int savemask): save %r0-%r3, the stack
   pointer of the caller of setjmp, past the return address the call
   pushed, and that return address; then __sigjmp_save (env, savemask)
   saves the signal mask if asked and returns 0 to the caller of setjmp,
   whose return address is still on the stack.  %r15 is not saved: a
   caller restores its own after setjmp returns, either time.  */
ENTRY (__sigsetjmp)
	ld.w	[%r6],%r0
	xld.w	[%r6+JB_R1*4],%r1
	xld.w	[%r6+JB_R2*4],%r2
	xld.w	[%r6+JB_R3*4],%r3
	ld.w	%r4,%sp
	add	%r4,4
	xld.w	[%r6+JB_SP*4],%r4
	ld.w	%r4,[%sp]
	xld.w	[%r6+JB_PC*4],%r4
	xjp	__sigjmp_save
END (__sigsetjmp)
hidden_def (__sigsetjmp)
