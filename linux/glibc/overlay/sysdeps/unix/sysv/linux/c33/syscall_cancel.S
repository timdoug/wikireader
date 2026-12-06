/* Cancellable syscall wrapper. C33 version.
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
#include <descr-const.h>

/* long int __syscall_cancel_arch (int *cancelhandling,
				   __syscall_arg_t nr,
				   __syscall_arg_t arg1,
				   __syscall_arg_t arg2,
				   __syscall_arg_t arg3,
				   __syscall_arg_t arg4,
				   __syscall_arg_t arg5,
				   __syscall_arg_t arg6)

   cancelhandling, nr, arg1 and arg2 arrive in %r6-%r9 and the rest on
   the stack. A cancellation signal checks its PC against the two
   labels: before the end, the system call has not run.  */

ENTRY (__syscall_cancel_arch)

	.globl __syscall_cancel_arch_start
__syscall_cancel_arch_start:
	ld.w	%r4,[%r6]
	xand	%r4,TCB_CANCELED_BITMASK
	jrne	1f
	ld.w	%r4,%r7
	ld.w	%r6,%r8
	ld.w	%r7,%r9
	xld.w	%r8,[%sp+4]
	xld.w	%r9,[%sp+8]
	xld.w	%r10,[%sp+12]
	xld.w	%r11,[%sp+16]
	int	0

	.globl __syscall_cancel_arch_end
__syscall_cancel_arch_end:
	ret

1:	xjp	__syscall_do_cancel

END (__syscall_cancel_arch)
