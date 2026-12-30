/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The vector registers of the extended core (kv260/MMU.md 8.12). A task
 * has a struct c33_vector_state from the first vector instruction on, and
 * thread.vector != NULL is the VE flag: c33_exception_exit() builds PSR.VE
 * from it. The registers of the running task are live in the core, and
 * thread.vector holds them while the task is switched out. Exception entry
 * clears VE and kernel code has no vector instructions outside vector.S,
 * so a system call or an interrupt preserves the live registers.
 */
#ifndef _ASM_C33_VECTOR_H
#define _ASM_C33_VECTOR_H

#include <linux/linkage.h>
#include <linux/sched.h>
#include <uapi/asm/ptrace.h>

struct pt_regs;
struct ksignal;

asmlinkage void c33_vector_save(struct c33_vector_state *state);
asmlinkage void c33_vector_load(const struct c33_vector_state *state);

int c33_vector_enable(void);
int c33_vector_fork(struct task_struct *p);
void c33_vector_flush(void);

static inline void c33_vector_switch(struct task_struct *prev,
				     struct task_struct *next)
{
	if (prev->thread.vector)
		c33_vector_save(prev->thread.vector);
	if (next->thread.vector)
		c33_vector_load(next->thread.vector);
}

#endif
