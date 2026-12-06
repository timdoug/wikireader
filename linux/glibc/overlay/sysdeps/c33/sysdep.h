/* Assembler macros for C33.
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

#include <sysdeps/generic/sysdep.h>

#ifdef __ASSEMBLER__

# define ASM_SIZE_DIRECTIVE(name) .size name,.-name

/* A function is 4-byte aligned, so the word after a %pc read in the delay
   slot of jp.d at its start is aligned.  */
# define ENTRY(name)					\
	.align 2				ASM_LINE_SEP	\
	.globl C_SYMBOL_NAME(name)		ASM_LINE_SEP	\
	.type C_SYMBOL_NAME(name),@function	ASM_LINE_SEP	\
	C_LABEL(name)				ASM_LINE_SEP	\
	cfi_startproc				ASM_LINE_SEP	\
	CALL_MCOUNT

# undef END
# define END(name)					\
	cfi_endproc				ASM_LINE_SEP	\
	ASM_SIZE_DIRECTIVE(name)

# define L(label) .L##label

# define CALL_MCOUNT

/* The DWARF column of the return address, one past the hard registers.  */
# define C33_RA_COLUMN	22

/* Set %r15 to this module's __dp, as a function's entry does: a %pc read
   in the delay slot of jp.d gives the address of the word after the
   slot, which holds __dp's offset from there. This must start a
   function (ENTRY aligns the word) and uses %r14.  */
# define C33_LOAD_DP					\
	jp.d	1f				ASM_LINE_SEP	\
	ld.w	%r14,%pc			ASM_LINE_SEP	\
	.long	__dp-.				ASM_LINE_SEP	\
1:	ld.w	%r15,[%r14]			ASM_LINE_SEP	\
	add	%r15,%r14

#endif	/* __ASSEMBLER__ */
