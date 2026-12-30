/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_PROCESSOR_H
#define _ASM_C33_PROCESSOR_H

#include <asm/ptrace.h>
#include <asm/page.h>

#ifdef CONFIG_MMU
/* User space lies below the kernel's direct map (kv260/MMU.md 9.1). */
#define TASK_SIZE PAGE_OFFSET
#define TASK_UNMAPPED_BASE PAGE_ALIGN(TASK_SIZE / 3)
#else
#define TASK_SIZE 0xffffffffUL
#define TASK_UNMAPPED_BASE 0
#endif
#define STACK_TOP TASK_SIZE
#define STACK_TOP_MAX STACK_TOP

struct c33_vector_state;

struct thread_struct {
	unsigned long ksp;
	unsigned long usp;
	struct pt_regs *regs;
	unsigned long in_kernel;
	/*
	 * The PSR at the switch, for its interrupt level: an interrupt that
	 * returns to userspace through schedule() runs the next task at its
	 * own level otherwise, masking the timer and everything below it.
	 */
	unsigned long psr;
	/* The bottom of an FDPIC program's stack, or 0: see c33_exception_enter. */
	unsigned long stack_lo;
	/* Userspace TLS base; published on each switch, without reserving a GPR. */
	unsigned long tls;
#ifdef CONFIG_MMU
	/* NULL until the first vector instruction: asm/vector.h. */
	struct c33_vector_state *vector;
#endif
#ifdef CONFIG_SMP
	/* Zero for native ELF, otherwise the legacy TLS slot's CPU + 1. */
	unsigned int fdpic_cpu;
#endif
};

#define INIT_THREAD { .ksp = 0, .usp = 0, .regs = NULL, .in_kernel = 1, .psr = 0, .stack_lo = 0 }

struct task_struct;
extern void start_thread(struct pt_regs *regs, unsigned long pc,
			 unsigned long sp);
extern unsigned long __get_wchan(struct task_struct *p);
extern unsigned long c33_current_tls;
/* xld.w %r4,__NR_rt_sigreturn; int 0: kernel/signal.c. */
extern const unsigned short c33_sigreturn_code[4];

#define task_pt_regs(task) ((struct pt_regs *)(THREAD_SIZE + task_stack_page(task)) - 1)
#define KSTK_EIP(task) ((task)->thread.regs ? (task)->thread.regs->pc : 0)
#define KSTK_ESP(task) ((task)->thread.usp)
#define cpu_relax() barrier()
#endif
