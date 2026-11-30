// SPDX-License-Identifier: GPL-2.0
#define COMPILE_OFFSETS
#include <linux/kbuild.h>
#include <linux/sched.h>

int main(void)
{
	DEFINE(TI_FLAGS, offsetof(struct thread_info, flags));
	DEFINE(TASK_STACK, offsetof(struct task_struct, stack));
	DEFINE(TASK_THREAD, offsetof(struct task_struct, thread));
	DEFINE(THREAD_KSP, offsetof(struct thread_struct, ksp));
	DEFINE(THREAD_PSR, offsetof(struct thread_struct, psr));
	DEFINE(THREAD_TLS, offsetof(struct thread_struct, tls));
	DEFINE(PT_REGS_SIZE, sizeof(struct pt_regs));
	return 0;
}
