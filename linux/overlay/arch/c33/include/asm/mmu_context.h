/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_MMU_CONTEXT_H
#define _ASM_C33_MMU_CONTEXT_H

#ifndef CONFIG_MMU
#include <asm-generic/nommu_context.h>
#else
#include <asm-generic/mm_hooks.h>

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
