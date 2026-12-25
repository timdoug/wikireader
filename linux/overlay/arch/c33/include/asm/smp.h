/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_SMP_H
#define _ASM_C33_SMP_H

#include <asm/current.h>

struct cpumask;
struct task_struct;

#define raw_smp_processor_id()	c33_cpu_id()

void c33_smp_detect(void);
bool c33_smp_interrupt(unsigned int vector);
void arch_send_call_function_single_ipi(int cpu);
void arch_send_call_function_ipi_mask(const struct cpumask *mask);
int __cpu_up(unsigned int cpu, struct task_struct *idle);

#endif
