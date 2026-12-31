/* System V ucontext for C33 Linux.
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

#ifndef _SYS_UCONTEXT_H
#define _SYS_UCONTEXT_H	1

#include <features.h>

#include <bits/types/sigset_t.h>
#include <bits/types/stack_t.h>

#ifdef __USE_MISC
# define __ctx(fld) fld
#else
# define __ctx(fld) __ ## fld
#endif

#ifdef __USE_MISC
/* A register as a signal frame saves it, and the 21 it saves.  */
typedef unsigned long int greg_t;
# define NGREG	21
typedef greg_t gregset_t[NGREG];
#endif

/* The kernel's struct sigcontext: %r0-%r15, the multiply-accumulate
   result's low and high words, the stack pointer, the PSR and the PC.  */
typedef struct
  {
    unsigned long int __ctx(r)[16];
    unsigned long int __ctx(alr);
    unsigned long int __ctx(ahr);
    unsigned long int __ctx(sp);
    unsigned long int __ctx(psr);
    unsigned long int __ctx(pc);
  } mcontext_t;

/* Userlevel context. The kernel's ends at a sigset_t of 64 bits.  */
typedef struct ucontext_t
  {
    unsigned long int __ctx(uc_flags);
    struct ucontext_t *uc_link;
    stack_t uc_stack;
    mcontext_t uc_mcontext;
    sigset_t uc_sigmask;
    /* A signal frame places %v8 at byte 144 from uc_sigmask (8 bytes
       of mask, 8 of return code and the first eight vectors).  Put
       the saved registers at the same offsets for swapcontext.  */
    unsigned long int __reserved[4];
    unsigned long int __v8_v11[4][4];
  } ucontext_t;

#undef __ctx

#endif /* sys/ucontext.h */
