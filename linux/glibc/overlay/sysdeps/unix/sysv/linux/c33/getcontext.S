/* Save current context. C33 version.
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

/* int getcontext (ucontext_t *ucp)  */
ENTRY (__getcontext)
	SAVE_CONTEXT
	/* rt_sigprocmask (SIG_BLOCK, NULL, &ucp->uc_sigmask, _NSIG8).  */
	ld.w	%r8,%r6
	xadd	%r8,UCONTEXT_SIGMASK
	ld.w	%r7,0
	SIGPROCMASK (SIG_BLOCK)
	ld.w	%r4,0
	ret
	UCONTEXT_SYSCALL_ERROR
END (__getcontext)
weak_alias (__getcontext, getcontext)
