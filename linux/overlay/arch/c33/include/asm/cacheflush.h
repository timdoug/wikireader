/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_CACHEFLUSH_H
#define _ASM_C33_CACHEFLUSH_H

#ifdef CONFIG_MMU
#include <asm/c33-mmu.h>

/*
 * The caches are physically addressed and the L1 holds code and data in one
 * array, but fetched instructions are not snooped: a fence discards them
 * after code is written (kv260/MMU.md, section 7).
 */
static inline void flush_icache_range(unsigned long start, unsigned long end)
{
	c33_fence();
}
#define flush_icache_range flush_icache_range

#define flush_icache_user_page(vma, page, addr, len) c33_fence()
#endif

#include <asm-generic/cacheflush.h>

#endif /* _ASM_C33_CACHEFLUSH_H */
