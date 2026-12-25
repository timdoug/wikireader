/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_ELF_H
#define _ASM_C33_ELF_H
#include <uapi/asm/elf.h>
#include <asm/ptrace.h>
#define ELF_CLASS ELFCLASS32
#define ELF_DATA ELFDATA2LSB
#define ELF_ARCH EM_SE_C33
#define ELF_EXEC_PAGESIZE PAGE_SIZE
#ifdef CONFIG_MMU
/* binfmt_elf places a PIE program two thirds of the way up. */
#define ELF_ET_DYN_BASE (TASK_SIZE / 3 * 2)
#else
#define ELF_ET_DYN_BASE 0
#endif
#ifdef CONFIG_C33_MMU
#include <asm/c33-mmu.h>
#include <uapi/asm/hwcap.h>
/* The upper half of CPUID reads as zero on the original core. */
#define ELF_HWCAP ((c33_read_sreg(C33_SREG_CPUID) >> 16) & \
		   (HWCAP_C33_ALIGN | HWCAP_C33_FILL | \
		    HWCAP_C33_COPY | HWCAP_C33_COPYU | HWCAP_C33_PIXEL | \
		    HWCAP_C33_DIVREM | HWCAP_C33_BINARY32 | HWCAP_C33_PACK565 | \
		    HWCAP_C33_CRC32 | HWCAP_C33_COPY565 | HWCAP_C33_ZCOUNT))
#else
#define ELF_HWCAP 0
#endif
#define ELF_PLATFORM NULL

/*
 * FDPIC programs, whose segments go anywhere, say so in e_flags.  The kernel
 * hands one the load maps of itself and of its interpreter, and the dynamic
 * section, in the first three argument registers; the program works out its
 * own %r15 from them.
 */
#define EF_C33_FDPIC 0x00000001
#define elf_check_fdpic(x) ((x)->e_flags & EF_C33_FDPIC)
#define ELF_FDPIC_CORE_EFLAGS EF_C33_FDPIC
#define ELF_FDPIC_PLAT_INIT(_regs, _exec_map_addr, _interp_map_addr,	\
			    _dynamic_addr)				\
	do {								\
		(_regs)->r[6] = (_exec_map_addr);			\
		(_regs)->r[7] = (_interp_map_addr);			\
		(_regs)->r[8] = (_dynamic_addr);			\
	} while (0)
#ifdef CONFIG_SMP
void c33_set_elf_abi(bool fdpic);
#define SET_PERSONALITY(ex) do {					\
	set_personality(PER_LINUX);					\
	c33_set_elf_abi(elf_check_fdpic(&(ex)));			\
} while (0)
#else
#define SET_PERSONALITY(ex) set_personality(PER_LINUX)
#endif

/*
 * The top byte of e_flags is the core an object is built for.  'M' is
 * the extended core's C33 Linux ELF ABI (kv260/MMU.md), which binfmt_elf
 * loads; binfmt_elf_fdpic loads FDPIC programs.
 */
#define EF_C33_CORE_SHIFT 24
#define EF_C33_CORE_MMU 'M'
#ifdef CONFIG_C33_MMU
#define elf_check_arch(x) ((x)->e_machine == ELF_ARCH &&		\
	(elf_check_fdpic(x) ||						\
	 ((x)->e_flags >> EF_C33_CORE_SHIFT) == EF_C33_CORE_MMU))
#else
#define elf_check_arch(x) ((x)->e_machine == ELF_ARCH)
#endif

#ifdef CONFIG_MMU
/* The legacy thread-pointer page (kv260/MMU.md 9.3). */
#define ARCH_HAS_SETUP_ADDITIONAL_PAGES 1
struct linux_binprm;
int arch_setup_additional_pages(struct linux_binprm *bprm, int uses_interp);
#endif
#endif
