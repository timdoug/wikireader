/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_MMU_H
#define _ASM_C33_MMU_H

#ifndef CONFIG_MMU
#include <asm-generic/mmu.h>
#else
#ifndef __ASSEMBLY__
typedef struct {
#ifdef CONFIG_BINFMT_ELF_FDPIC
	unsigned long exec_fdpic_loadmap;
	unsigned long interp_fdpic_loadmap;
#endif
	/*
	 * The page mapped at C33_TLS_PAGE for FDPIC programs, whose thread
	 * pointer is the word at C33_TLS_SLOT_ADDRESS (kv260/MMU.md 9.3).
	 */
	struct page *tls_page;
	/* Where the process's sigreturn page is mapped. */
	unsigned long sigreturn;
	/* First virtual page after the last executable fault window. */
	unsigned long exec_fault_end;
} mm_context_t;
#endif
#endif

#endif /* _ASM_C33_MMU_H */
