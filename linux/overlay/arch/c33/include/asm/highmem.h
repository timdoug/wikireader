/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_HIGHMEM_H
#define _ASM_C33_HIGHMEM_H

#include <asm/fixmap.h>
#include <asm/pgtable.h>

extern pte_t *pkmap_page_table;

#define LAST_PKMAP		PTRS_PER_PTE
#define LAST_PKMAP_MASK		(LAST_PKMAP - 1)
#define PKMAP_NR(addr)		(((addr) - PKMAP_BASE) >> PAGE_SHIFT)
#define PKMAP_ADDR(nr)		(PKMAP_BASE + ((nr) << PAGE_SHIFT))

/* Both caches are physically addressed. Invalidate a local slot's
 * translation before another page can use it.
 */
#define flush_cache_kmaps()			do { } while (0)
#define arch_kmap_local_post_unmap(addr)	c33_tlbi_va(addr)

#endif
