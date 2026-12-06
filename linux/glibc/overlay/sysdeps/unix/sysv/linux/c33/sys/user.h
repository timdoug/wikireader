/* Definitions for C33 core dumps and ptrace.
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

#ifndef _SYS_USER_H
#define _SYS_USER_H	1

/* The kernel's struct user_pt_regs: what PTRACE_GETREGSET reads and a
   core dump holds. vector is the trap that entered the kernel and
   orig_r4 the system call number, -1 outside a call.  */
struct user_regs_struct
{
  unsigned long int r[16];
  unsigned long int alr;
  unsigned long int ahr;
  unsigned long int sp;
  unsigned long int vector;
  unsigned long int orig_r4;
  unsigned long int reserved;
  unsigned long int psr;
  unsigned long int pc;
};

#endif /* sys/user.h */
