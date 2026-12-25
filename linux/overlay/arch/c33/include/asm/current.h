/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_CURRENT_H
#define _ASM_C33_CURRENT_H
struct task_struct;
#ifdef CONFIG_SMP
#include <asm/c33-mmu.h>
static inline unsigned int c33_cpu_id(void)
{
	return c33_read_sreg(C33_SREG_CPUID) & 0xffff;
}

extern struct task_struct *c33_current_task[CONFIG_NR_CPUS];
#define current (c33_current_task[c33_cpu_id()])
#else
extern struct task_struct *c33_current_task;
#define current c33_current_task
#endif
register unsigned long current_stack_pointer __asm__("sp");
#endif
