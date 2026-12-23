/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_FIXMAP_H
#define _ASM_C33_FIXMAP_H

#include <linux/threads.h>
#include <asm/c33-mmu.h>
#include <asm/kmap_size.h>
#include <asm/page.h>

enum fixed_addresses {
	FIX_KMAP_BEGIN = 1, /* virt_to_fix() excludes FIXADDR_TOP itself. */
	FIX_KMAP_END = FIX_KMAP_BEGIN + KM_MAX_IDX * NR_CPUS - 1,
	__end_of_fixed_addresses
};

#define FIXADDR_TOP	(C33_FDT_VIRT - PAGE_SIZE)
#define FIXADDR_SIZE	(__end_of_fixed_addresses << PAGE_SHIFT)
#define FIXADDR_START	(C33_FDT_VIRT - FIXADDR_SIZE)

#include <asm-generic/fixmap.h>
#endif
