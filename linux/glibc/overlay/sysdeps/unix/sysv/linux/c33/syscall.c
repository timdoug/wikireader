/* System call interface. C33 version.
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

#include <stdarg.h>
#include <sysdep.h>

/* A variadic function's arguments are all on the stack (the C33
   toolchain's gcc/ABI.md), so syscall reads all six; the kernel uses as
   many as the call takes.  */
long int
syscall (long int number, ...)
{
  va_list ap;
  long int a0, a1, a2, a3, a4, a5, ret;

  va_start (ap, number);
  a0 = va_arg (ap, long int);
  a1 = va_arg (ap, long int);
  a2 = va_arg (ap, long int);
  a3 = va_arg (ap, long int);
  a4 = va_arg (ap, long int);
  a5 = va_arg (ap, long int);
  va_end (ap);

  ret = INTERNAL_SYSCALL_NCS (number, 6, a0, a1, a2, a3, a4, a5);
  if (INTERNAL_SYSCALL_ERROR_P (ret))
    return __syscall_error (ret);
  return ret;
}
