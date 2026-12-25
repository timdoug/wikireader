/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_MMU_CONTEXT_H
#define _ASM_C33_MMU_CONTEXT_H

#ifndef CONFIG_MMU
#include <asm-generic/nommu_context.h>
#else
#include <asm-generic/mm_hooks.h>

#ifdef CONFIG_SMP
/* A legacy mm has just one memory location for its active thread's TLS.
 * The CPU restriction is inherited on fork, including CLONE_VM.
 */
#define task_cpu_possible_mask(p)						\
	((p)->thread.fdpic_cpu ? cpumask_of((p)->thread.fdpic_cpu - 1) :	\
				 cpu_possible_mask)
#define task_cpu_fallback_mask(p) task_cpu_possible_mask(p)
#endif

struct mm_struct;
struct task_struct;
struct vm_fault;

#define init_new_context init_new_context
int init_new_context(struct task_struct *tsk, struct mm_struct *mm);
#define destroy_context destroy_context
void destroy_context(struct mm_struct *mm);
void switch_mm(struct mm_struct *prev, struct mm_struct *next,
	       struct task_struct *tsk);

#define arch_fault_around_pages arch_fault_around_pages
unsigned long arch_fault_around_pages(struct vm_fault *vmf, unsigned long pages);

#include <asm-generic/mmu_context.h>
#endif

#endif /* _ASM_C33_MMU_CONTEXT_H */
