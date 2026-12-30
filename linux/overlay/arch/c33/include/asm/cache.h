/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_CACHE_H
#define _ASM_C33_CACHE_H

#include <asm-generic/cache.h>

#ifdef CONFIG_SMP
/* For ll.d and sc.d on an atomic64_t. A long long is aligned to only 4. */
#define ARCH_KMALLOC_MINALIGN	8
#define ARCH_SLAB_MINALIGN	8
#endif

#endif
