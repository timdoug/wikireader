/* SPDX-License-Identifier: GPL-2.0 */
#include <linux/linkage.h>
#include <generated/asm-offsets.h>
#ifdef CONFIG_SMP
#include <asm/c33-mmu.h>
#endif

SYM_FUNC_START(__c33_switch_to)
	pushn %r3
	ld.w %r10,%sp
	xld.w [%r6+TASK_THREAD+THREAD_KSP],%r10
	ld.w %r10,%psr
	xld.w [%r6+TASK_THREAD+THREAD_PSR],%r10
	ld.w %r4,%r6
	xld.w %r10,c33_current_task
#ifdef CONFIG_SMP
	c33_rsr 11,C33_SREG_CPUID
	xand %r11,0xffff
	sll %r11,2
	add %r10,%r11
#endif
	xld.w [%r10],%r7
#ifndef CONFIG_MMU
	xld.w %r11,[%r7+TASK_THREAD+THREAD_TLS]
	xld.w %r10,c33_current_tls
	ld.w [%r10],%r11
#endif
	xld.w %r10,[%r7+TASK_THREAD+THREAD_KSP]
	ld.w %sp,%r10
	/* Its own interrupt level, and interrupts still off. */
	xld.w %r10,[%r7+TASK_THREAD+THREAD_PSR]
	ld.w %psr,%r10
	popn %r3
	ret
SYM_FUNC_END(__c33_switch_to)

SYM_FUNC_START(ret_from_kernel_thread)
	ld.w %r6,%r4
	xcall schedule_tail
	ld.w %r4,[%sp]
	xld.w %r6,[%sp+4]
	call %r4
	ld.w %r6,%sp
	xjp c33_restore
SYM_FUNC_END(ret_from_kernel_thread)

SYM_FUNC_START(ret_from_fork)
	ld.w %r6,%r4
	xcall schedule_tail
	ld.w %r6,%sp
	xjp c33_restore
SYM_FUNC_END(ret_from_fork)
