/* Set current context. C33 version.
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

#include "ucontext-macros.h"

/* int setcontext (const ucontext_t *ucp): resume UCP, and return only
   for an error.  */
ENTRY (__setcontext)
	ld.w	%r12,%r6
	/* rt_sigprocmask (SIG_SETMASK, &ucp->uc_sigmask, NULL, _NSIG8).  */
	ld.w	%r7,%r6
	xadd	%r7,UCONTEXT_SIGMASK
	ld.w	%r8,0
	SIGPROCMASK (SIG_SETMASK)
	ld.w	%r6,%r12
	RESTORE_CONTEXT
	UCONTEXT_SYSCALL_ERROR
END (__setcontext)
weak_alias (__setcontext, setcontext)

/* A context makecontext made starts here, with the function in %r0, the
   context to resume after it in %r1 and its arguments in %r6-%r9 and on
   the stack.  */
ENTRY (__startcontext)
	/* The outermost frame.  */
	cfi_undefined (C33_RA_COLUMN)
	call	%r0
	ld.w	%r6,%r1
	cmp	%r6,0
	jreq	1f
	xcall	__setcontext
	/* setcontext returns only for an error.  */
	ld.w	%r6,%r4
1:	xcall	HIDDEN_JUMPTARGET (exit)
	int	3
END (__startcontext)
