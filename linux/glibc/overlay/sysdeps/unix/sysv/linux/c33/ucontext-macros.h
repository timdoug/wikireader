/* Macros for ucontext routines. C33 version.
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

#ifndef _LINUX_C33_UCONTEXT_MACROS_H
#define _LINUX_C33_UCONTEXT_MACROS_H

#include <sysdep.h>
#include "ucontext_i.h"

/* Match UC_C33_VECTOR in the kernel signal frame.  */
#define C33_VECTOR_STATE 1

/* Save the context of the caller of the function in %r6's ucontext_t,
   including the saved SIMD registers.  Use %r5 as scratch.  */
# define SAVE_CONTEXT					\
	ld.w	%r5,C33_VECTOR_STATE		ASM_LINE_SEP	\
	xld.w	[%r6+UCONTEXT_FLAGS],%r5	ASM_LINE_SEP	\
	vst.q	[%r6+UCONTEXT_V8],%v8		ASM_LINE_SEP	\
	vst.q	[%r6+UCONTEXT_V9],%v9		ASM_LINE_SEP	\
	vst.q	[%r6+UCONTEXT_V10],%v10		ASM_LINE_SEP	\
	vst.q	[%r6+UCONTEXT_V11],%v11		ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R0],%r0		ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R1],%r1		ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R2],%r2		ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R3],%r3		ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R15],%r15		ASM_LINE_SEP	\
	ld.w	%r5,0				ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_R4],%r5		ASM_LINE_SEP	\
	ld.w	%r5,%sp				ASM_LINE_SEP	\
	add	%r5,4				ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_SP],%r5		ASM_LINE_SEP	\
	ld.w	%r5,[%sp]			ASM_LINE_SEP	\
	xld.w	[%r6+MCONTEXT_PC],%r5

/* Resume the context in %r6's ucontext_t: %r0-%r11 and %r15, the stack
   pointer and the PC. makecontext's arguments are in %r6-%r9.  */
# define RESTORE_CONTEXT				\
	xld.w	%r5,[%r6+UCONTEXT_FLAGS]	ASM_LINE_SEP	\
	and	%r5,C33_VECTOR_STATE		ASM_LINE_SEP	\
	jreq	L (skip_vectors)		ASM_LINE_SEP	\
	vld.q	%v8,[%r6+UCONTEXT_V8]		ASM_LINE_SEP	\
	vld.q	%v9,[%r6+UCONTEXT_V9]		ASM_LINE_SEP	\
	vld.q	%v10,[%r6+UCONTEXT_V10]		ASM_LINE_SEP	\
	vld.q	%v11,[%r6+UCONTEXT_V11]		ASM_LINE_SEP	\
L (skip_vectors):				ASM_LINE_SEP	\
	xld.w	%r13,[%r6+MCONTEXT_PC]		ASM_LINE_SEP	\
	xld.w	%r12,[%r6+MCONTEXT_SP]		ASM_LINE_SEP	\
	ld.w	%sp,%r12			ASM_LINE_SEP	\
	xld.w	%r0,[%r6+MCONTEXT_R0]		ASM_LINE_SEP	\
	xld.w	%r1,[%r6+MCONTEXT_R1]		ASM_LINE_SEP	\
	xld.w	%r2,[%r6+MCONTEXT_R2]		ASM_LINE_SEP	\
	xld.w	%r3,[%r6+MCONTEXT_R3]		ASM_LINE_SEP	\
	xld.w	%r4,[%r6+MCONTEXT_R4]		ASM_LINE_SEP	\
	xld.w	%r5,[%r6+MCONTEXT_R5]		ASM_LINE_SEP	\
	xld.w	%r7,[%r6+MCONTEXT_R7]		ASM_LINE_SEP	\
	xld.w	%r8,[%r6+MCONTEXT_R8]		ASM_LINE_SEP	\
	xld.w	%r9,[%r6+MCONTEXT_R9]		ASM_LINE_SEP	\
	xld.w	%r10,[%r6+MCONTEXT_R10]		ASM_LINE_SEP	\
	xld.w	%r11,[%r6+MCONTEXT_R11]		ASM_LINE_SEP	\
	xld.w	%r15,[%r6+MCONTEXT_R15]		ASM_LINE_SEP	\
	xld.w	%r6,[%r6+MCONTEXT_R6]		ASM_LINE_SEP	\
	jp	%r13

/* rt_sigprocmask (HOW, %r7, %r8, _NSIG8), with the error to
   L (syscall_error).  */
# define SIGPROCMASK(how)				\
	ld.w	%r6,how				ASM_LINE_SEP	\
	ld.w	%r9,_NSIG8			ASM_LINE_SEP	\
	xld.w	%r4,__NR_rt_sigprocmask		ASM_LINE_SEP	\
	int	0				ASM_LINE_SEP	\
	xcmp	%r4,-4096			ASM_LINE_SEP	\
	jrugt	L (syscall_error)

# define UCONTEXT_SYSCALL_ERROR				\
L (syscall_error):				ASM_LINE_SEP	\
	ld.w	%r6,%r4				ASM_LINE_SEP	\
	xjp	HIDDEN_JUMPTARGET (__syscall_error)

#endif
