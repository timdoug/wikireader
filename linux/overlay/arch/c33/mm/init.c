// SPDX-License-Identifier: GPL-2.0
#include <linux/gfp.h>
#include <linux/init.h>
#include <linux/memblock.h>
#include <linux/mm.h>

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

void free_initmem(void)
{
	free_initmem_default(-1);
}
