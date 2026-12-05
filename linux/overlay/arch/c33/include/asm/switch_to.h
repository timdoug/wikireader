/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_SWITCH_TO_H
#define _ASM_C33_SWITCH_TO_H
struct task_struct;
extern struct task_struct *__c33_switch_to(struct task_struct *prev,
					   struct task_struct *next);
#ifdef CONFIG_MMU
/* The next thread's pointer goes into its address space's TLS page. */
void c33_publish_tls(struct task_struct *tsk);
#define switch_to(prev, next, last) do {			\
	c33_publish_tls(next);					\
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
