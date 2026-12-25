/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_BARRIER_H
#define _ASM_C33_BARRIER_H

#ifdef CONFIG_SMP
#include <asm/c33-mmu.h>
#define __mb() c33_fence()
#endif
#include <asm-generic/barrier.h>
#endif
