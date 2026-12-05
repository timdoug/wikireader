/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_MMU_CONTEXT_H
#define _ASM_C33_MMU_CONTEXT_H

#ifndef CONFIG_MMU
#include <asm-generic/nommu_context.h>
#else
#include <asm-generic/mm_hooks.h>

struct mm_struct;
struct task_struct;

#define init_new_context init_new_context
int init_new_context(struct task_struct *tsk, struct mm_struct *mm);
#define destroy_context destroy_context
void destroy_context(struct mm_struct *mm);
void switch_mm(struct mm_struct *prev, struct mm_struct *next,
	       struct task_struct *tsk);

#include <asm-generic/mmu_context.h>
#endif

#endif /* _ASM_C33_MMU_CONTEXT_H */
