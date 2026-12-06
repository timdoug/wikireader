/* vfork for C33 Linux.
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
#define _SIGNAL_H
#include <bits/signum-arch.h>

#define CLONE_VM	0x00000100
#define CLONE_VFORK	0x00004000

/* The child runs on the parent's stack until it calls execve or _exit,
   and would pop and then overwrite the return address the call left
   there while the parent waits. The return address crosses the system
   call in %r12, which the kernel preserves, and each process pushes its
   own back.  */
ENTRY (__vfork)
	pop	%r12
	cfi_adjust_cfa_offset (-4)
	cfi_register (C33_RA_COLUMN, %r12)
	xld.w	%r6,CLONE_VM | CLONE_VFORK | SIGCHLD
	ld.w	%r7,0
	ld.w	%r8,0
	ld.w	%r9,0
	ld.w	%r10,0
	xld.w	%r4,__NR_clone
	int	0
	push	%r12
	cfi_adjust_cfa_offset (4)
	cfi_restore (C33_RA_COLUMN)
	xcmp	%r4,-4096
	jrugt	L (syscall_error)
	ret
L (syscall_error):
	ld.w	%r6,%r4
	xjp	HIDDEN_JUMPTARGET (__syscall_error)
END (__vfork)
libc_hidden_def (__vfork)

weak_alias (__vfork, vfork)
strong_alias (__vfork, __libc_vfork)
