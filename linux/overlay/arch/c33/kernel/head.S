/* SPDX-License-Identifier: GPL-2.0 */
#include <linux/linkage.h>
#include <linux/init.h>
#include <asm/iram.h>
#include <asm/thread_info.h>
#include <uapi/asm/tls.h>
#ifdef CONFIG_MMU
#include <asm/c33-mmu.h>
#include <asm/page.h>
#endif

#define PGDIR_SIZE_ASM	0x00400000
#define PGDIR_MASK_ASM	0xffc00000

/* Grifo's picture: 240 pixels in 8 words a line, 208 lines. */
#define C33_BOOT_PICTURE_WORDS	(8 * 208)

/* Copy whole words from \from to \to up to \end, which is past \to. */
.macro	copy_words from, to, end, t
	cmp	\to,\end
	jruge	.Lcopied\@
.Lcopy\@:
	ld.w	\t,[\from]+
	ld.w	[\to]+,\t
	cmp	\to,\end
	jrult	.Lcopy\@
.Lcopied\@:
.endm

	.section .head.text,"ax"
	.global _start
	.type _start,@function
_start:
#ifdef CONFIG_MMU
/* A link-time address, as the physical address it is loaded at. */
#define PA(sym)		((sym) - PAGE_OFFSET + PHYS_OFFSET)
/* Megapage root entries: V R W X G A D for the kernel, V R W G A D for I/O. */
#define C33_MEGA_KERNEL	0xef
#define C33_MEGA_IO	0xe7
#define C33_MEGA_RO	0x63
	/*
	 * Translation is off and this runs at its physical address, so only
	 * PC-relative branches and PA() addresses are usable until the jump
	 * below. %r6 and %r7 hold the bootloader's arguments for c33_start.
	 * swapper_pg_dir is zero in the image; fill in the kernel image twice,
	 * at its physical address to turn translation on and at PAGE_OFFSET,
	 * then the I/O window and the device tree's window.
	 */
	psrclr	4
	xld.w	%r8,PA(swapper_pg_dir)
	xld.w	%r9,PA(_text)
	xand	%r9,PGDIR_MASK_ASM
	xld.w	%r10,PA(_end)
.Lmap_image:
	ld.w	%r11,%r9
	srl	%r11,2			/* the PPN, at bit 10 */
	xoor	%r11,C33_MEGA_KERNEL
	ld.w	%r12,%r9
	srl	%r12,8
	srl	%r12,8
	srl	%r12,4			/* the root index, times 4 */
	add	%r12,%r8
	ld.w	[%r12],%r11
	xadd	%r12,(PAGE_OFFSET - PHYS_OFFSET) >> 20
	ld.w	[%r12],%r11
	xadd	%r9,PGDIR_SIZE_ASM
	cmp	%r9,%r10
	jrult	.Lmap_image

	xld.w	%r12,PA(swapper_pg_dir) + (C33_IO_VIRT >> 20)
	xld.w	%r11,C33_MEGA_IO
	ld.w	%r9,C33_IO_SIZE >> 22
.Lmap_io:
	ld.w	[%r12]+,%r11
	xadd	%r11,PGDIR_SIZE_ASM >> 2
	sub	%r9,1
	jrne	.Lmap_io

	xcmp	%r6,0xd00dfeed
	jrne	.Lmapped
	ld.w	%r11,%r7
	xand	%r11,PGDIR_MASK_ASM
	srl	%r11,2
	xoor	%r11,C33_MEGA_RO
	xld.w	%r12,PA(swapper_pg_dir) + (C33_FDT_VIRT >> 20)
	ld.w	[%r12]+,%r11
	xadd	%r11,PGDIR_SIZE_ASM >> 2
	ld.w	[%r12],%r11
.Lmapped:
	/* The core reads the trap table at its physical address. */
	xld.w	%r4,PA(c33_vector_table)
	ld.w	%ttbr,%r4
	xld.w	%r4,PA(swapper_pg_dir)
	c33_wsr	C33_SREG_PTBR, 4
	c33_tlbi_all
	ld.w	%r4,C33_MMUCR_E
	c33_wsr	C33_SREG_MMUCR, 4
	/* The next fetch is translated, through the identity map. */
	xld.w	%r4,.Lvirtual
	jp	%r4
.Lvirtual:
	xld.w	%r4,init_stack + THREAD_SIZE
	ld.w	%sp,%r4
	xld.w	%r15,__dp
	ld.w	%r4,0
	ld.w	%psr,%r4
	c33_wsr	C33_SREG_USP, 4
	xcall	c33_start
1:
	halt
	jp	1b
#ifdef CONFIG_SMP
	/* CPU0 built a temporary root containing just the one identity
	 * mapping we need, alongside all of swapper's kernel mappings.
	 */
	.balign 4
	.global c33_secondary_start
c33_secondary_start:
	psrclr	4
	xld.w	%r4,PA(c33_vector_table)
	ld.w	%ttbr,%r4
	xld.w	%r4,PA(c33_secondary_pgd)
	c33_wsr	C33_SREG_PTBR, 4
	c33_tlbi_all
	ld.w	%r4,C33_MMUCR_E
	c33_wsr	C33_SREG_MMUCR, 4
	xld.w	%r4,.Lsecondary_virtual
	jp	%r4
.Lsecondary_virtual:
	xld.w	%r4,PA(swapper_pg_dir)
	c33_wsr	C33_SREG_PTBR, 4
	c33_tlbi_all
	xld.w	%r4,c33_secondary_sp
	ld.w	%r4,[%r4]
	ld.w	%sp,%r4
	xld.w	%r15,__dp
	ld.w	%r4,0
	ld.w	%psr,%r4
	c33_wsr	C33_SREG_USP, 4
	xcall	c33_secondary_main
#endif
#else
	psrclr 4
	xld.w %r4,init_stack + THREAD_SIZE
	ld.w %sp,%r4
	xld.w %r15,__dp
	ld.w %r4,0
	xld.w %r5,C33_TLS_SLOT_ADDRESS
	ld.w [%r5],%r4
	ld.w %psr,%r4

	/*
	 * A0 RAM (asm/iram.h).  Grifo leaves the panel scanning its picture
	 * from IVRAM: note where, for the return to it, and if that is IVRAM
	 * move the picture to SDRAM, until the display driver takes it over.
	 * %r6 and %r7 hold Grifo's argc and argv for c33_start.
	 */
	xld.w	%r4,C33_LCDC_MADD
	ld.w	%r5,[%r4]
	xld.w	%r8,c33_boot_madd
	ld.w	[%r8],%r5
	xld.w	%r8,C33_LCDC_MLADD
	ld.w	%r8,[%r8]
	xld.w	%r9,c33_boot_mladd
	ld.w	[%r9],%r8
	xld.w	%r8,C33_IVRAM_BASE
	ld.w	%r9,%r5
	sub	%r9,%r8
	xld.w	%r8,C33_IVRAM_SIZE
	cmp	%r9,%r8
	jruge	.Lpicture_moved
	xld.w	%r8,c33_boot_picture
	xld.w	%r9,c33_boot_picture + 4 * C33_BOOT_PICTURE_WORDS
	copy_words %r5, %r8, %r9, %r10
	xld.w	%r8,c33_boot_picture
	ld.w	[%r4],%r8
.Lpicture_moved:
	/* Then IVRAM joins area 0, and the hot sections go into place. */
	xld.w	%r4,C33_LCDC_IRAM
	ld.w	%r5,[%r4]
	or	%r5,1
	ld.w	[%r4],%r5
	xld.w	%r4,__a0_text_load
	xld.w	%r5,__a0_text_start
	xld.w	%r8,__a0_text_end
	copy_words %r4, %r5, %r8, %r9
	xld.w	%r4,__a0_data_load
	xld.w	%r5,__a0_data_start
	xld.w	%r8,__a0_data_end
	copy_words %r4, %r5, %r8, %r9

	xcall c33_start
1:
	halt
	jp 1b
#endif
	.size _start,.-_start

	.data
	.balign	4
SYM_DATA(c33_boot_madd, .long 0)
SYM_DATA(c33_boot_mladd, .long 0)

	__INITDATA
	.balign	4
SYM_DATA_START(c33_boot_picture)
	.space	4 * C33_BOOT_PICTURE_WORDS
SYM_DATA_END(c33_boot_picture)
