/* Wrapper around clone system call. C33 version.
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
#define _ERRNO_H	1
#include <bits/errno.h>

/* int clone (int (*fn) (void *arg), void *child_stack, int flags,
	      void *arg, ... pid_t *ptid, void *tls, pid_t *ctid);

   fn, child_stack and flags arrive in %r6-%r8. arg, a variadic
   function's last named argument, is on the stack above the return
   address, followed by ptid, tls and ctid. The kernel takes flags, the
   stack, ptid, ctid and tls in %r6-%r10 and gives the child a copy of
   every register, so fn and arg cross in %r0 and %r1.  */

ENTRY (__clone)
	cmp	%r6,0
	jreq	L (einval)
	cmp	%r7,0
	jreq	L (einval)
	pushn	%r1
	cfi_adjust_cfa_offset (8)
	cfi_rel_offset (%r0, 0)
	cfi_rel_offset (%r1, 4)
	ld.w	%r0,%r6
	xld.w	%r1,[%sp+12]
	ld.w	%r6,%r8
	ld.w	%r4,%r7
	and	%r4,-16
	ld.w	%r7,%r4
	xld.w	%r8,[%sp+16]
	xld.w	%r10,[%sp+20]
	xld.w	%r9,[%sp+24]
	xld.w	%r4,__NR_clone
	int	0
	cmp	%r4,0
	jreq	L (child)
	popn	%r1
	cfi_adjust_cfa_offset (-8)
	cfi_restore (%r0)
	cfi_restore (%r1)
	xcmp	%r4,-4096
	jrugt	L (syscall_error)
	ret

L (einval):
	xld.w	%r4,-EINVAL
L (syscall_error):
	ld.w	%r6,%r4
	xjp	HIDDEN_JUMPTARGET (__syscall_error)

	/* The child, on its new stack: the outermost frame of its thread.  */
L (child):
	cfi_undefined (C33_RA_COLUMN)
	ld.w	%r6,%r1
	call	%r0
	ld.w	%r6,%r4
	xld.w	%r4,__NR_exit
	int	0
	int	3
END (__clone)

libc_hidden_def (__clone)
weak_alias (__clone, clone)
