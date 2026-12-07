/* Machine-dependent ELF dynamic relocation inline functions. C33 version.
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

#ifndef dl_machine_h
#define dl_machine_h

#define ELF_MACHINE_NAME "c33"

#include <string.h>
#include <link.h>
#include <dl-tls.h>
#include <dl-static-tls.h>
#include <dl-machine-rel.h>

/* The C33 Linux ELF ABI (the C33 toolchain's gcc/ABI.md): objects for the
   extended core, which carries 'M' in the top byte of e_flags, and not
   FDPIC objects, which are the PE core's.  */
static inline int __attribute__ ((unused))
elf_machine_matches_host (const ElfW(Ehdr) *ehdr)
{
  return (ehdr->e_machine == EM_SE_C33
	  && (ehdr->e_flags >> EF_C33_CORE_SHIFT) == EF_C33_CORE_MMU
	  && (ehdr->e_flags & EF_C33_FDPIC) == 0);
}

/* Return the run-time load address of the shared object. The address of
   a hidden symbol is %r15 plus a link-time constant, which needs no
   relocation.  */
static inline ElfW(Addr) __attribute__ ((unused))
elf_machine_load_address (void)
{
  extern const ElfW(Ehdr) __ehdr_start attribute_hidden;
  return (ElfW(Addr)) &__ehdr_start;
}

/* Return the link-time address of _DYNAMIC.  */
static inline ElfW(Addr) __attribute__ ((unused))
elf_machine_dynamic (void)
{
  extern ElfW(Dyn) _DYNAMIC[] attribute_hidden;
  return (ElfW(Addr)) _DYNAMIC - elf_machine_load_address ();
}

/* A .plt entry reaches a .got.plt word PC-relative and jumps through it.
   Until the word is resolved it holds the address of the head of .plt,
   which enters the resolver named by the third word of .got.plt with the
   module's link map in the second (dl-trampoline.S).  */
static inline int __attribute__ ((unused, always_inline))
elf_machine_runtime_setup (struct link_map *l, struct r_scope_elem *scope[],
			   int lazy, int profile)
{
#ifndef RTLD_BOOTSTRAP
  if (l->l_info[DT_JMPREL] != NULL && lazy)
    {
      extern void _dl_runtime_resolve (void) attribute_hidden;
      extern void _dl_runtime_profile (void) attribute_hidden;
      ElfW(Addr) *got = (ElfW(Addr) *) D_PTR (l, l_info[DT_PLTGOT]);

      got[1] = (ElfW(Addr)) l;
# ifdef SHARED
      if (__glibc_unlikely (profile))
	{
	  got[2] = (ElfW(Addr)) &_dl_runtime_profile;
	  if (GLRO(dl_profile) != NULL
	      && _dl_name_match_p (GLRO(dl_profile), l))
	    GL(dl_profile_map) = l;
	}
      else
# endif
	got[2] = (ElfW(Addr)) &_dl_runtime_resolve;
    }
#endif
  return lazy;
}

/* ld.so's entry: the kernel enters with the stack holding argc and the
   rest, as for a program (start.S).  _dl_start relocates ld.so, loads
   the program and its libraries and returns the program's entry point;
   _dl_init (main_map, argc, argv, envp) runs the libraries' initializers;
   then the program is entered with the stack as the kernel left it and
   the address of _dl_fini in %r9.  _dl_start may remove arguments, when
   ld.so runs as a program, so argc is read after it.  %r15 holds ld.so's
   __dp throughout: each of ld.so's own functions computes the same.  */
#define RTLD_START asm ("\
	.text\n\
	.globl _start\n\
	.type _start, @function\n\
	.align 2\n\
_start:\n\
	jp.d	1f\n\
	ld.w	%r14,%pc\n\
	.long	__dp-.\n\
1:	ld.w	%r15,[%r14]\n\
	add	%r15,%r14\n\
	ld.w	%r1,%sp\n\
	ld.w	%r6,%sp\n\
	ld.w	%r4,%sp\n\
	and	%r4,-16\n\
	ld.w	%sp,%r4\n\
	xcall	_dl_start\n\
	ld.w	%r0,%r4\n\
	ext	doff_hi(_rtld_local)\n\
	ext	doff_lo(_rtld_local)\n\
	ld.w	%r6,[%r15]\n\
	ld.w	%r7,[%r1]\n\
	ld.w	%r8,%r1\n\
	add	%r8,4\n\
	ld.w	%r9,%r7\n\
	sll	%r9,2\n\
	add	%r9,%r8\n\
	add	%r9,4\n\
	xcall	_dl_init\n\
	ld.w	%r9,%r15\n\
	ext	dpoff_h(_dl_fini)\n\
	ext	dpoff_m(_dl_fini)\n\
	add	%r9,dpoff_l(_dl_fini)\n\
	ld.w	%sp,%r1\n\
	jp	%r0\n\
	.size _start, .-_start\n\
	.previous\n\
");

/* ELF_RTYPE_CLASS_PLT iff TYPE describes relocation of a PLT entry, so
   PLT entries should not be allowed to define the value. The C33 has
   no copy relocations: executables are position-independent.  */
#define elf_machine_type_class(type)				\
  (((type) == R_C33_JMP_SLOT					\
    || (type) == R_C33_TLS_DTPMOD32				\
    || (type) == R_C33_TLS_DTPREL32				\
    || (type) == R_C33_TLS_TPREL32) * ELF_RTYPE_CLASS_PLT)

/* A reloc type used for ld.so cmdline arg lookups to reject PLT entries.  */
#define ELF_MACHINE_JMP_SLOT	R_C33_JMP_SLOT

/* Fixup a PLT entry to bounce directly to the function at VALUE.  */
static inline ElfW(Addr)
elf_machine_fixup_plt (struct link_map *map, lookup_t t,
		       const ElfW(Sym) *refsym, const ElfW(Sym) *sym,
		       const ElfW(Rela) *reloc,
		       ElfW(Addr) *reloc_addr, ElfW(Addr) value)
{
  return *reloc_addr = value;
}

/* Return the final value of a plt relocation.  */
static inline ElfW(Addr)
elf_machine_plt_value (struct link_map *map, const ElfW(Rela) *reloc,
		       ElfW(Addr) value)
{
  return value + reloc->r_addend;
}

/* Names of the architecture-specific auditing callback functions.  */
#define ARCH_LA_PLTENTER c33_gnu_pltenter
#define ARCH_LA_PLTEXIT c33_gnu_pltexit

#endif /* !dl_machine_h */

#ifdef RESOLVE_MAP

/* Perform the relocation specified by RELOC and SYM (which is fully
   resolved). MAP is the object containing the reloc.  */
static inline void __attribute__ ((always_inline))
elf_machine_rela (struct link_map *map, struct r_scope_elem *scope[],
		  const ElfW(Rela) *reloc, const ElfW(Sym) *sym,
		  const struct r_found_version *version,
		  void *const reloc_addr_arg, int skip_ifunc)
{
  ElfW(Addr) *const reloc_addr = reloc_addr_arg;
  const unsigned int r_type = ELFW (R_TYPE) (reloc->r_info);

  if (__glibc_likely (r_type == R_C33_RELATIVE))
    {
      *reloc_addr = map->l_addr + reloc->r_addend;
      return;
    }
  if (__glibc_unlikely (r_type == R_C33_NONE))
    return;

  struct link_map *sym_map = RESOLVE_MAP (map, scope, &sym, version, r_type);
  ElfW(Addr) value = SYMBOL_ADDRESS (sym_map, sym, true);

  switch (r_type)
    {
    case R_C33_32:
    case R_C33_JMP_SLOT:
      *reloc_addr = value + reloc->r_addend;
      break;

    case R_C33_TLS_DTPMOD32:
      if (sym_map != NULL)
	*reloc_addr = sym_map->l_tls_modid;
      break;

    case R_C33_TLS_DTPREL32:
      if (sym != NULL)
	*reloc_addr = sym->st_value + reloc->r_addend;
      break;

    case R_C33_TLS_TPREL32:
      if (sym != NULL)
	{
	  CHECK_STATIC_TLS (map, sym_map);
	  *reloc_addr = sym_map->l_tls_offset + sym->st_value
			+ reloc->r_addend;
	}
      break;

    default:
      _dl_reloc_bad_type (map, r_type, 0);
      break;
    }
}

static inline void __attribute__ ((always_inline))
elf_machine_rela_relative (ElfW(Addr) l_addr, const ElfW(Rela) *reloc,
			   void *const reloc_addr_arg)
{
  ElfW(Addr) *const reloc_addr = reloc_addr_arg;
  *reloc_addr = l_addr + reloc->r_addend;
}

/* A PLT relocation left for later: the .got.plt word holds the link-time
   address of the head of .plt.  */
static inline void __attribute__ ((always_inline))
elf_machine_lazy_rel (struct link_map *map, struct r_scope_elem *scope[],
		      ElfW(Addr) l_addr, const ElfW(Rela) *reloc,
		      int skip_ifunc)
{
  ElfW(Addr) *const reloc_addr = (void *) (l_addr + reloc->r_offset);
  const unsigned int r_type = ELFW (R_TYPE) (reloc->r_info);

  if (__glibc_likely (r_type == R_C33_JMP_SLOT))
    *reloc_addr += l_addr;
  else if (r_type != R_C33_NONE)
    _dl_reloc_bad_type (map, r_type, 1);
}

#endif /* RESOLVE_MAP */
