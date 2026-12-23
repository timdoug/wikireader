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
#define HAVE_ELF_HWCAP          1

/* linux/arch/c33/include/uapi/asm/elf.h: one word of pt_regs each. */
typedef struct target_elf_gregset_t {
    struct target_user_pt_regs pt;
} target_elf_gregset_t;

#endif
