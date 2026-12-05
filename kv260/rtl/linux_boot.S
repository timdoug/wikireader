/*
 * The boot ROM of the C33 Linux machine (kv260_c33_linux.sv), at the
 * S1C33E07 boot address 0x00c00000. The reset vector points at the code,
 * and the words at 0x00c00004 and 0x00c00008 read the entry point and the
 * device tree address from the registers the ARM loader writes. The code
 * starts the kernel as Documentation/arch/c33/booting.rst describes: the
 * FDT magic in %r6 and the device tree address in %r7.
 */
	.text
	.long	0x00c00010		/* reset vector */
	.long	0			/* entry point register */
	.long	0			/* device tree register */
	.long	0
	xld.w	%r6, 0xd00dfeed
	xld.w	%r4, 0x00c00000
	xld.w	%r7, [%r4 + 8]
	xld.w	%r5, [%r4 + 4]
	jp	%r5
