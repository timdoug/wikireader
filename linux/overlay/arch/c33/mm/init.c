// SPDX-License-Identifier: GPL-2.0
#include <linux/gfp.h>
#include <linux/init.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/vmstat.h>

#ifndef CONFIG_MMU
void __init paging_init(void)
{
	high_memory = (void *)(memory_end & PAGE_MASK);
}
#endif

void __init arch_zone_limits_init(unsigned long *max_zone_pfn)
{
	max_zone_pfn[ZONE_NORMAL] = max_low_pfn;
#ifdef CONFIG_HIGHMEM
	max_zone_pfn[ZONE_HIGHMEM] = max_pfn;
#endif
}

#ifdef CONFIG_HIGHMEM
/* A highmem file page needs a new local translation on every read or
 * write. Use the direct map while more than half of lowmem is free.
 * Anonymous allocations still use highmem first.
 */
bool arch_prefer_lowmem_cache(void)
{
	struct zone *zone = &NODE_DATA(0)->node_zones[ZONE_NORMAL];

	return max_pfn > max_low_pfn &&
		zone_page_state(zone, NR_FREE_PAGES) > zone_managed_pages(zone) / 2;
}
#endif

void free_initmem(void)
{
	free_initmem_default(-1);
}
