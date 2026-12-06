/* Save and set current context. C33 version.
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

/* int swapcontext (ucontext_t *oucp, const ucontext_t *ucp)  */
ENTRY (__swapcontext)
	SAVE_CONTEXT
	ld.w	%r12,%r7
	/* rt_sigprocmask (SIG_SETMASK, &ucp->uc_sigmask,
			   &oucp->uc_sigmask, _NSIG8).  */
	ld.w	%r8,%r6
	xadd	%r8,UCONTEXT_SIGMASK
	xadd	%r7,UCONTEXT_SIGMASK
	SIGPROCMASK (SIG_SETMASK)
	ld.w	%r6,%r12
	RESTORE_CONTEXT
	UCONTEXT_SYSCALL_ERROR
END (__swapcontext)
weak_alias (__swapcontext, swapcontext)
