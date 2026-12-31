/* Machine-specific declarations for dynamic linker interface. C33 version.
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

#ifndef	_LINK_H
# error "Never include <bits/link.h> directly; use <link.h> instead."
#endif

/* Include the integer arguments that span %r9 and the independent FP
   slots.  A float occupies the low word of its slot.  */
typedef struct La_c33_regs
{
  uint32_t lr_reg[7];
  uint32_t lr_sp;
  uint64_t lr_fp[8];
} La_c33_regs;

typedef struct La_c33_retval
{
  uint32_t lrv_reg[2];
  uint64_t lrv_fp;
} La_c33_retval;

__BEGIN_DECLS

extern ElfW(Addr) la_c33_gnu_pltenter (ElfW(Sym) *__sym, unsigned int __ndx,
				       uintptr_t *__refcook,
				       uintptr_t *__defcook,
				       La_c33_regs *__regs,
				       unsigned int *__flags,
				       const char *__symname,
				       long int *__framesizep);
extern unsigned int la_c33_gnu_pltexit (ElfW(Sym) *__sym, unsigned int __ndx,
					uintptr_t *__refcook,
					uintptr_t *__defcook,
					const La_c33_regs *__inregs,
					La_c33_retval *__outregs,
					const char *__symname);

__END_DECLS
