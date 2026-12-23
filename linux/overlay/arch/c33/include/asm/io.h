/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_IO_H
#define _ASM_C33_IO_H
#define IO_SPACE_LIMIT 0xffffffff
#ifndef CONFIG_MMU
#define ioremap(addr, size) ((void __iomem *)(unsigned long)(addr))
#define iounmap(addr) do { } while (0)
#endif
#ifdef CONFIG_HIGHMEM
#include <asm/page.h>

/* read/write on /dev/mem visit one page at a time. Only RAM has a
 * struct page. mmap also supports the peripheral addresses below RAM.
 */
#define ARCH_HAS_VALID_PHYS_ADDR_RANGE
static inline int valid_phys_addr_range(phys_addr_t addr, size_t size)
{
	return addr >= PHYS_OFFSET && addr < memory_end && size <= memory_end - addr;
}

static inline int valid_mmap_phys_addr_range(unsigned long pfn, size_t size)
{
	return pfn <= (~0UL >> PAGE_SHIFT) && size - 1 <= ~(pfn << PAGE_SHIFT);
}

#define xlate_dev_mem_ptr xlate_dev_mem_ptr
#define unxlate_dev_mem_ptr unxlate_dev_mem_ptr
void *xlate_dev_mem_ptr(phys_addr_t addr);
void unxlate_dev_mem_ptr(phys_addr_t addr, void *ptr);
#endif
#include <asm-generic/io.h>
#endif
