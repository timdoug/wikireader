/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_SWITCH_TO_H
#define _ASM_C33_SWITCH_TO_H
struct task_struct;
extern struct task_struct *__c33_switch_to(struct task_struct *prev,
					   struct task_struct *next);
#ifdef CONFIG_MMU
#include <asm/vector.h>
/*
 * The thread pointer: %tp, writable in user mode, is saved for the thread
 * switched out and loaded for the next one.  The next thread's pointer is
 * also written into the TLS page of the address space.
 */
void c33_publish_tls(struct task_struct *tsk);
void c33_switch_tls(struct task_struct *prev, struct task_struct *next);
#define switch_to(prev, next, last) do {			\
	c33_switch_tls(prev, next);				\
	c33_vector_switch(prev, next);				\
	(last) = __c33_switch_to((prev), (next));		\
} while (0)
#else
#define switch_to(prev, next, last) \
	((last) = __c33_switch_to((prev), (next)))
#endif

/* Where copy_thread() starts a new task: kernel/switch.S. */
void ret_from_fork(void);
void ret_from_kernel_thread(void);
#endif
