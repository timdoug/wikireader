/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The extended C33 core of the KV260 (kv260/MMU.md): the user/supervisor
 * bit, the banked stack pointer, Sv32 translation, the fault registers and
 * the new instructions. The assembler targets the PE, so the new special
 * registers and instructions are emitted as halfwords.
 */
#ifndef _ASM_C33_C33_MMU_H
#define _ASM_C33_C33_MMU_H

#include <linux/const.h>

#define C33_PSR_U		(1 << 12)

/* Special register numbers for ld.w %sreg,%rs and ld.w %rd,%sreg. */
#define C33_SREG_PSR		0
#define C33_SREG_PTBR		4
#define C33_SREG_FAR		5
#define C33_SREG_FSR		6
#define C33_SREG_MMUCR		7
#define C33_SREG_TTBR		8
#define C33_SREG_TP		9
#define C33_SREG_CPUID		12
#define C33_SREG_USP		13
#define C33_SREG_SSP		14

#define C33_MMUCR_E		1
#define C33_CPUID_ALIGN		(1 << 16)
#define C33_CPUID_FILL		(1 << 17)
#define C33_CPUID_COPY		(1 << 18)
#define C33_CPUID_COPYU		(1 << 19)
#define C33_CPUID_PIXEL		(1 << 20)
#define C33_CPUID_DIVREM	(1 << 21)
#define C33_CPUID_BINARY32	(1 << 22)
#define C33_CPUID_PACK565	(1 << 23)
#define C33_CPUID_CRC32		(1 << 24)
#define C33_CPUID_COPY565	(1 << 25)
#define C33_CPUID_ZCOUNT	(1 << 26)

/* FSR: the cause, the kind of access and the mode it came from. */
#define C33_FSR_CAUSE(fsr)	((fsr) & 0xf)
#define C33_FSR_ACCESS(fsr)	(((fsr) >> 4) & 3)
#define C33_FSR_USER		(1 << 6)
#define C33_ACCESS_FETCH	0
#define C33_ACCESS_LOAD		1
#define C33_ACCESS_STORE	2
#define C33_ACCESS_RMW		3
#define C33_CAUSE_PRIVILEGED	8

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
	/* ld.w %sreg,%rs */
	.macro	c33_wsr sreg, rs
	.short	0xa000 | ((\rs) << 4) | (\sreg)
	.endm
	/* ld.w %rd,%sreg */
	.macro	c33_rsr rd, sreg
	.short	0xa400 | ((\sreg) << 4) | (\rd)
	.endm
	.macro	c33_tlbi_all
	.short	0x0320
	.endm
	.macro	c33_fence
	.short	0x0330
	.endm
	/* fill.w [%rb]+,%rs */
	.macro	c33_fill rb, rs
	.if (\rb != 6) && (\rb != 7)
	.error "fill.w requires r6 or r7 as its base"
	.endif
	.short	0xbf00 | ((\rb) << 4) | (\rs)
	.endm
	/* copy.w [%rb]+,%rd */
	.macro	c33_copy rb, rd
	.if (\rb != 10) && (\rb != 11)
	.error "copy.w requires r10 or r11 as its base"
	.endif
	.short	0xbf00 | ((\rb) << 4) | (\rd)
	.endm
	/* copyu.w [%rb]+,%rd */
	.macro	c33_copyu rb, rd
	.if (\rb != 10) && (\rb != 11)
	.error "copyu.w requires r10 or r11 as its base"
	.endif
	.short	0x0300 | ((\rb) << 4) | (\rd)
	.endm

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
#include <linux/stringify.h>

/* The value goes through %r4: the encoding names the register. */
#define c33_read_sreg(sreg) ({						\
	register unsigned long __v asm("r4");				\
	__asm__ volatile (".short 0xa404 | (" __stringify(sreg) " << 4)" \
			  : "=r" (__v));				\
	__v;								\
})

#define c33_write_sreg(sreg, val) do {					\
	register unsigned long __v asm("r4") = (val);			\
	__asm__ volatile (".short 0xa040 | " __stringify(sreg)		\
			  : : "r" (__v) : "memory");			\
} while (0)

static inline void c33_tlbi_va(unsigned long addr)
{
	register unsigned long r4 asm("r4") = addr;

	__asm__ volatile (".short 0x0304" : : "r" (r4) : "memory");
}

static inline void c33_tlbi_asid(unsigned long asid)
{
	register unsigned long r4 asm("r4") = asid;

	__asm__ volatile (".short 0x0314" : : "r" (r4) : "memory");
}

static inline void c33_tlbi_all(void)
{
	__asm__ volatile (".short 0x0320" : : : "memory");
}

static inline void c33_fence(void)
{
	__asm__ volatile (".short 0x0330" : : : "memory");
}
#endif

#endif /* _ASM_C33_C33_MMU_H */
