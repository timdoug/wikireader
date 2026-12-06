/* Startup code for C33 ELF programs.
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

   In addition to the permissions in the GNU Lesser General Public
   License, the Free Software Foundation gives you unlimited
   permission to link the compiled version of this file with other
   programs, and to distribute those programs without any restriction
   coming from the use of this file. (The GNU Lesser General Public
   License restrictions do apply in other respects; for example, they
   cover modification of the file, and distribution when not linked
   into another program.)

   Note that people who make modified versions of this file are not
   obligated to grant this special exception for their modified
   versions; it is their choice whether to do so. The GNU Lesser
   General Public License gives permission to release a modified
   version without this exception; this exception also makes it
   possible to release a modified version which carries forward this
   exception.

   You should have received a copy of the GNU Lesser General Public
   License along with the GNU C Library.  If not, see
   <https://www.gnu.org/licenses/>.  */

#include <sysdep.h>

/* The kernel enters with the stack holding argc, the argument pointers
   and a null, the environment pointers and a null, and the auxiliary
   vector, and every register but %sp zero. ld.so enters a dynamically
   linked program the same way, with the address of its _dl_fini in %r9.

   __libc_start_main (main, argc, argv, init, fini, rtld_fini, stack_end)
   takes the first four in %r6-%r9 and the rest on the stack, which is
   16-byte aligned at the call. init and fini are unused.  */

ENTRY (_start)
	/* The outermost frame.  */
	cfi_undefined (C33_RA_COLUMN)
	C33_LOAD_DP
	ld.w	%r5,%sp
	ld.w	%r4,%sp
	and	%r4,-16
	sub	%r4,16
	ld.w	%sp,%r4
	ld.w	%r4,0
	ld.w	[%sp],%r4
	xld.w	[%sp+4],%r9
	xld.w	[%sp+8],%r5
	ld.w	%r7,[%r5]
	ld.w	%r8,%r5
	add	%r8,4
	ld.w	%r9,0
	ext	doff_hi(.Lmain)
	ext	doff_lo(.Lmain)
	ld.w	%r6,[%r15]
	xcall	__libc_start_main
	/* __libc_start_main does not return.  */
	int	3
END (_start)

/* main, which may be in a shared library, as a word the dynamic linker
   relocates.  */
	.section .data.rel.ro.local,"aw"
	.align 2
.Lmain:
	.long	main

/* Define a symbol for the first piece of initialized data.  */
	.data
	.globl __data_start
__data_start:
	.long 0
	.weak data_start
	data_start = __data_start
