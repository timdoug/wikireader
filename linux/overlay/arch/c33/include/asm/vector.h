/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Scalar FP and SIMD share the extended core's registers (kv260/MMU.md
 * 8.12). The first use allocates thread.vector. c33_exception_exit()
 * sets PSR.VE if that pointer is non-NULL. The running task's registers
 * are live in the core. thread.vector holds them while it's switched out.
 * Exception entry clears VE. Only vector-regs.S accesses these registers
 * in the kernel, so system calls and interrupts preserve them.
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
