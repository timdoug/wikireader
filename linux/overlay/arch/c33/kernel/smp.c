// SPDX-License-Identifier: GPL-2.0
/* KV260 C33 SMP boot, software interrupts and per-CPU clock events. */
#include <linux/clockchips.h>
#include <linux/completion.h>
#include <linux/cpu.h>
#include <linux/delay.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/sched/mm.h>
#include <linux/sched/task_stack.h>
#include <linux/seq_file.h>
#include <linux/smp.h>

#include <asm/c33-mmu.h>
#include <asm/tlbflush.h>

#define SMP_REG(off)	((void __iomem *)C33_IO(0xc00100 + (off)))
#define SMP_ID		SMP_REG(0)
#define SMP_ENTRY(cpu)	SMP_REG(0x10 + 4 * (cpu))
#define SMP_SET(cpu)	SMP_REG(0x20 + 4 * (cpu))
#define SMP_ACK(cpu)	SMP_REG(0x30 + 4 * (cpu))
#define SMP_TIMER(cpu)	SMP_REG(0x40 + 4 * (cpu))

#define VECTOR_IPI	0xf0
#define VECTOR_TIMER	0xf1
#define IPI_RESCHEDULE	BIT(0)
#define IPI_CALL	BIT(1)
#define IPI_STOP	BIT(2)

extern void c33_secondary_start(void);
asmlinkage void c33_secondary_main(void);
pgd_t c33_secondary_pgd[PTRS_PER_PGD] __aligned(PAGE_SIZE);
unsigned long c33_secondary_sp;
static DECLARE_COMPLETION(cpu_running);

void __init c33_smp_detect(void)
{
	u32 id = readl(SMP_ID);
	unsigned int cpu, count = 1;

	if (id == 0x534d5002 || id == 0x534d5004)
		count = min_t(unsigned int, id & 0xff, NR_CPUS);
	for (cpu = 0; cpu < count; cpu++)
		set_cpu_possible(cpu, true);
}

void __init smp_prepare_boot_cpu(void)
{
}

void __init smp_prepare_cpus(unsigned int max_cpus)
{
	unsigned long pa = __pa(c33_secondary_start);
	unsigned int cpu;

	for_each_possible_cpu(cpu)
		set_cpu_present(cpu, true);
	/* Only the trampoline needs a low mapping. Don't put it into
	 * init_mm, which is already shared with kernel threads.
	 */
	memcpy(c33_secondary_pgd, swapper_pg_dir, PAGE_SIZE);
	c33_secondary_pgd[pgd_index(pa)] =
		__pgd((PFN_DOWN(pa & PGDIR_MASK) << _PAGE_PFN_SHIFT) |
		      _PAGE_KERNEL | _PAGE_EXEC);
}

int __cpu_up(unsigned int cpu, struct task_struct *idle)
{
	task_thread_info(idle)->cpu = cpu;
	c33_current_task[cpu] = idle;
	c33_secondary_sp = (unsigned long)task_stack_page(idle) + THREAD_SIZE;
	reinit_completion(&cpu_running);
	/* Generic CPU bring-up is serial. Publish the stack, task and
	 * translation root before releasing the secondary from reset.
	 */
	smp_wmb();
	writel(__pa(c33_secondary_start), SMP_ENTRY(cpu));
	if (!wait_for_completion_timeout(&cpu_running, 5 * HZ)) {
		writel(0, SMP_ENTRY(cpu));
		return -ETIMEDOUT;
	}
	return 0;
}

void __init smp_cpus_done(unsigned int max_cpus)
{
}

static DEFINE_PER_CPU(struct clock_event_device, c33_event);
static DEFINE_PER_CPU(unsigned int, c33_local_ticks);
static DEFINE_PER_CPU(unsigned int, c33_reschedules);
static DEFINE_PER_CPU(unsigned int, c33_calls);

#ifdef CONFIG_PROC_FS
int arch_show_interrupts(struct seq_file *p, int prec)
{
	if (num_possible_cpus() == 1)
		return 0;
	/* CPU0 keeps the ITC timer. LOC counts the secondary timers. */
	seq_printf(p, "%*s:", prec, "LOC");
	irq_proc_emit_counts(p, &c33_local_ticks);
	seq_puts(p, "  Local timer interrupts\n");
	seq_printf(p, "%*s:", prec, "RES");
	irq_proc_emit_counts(p, &c33_reschedules);
	seq_puts(p, "  Rescheduling interrupts\n");
	seq_printf(p, "%*s:", prec, "CAL");
	irq_proc_emit_counts(p, &c33_calls);
	seq_puts(p, "  Function call interrupts\n");
	return 0;
}
#endif

static int c33_timer_next(unsigned long delta, struct clock_event_device *evt)
{
	writel(delta, SMP_TIMER(raw_smp_processor_id()));
	return 0;
}

static int c33_timer_shutdown(struct clock_event_device *evt)
{
	return c33_timer_next(0, evt);
}

static void c33_timer_init(unsigned int cpu)
{
	struct clock_event_device *evt = this_cpu_ptr(&c33_event);

	evt->name = "c33-local";
	evt->rating = 300;
	evt->features = CLOCK_EVT_FEAT_ONESHOT | CLOCK_EVT_FEAT_PERCPU;
	evt->cpumask = cpumask_of(cpu);
	evt->irq = -1;
	evt->set_next_event = c33_timer_next;
	evt->set_state_shutdown = c33_timer_shutdown;
	evt->set_state_oneshot = c33_timer_shutdown;
	clockevents_config_and_register(evt, 1000000, 10, 0x7fffffff);
}

asmlinkage void c33_secondary_main(void)
{
	unsigned int cpu = raw_smp_processor_id();

	mmgrab(&init_mm);
	current->active_mm = &init_mm;
	cpumask_set_cpu(cpu, mm_cpumask(&init_mm));
	notify_cpu_starting(cpu);
	c33_timer_init(cpu);
	set_cpu_online(cpu, true);
	local_flush_tlb_all();
	complete(&cpu_running);
	local_irq_enable();
	cpu_startup_entry(CPUHP_AP_ONLINE_IDLE);
}

static void c33_send_ipi(unsigned int cpu, unsigned int bits)
{
	smp_wmb();
	writel(bits, SMP_SET(cpu));
}

void arch_smp_send_reschedule(int cpu)
{
	c33_send_ipi(cpu, IPI_RESCHEDULE);
}

void arch_send_call_function_single_ipi(int cpu)
{
	c33_send_ipi(cpu, IPI_CALL);
}

void arch_send_call_function_ipi_mask(const struct cpumask *mask)
{
	unsigned int cpu;

	for_each_cpu(cpu, mask)
		c33_send_ipi(cpu, IPI_CALL);
}

void smp_send_stop(void)
{
	unsigned int cpu, timeout = 10000;

	for_each_online_cpu(cpu)
		if (cpu != raw_smp_processor_id())
			c33_send_ipi(cpu, IPI_STOP);
	while (num_online_cpus() > 1 && timeout--)
		udelay(10);
}

bool c33_smp_interrupt(unsigned int vector)
{
	unsigned int cpu = raw_smp_processor_id();
	unsigned int bits;

	if (vector == VECTOR_TIMER) {
		struct clock_event_device *evt = this_cpu_ptr(&c33_event);

		writel(0, SMP_TIMER(cpu));
		(*this_cpu_ptr(&c33_local_ticks))++;
		evt->event_handler(evt);
		return true;
	}
	if (vector != VECTOR_IPI)
		return false;

	/* Acknowledge before draining work. A send after this point
	 * raises another interrupt even while the handler is running.
	 */
	bits = readl(SMP_SET(cpu));
	writel(bits, SMP_ACK(cpu));
	smp_mb();
	if (bits & IPI_STOP) {
		local_irq_disable();
		/* A pending local timer can wake HALT even with IE clear. */
		writel(0, SMP_TIMER(cpu));
		set_cpu_online(cpu, false);
		for (;;)
			asm volatile ("halt");
	}
	if (bits & IPI_RESCHEDULE) {
		(*this_cpu_ptr(&c33_reschedules))++;
		scheduler_ipi();
	}
	if (bits & IPI_CALL) {
		(*this_cpu_ptr(&c33_calls))++;
		generic_smp_call_function_single_interrupt();
	}
	return true;
}
