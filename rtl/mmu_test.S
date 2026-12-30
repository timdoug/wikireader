/*
 * Directed tests of the extended C33 (kv260/MMU.md, section 11.1), run by
 * mmu_lockstep.cpp on the C model and the RTL in lockstep. The program
 * runs in supervisor mode at the physical address, turns translation on
 * through an identity megapage, and enters user code with reti. Every
 * exception is logged at LOG: the vector, FAR, FSR, the saved PC and PSR,
 * and %usp. The handler then follows `action`: 0 returns to the kernel at
 * `resume` on the stack in `saved_ksp`, 1 sets the bits `fix_bits` in the
 * entry at `fix_pte` and restarts the instruction, and 2 continues after
 * the faulting halfword. int 0 always returns to the kernel, and int 1
 * returns to the next instruction.
 */
#include "mmu_test.h"

#define RESUME		(KDATA + 0)
#define SAVED_KSP	(KDATA + 4)
#define ACTION		(KDATA + 8)
#define FIX_PTE		(KDATA + 12)
#define FIX_BITS	(KDATA + 16)
#define LOG_PTR		(KDATA + 20)

#define PTE_A		0x40
#define PTE_D		0x80

/* The extended instructions, assembled as halfwords. */
.macro wsr sreg, rs
	.short	0xa000 | ((\rs) << 4) | (\sreg)
.endm
.macro rsr rd, sreg
	.short	0xa400 | ((\sreg) << 4) | (\rd)
.endm
.macro tlbi_va r
	.short	0x0300 | (\r)
.endm
.macro tlbi_asid r
	.short	0x0310 | (\r)
.endm
.macro tlbi_all
	.short	0x0320
.endm
.macro fence
	.short	0x0330
.endm
.macro llw rd, rb
	.short	0xaf00 | ((\rb) << 4) | (\rd)
.endm
.macro scw rs, rb
	.short	0x0500 | ((\rb) << 4) | (\rs)
.endm
.macro lld rd, rb
	.short	0xee00 | ((\rb) << 4) | (\rd)
.endm
.macro scd rs, rb
	.short	0xef00 | ((\rb) << 4) | (\rs)
.endm
#define PTBR	4
#define FAR	5
#define FSR	6
#define MMUCR	7
#define TP	9
#define USP	13
#define SSP	14

/* Store a constant in a kernel variable. */
.macro set var, value
	xld.w	%r10,\value
	xld.w	%r11,\var
	ld.w	[%r11],%r10
.endm

/* Return to the code after this macro when the next exception aborts. */
.macro resume_here
	xld.w	%r10,1f
	xld.w	%r11,RESUME
	ld.w	[%r11],%r10
	xld.w	%r11,SAVED_KSP
	ld.w	%r10,%sp
	ld.w	[%r11],%r10
.endm

/* Run user code at entry with the user stack usp until it aborts. */
.macro user_run entry, usp, psr=PSR_U
	resume_here
	xld.w	%r4,\entry
	xld.w	%r5,\usp
	wsr	USP, 5
	xld.w	%r6,\psr
	sub	%sp,2
	ld.w	[%sp+0x1],%r4
	ld.w	[%sp+0x0],%r6
	reti
1:
.endm

/* Rewrite the second-level entry of user page n. */
.macro set_pte n, pa, flags
	set	(L2_1+(\n)*4), ((((\pa)>>12)<<10)|(\flags))
.endm

	.section .ktext,"ax"
	.global	_start
_start:
	xld.w	%r4,KSTACK
	ld.w	%sp,%r4

	/* The vector table at 0: vectors 0-15 have stubs, the rest share 15. */
	ld.w	%r4,0
	xld.w	%r5,stubs
	ld.w	%r6,0
1:	ld.w	%r7,%r6
	xcmp	%r7,15
	jrle	2f
	ld.w	%r7,15
2:	sll	%r7,4
	add	%r7,%r5
	ld.w	[%r4]+,%r7
	add	%r6,1
	xcmp	%r6,256
	jrne	1b
	ld.w	%r4,0
	ld.w	%ttbr,%r4

	set	LOG_PTR, LOG
	set	ACTION, 0
	rsr	4, 12			/* CPUID and feature bits */

	/* Translation on through the identity megapage. */
	xld.w	%r4,ROOT1 + 1
	wsr	PTBR, 4
	tlbi_all
	ld.w	%r4,1
	wsr	MMUCR, 4

	/* Warm an unconditional branch, change its target and finally
	   replace it with a nop. Fetch must verify both the address and
	   the transfer before using an anticipated response. */
	xld.w	%r5,pred_jump
	ld.w	%r7,7
	ld.w	%r8,0
	.balign	4
pred_loop:
	add	%r8,1
	nop
	nop
	nop
pred_jump:
	jp	pred_old
	add	%r8,2
	jp	pred_done
pred_old:
	sub	%r7,1
	jrne	pred_loop
	xld.w	%r6,pred_word
	ld.uh	%r6,[%r6]
	ld.h	[%r5],%r6
	fence
	ld.w	%r7,7
	jp	pred_loop
pred_new:
	sub	%r7,1
	jrne	pred_loop
	ld.w	%r6,0
	ld.h	[%r5],%r6
	fence
	jp	pred_loop
pred_word:
	.short	0x1e00 + (pred_new - pred_jump) / 2
pred_done:

	/* Fused ordered branches. Compare opposite signs across the
	   signed overflow boundary, then test equal operands and a
	   load-dependent branch with a slot that consumes the carry. */
	xld.w	%r4,0x7fffffff
	xld.w	%r5,0x80000000
	xld.w	%r9,UPA(PG_DATA)
	ld.w	[%r9],%r5
	ld.w	%r8,1
	.irp	test,jrlt,jrge,jrle,jrgt,jrult,jruge,jrule,jrugt
	.balign	4
	cmp	%r4,%r5
	\test	1f
	add	%r8,1
1:	ld.w	%r10,%psr
	.balign	4
	nop
	cmp	%r4,%r4
	\test	1f
	add	%r8,2
1:	ld.w	%r10,%psr
	.balign	4
	nop
	ld.w	%r6,[%r9]
	cmp	%r4,%r6
	\test\().d 1f
	adc	%r8,%r8
	add	%r8,3
1:	ld.w	%r10,%psr
	.endr

	/* Values the address-space tests read. */
	set	UPA(PG_DATA), 0x11111111
	set	UPA(PG_DATA4), 0x44444444

	/* Fetch from both ends of the same root leaf without a flush. */
	xld.w	%r9,1f
	xld.w	%r4,k_far
	jp	%r4
	.pushsection .kfar,"ax"
k_far:
	jp	%r9
	.popsection
1:

	/* ---- reti to user mode and back with int 0 ---- */
	user_run	u_basic, UVA(PG_STACK)+0x800

	/* ---- privileged operations, each skipped ---- */
	set	ACTION, 2
	user_run	u_privileged, UVA(PG_STACK)+0x800
	set	ACTION, 0

	/* ---- fetch faults ---- */
	user_run	u_fetch_hole, UVA(PG_STACK)+0x800
	user_run	u_fetch_nox, UVA(PG_STACK)+0x800
	user_run	u_fetch_super, UVA(PG_STACK)+0x800
	/* An ext at the end of a page, the instruction in a hole. */
	user_run	UVA(PG_CODE2)+0xffe, UVA(PG_STACK)+0x800
	/* A taken jump before a hole: the prefetched words never execute. */
	xld.w	%r9,u_back
	user_run	UVA(PG_CODE2)+0xff8, UVA(PG_STACK)+0x800
	/* Delayed transfers at the end of a page, their slots faulting. */
	user_run	u_jpd_end, UVA(PG_STACK)+0x800
	user_run	u_calld_end, UVA(PG_STACK)+0x800
	user_run	u_retd_end, UVA(PG_STACK)+0x800
	user_run	u_slot_privileged, UVA(PG_STACK)+0x800
	user_run	u_cmp_slot_privileged, UVA(PG_STACK)+0x800
	user_run	u_slot_after_store, UVA(PG_STACK)+0x800
	user_run	u_slot_psr_ok, UVA(PG_STACK)+0x800
	user_run	u_slot_psr_fault, UVA(PG_STACK)+0x800

	/* ---- data faults, each skipped ---- */
	set	ACTION, 2
	user_run	u_data, UVA(PG_STACK)+0x800
	set	ACTION, 0
	user_run	u_ext_data, UVA(PG_STACK)+0x800

	/* ---- A and D faults, repaired and restarted ---- */
	set	ACTION, 1
	set	FIX_PTE, L2_1+PG_NOA*4
	set	FIX_BITS, PTE_A
	user_run	u_load_noa, UVA(PG_STACK)+0x800
	set	ACTION, 1
	set	FIX_PTE, L2_1+PG_NOD*4
	set	FIX_BITS, PTE_D
	user_run	u_store_nod, UVA(PG_STACK)+0x800
	set	ACTION, 0
	set_pte	PG_NOA, UPA(PG_NOA), 0x97	/* V R W U D */
	set_pte	PG_NOD, UPA(PG_NOD), 0x57	/* V R W U A */
	tlbi_all

	/* ---- stack transfers ---- */
	/* A probe within a hole faults at the first word, even when the
	   push starts with %sp on the next page's boundary. */
	user_run	u_pushn, UVA(PG_HOLE)+0x800
	user_run	u_popn, UVA(PG_HOLE)+0x800
	user_run	u_pushn, UVA(PG_STACK)
	/* pushn across into a hole: memory and %sp are unchanged. */
	user_run	u_pushn, UVA(PG_STACK)+8
	/* Same fault after a write to %sp on the decode edge. */
	user_run	u_setsp_pushn, UVA(PG_STACK)+0x800
	user_run	u_subsp_pushn, UVA(PG_STACK)+0x108
	/* A successful transfer in the middle of a page. */
	user_run	u_pushn, UVA(PG_STACK)+0x800
	/* pushs across into a hole. */
	user_run	u_pushs, UVA(PG_STACK)+4
	/* push into a hole. */
	user_run	u_push, UVA(PG_STACK)
	/* pop from a hole. */
	user_run	u_pop, UVA(PG_HOLE)+0x10
	/* popn across into a page without A, repaired. */
	set	ACTION, 1
	set	FIX_PTE, L2_1+PG_NOA*4
	set	FIX_BITS, PTE_A
	user_run	u_popn, UVA(PG_STACK)+0xff8
	/* pushn across into a page without D, repaired. */
	set	ACTION, 1
	set	FIX_PTE, L2_1+PG_NOD*4
	set	FIX_BITS, PTE_D
	user_run	u_pushn, UVA(PG_DATA3)+8
	/* call pushing into a page without A, repaired. */
	set_pte	PG_NOA, UPA(PG_NOA), 0x97
	tlbi_all
	set	ACTION, 1
	set	FIX_PTE, L2_1+PG_NOA*4
	set	FIX_BITS, PTE_A
	user_run	u_call, UVA(PG_NOD)
	set	ACTION, 0
	/* ret and ret.d popping from a hole. */
	user_run	u_ret, UVA(PG_HOLE)+0x20
	user_run	u_retd, UVA(PG_HOLE)+0x20

	/* ---- the frame straddles two kernel pages ---- */
	xld.w	%r4,0x00401004
	ld.w	%sp,%r4
	user_run	u_basic, UVA(PG_STACK)+0x800
	xld.w	%r4,KSTACK
	ld.w	%sp,%r4

	/* In the 32-set TLB these three user pages have the same set
	   and load hint. Alternate the first two, force a replacement,
	   and remap the second page while its translation is cached. */
	set	UPA(PG_DATA)+0x334, 0x11112222
	set	UPA(PG_DATA3)+0x334, 0x33334444
	set	UPA(PG_DATA4)+0x334, 0x55556666
	set_pte	0x109, UPA(PG_DATA), 0xd7
	set_pte	0x211, UPA(PG_DATA3), 0xd7
	set_pte	0x319, UPA(PG_DATA4), 0xd7
	tlbi_all
	xld.w	%r4,UVA(0x109)+0x334
	xld.w	%r5,UVA(0x211)+0x334
	xld.w	%r6,UVA(0x319)+0x334
	.rept	3
	ld.w	%r7,[%r4]
	ld.w	%r8,[%r5]
	.endr
	ld.w	%r9,[%r6]
	ld.w	%r8,[%r5]
	ld.w	%r9,[%r6]
	set_pte	0x211, UPA(PG_DATA4), 0xd7
	tlbi_va	5
	ld.w	%r8,[%r5]
	ld.w	%r7,[%r4]

	/* ---- address spaces ---- */
	xld.w	%r4,ROOT2 + 2
	wsr	PTBR, 4
	user_run	u_read_data, UVA(PG_STACK)+0x800
	xld.w	%r4,ROOT1 + 1
	wsr	PTBR, 4
	user_run	u_read_data, UVA(PG_STACK)+0x800

	/* ---- tlbi after changing an entry ---- */
	set_pte	PG_DATA, UPA(PG_DATA4), 0xd7
	xld.w	%r4,UVA(PG_DATA)
	tlbi_va	4
	user_run	u_read_data, UVA(PG_STACK)+0x800
	set_pte	PG_DATA, UPA(PG_DATA), 0xd7
	ld.w	%r4,1
	tlbi_asid 4
	user_run	u_read_data, UVA(PG_STACK)+0x800
	set_pte	PG_DATA, UPA(PG_DATA4), 0xd7
	fence
	tlbi_all
	user_run	u_read_data, UVA(PG_STACK)+0x800
	set_pte	PG_DATA, UPA(PG_DATA), 0xd7
	tlbi_all

	/* ---- ll.w, sc.w, ll.d and sc.d ---- */
	set	ACTION, 2
	user_run	u_llsc, UVA(PG_STACK)+0x800
	user_run	u_llscd, UVA(PG_STACK)+0x800
	set	ACTION, 0

	/* ---- supervisor accesses ---- */
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r4,[%r5]		/* a user page: allowed */
	ld.w	[%r5],%r4
	resume_here
	xld.w	%r5,UVA(PG_RO)
	ld.w	[%r5],%r4		/* read only: cause 3 */
1:
	resume_here
	xld.w	%r5,UVA(PG_HOLE)
	ld.w	%r4,[%r5]		/* unmapped: cause 2 */
1:
	resume_here
	xld.w	%r4,u_basic
	jp	%r4			/* a user page: cause 4 */
1:
	resume_here
	xld.w	%r4,0x00402000
	ld.w	[%r4],%r4		/* the unmapped kernel page */
1:
	/* %usp and %ssp */
	xld.w	%r4,0x12345678
	wsr	USP, 4
	rsr	5, USP
	rsr	6, SSP
	xld.w	%r4,KSTACK - 0x40
	wsr	SSP, 4
	rsr	7, SSP
	ld.w	%r8,%sp
	xld.w	%r4,KSTACK
	ld.w	%sp,%r4
	/* reti to supervisor mode */
	xld.w	%r4,1f
	ld.w	%r6,0
	sub	%sp,2
	ld.w	[%sp+0x1],%r4
	ld.w	[%sp+0x0],%r6
	reti
	nop
1:	ld.w	%r4,%psr
	rsr	5, FAR
	rsr	6, FSR
	rsr	7, PTBR
	rsr	8, MMUCR

	/* Each branch condition after each of the four outcomes, for
	   both formats. An unordered result fails every ordered test. */
	.macro fp_conditions word:vararg
	.irp cond, jreq, jrne, jrlt, jrle, jrgt, jrge, jrult, jrule, jrugt, jruge
	.short	\word
	\cond	2f
	add	%r4,1
2:	rl	%r4,1
	.endr
	.endm
	xld.w	%r6,0x40000000
	xld.w	%r7,0x40000000
	xld.w	%r8,0x40000001
	xld.w	%r9,0x40000000
	xld.w	%r10,0
	xld.w	%r11,0x7ff80000
	xld.w	%r12,0x7fc00000
	fp_conditions 0xe466
	fp_conditions 0xe486
	fp_conditions 0xe468
	fp_conditions 0xe46a
	fp_conditions 0xe4aa
	fp_conditions 0xe576
	fp_conditions 0xe586
	fp_conditions 0xe568
	fp_conditions 0xe56c

	xld.w	%r5,KDATA+0xf00
	/* A pseudorandom mix over the whole register file. The integer
	   operations between them feed one half of a pair. */
	.short	0xe97a			/* utof.d %r10,%r7 */
	.short	0xe930			/* utof.d %r0,%r3 */
	adc	%r12,%r15
	add	%r13,%r13
	.short	0xecbe			/* fcvt.d.s %r14,%r11 */
	adc	%r1,%r14
	.short	0xe10c			/* fsub.d %r12,%r0 */
	.short	0xe9f0			/* utof.d %r0,%r15 */
	.short	0xe00a			/* fadd.d %r10,%r0 */
	adc	%r4,%r3
	.short	0xe00e			/* fadd.d %r14,%r0 */
	ld.w	%r7,%r15
	.short	0xeaa2			/* ftoi.d %r2,%r10 */
	.short	0xe5c4			/* fcmp.s %r4,%r12 */
	.short	0xe42a			/* fcmp.d %r10,%r2 */
	.short	0xe128			/* fsub.d %r8,%r2 */
	.short	0xe06c			/* fadd.d %r12,%r6 */
	.short	0xe1ee			/* fsub.d %r14,%r14 */
	.short	0xebe4			/* ftou.d %r4,%r14 */
	add	%r15,%r2
	.short	0xe9ae			/* utof.d %r14,%r10 */
	ld.w	[%r5],%r15
	ld.w	%r14,[%r5]
	ld.w	[%r5],%r2
	ld.w	%r10,[%r5]
	.short	0xed68			/* fcvt.s.d %r8,%r6 */
	ld.w	[%r5],%r2
	ld.w	%r4,[%r5]
	.short	0xe106			/* fsub.d %r6,%r0 */
	.short	0xe0a0			/* fadd.d %r0,%r10 */
	.short	0xe1a6			/* fsub.d %r6,%r10 */
	.short	0xe38e			/* fdiv.d %r14,%r8 */
	.short	0xe4c6			/* fcmp.d %r6,%r12 */
	.short	0xe0c0			/* fadd.d %r0,%r12 */
	ld.w	[%r5],%r6
	ld.w	%r11,[%r5]
	xld.w	%r2,0x00000081
	.short	0xe82a			/* itof.d %r10,%r2 */
	xld.w	%r14,0x7fe17654
	.short	0xe00c			/* fadd.d %r12,%r0 */
	xld.w	%r11,0x00061d66
	adc	%r13,%r9
	ld.w	[%r5],%r8
	ld.w	%r4,[%r5]
	.short	0xe066			/* fadd.d %r6,%r6 */
	.short	0xe3c6			/* fdiv.d %r6,%r12 */
	ld.w	[%r5],%r13
	ld.w	%r1,[%r5]
	.short	0xe28c			/* fmul.d %r12,%r8 */
	.short	0xe5bd			/* fcmp.s %r13,%r11 */
	.short	0xe0ac			/* fadd.d %r12,%r10 */
	ld.w	%r9,%r10
	.short	0xe380			/* fdiv.d %r0,%r8 */
	.short	0xeae2			/* ftoi.d %r2,%r14 */
	.short	0xed0a			/* fcvt.s.d %r10,%r0 */
	.short	0xe026			/* fadd.d %r6,%r2 */
	adc	%r13,%r14
	.short	0xe18a			/* fsub.d %r10,%r8 */
	.short	0xe066			/* fadd.d %r6,%r6 */
	.short	0xe108			/* fsub.d %r8,%r0 */
	xld.w	%r9,0x5aad637b
	ld.w	%r13,%r8
	adc	%r6,%r2
	.short	0xe166			/* fsub.d %r6,%r6 */
	xld.w	%r14,0x0007c087
	.short	0xe10e			/* fsub.d %r14,%r0 */
	.short	0xe9b6			/* utof.d %r6,%r11 */
	ld.w	[%r5],%r3
	ld.w	%r11,[%r5]
	xld.w	%r12,0xf8596e49
	xld.w	%r4,0x78927195
	add	%r15,%r9
	.short	0xeb60			/* ftou.d %r0,%r6 */
	.short	0xe3c0			/* fdiv.d %r0,%r12 */
	.short	0xe480			/* fcmp.d %r0,%r8 */
	.short	0xe0aa			/* fadd.d %r10,%r10 */
	.short	0xe188			/* fsub.d %r8,%r8 */
	.short	0xe408			/* fcmp.d %r8,%r0 */
	.short	0xed6c			/* fcvt.s.d %r12,%r6 */
	.short	0xe022			/* fadd.d %r2,%r2 */
	ld.w	[%r5],%r7
	ld.w	%r0,[%r5]
	ld.w	[%r5],%r10
	ld.w	%r3,[%r5]
	xld.w	%r1,0x000000f9
	.short	0xecf2			/* fcvt.d.s %r2,%r15 */
	.short	0xe9de			/* utof.d %r14,%r13 */
	.short	0xe534			/* fcmp.s %r4,%r3 */
	ld.w	[%r5],%r4
	ld.w	%r15,[%r5]
	.short	0xe5ce			/* fcmp.s %r14,%r12 */
	.short	0xed07			/* fcvt.s.d %r7,%r0 */
	.short	0xe870			/* itof.d %r0,%r7 */
	.short	0xe22e			/* fmul.d %r14,%r2 */
	.short	0xe3ca			/* fdiv.d %r10,%r12 */
	.short	0xe260			/* fmul.d %r0,%r6 */
	ld.w	%r9,%r15
	.short	0xe828			/* itof.d %r8,%r2 */
	.short	0xe89a			/* itof.d %r10,%r9 */
	ld.w	%r1,%r14
	.short	0xe020			/* fadd.d %r0,%r2 */
	.short	0xe48a			/* fcmp.d %r10,%r8 */
	ld.w	[%r5],%r12
	ld.w	%r0,[%r5]
	ld.w	[%r5],%r1
	ld.w	%r6,[%r5]
	ld.w	%r8,%r2
	xld.w	%r0,0x400000ce
	.short	0xe9f2			/* utof.d %r2,%r15 */
	.short	0xe1a8			/* fsub.d %r8,%r10 */
	.short	0xe5b3			/* fcmp.s %r3,%r11 */
	xld.w	%r7,0x00028ade
	.short	0xec88			/* fcvt.d.s %r8,%r8 */
	.short	0xe57f			/* fcmp.s %r15,%r7 */
	.short	0xe126			/* fsub.d %r6,%r2 */
	.short	0xe488			/* fcmp.d %r8,%r8 */
	.short	0xede0			/* fcvt.s.d %r0,%r14 */
	.short	0xe40e			/* fcmp.d %r14,%r0 */
	ld.w	[%r5],%r14
	ld.w	%r6,[%r5]
	.short	0xe1c2			/* fsub.d %r2,%r12 */
	.short	0xe902			/* utof.d %r2,%r0 */
	xld.w	%r6,0x00042c9e
	.short	0xe940			/* utof.d %r0,%r4 */
	ld.w	[%r5],%r7
	ld.w	%r13,[%r5]
	.short	0xe928			/* utof.d %r8,%r2 */
	.short	0xe94a			/* utof.d %r10,%r4 */
	.short	0xe872			/* itof.d %r2,%r7 */
	.short	0xea24			/* ftoi.d %r4,%r2 */
	ld.w	[%r5],%r7
	ld.w	%r6,[%r5]
	.short	0xe3a6			/* fdiv.d %r6,%r10 */
	.short	0xe1e6			/* fsub.d %r6,%r14 */
	adc	%r12,%r6
	xld.w	%r14,0xbfe00002
	.short	0xe0ec			/* fadd.d %r12,%r14 */
	xld.w	%r13,0x40000092
	.short	0xe1ee			/* fsub.d %r14,%r14 */
	ld.w	%r8,%r8
	add	%r6,%r9
	.short	0xe1a6			/* fsub.d %r6,%r10 */
	xld.w	%r8,0x7ff0007c
	add	%r1,%r2
	ld.w	%r9,%r3
	adc	%r0,%r15
	.short	0xe200			/* fmul.d %r0,%r0 */
	add	%r0,%r11
	.short	0xeb27			/* ftou.d %r7,%r2 */
	xld.w	%r0,0x4dd1582c
	adc	%r3,%r1
	ld.w	[%r5],%r2
	ld.w	%r15,[%r5]
	ld.w	%r13,%r11
	xld.w	%r14,0x8c3fc2fe
	xld.w	%r9,0xbfcac8ee
	ld.w	[%r5],%r2
	ld.w	%r12,[%r5]
	.short	0xe5b4			/* fcmp.s %r4,%r11 */
	.short	0xec28			/* fcvt.d.s %r8,%r2 */
	add	%r7,%r14
	ld.w	%r8,%r4
	.short	0xe57a			/* fcmp.s %r10,%r7 */
	xld.w	%r13,0x4001178b
	add	%r12,%r8
	.short	0xe16a			/* fsub.d %r10,%r6 */
	.short	0xe84c			/* itof.d %r12,%r4 */
	adc	%r14,%r0
	add	%r9,%r15
	.short	0xe200			/* fmul.d %r0,%r0 */
	adc	%r1,%r0
	add	%r2,%r0
	.short	0xe1a6			/* fsub.d %r6,%r10 */
	ld.w	[%r5],%r9
	ld.w	%r1,[%r5]
	.short	0xe2e0			/* fmul.d %r0,%r14 */
	ld.w	%r7,%r15
	.short	0xe108			/* fsub.d %r8,%r0 */
	.short	0xea6b			/* ftoi.d %r11,%r6 */
	.short	0xe1aa			/* fsub.d %r10,%r10 */
	.short	0xe32a			/* fdiv.d %r10,%r2 */
	.short	0xe4a6			/* fcmp.d %r6,%r10 */
	.short	0xec82			/* fcvt.d.s %r2,%r8 */
	.short	0xed00			/* fcvt.s.d %r0,%r0 */
	.short	0xe3ca			/* fdiv.d %r10,%r12 */
	ld.w	[%r5],%r8
	ld.w	%r2,[%r5]
	ld.w	[%r5],%r7
	ld.w	%r15,[%r5]
	.short	0xe122			/* fsub.d %r2,%r2 */
	.short	0xe2e6			/* fmul.d %r6,%r14 */
	ld.w	[%r5],%r10
	ld.w	%r6,[%r5]
	.short	0xe0e2			/* fadd.d %r2,%r14 */
	.short	0xe06e			/* fadd.d %r14,%r6 */
	.short	0xebee			/* ftou.d %r14,%r14 */
	.short	0xe0ec			/* fadd.d %r12,%r14 */
	add	%r13,%r7
	.short	0xe2c8			/* fmul.d %r8,%r12 */
	ld.w	%r14,%r14
	ld.w	%r11,%r2
	.short	0xed82			/* fcvt.s.d %r2,%r8 */
	.short	0xeaef			/* ftoi.d %r15,%r14 */
	.short	0xeaa1			/* ftoi.d %r1,%r10 */
	.short	0xe426			/* fcmp.d %r6,%r2 */
	ld.w	[%r5],%r7
	ld.w	%r1,[%r5]
	adc	%r15,%r15
	.short	0xea04			/* ftoi.d %r4,%r0 */
	ld.w	[%r5],%r14
	ld.w	%r12,[%r5]
	.short	0xe288			/* fmul.d %r8,%r8 */
	.short	0xe30a			/* fdiv.d %r10,%r0 */
	.short	0xea8a			/* ftoi.d %r10,%r8 */
	adc	%r15,%r8
	.short	0xeca2			/* fcvt.d.s %r2,%r10 */
	add	%r0,%r10
	.short	0xea09			/* ftoi.d %r9,%r0 */
	ld.w	[%r5],%r7
	ld.w	%r15,[%r5]
	.short	0xe898			/* itof.d %r8,%r9 */
	ld.w	[%r5],%r1
	ld.w	%r14,[%r5]
	.short	0xe082			/* fadd.d %r2,%r8 */
	.short	0xe0c0			/* fadd.d %r0,%r12 */
	xld.w	%r1,0x0039cdcd
	.short	0xe380			/* fdiv.d %r0,%r8 */
	.short	0xe59c			/* fcmp.s %r12,%r9 */
	.short	0xe466			/* fcmp.d %r6,%r6 */
	.short	0xe4c8			/* fcmp.d %r8,%r12 */
	.short	0xe20e			/* fmul.d %r14,%r0 */
	ld.w	%r11,%r11
	ld.w	%r12,%r7
	ld.w	[%r5],%r8
	ld.w	%r12,[%r5]
	ld.w	%r11,%r13
	ld.w	[%r5],%r1
	ld.w	%r1,[%r5]
	ld.w	%r10,%r8
	.short	0xe522			/* fcmp.s %r2,%r2 */
	ld.w	[%r5],%r8
	ld.w	%r8,[%r5]
	.short	0xe8a2			/* itof.d %r2,%r10 */
	.short	0xe268			/* fmul.d %r8,%r6 */
	ld.w	%r15,%r11
	.short	0xe0a0			/* fadd.d %r0,%r10 */
	.short	0xe020			/* fadd.d %r0,%r2 */
	.short	0xe2ce			/* fmul.d %r14,%r12 */
	xld.w	%r14,0x7ffdf7b4
	.short	0xe1c8			/* fsub.d %r8,%r12 */
	.short	0xe3ea			/* fdiv.d %r10,%r14 */
	.short	0xe530			/* fcmp.s %r0,%r3 */
	.short	0xe592			/* fcmp.s %r2,%r9 */
	ld.w	[%r5],%r2
	ld.w	%r3,[%r5]
	.short	0xe2a6			/* fmul.d %r6,%r10 */
	.short	0xe16e			/* fsub.d %r14,%r6 */
	.short	0xe268			/* fmul.d %r8,%r6 */
	.short	0xe420			/* fcmp.d %r0,%r2 */
	add	%r8,%r13
	ld.w	[%r5],%r13
	ld.w	%r15,[%r5]
	.short	0xeaaa			/* ftoi.d %r10,%r10 */
	xld.w	%r7,0x0000005a
	.short	0xe2c0			/* fmul.d %r0,%r12 */
	add	%r2,%r11
	.short	0xeb0d			/* ftou.d %r13,%r0 */
	.short	0xe50c			/* fcmp.s %r12,%r0 */
	ld.w	[%r5],%r0
	ld.w	%r11,[%r5]
	xld.w	%r4,0x7ff00057
	ld.w	[%r5],%r3
	ld.w	%r10,[%r5]
	add	%r9,%r0
	xld.w	%r14,0x0000001d
	.short	0xec8e			/* fcvt.d.s %r14,%r8 */
	.short	0xe5ed			/* fcmp.s %r13,%r14 */
	xld.w	%r7,0x7ff3c878
	add	%r11,%r9
	ld.w	[%r5],%r9
	ld.w	%r11,[%r5]
	.short	0xec92			/* fcvt.d.s %r2,%r9 */
	.short	0xeb08			/* ftou.d %r8,%r0 */
	ld.w	[%r5],%r7
	ld.w	%r8,[%r5]
	.short	0xe482			/* fcmp.d %r2,%r8 */
	.short	0xec98			/* fcvt.d.s %r8,%r9 */
	ld.w	[%r5],%r2
	ld.w	%r13,[%r5]
	ld.w	[%r5],%r9
	ld.w	%r13,[%r5]
	.short	0xe460			/* fcmp.d %r0,%r6 */
	.short	0xeda3			/* fcvt.s.d %r3,%r10 */
	.short	0xe20a			/* fmul.d %r10,%r0 */
	.short	0xe9cc			/* utof.d %r12,%r12 */
	ld.w	%r0,%r8
	.short	0xe4c6			/* fcmp.d %r6,%r12 */
	.short	0xe02a			/* fadd.d %r10,%r2 */
	.short	0xe206			/* fmul.d %r6,%r0 */
	.short	0xe420			/* fcmp.d %r0,%r2 */
	.short	0xe4a6			/* fcmp.d %r6,%r10 */
	ld.w	[%r5],%r14
	ld.w	%r10,[%r5]
	ld.w	%r10,%r14
	.short	0xe180			/* fsub.d %r0,%r8 */
	ld.w	[%r5],%r2
	ld.w	%r14,[%r5]
	.short	0xeb60			/* ftou.d %r0,%r6 */
	.short	0xea6b			/* ftoi.d %r11,%r6 */
	.short	0xe1c2			/* fsub.d %r2,%r12 */
	ld.w	[%r5],%r11
	ld.w	%r9,[%r5]
	ld.w	[%r5],%r11
	ld.w	%r8,[%r5]
	ld.w	[%r5],%r9
	ld.w	%r11,[%r5]
	xld.w	%r0,0x006addb4
	adc	%r15,%r15
	.short	0xe2c0			/* fmul.d %r0,%r12 */
	add	%r7,%r7
	ld.w	%r15,%r4
	.short	0xeb07			/* ftou.d %r7,%r0 */
	.short	0xedc3			/* fcvt.s.d %r3,%r12 */
	ld.w	[%r5],%r12
	ld.w	%r7,[%r5]
	.short	0xe9ba			/* utof.d %r10,%r11 */
	ld.w	[%r5],%r2
	ld.w	%r10,[%r5]
	ld.w	%r11,%r9
	.short	0xe80c			/* itof.d %r12,%r0 */
	.short	0xe2ce			/* fmul.d %r14,%r12 */
	xld.w	%r4,0x7f93fa3a
	ld.w	%r7,%r8
	.short	0xe06a			/* fadd.d %r10,%r6 */
	.short	0xe420			/* fcmp.d %r0,%r2 */
	.short	0xe4a8			/* fcmp.d %r8,%r10 */
	.short	0xe402			/* fcmp.d %r2,%r0 */
	.short	0xe0e6			/* fadd.d %r6,%r14 */
	.short	0xe16c			/* fsub.d %r12,%r6 */
	.short	0xe16a			/* fsub.d %r10,%r6 */
	.short	0xeae4			/* ftoi.d %r4,%r14 */
	.short	0xe2ac			/* fmul.d %r12,%r10 */
	.short	0xe26a			/* fmul.d %r10,%r6 */
	.short	0xe4ec			/* fcmp.d %r12,%r14 */
	ld.w	%r10,%r3
	.short	0xe12c			/* fsub.d %r12,%r2 */
	ld.w	[%r5],%r0
	ld.w	%r15,[%r5]
	add	%r3,%r9
	.short	0xe26e			/* fmul.d %r14,%r6 */
	.short	0xe87e			/* itof.d %r14,%r7 */
	ld.w	[%r5],%r15
	ld.w	%r8,[%r5]
	xld.w	%r10,0xdec74bec
	adc	%r0,%r13
	adc	%r11,%r6
	ld.w	%r14,%r12
	adc	%r7,%r14
	ld.w	%r15,%r1
	.short	0xedcf			/* fcvt.s.d %r15,%r12 */
	add	%r4,%r12
	ld.w	[%r5],%r12
	ld.w	%r3,[%r5]
	.short	0xe572			/* fcmp.s %r2,%r7 */
	xld.w	%r15,0xb6f5fe84
	.short	0xea6f			/* ftoi.d %r15,%r6 */
	add	%r8,%r12
	xld.w	%r14,0x3f9ec8f5
	.short	0xe0e0			/* fadd.d %r0,%r14 */
	.short	0xe2a8			/* fmul.d %r8,%r10 */
	xld.w	%r6,0x00404b23
	.short	0xe2a2			/* fmul.d %r2,%r10 */
	.short	0xede3			/* fcvt.s.d %r3,%r14 */
	ld.w	[%r5],%r15
	ld.w	%r14,[%r5]
	.short	0xedc0			/* fcvt.s.d %r0,%r12 */
	.short	0xea0d			/* ftoi.d %r13,%r0 */
	ld.w	%r3,%r14
	ld.w	%r8,%r11
	.short	0xe820			/* itof.d %r0,%r2 */
	xld.w	%r9,0x002023c0
	.short	0xe2a2			/* fmul.d %r2,%r10 */
	.short	0xebe6			/* ftou.d %r6,%r14 */
	ld.w	[%r5],%r11
	ld.w	%r2,[%r5]
	.short	0xe08e			/* fadd.d %r14,%r8 */
	xld.w	%r8,0xbfec7bcb
	.short	0xe40a			/* fcmp.d %r10,%r0 */
	.short	0xedcd			/* fcvt.s.d %r13,%r12 */
	adc	%r11,%r15
	ld.w	[%r5],%r4
	ld.w	%r6,[%r5]
	ld.w	%r3,%r14
	.short	0xeb6d			/* ftou.d %r13,%r6 */
	.short	0xe16e			/* fsub.d %r14,%r6 */
	ld.w	[%r5],%r9
	ld.w	%r0,[%r5]
	.short	0xe840			/* itof.d %r0,%r4 */
	ld.w	[%r5],%r15
	ld.w	%r6,[%r5]
	.short	0xe08a			/* fadd.d %r10,%r8 */
	.short	0xeb6b			/* ftou.d %r11,%r6 */
	ld.w	[%r5],%r1
	ld.w	%r11,[%r5]
	.short	0xe3ea			/* fdiv.d %r10,%r14 */
	.short	0xed2e			/* fcvt.s.d %r14,%r2 */
	.short	0xe870			/* itof.d %r0,%r7 */
	ld.w	[%r5],%r11
	ld.w	%r14,[%r5]
	.short	0xe086			/* fadd.d %r6,%r8 */
	ld.w	%r4,%r10
	.short	0xe320			/* fdiv.d %r0,%r2 */
	.short	0xe26a			/* fmul.d %r10,%r6 */
	.short	0xea6c			/* ftoi.d %r12,%r6 */
	ld.w	[%r5],%r14
	ld.w	%r10,[%r5]
	.short	0xe938			/* utof.d %r8,%r3 */
	.short	0xe2e0			/* fmul.d %r0,%r14 */
	.short	0xe2e2			/* fmul.d %r2,%r14 */
	.short	0xe3ee			/* fdiv.d %r14,%r14 */
	.short	0xe020			/* fadd.d %r0,%r2 */
	.short	0xe5b9			/* fcmp.s %r9,%r11 */
	ld.w	%r3,%r3
	.short	0xe2ca			/* fmul.d %r10,%r12 */
	.short	0xe22c			/* fmul.d %r12,%r2 */
	adc	%r3,%r9
	.short	0xe26e			/* fmul.d %r14,%r6 */
	ld.w	%r14,%r8
	ld.w	[%r5],%r12
	ld.w	%r15,[%r5]
	add	%r10,%r8
	.short	0xec26			/* fcvt.d.s %r6,%r2 */
	.short	0xe38c			/* fdiv.d %r12,%r8 */
	ld.w	[%r5],%r9
	ld.w	%r12,[%r5]
	.short	0xe1e6			/* fsub.d %r6,%r14 */
	ld.w	[%r5],%r4
	ld.w	%r1,[%r5]
	.short	0xe2c8			/* fmul.d %r8,%r12 */
	.short	0xed87			/* fcvt.s.d %r7,%r8 */
	.short	0xe282			/* fmul.d %r2,%r8 */
	.short	0xebe3			/* ftou.d %r3,%r14 */
	adc	%r1,%r15
	.short	0xe128			/* fsub.d %r8,%r2 */
	ld.w	%r12,%r1
	.short	0xe1a6			/* fsub.d %r6,%r10 */
	ld.w	[%r5],%r14
	ld.w	%r3,[%r5]
	adc	%r6,%r9
	adc	%r0,%r15
	ld.w	%r3,%r15
	.short	0xe529			/* fcmp.s %r9,%r2 */
	ld.w	%r2,%r6
	.short	0xe280			/* fmul.d %r0,%r8 */
	add	%r12,%r13
	.short	0xe99c			/* utof.d %r12,%r9 */
	.short	0xebca			/* ftou.d %r10,%r12 */
	.short	0xe90c			/* utof.d %r12,%r0 */

	/* Halfwords and words at every address of two lines. The compare
	   at each retirement covers the results, memory and flags. */
	set	ACTION, 2
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc00
	xld.w	%r8,0x8192a3b4
	xld.w	%r9,0x01030507
	ld.w	%r4,%r10
	ld.w	%r5,16
1:	ld.w	[%r4]+,%r8
	add	%r8,%r9
	sub	%r5,1
	jrne	1b
	ld.w	%r7,18
unaligned:
	ld.w	%r4,[%r10]
	ld.h	%r5,[%r10]
	ld.uh	%r6,[%r10]
	ld.w	[%r10],%r8
	ld.w	%r4,[%r10]
	add	%r8,%r9
	ld.h	[%r10],%r8
	ld.w	%r4,[%r10]
	add	%r8,%r4
	/* The next store and the load of a part of it. */
	ld.w	%r11,%r10
	add	%r11,2
	ld.w	[%r10],%r8
	ld.w	%r4,[%r11]
	ld.b	[%r11],%r9
	ld.w	%r4,[%r10]
	/* Postincrement, also with the base as the destination. */
	ld.w	%r11,%r10
	ld.w	%r4,[%r11]+
	ld.w	[%r11]+,%r8
	ld.h	%r4,[%r11]+
	ld.uh	%r5,[%r11]+
	ld.h	[%r11]+,%r9
	ld.w	%r11,%r10
	ld.w	%r11,[%r11]
	ld.w	%r11,%r10
	ld.h	%r11,[%r11]+
	ld.w	%r11,%r10
	ld.w	%r11,[%r11]+
	ld.w	%r11,%r10
	ld.w	[%r11]+,%r11
	/* One and two prefixes. */
	.short	0xc003
	ld.w	%r4,[%r10]
	.short	0xc00b
	ld.h	[%r10],%r8
	.short	0xc000,0xc015
	ld.w	[%r10],%r8
	.short	0xdfff,0xdffb
	ld.uh	%r4,[%r10]
	/* Pairs with an ALU operation, a prefix and a branch, in both
	   halves of a fetch. */
	.balign	4
	ld.w	%r4,[%r10]
	add	%r6,1
	ld.w	[%r10],%r6
	sub	%r6,3
	ld.w	%r11,%r10
	nop
	ld.w	%r4,[%r11]+
	add	%r6,%r9
	ld.h	[%r11]+,%r6
	xor	%r6,%r8
	nop
	ld.h	%r4,[%r10]
	add	%r6,1
	ld.w	%r4,[%r10]
	.short	0xc001
	ld.w	%r5,[%r10]
	cmp	%r6,%r9
	nop
	.balign	4
	ld.w	%r4,[%r10]
	jreq	1f
	ld.w	[%r10],%r4
	jrne	1f
	nop
1:	nop
	ld.w	%r4,[%r10]
	jrgt	1f
	ld.h	[%r10],%r4
1:	/* A compare of the loaded value, and a delay slot. */
	.balign	4
	ld.w	%r4,[%r10]
	cmp	%r4,%r8
	jrlt	1f
	nop
1:	jp.d	1f
	ld.w	%r4,[%r10]
1:	jp.d	1f
	ld.w	[%r10],%r8
1:	add	%r4,%r8
	add	%r10,1
	sub	%r7,1
	xjrne	unaligned

	/* A displacement from the stack pointer. */
	ld.w	%r7,%sp
	xld.w	%r4,0x81000000+UPA(PG_DATA)+0xc00
	ld.w	%sp,%r4
	.irp	off,1,2,3,13,14,15
	.short	0xc000,0x5000|(\off<<4)|4
	.short	0xc000,0x5c00|(\off<<4)|8
	.short	0xc000,0x5800|(\off<<4)|5
	.endr
	ld.w	%sp,%r7

	/* Page crossings: unrelated frames, a fault on the second page,
	   on the first, a store to a read-only second page, and one
	   page outside RAM. A fault changes neither the base nor
	   memory. */
	xld.w	%r10,UVA(PG_SPLIT)+0xffd
	ld.w	%r7,6
crossing:
	ld.w	%r6,3
1:	ld.w	%r11,%r10
	ld.w	%r4,[%r11]+
	ld.w	%r11,%r10
	ld.w	[%r11]+,%r8
	ld.w	%r11,%r10
	ld.h	%r4,[%r11]+
	ld.w	%r11,%r10
	ld.h	[%r11]+,%r9
	.balign	4
	ld.w	%r4,[%r10]
	add	%r8,1
	ld.w	[%r10],%r8
	add	%r8,1
	ld.w	%r4,[%r10]
	jreq	2f
2:	add	%r10,1
	sub	%r6,1
	jrne	1b
	xld.w	%r4,0xffd
	add	%r10,%r4
	sub	%r7,1
	xjrne	crossing

	/* Outside RAM, and the instructions that need alignment. */
	xld.w	%r10,UVA(PG_DATA)+0xc00
	ld.w	%r7,16
1:	ld.w	%r4,[%r10]
	ld.h	%r4,[%r10]+
	sub	%r10,2
	ld.w	[%r10],%r8
	ld.h	[%r10],%r8
	add	%r10,1
	sub	%r7,1
	jrne	1b
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc02
	llw	4, 10
	scw	4, 10
	lld	4, 10
	scd	4, 10
	add	%r10,2
	lld	4, 10
	scd	4, 10
	ld.w	%r6,16
	.short	0xbfa6
	ld.w	%r6,%r10
	add	%r6,4
	.short	0xbf65

	/* ---- the last test ---- */
	xld.w	%r4,FINAL_TEST
	ld.w	%r4,[%r4]
	cmp	%r4,1
	jreq	df_frame
	cmp	%r4,2
	jreq	df_handler
done:
	set	FINISH, 0x600dc0de
1:	jp	1b

	/* An exception with the supervisor stack in an unmapped page. */
df_frame:
	xld.w	%r4,0x00403008
	ld.w	%sp,%r4
	int	0
	jp	done
	/* A handler in a user page: the fetch faults. */
df_handler:
	set	13*4, u_basic
	int	1
	jp	done

	/* ---- the exception handler ---- */
	.balign	16
stubs:
	.irp	v, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.balign	16
	pushn	%r3
	ld.w	%r0,\v
	xjp	common
	.endr

	/* %r0 is the vector; the frame is at [%sp+16]. */
common:
	xld.w	%r1,LOG_PTR
	ld.w	%r2,[%r1]
	ld.w	[%r2]+,%r0
	rsr	3, FAR
	ld.w	[%r2]+,%r3
	rsr	3, FSR
	ld.w	[%r2]+,%r3
	ld.w	%r3,[%sp+0x5]
	ld.w	[%r2]+,%r3
	ld.w	%r3,[%sp+0x4]
	ld.w	[%r2]+,%r3
	rsr	3, USP
	ld.w	[%r2]+,%r3
	ld.w	[%r1],%r2
	cmp	%r0,12
	jreq	abort
	cmp	%r0,13
	jreq	back
	xld.w	%r1,ACTION
	ld.w	%r2,[%r1]
	cmp	%r2,1
	jreq	fix
	cmp	%r2,2
	jreq	skip
abort:
	xld.w	%r1,SAVED_KSP
	ld.w	%r1,[%r1]
	ld.w	%sp,%r1
	xld.w	%r1,RESUME
	ld.w	%r1,[%r1]
	jp	%r1
fix:
	ld.w	%r3,0
	ld.w	[%r1],%r3
	xld.w	%r1,FIX_PTE
	ld.w	%r1,[%r1]
	xld.w	%r2,FIX_BITS
	ld.w	%r2,[%r2]
	ld.w	%r3,[%r1]
	or	%r3,%r2
	ld.w	[%r1],%r3
	rsr	1, FAR
	tlbi_va	1
	jp	back
skip:
	ld.w	%r3,[%sp+0x5]
	add	%r3,2
	ld.w	[%sp+0x5],%r3
back:
	popn	%r3
	reti

/* ---------------------------------------------------------------------- */
/* User code */

	.section .utext,"ax"
u_basic:
	ld.w	%r4,7
	int	0

u_privileged:
	psrset	4
	psrclr	4
	reti
	retd
	brk
	halt
	slp
	ld.w	%ttbr,%r4
	ld.w	%r4,%ttbr
	rsr	4, PTBR
	wsr	PTBR, 4
	rsr	4, FAR
	rsr	4, FSR
	rsr	4, MMUCR
	wsr	MMUCR, 4
	rsr	4, USP
	rsr	4, SSP
	wsr	SSP, 4
	rsr	4, 12
	tlbi_all
	tlbi_va	4
	tlbi_asid 4
	ld.w	%r5,%psr
	xxor	%r5,0x10
	ld.w	%psr,%r5		/* IE changes: refused */
	ld.w	%r5,%psr
	xxor	%r5,0x100
	ld.w	%psr,%r5		/* IL changes: refused */
	/* Allowed. */
	ld.w	%r5,%psr
	xxor	%r5,0x2
	ld.w	%psr,%r5		/* Z only */
	psrset	1
	psrclr	0
	fence
	xld.w	%r6,0xabcdef01
	wsr	TP, 6
	rsr	7, TP
	ld.w	%r8,%psr
	int	0

u_fetch_hole:
	xld.w	%r4,UVA(PG_HOLE) + 0x100
	jp	%r4
u_fetch_nox:
	xld.w	%r4,UVA(PG_NOX)
	jp	%r4
u_fetch_super:
	xld.w	%r4,UVA(PG_SUPERX)
	jp	%r4

u_jpd_end:
	xld.w	%r4,u_basic
	xld.w	%r9,UVA(PG_CODE)+0xffe
	jp	%r9

u_slot_privileged:
	jp.d	1f
	psrset	4
1:	int	0

	/* The compare must retire before the slot fault. The handler
	   sees its flags and a saved PC pointing at jreq.d. */
	.balign	4
u_cmp_slot_privileged:
	cmp	%r4,%r4
	jreq.d	1f
	psrset	4
1:	int	0

	/* The first store can still be pending at the call. Its translation
	   covers the return address too. Only the first store may issue. */
u_slot_after_store:
	xld.w	%r5,UVA(PG_STACK)+0x7f0
	ld.w	[%r5],%r6
	call.d	1f
	psrset	4
1:	int	0

	/* The privilege check needs the load just before the transfer.
	   The old and new register values imply opposite decisions. */
u_slot_psr_ok:
	xld.w	%r5,UVA(PG_DATA4)
	ld.w	%r6,16
	ld.ub	%r6,[%r5]		/* 0x44, IE stays clear */
	jp.d	1f
	ld.w	%psr,%r6
1:	int	0

u_slot_psr_fault:
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r6,0
	ld.ub	%r6,[%r5]		/* 0x11, IE would be set */
	jp.d	1f
	ld.w	%psr,%r6
1:	int	0

u_data:
	/* fill.w in a word-only region and its wide physical alias.
	   Load to source, consecutive updates, aliased base, delayed
	   execution, alignment and store permission faults. */
	xld.w	%r6,UVA(PG_DATA)+0xfd0
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r8,[%r5]
	.short	0xbf68
	.short	0xbf68
	jp.d	1f
	.short	0xbf66
1:	xld.w	%r7,0x81000000+UPA(PG_DATA)+0xfd0
	xld.w	%r9,0x89abcdef
	.short	0xbf79
	.short	0xbf79
	jp.d	1f
	.short	0xbf77
1:	xld.w	%r6,UVA(PG_DATA)+4
	.short	0xbf68
	xld.w	%r6,UVA(PG_RO)
	.short	0xbf68
	xld.w	%r6,UVA(PG_HOLE)
	.short	0xbf68

	/* copy.w at all four combinations of line and word interfaces.
	   Alternate the physical aliases and check the postincrement in
	   a delayed slot and in the following instruction. */
	xld.w	%r10,UVA(PG_DATA)+0xfd0
	xld.w	%r6,-0x80
	.short	0xbfa6
	.short	0xbfa6
	ld.w	%r8,[%r10]
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0xfd0
	xld.w	%r6,-0x100
	.short	0xbfb6
	jp.d	1f
	.short	0xbfb6
1:	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd00
	sub	%r6,%r10
	.short	0xbfa6
	xld.w	%r6,UVA(PG_DATA)+0xd10
	sub	%r6,%r11
	.short	0xbfb6

	/* Misaligned operands, a source fault with an inaccessible
	   destination, then a store denial after a completed line read. */
	xld.w	%r10,UVA(PG_DATA)+1
	xld.w	%r6,0
	.short	0xbfa6
	xld.w	%r10,UVA(PG_DATA)
	ld.w	%r6,1
	.short	0xbfa6
	xld.w	%r10,UVA(PG_HOLE)
	xld.w	%r6,UVA(PG_RO)-UVA(PG_HOLE)
	.short	0xbfa6
	xld.w	%r10,0x81000000+UPA(PG_DATA)
	xld.w	%r6,UVA(PG_RO)
	sub	%r6,%r10
	.short	0xbfa6
	xld.w	%r6,UVA(PG_HOLE)
	sub	%r6,%r10
	.short	0xbfa6

	/* copyu.w with every displacement in a line. Fill the source
	   with distinct words and test overlap in both directions. */
	xld.w	%r4,UVA(PG_DATA)+0xc00
	xld.w	%r5,0x1234567
	.rept	16
	ld.w	[%r4]+,%r5
	add	%r5,1
	.endr
	xld.w	%r10,UVA(PG_DATA)+0xc00
	xld.w	%r6,0x100
1:	.short	0x03a6
	sub	%r10,15
	sub	%r6,1
	xcmp	%r6,0xf0
	jrne	1b
	xld.w	%r10,UVA(PG_DATA)+0xc09
	ld.w	%r6,7
	.short	0x03a6
	xld.w	%r6,-9
	.short	0x03a6
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc01
	xld.w	%r6,0x10f
	jp.d	1f
	.short	0x03a6
1:	xld.w	%r6,UVA(PG_DATA)+0xd40
	sub	%r6,%r10
	.short	0x03a6
	xld.w	%r11,UVA(PG_DATA)+0xc04
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd50
	sub	%r6,%r11
	.short	0x03b6
	/* Two aliases of the same narrow memory. The displacement's
	   sign points in the wrong direction for both overlaps. */
	xld.w	%r10,UVA(PG_DATA)+0xc05
	xld.w	%r6,0x80000000+UPA(PG_DATA)+0xc00
	sub	%r6,%r10
	.short	0x03a6
	xld.w	%r10,0x80000000+UPA(PG_DATA)+0xc09
	xld.w	%r6,UVA(PG_DATA)+0xc10
	sub	%r6,%r10
	.short	0x03a6
	/* Consecutive wide copies at every byte offset. The second
	   and third reads can reuse a tail. Then force an alias with
	   that tail, so the following copy must see the new bytes. */
	.irp	off,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc00+\off
	xld.w	%r6,0x100-\off
	.short	0x03a6,0x03a6,0x03a6
	.endr
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0xc07
	ld.w	%r6,9
	.short	0x03b6,0x03b6,0x03b6

	/* Stop reusing lines before a source crosses a page, then
	   allow it again. Also exercise a narrow second page. */
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xfd5
	xld.w	%r6,-0x205
	.short	0x03a6,0x03a6,0x03a6,0x03a6,0x03a6
	xld.w	%r10,UVA(PG_MIXED)+0x1fe5
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd90
	sub	%r6,%r10
	.short	0x03a6,0x03a6

	/* copy565.w snapshots both source lines. Check postincrement,
	   overlapping outputs and a normal copy immediately afterwards. */
	xld.w	%r4,UVA(PG_DATA)+0xc00
	xld.w	%r5,0x12345678
	xld.w	%r8,0x5a3b1d2f
	.rept	24
	ld.w	[%r4]+,%r5
	add	%r5,%r8
	.endr
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc00
	xld.w	%r6,0x100
	.short	0x02a6
	sub	%r6,16
	.short	0x02a6
	ld.w	%r6,16
	jp.d	1f
	.short	0x02a6
1:	ld.w	%r8,[%r10]
	.short	0xbfa6
	xld.w	%r11,UVA(PG_DATA)+0xc00
	ld.w	%r6,0
	.short	0x02b6
	ld.w	%r6,16
	.short	0x02b6
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0xc00
	ld.w	%r6,0
	.short	0x02b6
	xld.w	%r6,UVA(PG_DATA)+0xd20
	sub	%r6,%r11
	.short	0x02b6
	xld.w	%r10,UVA(PG_DATA)+0xc00
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd30
	sub	%r6,%r10
	.short	0x02a6
	/* The displacement may come from the postincrement register. */
	xld.w	%r10,UVA(PG_DATA)+0xc00
	.short	0x02aa
	sub	%r10,16		/* Must see the incremented base. */
	ld.w	%r8,%r10

	/* Two translations, including a change of bus width and
	   noncontiguous physical pages. */
	.irp	base,0xff0,0x1ff0
	xld.w	%r10,UVA(PG_MIXED)+\base
	ld.w	%r6,%r10
	xld.w	%r5,0xaa2255cc
	.short	0xbf65
	xld.w	%r5,0x771144bb
	.short	0xbf65
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd40
	sub	%r6,%r10
	.short	0x02a6
	.endr

	/* Source and destination alignment, then missing first or
	   second input page and a read-only destination. */
	xld.w	%r10,UVA(PG_DATA)+4
	xld.w	%r6,-4
	.short	0x02a6
	xld.w	%r10,UVA(PG_DATA)
	ld.w	%r6,2
	.short	0x02a6
	xld.w	%r10,UVA(PG_HOLE)
	ld.w	%r6,0
	.short	0x02a6
	xld.w	%r10,UVA(PG_STACK2)+0xff0
	xld.w	%r6,UVA(PG_DATA)+0xd60
	sub	%r6,%r10
	.short	0x02a6
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc00
	xld.w	%r6,UVA(PG_RO)
	sub	%r6,%r10
	.balign	4
	.short	0x02a6
	sub	%r6,16			/* The fault must leave this pending. */
	ld.w	%r8,%r6
	ld.w	%r9,%psr

	/* Subtract the reverse stride from the updated source. Check
	   aliasing, both alignments, flags, byte fallback and faults. */
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc3f
	ld.w	%r6,1
	xld.w	%r7,32
	.balign	4
	.rept	4
	.short	0x03a6
	sub	%r10,%r7
	.endr
	ld.w	%r8,%psr
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0xc30
	ld.w	%r6,16
	.balign	4
	nop
	.short	0xbfb6
	sub	%r11,32
	.short	0xbfb6
	sub	%r11,%r11
	ld.w	%r8,%psr
	xld.w	%r10,UVA(PG_DATA)+0xc13
	xld.w	%r6,0xad
	.balign	4
	.short	0x03a6
	sub	%r10,%r7
	ld.w	%r8,%psr
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc03
	xld.w	%r6,UVA(PG_RO)
	sub	%r6,%r10
	.balign	4
	.short	0x03a6
	sub	%r10,%r7
	ld.w	%r8,%psr

	/* Reuse in reverse at every offset. Turn forward, then back.
	   Step through a page boundary, an alias of the saved head
	   and a subtract whose stride isn't one line. */
	xld.w	%r7,32
	.irp	off,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	xld.w	%r10,0x81000000+UPA(PG_DATA)+0xc30+\off
	xld.w	%r6,0x100-\off
	.balign	4
	.short	0x03a6
	sub	%r10,%r7
	.short	0x03a6
	sub	%r10,32
	.short	0x03a6,0x03a6
	sub	%r10,%r7
	.short	0x03a6
	.endr
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0x1017
	xld.w	%r6,-0x207
	.balign	4
	.rept	4
	.short	0x03b6
	sub	%r11,%r7
	.endr
	xld.w	%r11,0x81000000+UPA(PG_DATA)+0xc37
	ld.w	%r6,-7
	.balign	4
	.short	0x03b6
	sub	%r11,%r7
	.short	0x03b6
	sub	%r11,48
	.short	0x03b6

	/* Either source fragment can require the byte fallback. */
	xld.w	%r4,UVA(PG_MIXED)+0xffc
	xld.w	%r5,0xdeadcafe
	ld.w	[%r4]+,%r5
	add	%r5,1
	ld.w	[%r4],%r5
	xld.w	%r10,UVA(PG_MIXED)+0xffd
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd60
	sub	%r6,%r10
	.short	0x03a6
	xld.w	%r4,UVA(PG_MIXED)+0x1ffc
	ld.w	[%r4]+,%r5
	add	%r5,1
	ld.w	[%r4],%r5
	xld.w	%r10,UVA(PG_MIXED)+0x1ff3
	xld.w	%r6,0x81000000+UPA(PG_DATA)+0xd70
	sub	%r6,%r10
	.short	0x03a6
	/* Two readable pages, followed by a denial on the last byte
	   before the destination, and a misaligned destination. */
	xld.w	%r10,UVA(PG_DATA)+0xffe
	xld.w	%r6,-0x4e
	.short	0x03a6
	xld.w	%r10,UVA(PG_STACK2)+0xff1
	xld.w	%r6,UVA(PG_RO)
	sub	%r6,%r10
	.short	0x03a6
	ld.w	%r6,0
	.short	0x03a6

	/* Aligned byte windows. Exercise both bypass ports, the load
	   interlock, an aliased source, and a delayed branch slot. */
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r9,[%r5]
	.short	0x0499			/* align1 %r9,%r9 */
	xld.w	%r11,0xfedcba98
	.short	0x06b9			/* align2 %r9,%r11 */
	jp.d	1f
	.short	0x079b			/* align3 %r11,%r9 */
1:
	/* Read products immediately and from a branch slot. Halfword
	   multiplies preserve AHR, including a preceding full product. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r6,0x8a0afe37
	xld.w	%r7,0xe3398003
	mlt.w	%r6,%r7
	ld.w	%r8,%alr
	ld.w	%r9,%ahr
	mltu.w	%r7,%r6
	mlt.h	%r6,%r7
	ld.w	%r10,%ahr
	ld.w	%r11,%alr
	ld.w	%ahr,%r8
	ld.w	[%r5],%r9
	ld.w	%r12,[%r5]
	mltu.h	%r12,%r12
	ld.w	%r13,%alr
	ld.w	%r14,%ahr
	jp.d	1f
	mlt.w	%r6,%r12
1:	jp.d	1f
	ld.w	%r10,%alr
1:	ld.w	%r11,%ahr
	ld.w	%alr,%r7
	ld.w	%r12,%alr
	/* A younger write wins over the buffered product. The other
	   half still holds the result of the multiply. */
	mltu.w	%r6,%r7
	ld.w	%ahr,%r12
	ld.w	%r8,%alr
	ld.w	%r9,%ahr
	mlt.w	%r6,%r7
	ld.w	%alr,%r8
	ld.w	%r10,%ahr
	ld.w	%r11,%alr

	/* Pixel pairs and A8 masks. Check ALR forwarding, both register
	   ports, a load-use hazard, aliasing, and a delayed slot. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r6,0x594df98a
	xld.w	%r8,0xadbe80e6
	xld.w	%r4,0xaaa659ea
	ld.w	%alr,%r4
	.short	0x0386			/* blend565 %r6,%r8 */
	.short	0x0388			/* blend565 %r8,%r8 */
	ld.w	[%r5],%r8
	ld.w	%r9,[%r5]
	.short	0x0396			/* blend565 %r6,%r9 */
	ld.w	%r13,%r6
	.short	0x03dd			/* addsat.b %r13,%r13 */
	.short	0x03d6			/* addsat.b %r6,%r13 */
	ld.w	%r15,[%r5]
	jp.d	1f
	.short	0x03f6			/* addsat.b %r6,%r15 */
1:	ld.w	[%r5],%r6
	ld.w	%r6,%alr
	.short	0xc000,0x0386		/* prefixed forms are undefined */
	.short	0xc000,0x03d6

	/* Pack distinct, aliased, forwarded and loaded RGB888 colors.
	   Store the result from a branch slot without losing ALR. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r6,0x7779653f
	xld.w	%r10,0x12d4bead
	.short	0x01a6			/* pack565 %r6,%r10 */
	ld.w	[%r5],%r6
	ld.w	%r11,[%r5]
	.short	0x01ba			/* pack565 %r10,%r11 */
	.short	0x01aa			/* pack565 %r10,%r10 */
	ld.w	%r6,[%r5]
	.short	0x01b6			/* pack565 %r6,%r11 */
	jp.d	1f
	.short	0x01ab			/* pack565 %r11,%r10 */
1:	ld.w	[%r5],%r11
	.short	0xc000,0x01b6		/* prefixed form is undefined */

	/* Chained CRC over "12345678", load forwarding, both sources,
	   a delayed slot and aliased operands. */
	xld.w	%r6,0xffffffff
	xld.w	%r14,0x34333231
	xld.w	%r15,0x38373635
	.short	0x01e6			/* crc32.w %r6,%r14 */
	.short	0x01f6			/* crc32.w %r6,%r15 */
	ld.w	[%r5],%r6
	ld.w	%r14,[%r5]
	.short	0x01ef			/* crc32.w %r15,%r14 */
	jp.d	1f
	.short	0x01fe			/* crc32.w %r14,%r15 */
1:	.short	0x01ee			/* crc32.w %r14,%r14 */
	.short	0xc000,0x01e6

	/* Zero, reversal, both ends of the register file, a load
	   dependency and a delayed slot. */
	ld.w	%r0,0
	.short	0x02e0			/* clz.w %r0 */
	.short	0x02f0			/* ctz.w %r0 */
	ld.w	[%r5],%r0
	ld.w	%r15,[%r5]
	.short	0x02ef			/* clz.w %r15 */
	xld.w	%r6,0x80000000
	jp.d	1f
	.short	0x02f6			/* ctz.w %r6 */
1:	.short	0xc000,0x02f6		/* prefixed form is undefined */

	/* Unsigned division. Follow the quotient and remainder immediately,
	   alias operands and test a zero divisor in a delayed slot. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r6,0xffffffff
	xld.w	%r12,1
	.short	0x07c6			/* divremu.w %r6,%r12 */
	xld.w	%r14,73
	.short	0x07e6			/* divremu.w %r6,%r14 */
	.short	0x07e6
	ld.w	%r4,%alr
	ld.w	[%r5],%r4
	ld.w	%r12,[%r5]
	.short	0x07c6
	ld.w	%r6,[%r5]
	.short	0x07e6
	.short	0x07ee			/* divremu.w %r14,%r14 */
	xld.w	%r12,0
	jp.d	1f
	.short	0x07ce			/* divremu.w %r14,%r12 */
1:	ld.w	%r6,%alr
	.short	0xc000,0x07c6		/* prefixed form is undefined */

	/* Binary64 on register pairs. Forward both halves from the ALU,
	   from loads that are still in the memory stage, and from the
	   results of older operations. Overlap the operands, and use a
	   branch slot. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r6,0x9999999a
	xld.w	%r7,0x3fb99999
	xld.w	%r8,0x33333333
	xld.w	%r9,0x40088888
	.short	0xe086			/* fadd.d %r6,%r8 */
	ld.w	[%r5],%r7
	.short	0xe268			/* fmul.d %r8,%r6 */
	ld.w	%r10,%r8
	ld.w	%r11,%r9
	.short	0xe36a			/* fdiv.d %r10,%r6 */
	.short	0xe1aa			/* fsub.d %r10,%r10 */
	ld.w	%r7,[%r5]		/* the high word arrives with the operation */
	.short	0xe086			/* fadd.d %r6,%r8 */
	ld.w	%r6,[%r5]		/* the low word */
	.short	0xe168			/* fsub.d %r8,%r6 */
	ld.w	%r9,[%r5]
	.short	0xe286			/* fmul.d %r6,%r8 */
	ld.w	%r9,[%r5]
	.short	0xe388			/* fdiv.d %r8,%r8 */
	pushn	%r3
	ld.w	%r3,%r7
	ld.w	%r2,%r6
	ld.w	%r1,%r9
	ld.w	%r0,%r8
	.short	0xe220			/* fmul.d %r0,%r2 */
	add	%r1,%r0
	.short	0xe002			/* fadd.d %r2,%r0 */
	pushn	%r3
	popn	%r3
	.short	0xe302			/* fdiv.d %r2,%r0 */
	popn	%r3
	xld.w	%r6,-1234567
	.short	0xe868			/* itof.d %r8,%r6 */
	.short	0xe96a			/* utof.d %r10,%r6 */
	.short	0xe18a			/* fsub.d %r10,%r8 */
	.short	0xeaa7			/* ftoi.d %r7,%r10 */
	.short	0xebab			/* ftou.d %r11,%r10 */
	.short	0xec98			/* fcvt.d.s %r8,%r9 */
	.short	0xed89			/* fcvt.s.d %r9,%r8 */
	.short	0xec9a			/* fcvt.d.s %r10,%r9 */
	jp.d	1f
	.short	0xe0aa			/* fadd.d %r10,%r10 */
1:	ld.w	[%r5],%r11
	ld.w	%r12,[%r5]
	.short	0xe8ce			/* itof.d %r14,%r12 */
	.short	0xeded			/* fcvt.s.d %r13,%r14 */

	/* A prefix, an odd register in a pair and the open operations are
	   undefined. */
	.short	0xc000,0xe086
	nop			/* skipped by the handler */
	.short	0xe087
	nop
	.short	0xe096
	nop
	.short	0xe487
	nop
	.short	0xe867
	nop
	.short	0xea76
	nop
	.short	0xec67
	nop
	.short	0xed76
	nop
	.short	0xe686
	nop
	.short	0xe786
	nop

	/* Binary32 operations use the ordinary GPR bypasses. Exercise
	   dependencies on both load ports, exact cancellation, subnormal
	   inputs and outputs, signed conversion and a delayed divide. */
	xld.w	%r6,0x40400000
	xld.w	%r7,0x40000000
	.short	0x0076			/* fadd.s %r6,%r7 */
	.short	0x0267			/* fmul.s %r7,%r6 */
	.short	0x0166			/* fsub.s %r6,%r6 */
	.short	0x0367			/* fdiv.s %r7,%r6 */
	.short	0x0137			/* ftoi.s %r7 */
	.short	0x0127			/* itof.s %r7 */
	xld.w	%r6,0x00800000
	ld.w	[%r5],%r6
	ld.w	%r7,[%r5]
	.short	0x0077
	ld.w	%r6,[%r5]
	.short	0x0167
	xld.w	%r6,1
	.short	0x0276
	xld.w	%r4,-17
	.short	0x0124
	xld.w	%r6,3
	jp.d	1f
	.short	0x0364			/* fdiv.s %r4,%r6 */
1:	.short	0x0134
	ld.w	[%r5],%r4
	.short	0xc000,0x0067
	.short	0xc000,0x0137

	/* Move and dependent ALU operation in one fetch. Exercise load
	   forwarding to each source, both operands referring to the move,
	   an immediate shift, and a dependency on the result. */
	xld.w	%r4,0x80000001
	ld.w	[%r5],%r4
	.balign	4
	nop
	ld.w	%r6,[%r5]
	ld.w	%r4,%r6
	add	%r4,%r4
	ld.w	%r10,%psr
	ld.w	%r7,[%r5]
	ld.w	%r4,%r10
	xor	%r4,%r7
	ld.w	%r7,%r4
	srl	%r7,3
	ld.w	%r4,%r7
	sub	%r4,7
	ld.w	%r6,%r4
	.short	0x8976			/* srl %r6,%r7 */
	ld.w	%r4,%r6
	and	%r4,15
	ld.w	%r4,%r4
	or	%r4,1
	ld.w	%r10,%psr

	/* A different destination, a move in a delay slot, a prefixed
	   move and a move targeting another register stay separate. */
	.balign	4
	ld.w	%r7,%r6
	add	%r4,%r7
	nop
	jp.d	1f
	ld.w	%r4,%r6
	add	%r4,1
1:	ld.w	%r10,%r4
	.short	0xc000
	ld.w	%r4,%r7
	add	%r4,%r6
	/* Pairs that straddle fetches. In the last pair the
	   destination is also the second operand. */
	.balign	4
	nop
	ld.w	%r6,%r4
	xor	%r6,%r7
	ld.w	%r6,%r4
	add	%r6,2
	ld.w	%r4,%r6
	srl	%r4,3
	ld.w	%r6,%r4
	add	%r6,%r6
	xld.w	%r5,UVA(PG_DATA)+0xda0

	/* Independent ALU results, forwarded to both inputs of the
	   next pair. A logical second operation preserves the first
	   operation's carry. The second compare owns all four flags. */
	.balign	4
	ld.w	%r4,-1
	ld.w	%r6,7
	add	%r4,1
	xor	%r6,%r6
	ld.w	%r10,%psr
	.balign	4
	ld.w	%r4,18
	ld.w	%r6,-9
	ld.w	%r7,%r6
	ld.w	%r8,%r4
	sub	%r4,%r7
	or	%r6,%r8
	add	%r7,63
	cmp	%r6,-1
	ld.w	%r10,%psr
	/* A shift of the second operand writes N and Z and preserves
	   overflow and carry from the first lane. Exercise the count
	   field matching a real register, a split fetch and a true
	   load dependence. */
	xld.w	%r8,0x80000000
	xld.w	%r6,0x000000ff
	.balign	4
	sub	%r8,1
	srl	%r6,8
	ld.w	%r10,%psr
	xld.w	%r6,0x10000001
	.balign	4
	nop
	add	%r8,1
	sll	%r6,3
	ld.w	%r10,%psr
	.balign	4
	ld.w	%r8,[%r5]
	sll	%r6,2
	ld.w	%r6,[%r5]
	srl	%r6,8
	ld.w	%r10,%psr

	/* Forward a scaled operand to the left input, the right
	   input and both. Exercise overflow and a cross-fetch pair.
	   A dependent byte move keeps the logical operation's flags. */
	xld.w	%r4,0x28000000
	xld.w	%r6,0xc0000001
	.balign	4
	sll	%r4,2
	add	%r4,%r6
	ld.w	%r10,%psr
	sll	%r6,3
	add	%r4,%r6
	ld.w	%r10,%psr
	sll	%r6,1
	add	%r6,%r6
	ld.w	%r10,%psr
	xor	%r6,%r4
	ld.ub	%r6,%r6
	ld.w	%r10,%psr
	or	%r4,%r6
	ld.ub	%r7,%r4
	ld.w	%r10,%psr
	/* A register dependence must split a pair even across fetches.
	   Check a load into an input as well as a younger overwrite. */
	.balign	4
	ld.w	[%r5],%r4
	ld.w	%r6,-7
	ld.w	%r7,[%r5]
	add	%r8,%r7
	nop
	ld.w	%r7,[%r5]
	add	%r4,1
	xor	%r8,%r7
	ld.w	%r7,[%r5]
	ld.w	%r7,-1
	ld.w	%r6,[%r5]
	and	%r8,-8
	ld.w	%r4,%r8
	ld.w	%r7,%r6
	/* The branch tests the old flags. The slot commits new flags
	   even when execute redirects to recover a misprediction. */
	cmp	%r4,%r4
	.balign	4
	jreq.d	1f
	add	%r8,3
	sub	%r7,1
1:	ld.w	%r10,%psr
	.balign	4
	jrne.d	1f
	sub	%r8,3
	add	%r7,1
1:	ld.w	%r10,%psr

	/* Compare and branch together and across fetches. Keep the flags
	   visible after the branch, including overflow, and use both
	   register ports immediately after loads. */
	xld.w	%r4,-32
	ld.w	[%r5],%r4
	.balign	4
	cmp	%r4,-32
	jreq	1f
	add	%r4,1
1:	ld.w	%r10,%psr
	.balign	4
	nop
	ld.w	%r6,[%r5]
	cmp	%r4,%r6
	jrne	1f
	ld.w	%r10,%psr
1:	xld.w	%r4,0x7fffffff
	.balign	4
	nop
	ld.w	%r6,[%r5]
	cmp	%r4,%r6
	jrne	1f
	add	%r4,1
1:	ld.w	%r10,%psr
	.balign	4
	nop
	cmp	%r4,-1
	jreq	1f
	ld.w	%r10,%psr
1:	ld.w	%r7,9
	.balign	4
1:	nop
	sub	%r7,1
	cmp	%r7,0
	jrne	1b
	ld.w	%r10,%psr
	/* The branch starts the next fetch. A taken prediction discards
	   its upper word. A miss on loop exit must recover that word. */
	ld.w	%r7,17
	.balign	4
1:	sub	%r7,1
	cmp	%r7,0
	jrne	1b
	add	%r8,1
	/* Stall a cross-fetch prefix and an undelayed transfer behind
	   a load. The call must push the PC of the halfword after it. */
	.balign	4
	ld.w	%r6,[%r5]
	.short	0xc000
	call	2f
	add	%r8,3
	ld.w	%r6,[%r5]
	.short	0xc000
	jp	3f
	add	%r8,7
2:	add	%r8,5
	ret
3:	ld.w	%r10,%psr
	/* Load into both cmp inputs. A bad prediction must cancel
	   the store. Read the flags again at the actual target. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	xld.w	%r4,0x7fffffff
	ld.w	[%r5],%r4
	/* An overwrite can follow the load immediately. Extending the
	   loaded register itself still needs the value. RET.D doesn't
	   read r4, but the instruction in its delay slot does. */
	ld.w	%r7,-4
	.balign	4
	ld.w	%r4,[%r5]
	ld.ub	%r4,%r7
	ld.w	%r9,%r4
	ld.w	%r4,[%r5]
	ld.ub	%r4,%r4
	add	%r9,%r4
	call	1f
	jp	2f
1:	ld.w	%r4,[%r5]
	ret.d
	add	%r9,%r4
2:
	ld.w	%r8,3
	.balign	4
	nop
	ld.w	%r6,[%r5]
	cmp	%r6,%r6
	jreq	1f
	ld.w	[%r5],%r8
1:	ld.w	%r10,%psr
	ld.w	%r11,[%r5]

	/* A mask paired with a zero test still writes the original
	   destination. Check the register after a redirect and in the
	   slot of a delayed branch across a fetch boundary. */
	xld.w	%r4,0x8000001f
	ld.w	%r6,-32
	.balign	4
	and	%r4,%r6
	jrne	1f
	ld.w	[%r5],%r4
1:	ld.w	%r10,%psr
	ld.w	%r7,%r4
	.balign	4
	nop
	and	%r4,31
	jreq.d	1f
	ld.w	%r8,%r4
	ld.w	[%r5],%r7
1:	ld.w	%r10,%psr
	ld.w	%r11,[%r5]
	/* Keep the load interlock on the mask. Check carry preservation
	   and that ordered branches still issue after the mask. */
	cmp	%r4,-1
	.balign	4
	nop
	ld.w	%r6,[%r5]
	and	%r6,7
	jreq.d	1f
	adc	%r8,%r6
	ld.w	%r10,%psr
1:	.balign	4
	and	%r7,%r7
	jrlt	1f
	ld.w	[%r5],%r7
1:	ld.w	%r10,%psr

	/* Subtracting -1 sets overflow and borrow. The delay slot
	   must consume the new carry exactly once, even on a miss. */
	.balign	4
	nop
	ld.w	%r6,[%r5]
	cmp	%r6,-1
	jrne.d	1f
	adc	%r8,%r8
	ld.w	[%r5],%r8
1:	ld.w	%r10,%psr
	ld.w	%r11,[%r5]

	/* A standalone compare feeds a different branch condition
	   or an immediate PSR read. Test sign and zero extension. */
	ld.b	%r6,[%r5]
	cmp	%r6,-1
	ld.w	%r10,%psr
	ld.ub	%r6,[%r5]
	cmp	%r6,%r4
	jrult	1f
	add	%r8,2
1:	ld.w	%r10,%psr

	/* A trailing prefix after an ordinary instruction. Exercise
	   both fetch positions, a pair of prefixes and a dependency
	   on the first lane. Keep the following flags observable. */
	.balign	4
	ld.w	%r9,3
	.short	0xc123
	add	%r9,5
	.short	0xc456,0xc789
	sub	%r9,3
	ld.w	%r10,%psr
	.balign	4
	nop
	ld.w	%r8,%r9
	.short	0xc321
	xor	%r8,7
	ld.w	%r10,%psr

	/* A prefix with a direct transfer. Exercise both fetch
	   positions, both directions, return addresses and slots. */
	ld.w	%r7,19
	.balign	4
1:	sub	%r7,1
	cmp	%r7,0
	.short	0xdfff
	jrne.d	1b
	ld.w	%r8,%r7
	ld.w	%r10,%psr
	.balign	4
	.short	0xc000
	call.d	2f
	add	%r8,1
	nop
	.short	0xc000
	call	2f
	nop
	.short	0xc000
	jp	3f
2:	add	%r8,3
	ret
3:	ld.w	%r10,%psr
	ld.w	%r7,23
	.balign	4
	nop
1:	sub	%r7,1
	cmp	%r7,0
	.short	0xdfff
	jrne.d	1b
	ld.w	%r9,%r7
	ld.w	%r10,%psr
	.short	0xc000
	call.d	2f
	add	%r8,1
	jp	3f
2:	add	%r8,3
	ret
3:	ld.w	%r10,%psr
	/* Overwrite a predicted return address. A wrong-path store
	   must disappear, but the delay slot must still run once. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	ld.w	%r8,1
	call	1f
	ld.w	[%r5],%r8
	jp	2f
1:	xld.w	%r4,2f
	ld.w	[%sp+0x0],%r4
	ret
2:	ld.w	%r9,[%r5]
	call	1f
	ld.w	[%r5],%r8
	jp	2f
1:	xld.w	%r4,2f
	ld.w	[%sp+0x0],%r4
	ret.d
	add	%r8,4
2:	ld.w	%r9,[%r5]
	call	1f
	add	%r8,1
	jp	2f
1:	ret.d
	add	%r8,2
2:	ld.w	%r10,%psr
	/* An upper-half target, a stalled compare and its delayed
	   branch can fill the queue with the anticipated target.
	   The following fetch must restart at the target's successor. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	ld.w	%r4,0
	ld.w	[%r5],%r4
	ld.w	%r7,24
	.balign	4
	nop
1:	sub	%r7,1
	ld.w	%r4,[%r5]
	cmp	%r4,%r7
	jrne.d	1b
	ld.w	%r8,%r7
	ld.w	%r10,%psr
	/* Delayed equality branches within and across fetches. Check
	   the slot on both paths and keep flags visible after the slot. */
	ld.w	%r7,11
	.balign	4
1:	nop
	sub	%r7,1
	cmp	%r7,0
	jrne.d	1b
	ld.w	%r8,%r7
	ld.w	%r10,%psr
	.balign	4
	nop
	cmp	%r8,%r7
	jrne.d	1f
	ld.w	%r9,-17
	ld.w	%r10,%psr
1:	ld.w	%r7,7
	.balign	4
1:	sub	%r7,1
	cmp	%r7,0
	jrne.d	1b
	add	%r9,1
	ld.w	%r10,%psr
	.balign	4
	nop
	ld.w	%r6,[%r5]
	cmp	%r6,-32
	jreq.d	1f
	ld.w	%r8,%r6
	add	%r6,5
1:	ld.w	%r10,%psr
	/* These must stay separate. A delay slot has its own restart
	   rules, and the prefix changes the immediate operand. */
	.balign	4
	nop
	jp.d	1f
	cmp	%r4,%r4
1:	jrne	2f
	ld.w	%r10,%psr
2:	.balign	4
	nop
	.short	0xc001
	cmp	%r7,0
	jreq	1f
	ld.w	%r10,%psr
1:

	/* Pair a postincrement store with a backwards branch across
	   fetches. The branch uses SUB's flags even on a cache miss. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	ld.w	%r7,8
	.balign	4
1:	sub	%r7,1
	ld.b	[%r5]+,%r7
	jrne	1b
	ld.w	%r10,%psr
	/* Pair a load with a taken forward branch. Preserve its
	   destination and base, and discard the wrong-path store. */
	xld.w	%r5,UVA(PG_DATA)+0xda0
	cmp	%r7,0
	.balign	4
	ld.w	%r6,[%r5]+
	jreq	1f
	ld.w	[%r5],%r6
1:	ld.w	%r7,[%r5]
	cmp	%r6,%r7
	.balign	4
	ld.w	[%sp+0x3],%r6
	jrlt	1f
	add	%r8,1
1:	cmp	%r6,%r6
	.balign	4
	ld.w	%r9,[%sp+0x3]
	jruge	1f
	ld.w	%r9,0
1:	/* A delayed branch must still issue after the load. */
	.balign	4
	ld.h	%r6,[%r5]
	jreq.d	1f
	add	%r6,1
	add	%r6,2
1:
	/* Each trap saves the memory PC. The handler skips only
	   that access, leaving the branch and original base intact. */
	xld.w	%r5,UVA(PG_DATA)+1
	cmp	%r6,%r6
	.balign	4
	ld.w	%r4,[%r5]+
	jreq	1f
	add	%r8,1
1:	xld.w	%r5,UVA(PG_RO)
	.balign	4
	nop
	ld.h	[%r5]+,%r6
	jrne	1f
	add	%r8,1
1:	xld.w	%r5,UVA(PG_HOLE)
	cmp	%r5,%r5
	.balign	4
	ld.b	%r4,[%r5]+
	jreq	1f
	add	%r8,1
1:
	/* A fault in the first lane leaves r8 and PSR unchanged.
	   The handler skips the load and resumes at the add. */
	.balign	4
	ld.w	%r4,[%r5]
	add	%r8,3
	/* A prefix after a faulting instruction must be fetched again
	   when the handler resumes execution at the prefix. */
	.balign	4
	ld.w	%r4,[%r5]		/* cause 2 */
	.short	0xc123
	ld.w	%r9,7
	ld.w	%r4,[%r5]+		/* cause 2, %r5 unchanged */
	xld.w	%r5,UVA(PG_RO)
	ld.w	%r4,[%r5]		/* allowed */
	ld.w	[%r5],%r4		/* cause 3 store */
	bset	[%r5],1			/* cause 3, read-modify-write */
	btst	[%r5],1			/* allowed */
	xld.w	%r5,UVA(PG_SUPER)
	ld.w	%r4,[%r5]		/* cause 4 */
	xld.w	%r5,UVA(PG_XONLY)
	ld.w	%r4,[%r5]		/* cause 3 */
	xld.w	%r5,UVA(PG_WONLY)
	ld.w	%r4,[%r5]		/* cause 3, from the walk */
	xld.w	%r5,UVA(PG_NOA)
	btst	[%r5],1			/* cause 5 */
	xld.w	%r5,UVA(PG_NOD)
	ld.w	%r4,[%r5]		/* allowed */
	ld.b	[%r5],%r4		/* cause 6 */
	xld.w	%r5,0x80000000 + KDATA
	ld.w	%r4,[%r5]		/* a user megapage: allowed */
	/* Different offsets in that same mapping, then a 4 KiB leaf and
	   another offset from the shared TLB. */
	xld.w	%r5,0x80000000 + UPA(PG_DATA)
	ld.w	%r4,[%r5]
	xld.w	%r5,0x80000000 + UPA(PG_DATA4)
	ld.w	%r4,[%r5]
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r4,[%r5]
	xld.w	%r5,0x80000000 + UPA(PG_DATA4)
	ld.w	%r4,[%r5]
	xld.w	%r5,0x80400000
	ld.w	%r4,[%r5]		/* cause 7 */
	xld.w	%r5,0x80800000
	ld.w	%r4,[%r5]		/* cause 9 */
	xld.w	%r5,0x80c00000
	ld.w	%r4,[%r5]		/* cause 9, second level */
	xld.w	%r5,0x40400000
	ld.w	%r4,[%r5]		/* cause 3: A in a pointer */
	xld.w	%r5,0x40800000
	ld.w	%r4,[%r5]		/* cause 1 */
	xld.w	%r5,KDATA
	ld.w	%r4,[%r5]		/* the kernel: cause 4 */
	xld.w	%r5,UVA(PG_DATA) + 2
	ld.w	%r4,[%r5]		/* misaligned: vector 6 */
	int	0

u_ext_data:
	xld.w	%r5,UVA(PG_STACK2)
	xld.w	%r4,[%r5+0x1000]	/* the hole after the page */
	int	0

u_load_noa:
	xld.w	%r5,UVA(PG_NOA) + 0x10
	ld.w	%r4,[%r5]
	xld.w	%r5,UVA(PG_DATA3)
	ld.w	[%r5],%r4
	int	0

u_store_nod:
	xld.w	%r5,UVA(PG_NOD) + 0x20
	ld.w	%r4,0x15
	ld.h	[%r5],%r4
	int	0

u_pushn:
	ld.w	%r0,1
	ld.w	%r1,2
	ld.w	%r2,3
	ld.w	%r3,4
	pushn	%r3
	ld.w	%r0,0
	popn	%r3
	int	0
u_setsp_pushn:
	xld.w	%r4,UVA(PG_STACK)+8
	ld.w	%sp,%r4
	pushn	%r3
	int	0
u_subsp_pushn:
	sub	%sp,0x40
	pushn	%r3
	int	0
u_pushs:
	ld.w	%r4,9
	ld.w	%alr,%r4
	pushs	%ahr
	int	0
u_push:
	ld.w	%r4,5
	push	%r4
	int	0
u_pop:
	pop	%r4
	int	0
u_popn:
	popn	%r3
	int	0
u_call:
	call	1f
	int	0
1:	ret
u_ret:
	ret
u_retd:
	ret.d
	nop

u_read_data:
	xld.w	%r5,UVA(PG_DATA)
	ld.w	%r4,[%r5]
	xld.w	%r6,UVA(PG_DATA3) + 0x40
	ld.w	[%r6],%r4
	int	0

u_llsc:
	xld.w	%r5,UVA(PG_DATA3) + 0x100
	llw	4, 5
	add	%r4,1
	scw	4, 5			/* held: stored, Z set */
	ld.w	%r6,%psr
	scw	4, 5			/* not held: Z clear */
	ld.w	%r7,%psr
	llw	4, 5
	int	1			/* exception entry clears it */
	scw	4, 5
	ld.w	%r8,%psr
	llw	4, 5
	add	%r5,16
	scw	4, 5			/* another line */
	ld.w	%r9,%psr
	sub	%r5,16
	llw	4, 5
	add	%r5,4
	scw	4, 5			/* the same line */
	ld.w	%r10,%psr
	xld.w	%r5,UVA(PG_RO)
	scw	4, 5			/* not held, still a store fault */
	xld.w	%r5,UVA(PG_HOLE)
	llw	4, 5			/* cause 2 */
	xld.w	%r5,UVA(PG_DATA3) + 2
	llw	4, 5			/* misaligned */
	int	0

u_llscd:
	xld.w	%r5,UVA(PG_DATA3) + 0x120
	xld.w	%r8,0x89abcdef
	xld.w	%r9,0xfffffffe
	ld.w	[%r5],%r8
	xld.w	[%r5+4],%r9
	ld.w	%r4,0
	xld.w	[%r5+8],%r4
	lld	6, 5
	add	%r6,%r8
	adc	%r7,%r9
	scd	6, 5			/* held: both words stored */
	ld.w	%r10,%psr
	ld.w	%r8,[%r5]
	xld.w	%r9,[%r5+4]
	scd	8, 5			/* not held */
	ld.w	%r11,%psr
	lld	8, 5
	int	1			/* exception entry clears it */
	scd	8, 5
	ld.w	%r12,%psr
	lld	8, 5
	ld.w	%r4,%r5
	add	%r4,4
	add	%r5,8
	add	%r8,1
	ld.w	%r9,[%r4]		/* the high word straight from a load */
	scd	8, 5			/* the same line */
	ld.w	%r12,%psr
	lld	2, 5
	llw	0, 5
	scd	6, 5			/* a word reservation */
	sub	%r5,8
	lld	2, 5
	scw	6, 5			/* a word of a pair */
	ld.w	%r12,%psr
	add	%r5,16
	lld	2, 5
	sub	%r5,16
	scd	6, 5			/* another line */
	ld.w	%r12,%psr
	ld.w	%r4,%r5
	lld	4, 4			/* the base in the low register */
	xld.w	%r5,UVA(PG_DATA3) + 0x120
	lld	4, 5			/* the base in the high register */
	xld.w	%r5,UVA(PG_DATA3) + 0x120
	jp.d	1f
	lld	2, 5			/* in delay slots */
1:	jp.d	1f
	scd	2, 5
1:	ld.w	%r12,%psr
	xld.w	%r5,UVA(PG_RO)
	scd	4, 5			/* not held, still a store fault */
	xld.w	%r5,UVA(PG_RO) + 8
	lld	6, 5
	scd	6, 5			/* held, a store fault */
	xld.w	%r5,UVA(PG_HOLE)
	lld	6, 5			/* cause 2 */
	xld.w	%r5,UVA(PG_DATA3) + 0x124
	lld	6, 5			/* misaligned */
	scd	6, 5
	xld.w	%r5,UVA(PG_DATA3) + 0x120
	.short	0xee57			/* an odd register: undefined */
	nop				/* skipped by the handler */
	.short	0xef57
	nop
	ext	8
	lld	6, 5			/* a prefix: undefined */
	nop
	ext	8
	scd	6, 5
	nop
	/* Memory with line transfers: one store of eight bytes. */
	xld.w	%r5,0x81000000+UPA(PG_DATA3)+0x128
	xld.w	%r7,0x01234567
	lld	8, 5
	ld.w	%r6,%r5
	scd	6, 5
	ld.w	%r12,%psr
	lld	8, 5
	add	%r8,1
	scd	8, 5
	scd	6, 5			/* not held */
	ld.w	%r12,%psr
	ld.w	%r10,[%r5]
	lld	10, 5
	add	%r5,8
	scd	6, 5			/* another line */
	ld.w	%r12,%psr
	sub	%r5,16
	lld	10, 5
	jp.d	1f
	scd	6, 5
1:	ld.w	%r12,%psr
	lld	10, 5
	int	0

	/* The end of the first code page: a jp.d whose slot is in a data page. */
	.section .utext_end,"ax"
	jp.d	%r4
	/* A call.d whose slot is in a hole. */
	.section .utext3_end,"ax"
	call.d	%r4
	/* A ret.d whose slot is in a supervisor page. */
	.section .utext4_end,"ax"
	ret.d

	.section .utext2,"ax"
u_back:
	ld.w	%r4,8
	int	0
	.org	0xff8
	nop
	nop
	jp	%r9			/* %r9 is u_back, set by the kernel */
	.short	0xc010			/* ext, the instruction in the hole */

	.section .utext3,"ax"
u_calld_end:
	xld.w	%r4,u_basic
	xld.w	%r9,UVA(PG_CODE3)+0xffe
	jp	%r9
	.section .utext4,"ax"
u_retd_end:
	xld.w	%r9,UVA(PG_CODE4)+0xffe
	jp	%r9
