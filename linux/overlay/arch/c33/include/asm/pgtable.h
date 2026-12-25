/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_PGTABLE_H
#define _ASM_C33_PGTABLE_H

#ifdef CONFIG_MMU
/*
 * The extended core walks RISC-V Sv32 tables (kv260/MMU.md, section 5.2):
 * a 1024-entry root, 1024-entry second-level tables of 4 KiB pages, and 4
 * MiB megapages in the root. The hardware sets neither A nor D: an access
 * through an entry with A clear, or a store through one with D clear,
 * faults, and the generic fault path sets the bit.
 */
#include <asm-generic/pgtable-nopmd.h>
#include <asm/page.h>
#include <asm/c33-mmu.h>

/* A short, fixed-length sequence of stores lets GCC eliminate the
 * words immediately overwritten in __init_single_page(). */
#define mm_zero_struct_page(pp) do {					\
	unsigned long *__p = (void *)(pp);				\
	BUILD_BUG_ON(sizeof(struct page) % sizeof(*__p));		\
	_Pragma("GCC unroll 16")					\
	for (unsigned int __i = 0; __i < sizeof(struct page) / sizeof(*__p); __i++) \
		__p[__i] = 0;						\
} while (0)

#define PGDIR_SHIFT		22
#define PGDIR_SIZE		(_AC(1, UL) << PGDIR_SHIFT)
#define PGDIR_MASK		(~(PGDIR_SIZE - 1))
#define PTRS_PER_PGD		1024
#define PTRS_PER_PTE		1024
#define USER_PTRS_PER_PGD	(PAGE_OFFSET / PGDIR_SIZE)

#define _PAGE_PRESENT		(1 << 0)
#define _PAGE_READ		(1 << 1)
#define _PAGE_WRITE		(1 << 2)
#define _PAGE_EXEC		(1 << 3)
#define _PAGE_USER		(1 << 4)
#define _PAGE_GLOBAL		(1 << 5)
#define _PAGE_ACCESSED		(1 << 6)
#define _PAGE_DIRTY		(1 << 7)
#define _PAGE_SPECIAL		(1 << 8)	/* RSW */
#define _PAGE_PFN_SHIFT		10
#define _PAGE_LEAF		(_PAGE_READ | _PAGE_WRITE | _PAGE_EXEC)

/*
 * A PROT_NONE entry is not valid to the hardware. G is never set in a user
 * entry, so G marks a PROT_NONE entry apart from a swap entry.
 */
#define _PAGE_PROT_NONE		_PAGE_GLOBAL
#define _PAGE_SWP_EXCLUSIVE	_PAGE_ACCESSED
#define _PAGE_TABLE		_PAGE_PRESENT
/* The kernel's own second-level tables: every translation below is global. */
#define _PAGE_KERNEL_TABLE	(_PAGE_PRESENT | _PAGE_GLOBAL)

#define _PAGE_CHG_MASK	(~(unsigned long)(_PAGE_PRESENT | _PAGE_READ |	\
					  _PAGE_WRITE | _PAGE_EXEC |	\
					  _PAGE_USER | _PAGE_GLOBAL))

#define _PAGE_BASE	(_PAGE_PRESENT | _PAGE_ACCESSED | _PAGE_USER)

#define PAGE_NONE		__pgprot(_PAGE_PROT_NONE | _PAGE_READ)
#define PAGE_READ		__pgprot(_PAGE_BASE | _PAGE_READ)
#define PAGE_WRITE		__pgprot(_PAGE_BASE | _PAGE_READ | _PAGE_WRITE)
#define PAGE_EXEC		__pgprot(_PAGE_BASE | _PAGE_EXEC)
#define PAGE_READ_EXEC		__pgprot(_PAGE_BASE | _PAGE_READ | _PAGE_EXEC)
#define PAGE_WRITE_EXEC		__pgprot(_PAGE_BASE | _PAGE_READ |	\
					 _PAGE_WRITE | _PAGE_EXEC)
#define PAGE_COPY		PAGE_READ
#define PAGE_COPY_EXEC		PAGE_READ_EXEC
#define PAGE_SHARED		PAGE_WRITE
#define PAGE_SHARED_EXEC	PAGE_WRITE_EXEC

#define _PAGE_KERNEL		(_PAGE_READ | _PAGE_WRITE | _PAGE_PRESENT | \
				 _PAGE_ACCESSED | _PAGE_DIRTY | _PAGE_GLOBAL)
#define PAGE_KERNEL		__pgprot(_PAGE_KERNEL)
#define PAGE_KERNEL_RO		__pgprot(_PAGE_KERNEL & ~_PAGE_WRITE)
#define PAGE_KERNEL_EXEC	__pgprot(_PAGE_KERNEL | _PAGE_EXEC)
#define PAGE_KERNEL_READ_EXEC	__pgprot((_PAGE_KERNEL & ~_PAGE_WRITE) | \
					 _PAGE_EXEC)
#define PAGE_TABLE		__pgprot(_PAGE_TABLE)
/* Whether an address is cached is set by the physical map, not the entry. */
#define _PAGE_IOREMAP		_PAGE_KERNEL

/* Limit speculative reads at a file fault to two KV260 disk buffers. */
#define ARCH_MMAP_READAHEAD_PAGES	(128 * 1024UL / PAGE_SIZE)

#define VMALLOC_START		_AC(0xf0000000, UL)
#ifdef CONFIG_HIGHMEM
#define arch_prefer_lowmem_cache arch_prefer_lowmem_cache
bool arch_prefer_lowmem_cache(void);

/* One Sv32 page table each for permanent and local highmem mappings. */
#define PKMAP_BASE		(C33_FDT_VIRT - 2 * PGDIR_SIZE)
#define VMALLOC_END		PKMAP_BASE
#else
#define VMALLOC_END		C33_FDT_VIRT
#endif

#ifndef __ASSEMBLY__
#include <linux/mm_types.h>

extern pgd_t swapper_pg_dir[PTRS_PER_PGD];
extern void paging_init(void);

#define pte_ERROR(e) \
	pr_err("%s:%d: bad pte %08lx\n", __FILE__, __LINE__, pte_val(e))
#define pgd_ERROR(e) \
	pr_err("%s:%d: bad pgd %08lx\n", __FILE__, __LINE__, pgd_val(e))

#define PFN_PTE_SHIFT		_PAGE_PFN_SHIFT

static inline unsigned long pte_pfn(pte_t pte)
{
	return pte_val(pte) >> _PAGE_PFN_SHIFT;
}

static inline pte_t pfn_pte(unsigned long pfn, pgprot_t prot)
{
	return __pte((pfn << _PAGE_PFN_SHIFT) | pgprot_val(prot));
}

#define pte_page(pte)		pfn_to_page(pte_pfn(pte))

static inline int pte_none(pte_t pte)
{
	return pte_val(pte) == 0;
}

static inline int pte_present(pte_t pte)
{
	return pte_val(pte) & (_PAGE_PRESENT | _PAGE_PROT_NONE);
}

static inline int pte_read(pte_t pte)
{
	return pte_val(pte) & _PAGE_READ;
}

static inline int pte_write(pte_t pte)
{
	return pte_val(pte) & _PAGE_WRITE;
}

static inline int pte_exec(pte_t pte)
{
	return pte_val(pte) & _PAGE_EXEC;
}

static inline int pte_user(pte_t pte)
{
	return pte_val(pte) & _PAGE_USER;
}

static inline int pte_dirty(pte_t pte)
{
	return pte_val(pte) & _PAGE_DIRTY;
}

static inline int pte_young(pte_t pte)
{
	return pte_val(pte) & _PAGE_ACCESSED;
}

static inline int pte_special(pte_t pte)
{
	return pte_val(pte) & _PAGE_SPECIAL;
}

#define C33_PTE_OP(name, op)					\
static inline pte_t name(pte_t pte)				\
{								\
	return __pte(pte_val(pte) op);				\
}
C33_PTE_OP(pte_wrprotect, & ~_PAGE_WRITE)
C33_PTE_OP(pte_mkwrite_novma, | _PAGE_WRITE)
C33_PTE_OP(pte_mkdirty, | _PAGE_DIRTY)
C33_PTE_OP(pte_mkclean, & ~_PAGE_DIRTY)
C33_PTE_OP(pte_mkyoung, | _PAGE_ACCESSED)
C33_PTE_OP(pte_mkold, & ~_PAGE_ACCESSED)
C33_PTE_OP(pte_mkspecial, | _PAGE_SPECIAL)
#undef C33_PTE_OP

static inline pte_t pte_modify(pte_t pte, pgprot_t newprot)
{
	return __pte((pte_val(pte) & _PAGE_CHG_MASK) | pgprot_val(newprot));
}

static inline void set_pte(pte_t *ptep, pte_t pte)
{
	WRITE_ONCE(*ptep, pte);
}

static inline void pte_clear(struct mm_struct *mm, unsigned long addr,
			     pte_t *ptep)
{
	set_pte(ptep, __pte(0));
}

static inline int pmd_present(pmd_t pmd)
{
	return pmd_val(pmd) & (_PAGE_PRESENT | _PAGE_PROT_NONE);
}

static inline int pmd_none(pmd_t pmd)
{
	return pmd_val(pmd) == 0;
}

#define pmd_leaf pmd_leaf
static inline bool pmd_leaf(pmd_t pmd)
{
	return pmd_present(pmd) && (pmd_val(pmd) & _PAGE_LEAF);
}

static inline int pmd_bad(pmd_t pmd)
{
	return !pmd_present(pmd) || (pmd_val(pmd) & _PAGE_LEAF);
}

static inline void set_pmd(pmd_t *pmdp, pmd_t pmd)
{
	WRITE_ONCE(*pmdp, pmd);
}

static inline void pmd_clear(pmd_t *pmdp)
{
	set_pmd(pmdp, __pmd(0));
}

static inline unsigned long pmd_pfn(pmd_t pmd)
{
	return pmd_val(pmd) >> _PAGE_PFN_SHIFT;
}

static inline pmd_t pfn_pmd(unsigned long pfn, pgprot_t prot)
{
	return __pmd((pfn << _PAGE_PFN_SHIFT) | pgprot_val(prot));
}

#define pmd_page(pmd)		pfn_to_page(pmd_pfn(pmd))
#define pmd_pgtable(pmd)	pmd_page(pmd)

static inline unsigned long pmd_page_vaddr(pmd_t pmd)
{
	return (unsigned long)pfn_to_virt(pmd_pfn(pmd));
}

/* The fault path changed an entry: drop what the TLB holds for it. */
static inline void update_mmu_cache_range(struct vm_fault *vmf,
		struct vm_area_struct *vma, unsigned long address,
		pte_t *ptep, unsigned int nr)
{
	for (; nr; nr--, address += PAGE_SIZE)
		c33_tlbi_va(address);
}
#define update_mmu_cache(vma, addr, ptep) \
	update_mmu_cache_range(NULL, vma, addr, ptep, 1)

/*
 * A swap entry: V, R, W, X and G (PROT_NONE) clear,
 *	bit 6		exclusive marker
 *	bits 7-11	type
 *	bits 12-31	offset
 */
#define __SWP_TYPE_SHIFT	7
#define __SWP_TYPE_BITS		5
#define __SWP_TYPE_MASK		((1UL << __SWP_TYPE_BITS) - 1)
#define __SWP_OFFSET_SHIFT	(__SWP_TYPE_BITS + __SWP_TYPE_SHIFT)

#define MAX_SWAPFILES_CHECK()	\
	BUILD_BUG_ON(MAX_SWAPFILES_SHIFT > __SWP_TYPE_BITS)

#define __swp_type(x)	(((x).val >> __SWP_TYPE_SHIFT) & __SWP_TYPE_MASK)
#define __swp_offset(x)	((x).val >> __SWP_OFFSET_SHIFT)
#define __swp_entry(type, offset) ((swp_entry_t) \
	{ (((type) & __SWP_TYPE_MASK) << __SWP_TYPE_SHIFT) | \
	  ((offset) << __SWP_OFFSET_SHIFT) })
#define __pte_to_swp_entry(pte)	((swp_entry_t) { pte_val(pte) })
#define __swp_entry_to_pte(x)	((pte_t) { (x).val })

static inline bool pte_swp_exclusive(pte_t pte)
{
	return pte_val(pte) & _PAGE_SWP_EXCLUSIVE;
}

static inline pte_t pte_swp_mkexclusive(pte_t pte)
{
	return __pte(pte_val(pte) | _PAGE_SWP_EXCLUSIVE);
}

static inline pte_t pte_swp_clear_exclusive(pte_t pte)
{
	return __pte(pte_val(pte) & ~_PAGE_SWP_EXCLUSIVE);
}
#endif /* !__ASSEMBLY__ */

#else /* !CONFIG_MMU */
#include <asm-generic/pgtable-nopud.h>
#include <asm/page.h>

#define pgd_present(pgd) (1)
#define pgd_none(pgd) (0)
#define pgd_bad(pgd) (0)
#define pgd_clear(pgdp) do { } while (0)
#define pmd_offset(a, b) ((void *)0)

#define PAGE_NONE __pgprot(0)
#define PAGE_SHARED __pgprot(0)
#define PAGE_COPY __pgprot(0)
#define PAGE_READONLY __pgprot(0)
#define PAGE_KERNEL __pgprot(0)

#define swapper_pg_dir ((pgd_t *)0)

#define VMALLOC_START 0
#define VMALLOC_END 0xffffffffUL
#define KMAP_START 0
#define KMAP_END 0xffffffffUL

extern void paging_init(void);
#endif /* CONFIG_MMU */
#endif
