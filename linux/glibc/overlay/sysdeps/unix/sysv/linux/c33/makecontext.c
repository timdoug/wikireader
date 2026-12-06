/* Create new context. C33 version.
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
#include <stdarg.h>
#include <stdint.h>
#include <sys/ucontext.h>

/* setcontext resumes UCP at __startcontext, which calls FUNC with the
   first four arguments in %r6-%r9 and the rest on the stack, 16-byte
   aligned, and then resumes uc_link or exits.  */
void
__makecontext (ucontext_t *ucp, void (*func) (void), int argc, ...)
{
  extern void __startcontext (void) attribute_hidden;
  unsigned long int sp, *stack_args;
  va_list ap;
  int i;

  sp = (unsigned long int) ucp->uc_stack.ss_sp + ucp->uc_stack.ss_size;
  sp &= -16UL;
  if (argc > 4)
    sp -= ((argc - 4) * sizeof (unsigned long int) + 15) & -16UL;
  stack_args = (unsigned long int *) sp;

  ucp->uc_mcontext.sp = sp;
  ucp->uc_mcontext.pc = (unsigned long int) &__startcontext;
  ucp->uc_mcontext.r[0] = (unsigned long int) func;
  ucp->uc_mcontext.r[1] = (unsigned long int) ucp->uc_link;

  va_start (ap, argc);
  for (i = 0; i < argc; i++)
    {
      unsigned long int arg = va_arg (ap, unsigned long int);
      if (i < 4)
	ucp->uc_mcontext.r[6 + i] = arg;
      else
	stack_args[i - 4] = arg;
    }
  va_end (ap);
}

weak_alias (__makecontext, makecontext)
