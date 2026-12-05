/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_PGALLOC_H
#define _ASM_C33_PGALLOC_H

#ifdef CONFIG_MMU
#include <linux/mm.h>
#include <linux/string.h>
#include <asm/pgtable.h>
#include <asm-generic/pgalloc.h>

static inline void pmd_populate_kernel(struct mm_struct *mm, pmd_t *pmd,
				       pte_t *pte)
{
	set_pmd(pmd, __pmd((virt_to_pfn(pte) << _PAGE_PFN_SHIFT) |
			   _PAGE_KERNEL_TABLE));
}

static inline void pmd_populate(struct mm_struct *mm, pmd_t *pmd,
				pgtable_t pte)
{
	set_pmd(pmd, __pmd((page_to_pfn(pte) << _PAGE_PFN_SHIFT) |
			   _PAGE_TABLE));
}

/*
 * Every second-level table of the kernel's half exists from boot
 * (paging_init()), so a copy of swapper_pg_dir's upper half stays current.
 */
static inline pgd_t *pgd_alloc(struct mm_struct *mm)
{
	pgd_t *pgd = __pgd_alloc(mm, 0);

	if (pgd)
		memcpy(pgd + USER_PTRS_PER_PGD,
		       swapper_pg_dir + USER_PTRS_PER_PGD,
		       (PTRS_PER_PGD - USER_PTRS_PER_PGD) * sizeof(pgd_t));
	return pgd;
}

#define __pte_free_tlb(tlb, pte, addr) \
	tlb_remove_ptdesc((tlb), page_ptdesc(pte))
#endif

#endif /* _ASM_C33_PGALLOC_H */
