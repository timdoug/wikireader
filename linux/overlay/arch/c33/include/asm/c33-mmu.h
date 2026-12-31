/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The extended C33 core of the KV260 (kv260/MMU.md): the user/supervisor
 * bit, the banked stack pointer, Sv32 translation, the fault registers and
 * the new instructions.
 */
#ifndef _ASM_C33_C33_MMU_H
#define _ASM_C33_C33_MMU_H

#include <linux/const.h>

#define C33_PSR_U		(1 << 12)
#define C33_PSR_VE		(1 << 13)	/* vector enable */

#define C33_MMUCR_E		1

/* FSR: the cause, the kind of access and the mode it came from. */
#define C33_FSR_CAUSE(fsr)	((fsr) & 0xf)
#define C33_FSR_ACCESS(fsr)	(((fsr) >> 4) & 3)
#define C33_FSR_USER		(1 << 6)
#define C33_ACCESS_FETCH	0
#define C33_ACCESS_LOAD		1
#define C33_ACCESS_STORE	2
#define C33_ACCESS_RMW		3
#define C33_CAUSE_PRIVILEGED	8
#define C33_CAUSE_VECTOR	10	/* FP or SIMD instruction, VE = 0 */

#define C33_VECTOR_PAGE_FAULT	4
#define C33_VECTOR_PRIVILEGE	5

/*
 * The S1C33E07 blocks sit in the first 16 MiB of the physical map: A0 RAM,
 * the peripheral registers at 0x300000 and the KV260's virtio-mmio devices
 * at 0x400000. head.S maps them at C33_IO_VIRT for code that runs before
 * ioremap() does, the early console and the watchdog.
 */
#define C33_IO_VIRT		_AC(0xff000000, UL)
#define C33_IO_SIZE		_AC(0x01000000, UL)
#define C33_IO(pa)		((pa) + C33_IO_VIRT)

/* A bootloader's device tree, mapped by head.S until it is copied. */
#define C33_FDT_VIRT		_AC(0xfe800000, UL)
#define C33_FDT_SIZE		_AC(0x00800000, UL)

#ifdef __ASSEMBLY__
	/* Enter a group of 32 two-byte line instructions at the right
	 * offset for its first pass. skip holds the negative number of
	 * bytes in whole lines, with at least one line left. Each 16
	 * bytes skips two bytes of code modulo 64. The jump and its
	 * one-word delay slot account for four more bytes. */
	.macro	c33_line_entry skip, op, dst, src
	xsrl	\skip,3
	xand	\skip,62
	add	\skip,4
	jpr.d	\skip
	\op	\dst,\src
	.endm
#else

#define c33_read_sreg(sreg) ({						\
	unsigned long __v;						\
	__asm__ volatile ("ld.w %0,%%" #sreg : "=r" (__v));		\
	__v;								\
})

#define c33_write_sreg(sreg, val)					\
	__asm__ volatile ("ld.w %%" #sreg ",%0"				\
			  : : "r" ((unsigned long)(val)) : "memory")

static inline void c33_tlbi_va(unsigned long addr)
{
	__asm__ volatile ("tlbi.va %0" : : "r" (addr) : "memory");
}

static inline void c33_tlbi_asid(unsigned long asid)
{
	__asm__ volatile ("tlbi.asid %0" : : "r" (asid) : "memory");
}

static inline void c33_tlbi_all(void)
{
	__asm__ volatile ("tlbi.all" : : : "memory");
}

static inline void c33_fence(void)
{
	__asm__ volatile ("fence" : : : "memory");
}
#endif

#endif /* _ASM_C33_C33_MMU_H */
