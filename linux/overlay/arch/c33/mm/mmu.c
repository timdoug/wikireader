// SPDX-License-Identifier: GPL-2.0
/*
 * Page tables, address spaces and the legacy thread-pointer page of the
 * extended C33 core (kv260/MMU.md).
 */
#include <linux/extable.h>
#include <linux/highmem.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/mman.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/binfmts.h>
#include <linux/elf-fdpic.h>

#include <asm/c33-mmu.h>
#include <asm/cacheflush.h>
#include <asm/mmu_context.h>
#include <asm/pgtable.h>
#include <asm/switch_to.h>
#include <asm/tlbflush.h>
#include <uapi/asm/tls.h>

/*
 * The kernel's page table. head.S fills it before translation is on, so it
 * lives in initialised data, where clearing the BSS leaves it alone.
 */
pgd_t swapper_pg_dir[PTRS_PER_PGD] __page_aligned_data;

static const pgprot_t protection_map[16] = {
	[VM_NONE]					= PAGE_NONE,
	[VM_READ]					= PAGE_READ,
	[VM_WRITE]					= PAGE_COPY,
	[VM_WRITE | VM_READ]				= PAGE_COPY,
	[VM_EXEC]					= PAGE_EXEC,
	[VM_EXEC | VM_READ]				= PAGE_READ_EXEC,
	[VM_EXEC | VM_WRITE]				= PAGE_COPY_EXEC,
	[VM_EXEC | VM_WRITE | VM_READ]			= PAGE_COPY_EXEC,
	[VM_SHARED]					= PAGE_NONE,
	[VM_SHARED | VM_READ]				= PAGE_READ,
	[VM_SHARED | VM_WRITE]				= PAGE_SHARED,
	[VM_SHARED | VM_WRITE | VM_READ]		= PAGE_SHARED,
	[VM_SHARED | VM_EXEC]				= PAGE_EXEC,
	[VM_SHARED | VM_EXEC | VM_READ]			= PAGE_READ_EXEC,
	[VM_SHARED | VM_EXEC | VM_WRITE]		= PAGE_SHARED_EXEC,
	[VM_SHARED | VM_EXEC | VM_WRITE | VM_READ]	= PAGE_SHARED_EXEC
};
DECLARE_VM_GET_PAGE_PROT

/*
 * head.S mapped the kernel image twice, at its physical address to turn
 * translation on and at PAGE_OFFSET, plus the I/O and device tree windows.
 * Here lowmem is mapped in megapages, the identity map is dropped, and
 * the vmalloc and kmap page tables are allocated, so that the
 * kernel half of swapper_pg_dir never changes after boot and pgd_alloc()
 * copies it once.
 */
void __init paging_init(void)
{
	phys_addr_t start, end, pa;
	unsigned long va;
	u64 i;

	for_each_mem_range(i, &start, &end)
		for (pa = ALIGN_DOWN(start, PGDIR_SIZE);
		     pa < end && pa < PFN_PHYS(max_low_pfn);
		     pa += PGDIR_SIZE)
			swapper_pg_dir[pgd_index((unsigned long)__va(pa))] =
				__pgd((PFN_DOWN(pa) << _PAGE_PFN_SHIFT) |
				      _PAGE_KERNEL | _PAGE_EXEC);

	high_memory = __va(PFN_PHYS(max_low_pfn));
	memset(swapper_pg_dir, 0, USER_PTRS_PER_PGD * sizeof(pgd_t));
	c33_tlbi_all();

	for (va = VMALLOC_START; va < C33_FDT_VIRT; va += PGDIR_SIZE) {
		pte_t *pte = memblock_alloc_or_panic(PAGE_SIZE, PAGE_SIZE);

#ifdef CONFIG_HIGHMEM
		if (va == PKMAP_BASE)
			pkmap_page_table = pte;
#endif
		swapper_pg_dir[pgd_index(va)] =
			__pgd((virt_to_pfn(pte) << _PAGE_PFN_SHIFT) |
			      _PAGE_KERNEL_TABLE);
	}
	c33_tlbi_all();
}

#ifdef CONFIG_HIGHMEM
void *xlate_dev_mem_ptr(phys_addr_t addr)
{
	unsigned long pfn = PHYS_PFN(addr);

	if (!pfn_valid(pfn))
		return NULL;
	return kmap_local_page(pfn_to_page(pfn)) + offset_in_page(addr);
}

void unxlate_dev_mem_ptr(phys_addr_t addr, void *ptr)
{
	kunmap_local(ptr);
}
#endif

void local_flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
			   unsigned long end)
{
	if (end - start > 64 * PAGE_SIZE) {
		c33_tlbi_all();
		return;
	}
	for (start &= PAGE_MASK; start < end; start += PAGE_SIZE)
		c33_tlbi_va(start);
}

#ifdef CONFIG_SMP
struct c33_flush {
	unsigned long start, end;
};

static void c33_flush_local(void *arg)
{
	struct c33_flush *range = arg;

	if (range)
		local_flush_tlb_range(NULL, range->start, range->end);
	else
		local_flush_tlb_all();
}

static void c33_shootdown(struct mm_struct *mm, struct c33_flush *range)
{
	const struct cpumask *mask = mm ? mm_cpumask(mm) : cpu_online_mask;

	preempt_disable();
	/* Publish the PTE change before sampling the active CPU mask.
	 * switch_mm() flushes on entry if a CPU joins after this point.
	 */
	smp_mb();
	if (cpumask_any_but(mask, smp_processor_id()) < nr_cpu_ids)
		smp_call_function_many(mask, c33_flush_local, range, true);
	c33_flush_local(range);
	preempt_enable();
}

void flush_tlb_all(void)
{
	c33_shootdown(NULL, NULL);
}

void flush_tlb_mm(struct mm_struct *mm)
{
	c33_shootdown(mm, NULL);
}

void flush_tlb_range(struct vm_area_struct *vma, unsigned long start,
		     unsigned long end)
{
	struct c33_flush range = { start, end };

	c33_shootdown(vma ? vma->vm_mm : NULL, &range);
}

void flush_tlb_kernel_range(unsigned long start, unsigned long end)
{
	flush_tlb_range(NULL, start, end);
}
#else
void flush_tlb_kernel_range(unsigned long start, unsigned long end)
{
	local_flush_tlb_range(NULL, start, end);
}
#endif

/*
 * Every address space runs under ASID 0: a switch loads the new root and
 * empties the TLB, global entries included.
 */
void switch_mm(struct mm_struct *prev, struct mm_struct *next,
	       struct task_struct *tsk)
{
	if (prev == next)
		return;
#ifdef CONFIG_SMP
	cpumask_set_cpu(smp_processor_id(), mm_cpumask(next));
	smp_mb();
#endif
	c33_write_sreg(C33_SREG_PTBR, __pa(next->pgd));
	c33_tlbi_all();
#ifdef CONFIG_SMP
	cpumask_clear_cpu(smp_processor_id(), mm_cpumask(prev));
#endif
}

/*
 * The legacy thread pointer (kv260/MMU.md 9.3). FDPIC programs load their
 * thread pointer from the word at C33_TLS_SLOT_ADDRESS. Each address space
 * gets a read-only page there holding the pointer of the thread that runs
 * in it, written through the direct map at each switch to the thread, when
 * the thread sets it, and on exec.
 */
#define C33_TLS_PAGE		(C33_TLS_SLOT_ADDRESS & PAGE_MASK)
#define C33_TLS_OFFSET		(C33_TLS_SLOT_ADDRESS & ~PAGE_MASK)

/*
 * TSK is the thread about to run, or running.  The pointer of TSK is
 * written into %tp, which C33 Linux ELF programs read, and into the TLS
 * page.
 */
void c33_publish_tls(struct task_struct *tsk)
{
	struct mm_struct *mm = tsk->mm;
	unsigned long *slot;

	c33_write_sreg(C33_SREG_TP, tsk->thread.tls);
	if (!mm || !mm->context.tls_page)
		return;
	slot = page_address(mm->context.tls_page) + C33_TLS_OFFSET;
	WRITE_ONCE(*slot, tsk->thread.tls);
}

void c33_switch_tls(struct task_struct *prev, struct task_struct *next)
{
	prev->thread.tls = c33_read_sreg(C33_SREG_TP);
	c33_publish_tls(next);
}

int init_new_context(struct task_struct *tsk, struct mm_struct *mm)
{
	mm->context.exec_fault_end = 0;
	mm->context.tls_page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	return mm->context.tls_page ? 0 : -ENOMEM;
}

void destroy_context(struct mm_struct *mm)
{
	if (mm->context.tls_page)
		__free_page(mm->context.tls_page);
	mm->context.tls_page = NULL;
}

/*
 * The page is supplied on a fault rather than inserted at exec: a fork
 * copies the mapping but not its entry, so the child's first access maps
 * the child's own page.
 */
static vm_fault_t c33_tls_fault(const struct vm_special_mapping *sm,
				struct vm_area_struct *vma,
				struct vm_fault *vmf)
{
	struct page *page = vma->vm_mm->context.tls_page;

	if (vmf->pgoff || !page)
		return VM_FAULT_SIGBUS;
	get_page(page);
	vmf->page = page;
	return 0;
}

static const struct vm_special_mapping c33_tls_mapping = {
	.name = "[tls]",
	.fault = c33_tls_fault,
};

/*
 * Signal handlers return through rt_sigreturn code in a page shared by
 * every process, read-only and executable: user stacks are not executable.
 */
static struct page *c33_sigreturn_pages[2];

static const struct vm_special_mapping c33_sigreturn_mapping = {
	.name = "[sigpage]",
	.pages = c33_sigreturn_pages,
};

static int __init c33_sigreturn_init(void)
{
	struct page *page = alloc_page(GFP_KERNEL | __GFP_ZERO);

	if (!page)
		return -ENOMEM;
	memcpy(page_address(page), c33_sigreturn_code,
	       sizeof(c33_sigreturn_code));
	flush_icache_range((unsigned long)page_address(page),
			   (unsigned long)page_address(page) + PAGE_SIZE);
	c33_sigreturn_pages[0] = page;
	return 0;
}
arch_initcall(c33_sigreturn_init);

int arch_setup_additional_pages(struct linux_binprm *bprm, int uses_interp)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	unsigned long addr;
	int ret = 0;

	if (mmap_write_lock_killable(mm))
		return -EINTR;
	vma = _install_special_mapping(mm, C33_TLS_PAGE, PAGE_SIZE,
				       VM_READ | VM_MAYREAD, &c33_tls_mapping);
	if (IS_ERR(vma)) {
		ret = PTR_ERR(vma);
		goto out;
	}

	addr = get_unmapped_area(NULL, 0, PAGE_SIZE, 0, 0);
	if (IS_ERR_VALUE(addr)) {
		ret = addr;
		goto out;
	}
	vma = _install_special_mapping(mm, addr, PAGE_SIZE,
				       VM_READ | VM_EXEC | VM_MAYREAD |
				       VM_MAYEXEC, &c33_sigreturn_mapping);
	if (IS_ERR(vma)) {
		ret = PTR_ERR(vma);
		goto out;
	}
	mm->context.sigreturn = addr;
out:
	mmap_write_unlock(mm);
	return ret;
}

/* A user access the fault path could not satisfy continues at its fixup. */
int fixup_exception(struct pt_regs *regs)
{
	const struct exception_table_entry *entry;

	entry = search_exception_tables(regs->pc);
	if (!entry)
		return 0;
	regs->pc = entry->fixup;
	return 1;
}

/*
 * FDPIC programs on the MMU kernel: the executable and the interpreter go
 * wherever mmap() puts them, and the stack ends at the top of user space.
 */
void elf_fdpic_arch_lay_out_mm(struct elf_fdpic_params *exec_params,
			       struct elf_fdpic_params *interp_params,
			       unsigned long *start_stack,
			       unsigned long *start_brk)
{
	exec_params->load_addr = 0;
	interp_params->load_addr = 0;
	*start_stack = STACK_TOP;
}
