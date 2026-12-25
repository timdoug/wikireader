// SPDX-License-Identifier: GPL-2.0
#include <linux/clocksource/timer-s1c33.h>
#include <linux/delay.h>
#include <linux/of.h>
#include <linux/seq_file.h>
#include <linux/smp.h>
#include <asm/elf.h>

static void c33_show_rate(struct seq_file *m, unsigned long hz)
{
	if (hz)
		seq_printf(m, "%lu.%02lu MHz\n", hz / 1000000, hz / 10000 % 100);
	else
		seq_puts(m, "unknown\n");
}

static int c33_cpuinfo_show(struct seq_file *m, void *v)
{
#ifdef CONFIG_C33_MMU
	unsigned long caps = ELF_HWCAP;
#endif
	bool wikireader = of_machine_is_compatible("openmoko,wikireader");
	unsigned long mclk = s1c33_timer_rate();
	struct device_node *cpu = of_get_cpu_node(0, NULL);
	const char *model;
	u32 hz = 0;

	/* An older KV260 loader can leave the core rate unknown. */
	if (cpu) {
		of_property_read_u32(cpu, "clock-frequency", &hz);
		of_node_put(cpu);
	}
	if (!hz && wikireader)
		hz = mclk;

	seq_printf(m, "processor\t: %lu\n"
		      "cpu family\t: Epson S1C33\n", (unsigned long)v - 1);
	if (!of_property_read_string(of_root, "model", &model))
		seq_printf(m, "machine\t\t: %s\n", model);
#ifdef CONFIG_C33_MMU
	seq_puts(m, "cpu model\t: C33 extended\n"
		    "MMU\t\t: Sv32\n");
	seq_puts(m, "features\t:");
	if (caps & HWCAP_C33_ALIGN)
		seq_puts(m, " align1 align2 align3");
	if (caps & HWCAP_C33_FILL)
		seq_puts(m, " fill.w");
	if (caps & HWCAP_C33_COPY)
		seq_puts(m, " copy.w");
	if (caps & HWCAP_C33_COPYU)
		seq_puts(m, " copyu.w");
	if (caps & HWCAP_C33_PIXEL)
		seq_puts(m, " blend565 addsat.b");
	if (caps & HWCAP_C33_DIVREM)
		seq_puts(m, " divremu.w");
	if (caps & HWCAP_C33_BINARY32)
		seq_puts(m, " fadd.s fsub.s fmul.s fdiv.s itof.s ftoi.s");
	if (caps & HWCAP_C33_PACK565)
		seq_puts(m, " pack565");
	if (caps & HWCAP_C33_CRC32)
		seq_puts(m, " crc32");
	if (caps & HWCAP_C33_COPY565)
		seq_puts(m, " copy565");
	if (caps & HWCAP_C33_ZCOUNT)
		seq_puts(m, " clz.w ctz.w");
	seq_putc(m, '\n');
#else
	seq_printf(m, "cpu model\t: %s\n", wikireader ? "S1C33E07" : "C33 PE");
	seq_puts(m, "MMU\t\t: none\n");
#endif
	seq_puts(m, "clock\t\t: ");
	c33_show_rate(m, hz);
	seq_puts(m, "timer clock\t: ");
	c33_show_rate(m, mclk);
	/* Delay calibration counts timer ticks, even on a faster core. */
	seq_printf(m, "BogoMIPS\t: %lu.%02lu\n",
		   (loops_per_jiffy * HZ) / 500000,
		   ((loops_per_jiffy * HZ) / 5000) % 100);
	seq_putc(m, '\n');
	return 0;
}

static void *c33_cpuinfo_start(struct seq_file *m, loff_t *pos)
{
	while (*pos < nr_cpu_ids && !cpu_online(*pos))
		++*pos;
	return *pos < nr_cpu_ids ? (void *)(unsigned long)(*pos + 1) : NULL;
}

static void *c33_cpuinfo_next(struct seq_file *m, void *v, loff_t *pos)
{
	++*pos;
	return c33_cpuinfo_start(m, pos);
}

static void c33_cpuinfo_stop(struct seq_file *m, void *v)
{
}

const struct seq_operations cpuinfo_op = {
	.start = c33_cpuinfo_start,
	.next = c33_cpuinfo_next,
	.stop = c33_cpuinfo_stop,
	.show = c33_cpuinfo_show,
};
