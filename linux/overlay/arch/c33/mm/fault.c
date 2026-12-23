// SPDX-License-Identifier: GPL-2.0
/*
 * Page faults on the extended C33 core (kv260/MMU.md, section 5): vector 4,
 * with the address in FAR and the cause, the kind of access and the mode in
 * FSR. The fault is precise, so returning restarts the access.
 */
#include <linux/extable.h>
#include <linux/mm.h>
#include <linux/perf_event.h>
#include <linux/sched/signal.h>
#include <linux/uaccess.h>

#include <asm/c33-mmu.h>
#include <asm/mmu_context.h>
#include <asm/ptrace.h>
#include <asm/traps.h>

static void __noreturn c33_kernel_fault(struct pt_regs *regs,
					unsigned long addr, unsigned long fsr)
{
	pr_emerg("C33 kernel page fault at %08lx, FSR %02lx: %s\n", addr, fsr,
		 addr < PAGE_SIZE ? "NULL pointer dereference" :
				    "paging request");
	c33_die(C33_VECTOR_PAGE_FAULT, regs);
}

static void c33_no_context(struct pt_regs *regs, unsigned long addr,
			   unsigned long fsr)
{
	if (fixup_exception(regs))
		return;
	c33_kernel_fault(regs, addr, fsr);
}

static void c33_bad_area(struct pt_regs *regs, int code, unsigned long addr,
			 unsigned long fsr)
{
	if (!user_mode(regs)) {
		c33_no_context(regs, addr, fsr);
		return;
	}
	c33_user_signal(SIGSEGV, code, addr, regs);
}

/*
 * Startup touches scattered parts of shared libraries. Installing and
 * later unmapping 16 PTEs per fault costs more than a few extra faults.
 * Start with four pages and restore the full window for a sequential
 * scan. Threads may race on the hint. It only affects the window size.
 */
unsigned long arch_fault_around_pages(struct vm_fault *vmf, unsigned long pages)
{
	struct vm_area_struct *vma = vmf->vma;
	mm_context_t *ctx = &vma->vm_mm->context;
	unsigned long page = vmf->address >> PAGE_SHIFT;
	unsigned long end;

	if (pages <= 4 || !(vma->vm_flags & VM_EXEC) ||
	    (vma->vm_flags & VM_SEQ_READ))
		return pages;

	end = READ_ONCE(ctx->exec_fault_end);
	if (!end || page - end >= 4)
		pages = 4;
	WRITE_ONCE(ctx->exec_fault_end, ALIGN_DOWN(page, pages) + pages);
	return pages;
}

static bool c33_access_error(unsigned int access, struct vm_area_struct *vma)
{
	switch (access) {
	case C33_ACCESS_FETCH:
		return !(vma->vm_flags & VM_EXEC);
	case C33_ACCESS_LOAD:
		return !(vma->vm_flags & VM_READ);
	default:
		return !(vma->vm_flags & VM_WRITE);
	}
}

void c33_do_page_fault(struct pt_regs *regs, unsigned long addr,
		       unsigned long fsr)
{
	unsigned int access = C33_FSR_ACCESS(fsr);
	unsigned int flags = FAULT_FLAG_DEFAULT;
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	vm_fault_t fault;

	/*
	 * The kernel's half is mapped from boot and never faults; a fault
	 * there, or a supervisor fetch from a user page, is a kernel bug or
	 * a user access to kernel memory.
	 */
	if (addr >= TASK_SIZE ||
	    (!user_mode(regs) && access == C33_ACCESS_FETCH)) {
		c33_bad_area(regs, SEGV_ACCERR, addr, fsr);
		return;
	}

	if (!regs_irqs_disabled(regs))
		local_irq_enable();

	if (faulthandler_disabled() || !mm) {
		c33_no_context(regs, addr, fsr);
		return;
	}

	if (user_mode(regs))
		flags |= FAULT_FLAG_USER;
	if (access == C33_ACCESS_STORE || access == C33_ACCESS_RMW)
		flags |= FAULT_FLAG_WRITE;
	else if (access == C33_ACCESS_FETCH)
		flags |= FAULT_FLAG_INSTRUCTION;

	perf_sw_event(PERF_COUNT_SW_PAGE_FAULTS, 1, regs, addr);

retry:
	vma = lock_mm_and_find_vma(mm, addr, regs);
	if (unlikely(!vma)) {
		c33_bad_area(regs, SEGV_MAPERR, addr, fsr);
		return;
	}
	if (unlikely(c33_access_error(access, vma))) {
		mmap_read_unlock(mm);
		c33_bad_area(regs, SEGV_ACCERR, addr, fsr);
		return;
	}

	fault = handle_mm_fault(vma, addr, flags, regs);

	if (fault_signal_pending(fault, regs)) {
		if (!user_mode(regs))
			c33_no_context(regs, addr, fsr);
		return;
	}
	/* Completed, the mmap lock already released. */
	if (fault & VM_FAULT_COMPLETED)
		return;
	if (unlikely(fault & VM_FAULT_RETRY)) {
		flags |= FAULT_FLAG_TRIED;
		goto retry;
	}
	mmap_read_unlock(mm);

	if (likely(!(fault & VM_FAULT_ERROR)))
		return;
	if (!user_mode(regs)) {
		c33_no_context(regs, addr, fsr);
		return;
	}
	if (fault & VM_FAULT_OOM)
		pagefault_out_of_memory();
	else if (fault & (VM_FAULT_SIGBUS | VM_FAULT_HWPOISON |
			  VM_FAULT_HWPOISON_LARGE))
		c33_user_signal(SIGBUS, BUS_ADRERR, addr, regs);
	else
		c33_user_signal(SIGSEGV, SEGV_MAPERR, addr, regs);
}
