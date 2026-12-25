/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_TLBFLUSH_H
#define _ASM_C33_TLBFLUSH_H

#ifndef CONFIG_MMU
#include <asm-generic/tlbflush.h>
#else
#include <linux/mm_types.h>
#include <asm/c33-mmu.h>

/*
 * Every address space runs under ASID 0, and switch_mm() empties the TLB,
 * so the TLB holds only the current space's translations and the kernel's.
 */
static inline void local_flush_tlb_all(void)
{
	c33_tlbi_all();
}

static inline void local_flush_tlb_page(struct vm_area_struct *vma,
					unsigned long addr)
{
	c33_tlbi_va(addr);
}

void local_flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
			   unsigned long end);
void flush_tlb_kernel_range(unsigned long start, unsigned long end);

#ifdef CONFIG_SMP
void flush_tlb_all(void);
void flush_tlb_mm(struct mm_struct *mm);
void flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
		     unsigned long end);
#define flush_tlb_page(vma, addr) flush_tlb_range(vma, addr, (addr) + PAGE_SIZE)
#else
#define flush_tlb_all()			local_flush_tlb_all()
#define flush_tlb_mm(mm)		local_flush_tlb_all()
#define flush_tlb_page(vma, addr)	local_flush_tlb_page(vma, addr)
#define flush_tlb_range(vma, s, e)	local_flush_tlb_range(vma, s, e)
#endif
#endif

#endif /* _ASM_C33_TLBFLUSH_H */
