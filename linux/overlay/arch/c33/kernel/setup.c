// SPDX-License-Identifier: GPL-2.0
#include <linux/export.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/libfdt.h>
#include <linux/memblock.h>
#include <linux/mm.h>
#include <linux/of_fdt.h>
#include <linux/sizes.h>
#include <linux/start_kernel.h>
#include <linux/string.h>

#include <asm/iram.h>
#include <asm/sections.h>
#include <asm/setup.h>
#include <asm/wikireader.h>

#ifdef CONFIG_MMU
#include <asm/c33-mmu.h>
/* Registers reached before ioremap(), through head.S's I/O window. */
#define C33_REG(pa)                C33_IO(pa)
#else
#define C33_REG(pa)                (pa)
#endif

#define C33_WATCHDOG_WRITE_PROTECT ((volatile u16 *)C33_REG(0x00300660UL))
#define C33_WATCHDOG_ENABLE        ((volatile u16 *)C33_REG(0x00300662UL))
#define C33_SDRAMC_CTL             ((volatile u32 *)C33_REG(0x00301604UL))
/* Port A reads the board revision straps: D3-D0 are 8 ^ the revision. */
#define C33_PORT_A_DATA            ((volatile u8 *)C33_REG(0x00300c01UL))
#define C33_REVISION_ONECHIPBOOK12 14
/*
 * A reserved word of the LCD controller reads the devices that an FPGA
 * build adds: a tag in the upper half and one bit a device in the lower.
 */
#define C33_BOARD_FEATURES         ((volatile u32 *)C33_REG(0x00301af8UL))
#define C33_BOARD_FEATURES_TAG     0x57460000U
#define C33_BOARD_FEATURE_ETHERNET 0x00000001U
#define C33_SDRAMC_ADDRC_MASK      7
#define C33_SDRAMC_WREMU_128M      0x57510000U
#define C33_SDRAMC_WREMU_256M      0x57520000U
#define C33_SDRAMC_WREMU_1G        0x57540000U
#define C33_SDRAMC_WREMU_2G        0x57550000U

unsigned long memory_start;
EXPORT_SYMBOL(memory_start);
unsigned long memory_end;
EXPORT_SYMBOL(memory_end);

asmlinkage __visible void __init c33_start(unsigned long arg0,
					   unsigned long arg1);

/* The launcher's arguments, copied out of its memory before anything runs. */
static char c33_launcher_args[COMMAND_LINE_SIZE] __initdata;
static bool c33_launched __initdata;

/*
 * A bootloader other than Grifo enters with the FDT magic in %r6 and the
 * physical address of a flattened device tree in %r7
 * (Documentation/arch/c33/booting.rst).
 */
#define C33_BOOT_FDT_MAGIC 0xd00dfeedUL
static void *c33_boot_fdt __initdata;
static unsigned long c33_boot_fdt_pa __initdata;

static void early_uart_putc(char c)
{
	volatile unsigned char *tx = (void *)C33_REG(0x00300b00UL);
	volatile unsigned char *status = (void *)C33_REG(0x00300b02UL);

	while (!(*status & 2))
		;
	*tx = c;
}

static void early_uart_puts(const char *s)
{
	while (*s)
		early_uart_putc(*s++);
}

/*
 * Grifo enters an application as code(argc, argv) with the arguments its
 * init.ini line carried, so the launcher can hand Linux a command line that is
 * editable on the card. A direct boot arrives with whatever the loader left
 * in those registers, so they are trusted only when the incoming trap table
 * is Grifo's, and the strings are copied out before the kernel reuses that
 * memory.
 */
static void __init c33_save_launcher_args(int argc, char **argv)
{
	unsigned long ttbr;
	size_t used = 0;
	int i;

	__asm__ volatile ("ld.w %0, %%ttbr" : "=r" (ttbr));
	if (ttbr != C33_GRIFO_TTBR)
		return;
	c33_launched = true;
	if (argc < 2 || argc > 16 || !argv)
		return;

	/* argv[0] is the application's own name. */
	for (i = 1; i < argc; i++) {
		const char *argument = argv[i];
		size_t length;

		if (!argument)
			break;
		length = strnlen(argument, sizeof(c33_launcher_args));
		if (used + length + 2 > sizeof(c33_launcher_args))
			break;
		if (used)
			c33_launcher_args[used++] = ' ';
		memcpy(c33_launcher_args + used, argument, length);
		used += length;
	}
	c33_launcher_args[used] = '\0';
}

/*
 * The tree is used only if it lies above the kernel image, where clearing
 * the BSS leaves it intact, and its header checks out; otherwise the boot
 * continues on the built-in tree.
 */
static void __init c33_save_boot_fdt(unsigned long magic, unsigned long addr)
{
	void *fdt = (void *)addr;

	if (magic != C33_BOOT_FDT_MAGIC)
		return;
#ifdef CONFIG_MMU
	/* head.S mapped the 8 MiB from the tree's megapage at C33_FDT_VIRT. */
	fdt = (void *)(C33_FDT_VIRT + (addr & (SZ_4M - 1)));
#endif
	if ((addr & 7) || addr < __pa(_end) || fdt_check_header(fdt)) {
		early_uart_puts("\r\nC33 Linux: bad boot device tree\r\n");
		return;
	}
#ifdef CONFIG_MMU
	if ((addr & (SZ_4M - 1)) + fdt_totalsize(fdt) > C33_FDT_SIZE) {
		early_uart_puts("\r\nC33 Linux: boot device tree too large\r\n");
		return;
	}
#endif
	c33_boot_fdt = fdt;
	c33_boot_fdt_pa = addr;
}

asmlinkage __visible void __init c33_start(unsigned long arg0,
					   unsigned long arg1)
{
	unsigned long *p;

	for (p = (unsigned long *)__bss_start;
	     p < (unsigned long *)__bss_stop; p++)
		*p = 0;

	c33_save_launcher_args((int)arg0, (char **)arg1);
	if (!c33_launched)
		c33_save_boot_fdt(arg0, arg1);

	/* Grifo arms a 20-second watchdog before starting an application. */
	*C33_WATCHDOG_WRITE_PROTECT = 0x96;
	*C33_WATCHDOG_ENABLE = 0;
	*C33_WATCHDOG_WRITE_PROTECT = 0;

	early_uart_puts("\r\nC33 Linux: entry\r\n");
	start_kernel();
}

/*
 * Board revisions differ: early WikiReaders carry 32 MiB of SDRAM, production
 * rev 6 and V4 boards carry 16 MiB and alias the upper half.  The address
 * configuration the loader programmed into the SDRAM controller is the only
 * description of memory this machine has, so read it rather than trusting a
 * build-time size.
 */
static unsigned long __init c33_ram_size(void)
{
	static const unsigned long addrc_size[8] __initconst = {
		SZ_2M,  /*  1M x 16 bits x 1 */
		SZ_8M,  /*  4M x 16 bits x 1 */
		SZ_16M, /*  8M x 16 bits x 1 */
		SZ_32M, /* 16M x 16 bits x 1 */
		SZ_4M,  /*  2M x  8 bits x 2 */
		SZ_16M, /*  8M x  8 bits x 2 */
		SZ_32M, /* 16M x  8 bits x 2 */
		SZ_64M, /* 32M x 16 bits x 1 */
	};

	u32 ctl = *C33_SDRAMC_CTL;

	/* The Primer and larger wremu boards report their capacity in reserved CTL bits. */
	switch (ctl & 0xffff0000U) {
	case C33_SDRAMC_WREMU_128M:
		return SZ_128M;
	case C33_SDRAMC_WREMU_256M:
		return SZ_256M;
	case C33_SDRAMC_WREMU_1G:
		return SZ_1G;
	case C33_SDRAMC_WREMU_2G:
		return SZ_2G;
	default:
		return addrc_size[ctl & C33_SDRAMC_ADDRC_MASK];
	}
}

/*
 * One image boots every WikiReader board, so the built-in tree carries the
 * devices that only some boards have, disabled. On the OneChipBook-12, an
 * FPGA build inside a laptop, the straps read as revision 14 and the laptop
 * keyboard is on a PS/2 port. On the Tang Primer 20K Dock the features word
 * reports the Ethernet MAC.
 */
static void __init c33_enable_board_device(void *fdt, const char *compatible)
{
	int node = fdt_node_offset_by_compatible(fdt, -1, compatible);

	/* A node without a status property is enabled. */
	if (node >= 0)
		fdt_nop_property(fdt, node, "status");
}

static void __init c33_enable_board_devices(void *fdt)
{
	u32 features = *C33_BOARD_FEATURES;

	if ((features & 0xffff0000U) != C33_BOARD_FEATURES_TAG)
		features = 0;
	if ((8 ^ (*C33_PORT_A_DATA & 15)) == C33_REVISION_ONECHIPBOOK12)
		c33_enable_board_device(fdt, "altr,ps2-1.0");
	if (features & C33_BOARD_FEATURE_ETHERNET)
		c33_enable_board_device(fdt, "opencores,ethoc");
}

void __init setup_arch(char **cmdline_p)
{
	void *fdt = c33_boot_fdt ?: __dtb_start;
	unsigned long size;

	c33_iram_init();
	if (!c33_boot_fdt)
		c33_enable_board_devices(fdt);

#ifdef CONFIG_SMP
	/* Declare possible CPUs before the generic percpu allocation. */
	c33_smp_detect();
#endif

	if (!early_init_dt_scan(fdt, c33_boot_fdt ? c33_boot_fdt_pa : __pa(fdt)))
		early_uart_puts("\r\nC33 Linux: no device tree\r\n");

	/*
	 * A bootloader's tree describes memory in /memory, and the scan has
	 * added it to memblock. The built-in WikiReader tree omits /memory:
	 * the address configuration in the SDRAM controller gives the size.
	 */
#if defined(CONFIG_MMU) && !defined(CONFIG_HIGHMEM)
	/* Without highmem only the linear map below vmalloc is usable. */
	memblock_remove(__pa(VMALLOC_START), -__pa(VMALLOC_START));
#endif
	if (memblock_phys_mem_size())
		size = memblock_end_of_DRAM() - CONFIG_PHYSICAL_START;
	else
		size = c33_ram_size();

	memory_start = PAGE_ALIGN(__pa(_end));
	if (memory_start - CONFIG_PHYSICAL_START > size) {
		/* The kernel itself does not fit: say so before faulting. */
		early_uart_puts("\r\nC33 Linux: SDRAM too small for kernel\r\n");
		size = CONFIG_C33_MEMORY_SIZE;
	}
	memory_end = CONFIG_PHYSICAL_START + size;

	setup_initial_init_mm(_stext, _etext, _edata, _end);
	if (!memblock_phys_mem_size())
		memblock_add(CONFIG_PHYSICAL_START, size);
	memblock_reserve(CONFIG_PHYSICAL_START,
			 memory_start - CONFIG_PHYSICAL_START);
#ifdef CONFIG_MMU
	/* Early allocations need a permanent kernel mapping. */
	min_low_pfn = PFN_DOWN(CONFIG_PHYSICAL_START);
	max_pfn = PFN_DOWN(memory_end);
	max_low_pfn = min(max_pfn, PFN_DOWN(__pa(VMALLOC_START)));
	memblock_set_current_limit(PFN_PHYS(max_low_pfn));
	if (c33_boot_fdt)
		memblock_reserve(c33_boot_fdt_pa, fdt_totalsize(c33_boot_fdt));
#else
	early_init_fdt_reserve_self();
#endif
	early_init_fdt_scan_reserved_mem();
	pr_info("C33 memory: %lu MiB of SDRAM at %08x\n",
		size >> 20, CONFIG_PHYSICAL_START);

	if (c33_launched) {
		/*
		 * The launcher's arguments extend the built-in line rather
		 * than replacing it, so a card entry carrying no arguments
		 * still gets a console, and a later argument still wins over
		 * an earlier one.
		 */
		if (c33_launcher_args[0])
			snprintf(boot_command_line, COMMAND_LINE_SIZE, "%s %s",
				 CONFIG_CMDLINE, c33_launcher_args);
		else
			strscpy(boot_command_line, CONFIG_CMDLINE,
				COMMAND_LINE_SIZE);
	} else if (!c33_boot_fdt) {
		/*
		 * A direct boot is the bring-up and recovery path, so it
		 * prints the whole boot log and runs the userspace
		 * self-tests; from the launcher both are asked for by name on
		 * the init.ini line. See the initramfs rcS.
		 */
		strscpy(boot_command_line, CONFIG_CMDLINE, COMMAND_LINE_SIZE);
		strlcat(boot_command_line, " loglevel=7 wr.selftest",
			COMMAND_LINE_SIZE);
	}
	/*
	 * With a bootloader's tree, the scan has already set the line from
	 * /chosen/bootargs, or from CONFIG_CMDLINE when bootargs is absent.
	 */
	*cmdline_p = boot_command_line;
	parse_early_param();

#ifdef CONFIG_MMU
	paging_init();
#endif

	/* The built-in blob is init data, so the tree is copied out of it. */
	unflatten_and_copy_device_tree();

#ifndef CONFIG_MMU
	/* The lowest RAM page: freed init memory lies below memory_start. */
	min_low_pfn = PFN_DOWN(CONFIG_PHYSICAL_START);
	max_pfn = max_low_pfn = PFN_DOWN(memory_end);
	paging_init();
#endif
}
