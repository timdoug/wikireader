// SPDX-License-Identifier: GPL-2.0
#include <linux/errno.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/slab.h>
#include <linux/string.h>

#include <asm/vector.h>

/*
 * The first vector instruction of a task: vector 5 with CAUSE 10. The
 * registers start at zero, so the contents left by another task are not
 * visible.
 */
int c33_vector_enable(void)
{
	struct c33_vector_state *state;

	if (current->thread.vector)
		return 0;
	state = kzalloc(sizeof(*state), GFP_KERNEL);
	if (!state)
		return -ENOMEM;
	c33_vector_load(state);
	current->thread.vector = state;
	return 0;
}

/* A child starts with the registers of the parent. */
int c33_vector_fork(struct task_struct *p)
{
	if (!current->thread.vector)
		return 0;
	p->thread.vector = kmalloc(sizeof(*p->thread.vector), GFP_KERNEL);
	if (!p->thread.vector)
		return -ENOMEM;
	c33_vector_save(p->thread.vector);
	return 0;
}

/* exec: the new program starts with VE clear. */
void c33_vector_flush(void)
{
	kfree(current->thread.vector);
	current->thread.vector = NULL;
}

int arch_dup_task_struct(struct task_struct *dst, struct task_struct *src)
{
	*dst = *src;
	/* copy_thread() allocates another state for the child. */
	dst->thread.vector = NULL;
	return 0;
}

void arch_release_task_struct(struct task_struct *tsk)
{
	kfree(tsk->thread.vector);
}
