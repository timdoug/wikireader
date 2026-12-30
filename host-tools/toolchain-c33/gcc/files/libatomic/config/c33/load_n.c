/* Eight-byte atomic loads for the C33.
   Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of the GNU Atomic Library (libatomic).

   Libatomic is free software; you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3 of the License, or
   (at your option) any later version.

   Libatomic is distributed in the hope that it will be useful, but WITHOUT ANY
   WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
   FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
   more details.

   Under Section 7 of GPL version 3, you are granted additional
   permissions described in the GCC Runtime Library Exception, version
   3.1, as published by the Free Software Foundation.

   You should have received a copy of the GNU General Public License and
   a copy of the GCC Runtime Library Exception along with this program;
   see the files COPYING3 and COPYING.RUNTIME respectively.  If not, see
   <http://www.gnu.org/licenses/>.  */

#include <libatomic_i.h>

/* The generic load is a compare-and-swap, which would store to an object
   that can be in read-only memory.  */

#if !DONE && N == 8
UTYPE
SIZE(libat_load) (UTYPE *mptr, int smodel)
{
  UTYPE val;

  pre_barrier (smodel);
  val = c33_load_8 (mptr);
  post_barrier (smodel);
  return val;
}

#define DONE 1
#endif /* N == 8 */

#include "../../load_n.c"
