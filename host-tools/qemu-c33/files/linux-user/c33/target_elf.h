/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef C33_TARGET_ELF_H
#define C33_TARGET_ELF_H

#include "target_ptrace.h"

#define ELF_MACHINE             EM_SE_C33
#define ELF_CLASS               ELFCLASS32

/*
 * e_flags bits 31-24 name the core; the extended core's programs carry
 * 'M'. FDPIC programs are the PE core's, for the kernel without an MMU.
 */
#define EF_C33_FDPIC            0x00000001
#define EF_C33_CORE_SHIFT       24
#define EF_C33_CORE_MMU         'M'
#define elf_check_abi(x) \
    (!((x) & EF_C33_FDPIC) && ((x) >> EF_C33_CORE_SHIFT) == EF_C33_CORE_MMU)

#define HAVE_ELF_CORE_DUMP      1
#define elf_core_eflags(info)   ((info)->elf_flags)

/* linux/arch/c33/include/uapi/asm/elf.h: one word of pt_regs each. */
typedef struct target_elf_gregset_t {
    struct target_user_pt_regs pt;
} target_elf_gregset_t;

/* Linux exposes the shared FP and SIMD bank as NT_C33_VECTOR. */
#define HAVE_ELF_CORE_FPREGS    1
#define ELF_CORE_FPREGSET_NAME  "LINUX"
#define ELF_CORE_FPREGSET_TYPE  0xc33

typedef struct target_elf_fpregset_t {
    abi_ulong v[16][4];
} target_elf_fpregset_t;

#endif
