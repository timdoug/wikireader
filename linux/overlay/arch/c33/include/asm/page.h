/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_PAGE_H
#define _ASM_C33_PAGE_H

#include <linux/const.h>
#include <vdso/page.h>

#ifdef CONFIG_MMU
/*
 * The extended core (asm/c33-mmu.h): lowmem is mapped from PAGE_OFFSET, user
 * space lies below it.
 */
#define PAGE_OFFSET _AC(0x80000000, UL)
#else
#define PAGE_OFFSET CONFIG_PHYSICAL_START
#endif
#define PHYS_OFFSET _AC(CONFIG_PHYSICAL_START, UL)

#ifndef __ASSEMBLER__
#include <linux/types.h>

typedef struct { unsigned long pte; } pte_t;
#ifndef CONFIG_MMU
/* With an MMU the middle level is folded: asm-generic/pgtable-nopmd.h. */
typedef struct { unsigned long pmd; } pmd_t;
#endif
typedef struct { unsigned long pgd; } pgd_t;
typedef struct { unsigned long pgprot; } pgprot_t;
#ifdef CONFIG_MMU
typedef struct page *pgtable_t;
#else
typedef pte_t *pgtable_t;
#endif

#define pte_val(x) ((x).pte)
#ifndef CONFIG_MMU
#define pmd_val(x) ((x).pmd)
#endif
#define pgd_val(x) ((x).pgd)
#define pgprot_val(x) ((x).pgprot)
#define __pte(x) ((pte_t) { (x) })
#ifndef CONFIG_MMU
#define __pmd(x) ((pmd_t) { (x) })
#endif
#define __pgd(x) ((pgd_t) { (x) })
#define __pgprot(x) ((pgprot_t) { (x) })

extern unsigned long memory_start;
extern unsigned long memory_end;

#define clear_page(page) memset((page), 0, PAGE_SIZE)
#define copy_page(to, from) memcpy((to), (from), PAGE_SIZE)
#define copy_user_page(to, from, vaddr, pg) \
	do { (void)(vaddr); (void)(pg); copy_page(to, from); } while (0)

#ifdef CONFIG_MMU
#define __pa(vaddr) ((unsigned long)(vaddr) - PAGE_OFFSET + PHYS_OFFSET)
#define __va(paddr) ((void *)((unsigned long)(paddr) - PHYS_OFFSET + PAGE_OFFSET))
#define virt_to_pfn(kaddr) (__pa(kaddr) >> PAGE_SHIFT)
#define pfn_to_virt(pfn) __va((pfn) << PAGE_SHIFT)
#define virt_to_page(addr) pfn_to_page(virt_to_pfn(addr))
#define page_to_virt(page) pfn_to_virt(page_to_pfn(page))
extern void *high_memory;
#define virt_addr_valid(addr) \
	((unsigned long)(addr) >= PAGE_OFFSET && \
	 (unsigned long)(addr) < (unsigned long)high_memory && \
	 pfn_valid(virt_to_pfn(addr)))
#else
#define __pa(vaddr) ((unsigned long)(vaddr))
#define __va(paddr) ((void *)((unsigned long)(paddr)))
#define virt_to_pfn(kaddr) (__pa(kaddr) >> PAGE_SHIFT)
#define pfn_to_virt(pfn) __va((pfn) << PAGE_SHIFT)
#define virt_to_page(addr) (mem_map + (((unsigned long)(addr) - PAGE_OFFSET) >> PAGE_SHIFT))
#define page_to_virt(page) __va((((page) - mem_map) << PAGE_SHIFT) + PAGE_OFFSET)
#define virt_addr_valid(addr) pfn_valid(virt_to_pfn(addr))
#endif
#define ARCH_PFN_OFFSET PFN_UP(CONFIG_PHYSICAL_START)
#endif

#include <asm-generic/getorder.h>
#include <asm-generic/memory_model.h>
#endif
