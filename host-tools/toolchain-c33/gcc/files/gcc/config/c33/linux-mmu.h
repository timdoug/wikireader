/* Definitions for C33 Linux on the extended core, after c33/linux.h.
   Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of GCC.

   GCC is free software; you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published
   by the Free Software Foundation; either version 3, or (at your
   option) any later version.

   GCC is distributed in the hope that it will be useful, but WITHOUT
   ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
   or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public
   License for more details.

   Under Section 7 of GPL version 3, you are granted additional
   permissions described in the GCC Runtime Library Exception, version
   3.1, as published by the Free Software Foundation.

   You should have received a copy of the GNU General Public License and
   a copy of the GCC Runtime Library Exception along with this program;
   see the files COPYING3 and COPYING.RUNTIME respectively.  If not, see
   <http://www.gnu.org/licenses/>.  */

/* The extended core (kv260/MMU.md) has an MMU, so its Linux runs ordinary
   ELF programs: the C33 Linux ELF ABI.  Code is -msep-data code, and every
   function that reaches its data computes %r15 at entry, PC-relative
   (c33_output_function_prologue).  Function pointers are entry addresses,
   a call into another module goes through a PC-relative PLT entry, and
   the caller restores %r15 after it.  Executables are PIE unless linked
   -static. Atomics are ll.w/sc.w loops and the thread pointer is %tp.
   The C library is glibc for c33mmu-*-linux-gnu and musl for
   c33mmu-*-linux-musl, and the dynamic linker is that library's.  */

#define GLIBC_DYNAMIC_LINKER "/lib/ld-linux-c33mmu.so.1"
#undef MUSL_DYNAMIC_LINKER
#define MUSL_DYNAMIC_LINKER "/lib/ld-musl-c33mmu.so.1"
#undef C33_DYNAMIC_LINKER
#define C33_DYNAMIC_LINKER GNU_USER_DYNAMIC_LINKER

#undef DRIVER_SELF_SPECS
#define DRIVER_SELF_SPECS				\
  "%{!mcore=*:-mcore=c33mmu}",				\
  "%{!mno-sep-data:%{!medda32:-msep-data}}"

#undef TARGET_OS_CPP_BUILTINS
#define TARGET_OS_CPP_BUILTINS()			\
  do							\
    {							\
      GNU_USER_TARGET_OS_CPP_BUILTINS ();		\
    }							\
  while (0)

/* musl's crt1.o, Scrt1.o for PIE and rcrt1.o for static PIE, and the
   crtbegin that matches.  */
#undef STARTFILE_SPEC
#define STARTFILE_SPEC GNU_USER_TARGET_STARTFILE_SPEC
#undef ENDFILE_SPEC
#define ENDFILE_SPEC GNU_USER_TARGET_ENDFILE_SPEC

/* The unwind tables are PC-relative (c33.h), so the unwinder has no use
   for a data base.  */
#undef CRT_GET_RFIB_DATA

#undef LINK_SPEC
#define LINK_SPEC "-m c33linux %{shared} %{static} \
  %{!shared:%{!static:%{!static-pie:%{rdynamic:-export-dynamic} \
    -dynamic-linker " C33_DYNAMIC_LINKER "}}} \
  %{static-pie:-static -pie --no-dynamic-linker -z text} \
  %{!r:--eh-frame-hdr}"
