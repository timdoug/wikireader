/* mmu_test.S: the kernel part at the physical address, each user code
   page at the virtual address and loaded at the physical one. */
ENTRY(_start)
SECTIONS
{
	.ktext 0x1000 : { *(.ktext) }
	.kfar 0x3ff000 : { *(.kfar) }
	.utext 0x40000000 : AT(0x200000) { *(.utext) }
	.utext_end 0x40000ffe : AT(0x200ffe) { *(.utext_end) }
	.utext2 0x40009000 : AT(0x209000) { *(.utext2) }
	.utext3 0x40010000 : AT(0x210000) { *(.utext3) }
	.utext3_end 0x40010ffe : AT(0x210ffe) { *(.utext3_end) }
	.utext4 0x40012000 : AT(0x212000) { *(.utext4) }
	.utext4_end 0x40012ffe : AT(0x212ffe) { *(.utext4_end) }
	/DISCARD/ : { *(.comment) *(.note*) }
}
