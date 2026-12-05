/* SPDX-License-Identifier: GPL-2.0 */
#include <linux/linkage.h>
#include <asm/thread_info.h>
#include <generated/asm-offsets.h>
#ifdef CONFIG_MMU
#include <asm/c33-mmu.h>
#endif

	.text

/*
 * One stub per trap, generated rather than hand-counted. The table used to
 * name only the vectors the port happened to use and send everything else to
 * a catch-all that called itself vector 255, so the first interrupt from a
 * timer channel added later panicked the kernel instead of being handled.
 * Each stub now pushes its own number, which is also what an unexpected
 * interrupt reports.
 */
#define C33_STUB_SIZE	16

	.altmacro
	.macro c33_vector_stub number
	.balign C33_STUB_SIZE
	push %r4
	xld.w %r4,\number
	xjp c33_exception
	.endm

	.balign C33_STUB_SIZE
	.global c33_vector_stubs
c33_vector_stubs:
	.set vector, 0
	.rept 256
	c33_vector_stub %vector
	.set vector, vector + 1
	.endr
	.noaltmacro
	.size c33_vector_stubs,.-c33_vector_stubs

#ifdef CONFIG_MMU
	.type c33_exception,@function
c33_exception:
	/*
	 * The extended core pushes PSR and PC on the supervisor stack, which
	 * is empty while a program runs: an exception from user mode builds
	 * its frame at the top of the task's kernel stack, the address
	 * task_pt_regs() returns, and the interrupted %sp is the user bank.
	 * The vector stub has pushed r4; another 21 words make the 96-byte
	 * frame whose last two words RETI consumes.
	 */
	sub %sp,21
	xld.w [%sp+76],%r4
	xld.w [%sp+20],%r5
	xld.w [%sp+0],%r0
	xld.w [%sp+4],%r1
	xld.w [%sp+8],%r2
	xld.w [%sp+12],%r3
	xld.w [%sp+24],%r6
	xld.w [%sp+28],%r7
	xld.w [%sp+32],%r8
	xld.w [%sp+36],%r9
	xld.w [%sp+40],%r10
	xld.w [%sp+44],%r11
	xld.w [%sp+48],%r12
	xld.w [%sp+52],%r13
	xld.w [%sp+56],%r14
	xld.w [%sp+60],%r15
	xld.w %r5,[%sp+84]
	xld.w [%sp+16],%r5
	ld.w %r5,%alr
	xld.w [%sp+64],%r5
	ld.w %r5,%ahr
	xld.w [%sp+68],%r5

	xld.w %r5,[%sp+88]
	xand %r5,C33_PSR_U
	jreq 1f
	c33_rsr 5, C33_SREG_USP
	ld.w %r6,1
	jp 2f
1:	ld.w %r5,%sp
	xadd %r5,PT_REGS_SIZE
	ld.w %r6,0
2:	xld.w [%sp+72],%r5
	xld.w [%sp+84],%r6

	xld.w %r15,__dp
	ld.w %r6,%sp
	ld.w %r5,%sp
	xand %r5,0xfffffff0
	ld.w %sp,%r5
	xcall c33_exception_enter
	ld.w %r7,%r4
	xld.w %r6,[%r7+76]
	ld.w %r5,%r7
	xand %r5,0xfffffff0
	ld.w %sp,%r5
	xcall c33_handle_irq
	ld.w %r6,%r4

	.global c33_restore
	.type c33_restore,@function
c33_restore:
	psrclr 4
	xld.w %r15,__dp
	xcall c33_exception_exit
	ld.w %sp,%r4
	/* Back to a program: its stack pointer goes into the user bank. */
	xld.w %r5,[%sp+88]
	xand %r5,C33_PSR_U
	jreq 1f
	xld.w %r5,[%sp+72]
	c33_wsr C33_SREG_USP, 5
1:	xld.w %r5,[%sp+64]
	ld.w %alr,%r5
	xld.w %r5,[%sp+68]
	ld.w %ahr,%r5
	xld.w %r0,[%sp+0]
	xld.w %r1,[%sp+4]
	xld.w %r2,[%sp+8]
	xld.w %r3,[%sp+12]
	xld.w %r5,[%sp+20]
	xld.w %r6,[%sp+24]
	xld.w %r7,[%sp+28]
	xld.w %r8,[%sp+32]
	xld.w %r9,[%sp+36]
	xld.w %r10,[%sp+40]
	xld.w %r11,[%sp+44]
	xld.w %r12,[%sp+48]
	xld.w %r13,[%sp+52]
	xld.w %r14,[%sp+56]
	xld.w %r15,[%sp+60]
	xld.w %r4,[%sp+16]
	add %sp,22
	reti
	.size c33_restore,.-c33_restore
	.size c33_exception,.-c33_exception
#else
	.type c33_exception,@function
c33_exception:
	/*
	 * The core has pushed PSR and PC, and the vector stub has pushed r4.
	 * Reserving another 21 words makes a 96-byte pt_regs frame whose final
	 * two words are the hardware return frame consumed by RETI.
	 */
	sub %sp,21
	xld.w [%sp+76],%r4

	/*
	 * A program can leave %sp anywhere.  Outside SDRAM the frame's stores
	 * reach another address or none, and the call into C below returns
	 * through the same stack, so the whole frame must lie in SDRAM.
	 */
	ld.w %r4,%sp
	xcmp %r4,CONFIG_PHYSICAL_START
	xjrult .Lbad_stack
	xcmp %r4,CONFIG_PHYSICAL_START + 0x80000000 - PT_REGS_SIZE
	xjrugt .Lbad_stack
	xld.w [%sp+20],%r5
	xld.w %r5,memory_end
	ld.w %r5,[%r5]
	xsub %r5,PT_REGS_SIZE
	cmp %r4,%r5
	xjrugt .Lbad_stack

	xld.w [%sp+0],%r0
	xld.w [%sp+4],%r1
	xld.w [%sp+8],%r2
	xld.w [%sp+12],%r3
	xld.w [%sp+24],%r6
	xld.w [%sp+28],%r7
	xld.w [%sp+32],%r8
	xld.w [%sp+36],%r9
	xld.w [%sp+40],%r10
	xld.w [%sp+44],%r11
	xld.w [%sp+48],%r12
	xld.w [%sp+52],%r13
	xld.w [%sp+56],%r14
	xld.w [%sp+60],%r15
	xld.w %r5,[%sp+84]
	xld.w [%sp+16],%r5
	ld.w %r5,%alr
	xld.w [%sp+64],%r5
	ld.w %r5,%ahr
	xld.w [%sp+68],%r5
	ld.w %r5,%sp
	xadd %r5,96
	xld.w [%sp+72],%r5

	/* Move user exceptions onto the current task's kernel stack. */
	ld.w %r6,%sp
	ld.w %r5,%sp
	xand %r5,0xfffffff0
	ld.w %sp,%r5
	xld.w %r15,__dp
	xcall c33_exception_enter
	ld.w %r7,%r4
	xld.w %r6,[%r7+76]
	ld.w %r5,%r7
	xand %r5,0xfffffff0
	ld.w %sp,%r5
	xcall c33_handle_irq
	ld.w %r6,%r4

	.global c33_restore
	.type c33_restore,@function
c33_restore:
	psrclr 4
	xld.w %r15,__dp
	xcall c33_exception_exit
	ld.w %r6,%r4
	ld.w %sp,%r6
	/*
	 * RETI consumes its PC/PSR pair from the current stack.  The saved SP
	 * can differ from that stack: exec installs a new userspace stack and
	 * signal delivery will move it again.  Build a three-word return shim
	 * below the requested SP.  POP restores r4 and leaves RETI immediately
	 * below the final userspace SP.
	 */
	xld.w %r4,[%sp+72]
	xsub %r4,12
	xld.w %r5,[%sp+16]
	xld.w [%r4+0],%r5
	xld.w %r5,[%sp+88]
	xld.w [%r4+4],%r5
	xld.w %r5,[%sp+92]
	xld.w [%r4+8],%r5
	xld.w %r5,[%sp+64]
	ld.w %alr,%r5
	xld.w %r5,[%sp+68]
	ld.w %ahr,%r5
	xld.w %r0,[%sp+0]
	xld.w %r1,[%sp+4]
	xld.w %r2,[%sp+8]
	xld.w %r3,[%sp+12]
	xld.w %r5,[%sp+20]
	xld.w %r6,[%sp+24]
	xld.w %r7,[%sp+28]
	xld.w %r8,[%sp+32]
	xld.w %r9,[%sp+36]
	xld.w %r10,[%sp+40]
	xld.w %r11,[%sp+44]
	xld.w %r12,[%sp+48]
	xld.w %r13,[%sp+52]
	xld.w %r14,[%sp+56]
	xld.w %r15,[%sp+60]
	xld.w %r4,[%sp+72]
	xsub %r4,12
	ld.w %sp,%r4
	pop %r4
	reti
	.size c33_restore,.-c33_restore

	/*
	 * The interrupted %sp is outside SDRAM, so the program's registers are
	 * lost and it cannot continue.  Take the task's kernel stack from
	 * c33_current_task and kill the program there; the call does not
	 * return.
	 */
.Lbad_stack:
	ld.w %r7,%sp
	xadd %r7,PT_REGS_SIZE
	xld.w %r6,c33_current_task
	ld.w %r6,[%r6]
	xld.w %r6,[%r6+TASK_STACK]
	xadd %r6,THREAD_SIZE - PT_REGS_SIZE
	ld.w %r5,%r6
	xand %r5,0xfffffff0
	ld.w %sp,%r5
	xld.w %r15,__dp
	xcall c33_bad_user_stack
	.size c33_exception,.-c33_exception
#endif

	.section .vectors,"a"
	.balign 1024
	.global c33_vector_table
c33_vector_table:
	.set vector, 0
	.rept 256
	.long c33_vector_stubs + vector * C33_STUB_SIZE
	.set vector, vector + 1
	.endr
