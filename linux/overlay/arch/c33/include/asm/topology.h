/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_TOPOLOGY_H
#define _ASM_C33_TOPOLOGY_H

/*
 * Every CPU of the KV260 cluster shares the one L2 cache, so the
 * multi-core scheduler domain covers all of them and a wake-up is placed
 * on an idle CPU.
 */
#ifdef CONFIG_SMP
#define cpu_coregroup_mask(cpu)	cpu_possible_mask
#endif

#include <asm-generic/topology.h>

#endif
