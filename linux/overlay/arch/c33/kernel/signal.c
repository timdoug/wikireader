// SPDX-License-Identifier: GPL-2.0
#include <linux/errno.h>
#include <linux/irq-entry-common.h>
#include <linux/mm.h>
#include <linux/personality.h>
#include <linux/resume_user_mode.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/signal.h>
#include <linux/syscalls.h>
#include <linux/uaccess.h>
#include <linux/unistd.h>

#include <asm/ptrace.h>
#include <asm/syscall.h>
#include <asm/ucontext.h>
#ifdef CONFIG_MMU
#include <asm/vector.h>
#endif

/*
 * The handler returns to retcode, in the frame, which calls rt_sigreturn:
 * xld.w %r4,__NR_rt_sigreturn; int 0. On the user's stack a debugger can
 * read it and find the frame from it. With an MMU the stack is not
 * executable, so the handler returns to the same code in the process's
 * sigreturn page (mm/mmu.c), and retcode is a copy for debuggers.
 */
struct c33_rt_sigframe {
	unsigned long return_address;
	struct siginfo info;
	struct ucontext uc;
	unsigned short retcode[4];
};

const unsigned short c33_sigreturn_code[4] = {
	0xc002,		/* ext 2 */
	0x6cb4,		/* ld.w %r4,0xb: %r4 = 139, __NR_rt_sigreturn */
	0x0480,		/* int 0 */
	0x0000,		/* nop */
};
static_assert(__NR_rt_sigreturn == 139);

#ifdef CONFIG_MMU
/*
 * The vector registers are saved above the frame of a thread that has
 * them. They pass through a buffer here, because a fault in the user copy
 * can switch tasks and overwrite thread.vector.
 */
static_assert(offsetofend(struct c33_rt_sigframe, uc) + UC_C33_VECTOR_OFFSET ==
	      sizeof(struct c33_rt_sigframe));

static size_t c33_vector_frame_size(void)
{
	return current->thread.vector ? sizeof(struct c33_vector_state) : 0;
}

static int c33_save_vector(struct c33_rt_sigframe __user *frame)
{
	struct c33_vector_state state;

	if (!current->thread.vector)
		return __put_user(0, &frame->uc.uc_flags);
	c33_vector_save(&state);
	if (__copy_to_user(frame + 1, &state, sizeof(state)))
		return -EFAULT;
	return __put_user(UC_C33_VECTOR, &frame->uc.uc_flags);
}

static int c33_restore_vector(struct c33_rt_sigframe __user *frame)
{
	struct c33_vector_state state;
	unsigned long flags;

	if (__get_user(flags, &frame->uc.uc_flags))
		return -EFAULT;
	if (!(flags & UC_C33_VECTOR))
		return 0;
	if (copy_from_user(&state, frame + 1, sizeof(state)))
		return -EFAULT;
	if (c33_vector_enable())
		return -ENOMEM;
	c33_vector_load(&state);
	return 0;
}
#else
static size_t c33_vector_frame_size(void)
{
	return 0;
}

static int c33_save_vector(struct c33_rt_sigframe __user *frame)
{
	return __put_user(0, &frame->uc.uc_flags);
}

static int c33_restore_vector(struct c33_rt_sigframe __user *frame)
{
	return 0;
}
#endif

static int c33_restore_sigcontext(struct pt_regs *regs,
				  struct sigcontext __user *context)
{
	unsigned long psr;
	int error = 0;

	current->restart_block.fn = do_no_restart_syscall;
	error |= __copy_from_user(regs->r, context->r, sizeof(regs->r));
	error |= __get_user(regs->alr, &context->alr);
	error |= __get_user(regs->ahr, &context->ahr);
	error |= __get_user(regs->sp, &context->sp);
	error |= __get_user(psr, &context->psr);
	error |= __get_user(regs->pc, &context->pc);
	regs->psr = c33_user_psr(psr);
	regs->orig_r4 = -1;
	regs->from_user = 1;
	return error;
}

SYSCALL_DEFINE0(rt_sigreturn)
{
	struct pt_regs *regs = current_pt_regs();
	struct c33_rt_sigframe __user *frame;
	sigset_t set;

	frame = (void __user *)(regs->sp -
			offsetof(struct c33_rt_sigframe, info));
	if ((((unsigned long)frame + sizeof(frame->return_address)) & 15) ||
	    !access_ok(frame, sizeof(*frame)))
		goto badframe;
	if (__copy_from_user(&set, &frame->uc.uc_sigmask, sizeof(set)))
		goto badframe;
	set_current_blocked(&set);
	if (c33_restore_sigcontext(regs, &frame->uc.uc_mcontext))
		goto badframe;
	if (c33_restore_vector(frame))
		goto badframe;
	if (restore_altstack(&frame->uc.uc_stack))
		goto badframe;
	return regs->r[4];

badframe:
	force_sig(SIGSEGV);
	return 0;
}

static int c33_save_sigcontext(struct sigcontext __user *context,
			       struct pt_regs *regs)
{
	int error = 0;

	error |= __copy_to_user(context->r, regs->r, sizeof(regs->r));
	error |= __put_user(regs->alr, &context->alr);
	error |= __put_user(regs->ahr, &context->ahr);
	error |= __put_user(regs->sp, &context->sp);
	error |= __put_user(regs->psr, &context->psr);
	error |= __put_user(regs->pc, &context->pc);
	return error;
}

/* RAM the page allocator manages and has not reserved for the kernel. */
static bool __maybe_unused c33_user_ram(unsigned long addr)
{
	return virt_addr_valid(addr) && !PageReserved(virt_to_page(addr));
}

static void __user *c33_get_sigframe(struct ksignal *ksig,
				     struct pt_regs *regs, size_t size)
{
	unsigned long sp = sigsp(regs->sp, ksig);

	/*
	 * Emulate call's four-byte return-address push: C enters at 12 mod
	 * 16, while the argument base immediately above it is aligned.
	 */
	return (void __user *)(((sp - size + sizeof(unsigned long)) & ~15UL)
			     - sizeof(unsigned long));
}

static int c33_setup_rt_frame(struct ksignal *ksig, sigset_t *set,
			      struct pt_regs *regs)
{
	struct c33_rt_sigframe __user *frame;
	size_t size = sizeof(*frame) + c33_vector_frame_size();
	int error = 0;

	frame = c33_get_sigframe(ksig, regs, size);
	if (!access_ok(frame, size))
		return -EFAULT;
	/*
	 * Without an MMU a wild stack pointer is not stopped, and access_ok()
	 * passes any address: a frame written there lands on whatever the
	 * kernel keeps at it, its own internal-RAM code included.  A user
	 * stack is in SDRAM pages the allocator handed out, which may be the
	 * kernel's freed init memory below memory_start; the kernel's own
	 * image is reserved.  Otherwise the process dies without a frame.
	 * The frame is smaller than a page, so its two ends cover it.
	 */
#ifndef CONFIG_MMU
	if (!c33_user_ram((unsigned long)frame) ||
	    !c33_user_ram((unsigned long)frame + sizeof(*frame) - 1))
		return -EFAULT;
#endif

	error |= __copy_to_user(frame->retcode, c33_sigreturn_code,
				sizeof(frame->retcode));
#ifdef CONFIG_MMU
	error |= __put_user(current->mm->context.sigreturn,
			    &frame->return_address);
#else
	error |= __put_user((unsigned long)frame->retcode,
			    &frame->return_address);
#endif
	if (ksig->ka.sa.sa_flags & SA_SIGINFO)
		error |= copy_siginfo_to_user(&frame->info, &ksig->info);
	error |= c33_save_vector(frame);
	error |= __put_user(NULL, &frame->uc.uc_link);
	error |= __save_altstack(&frame->uc.uc_stack, regs->sp);
	error |= c33_save_sigcontext(&frame->uc.uc_mcontext, regs);
	error |= __copy_to_user(&frame->uc.uc_sigmask, set, sizeof(*set));
	if (error)
		return -EFAULT;

	if (current->personality & FDPIC_FUNCPTRS) {
		/*
		 * An FDPIC handler is a function descriptor: its entry point
		 * and its module's %r15.  sigreturn puts the interrupted
		 * %r15 back with everything else.
		 */
		unsigned long __user *fd =
			(unsigned long __user *)ksig->ka.sa.sa_handler;
		unsigned long entry, got;

		if (get_user(entry, &fd[0]) || get_user(got, &fd[1]))
			return -EFAULT;
		regs->pc = entry;
		regs->r[15] = got;
	} else {
		regs->pc = (unsigned long)ksig->ka.sa.sa_handler;
	}
	regs->sp = (unsigned long)frame;
	regs->r[6] = ksig->sig;
	regs->r[7] = (unsigned long)&frame->info;
	regs->r[8] = (unsigned long)&frame->uc;
	return 0;
}

static void c33_handle_signal(struct ksignal *ksig, struct pt_regs *regs)
{
	int error;

	rseq_signal_deliver(ksig, regs);
	error = c33_setup_rt_frame(ksig, sigmask_to_save(), regs);
	signal_setup_done(error, ksig, 0);
}

static void c33_restart_syscall(struct pt_regs *regs,
				struct k_sigaction *action, bool handler)
{
	switch (regs->r[4]) {
	case -ERESTART_RESTARTBLOCK:
	case -ERESTARTNOHAND:
		if (handler) {
			regs->r[4] = -EINTR;
			return;
		}
		break;
	case -ERESTARTSYS:
		if (handler && !(action->sa.sa_flags & SA_RESTART)) {
			regs->r[4] = -EINTR;
			return;
		}
		break;
	case -ERESTARTNOINTR:
		break;
	default:
		return;
	}

	/*
	 * Timed waits save an absolute deadline in the restart block. Calling
	 * the original syscall again would start a fresh relative timeout,
	 * including after SIGSTOP/SIGCONT with no userspace handler.
	 */
	regs->r[4] = regs->r[4] == -ERESTART_RESTARTBLOCK ?
		__NR_restart_syscall : regs->orig_r4;
	regs->pc -= 2;
}

/*
 * The generic entry code calls this whenever a signal or a restart is due.
 * Only a frame that entered through the syscall trap carries a number in
 * orig_r4, and only such a frame may have its call restarted.
 */
void arch_do_signal_or_restart(struct pt_regs *regs)
{
	bool in_syscall = syscall_get_nr(current, regs) >= 0;
	struct ksignal ksig;

	if (get_signal(&ksig)) {
		if (in_syscall)
			c33_restart_syscall(regs, &ksig.ka, true);
		c33_handle_signal(&ksig, regs);
		return;
	}
	if (in_syscall)
		c33_restart_syscall(regs, NULL, false);
	restore_saved_sigmask();
}
