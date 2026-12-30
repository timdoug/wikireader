// SPDX-License-Identifier: GPL-2.0
/*
 * The interrupt-masking atomics of existing C33 binaries, on the extended
 * core (kv260/MMU.md, section 9.4). GCC and LLVM emit compare-and-swap
 * and exchange as
 *
 *	ld.w	%rS,%psr		ld.w	%rS,%psr
 *	psrclr	4			psrclr	4
 *	LD	%rD,[%rA]		LD	%rD,[%rA]
 *	cmp	%rD,%rE			ST	[%rA],%rN
 *	jrne	1f			ld.w	%psr,%rS
 *	ST	[%rA],%rN
 * 1:	ld.w	%psr,%rS
 *
 * An access of 8 bytes is two of these loads and stores, of [%rA] and, with
 * ext 4 before it, [%rA+4]. A compare-and-swap has a cmp and a jrne for each
 * word after both loads. An 8-byte atomic load is the sequence without cmp
 * and ST.
 *
 * In user mode psrclr 4 raises the privilege violation. The sequence is
 * then performed here with ll.w and sc.w on the containing word, or ll.d
 * and sc.d for 8 bytes, and the program resumes after it. Every signal raised here is reported at the
 * psrclr 4, with the registers and flags as they were at the trap.
 */
#include <linux/signal.h>
#include <linux/mm.h>
#include <linux/sched.h>
#include <linux/uaccess.h>

#include <asm/c33-mmu.h>
#ifdef CONFIG_SMP
#include <asm/futex.h>
#endif
#include <asm/ptrace.h>
#include <asm/traps.h>

#define C33_INSN_PSRCLR_IE	0xbf84
#define C33_INSN_LD_PSR(s)	(0xa400 | (s))		/* ld.w %rS,%psr */
#define C33_INSN_ST_PSR(s)	(0xa000 | ((s) << 4))	/* ld.w %psr,%rS */
#define C33_INSN_CMP(d, e)	(0x2a00 | ((e) << 4) | (d))
#define C33_INSN_JRNE(n)	(0x1a00 | (n))		/* jrne .+2n */
#define C33_INSN_EXT_4		0xc004			/* ext 4 */
#define C33_INSN_LD_W(d, a)	(0x3000 | ((a) << 4) | (d))
#define C33_INSN_ST_W(a, n)	(0x3c00 | ((a) << 4) | (n))

/* LD %rD,[%rA] and ST [%rA],%rN, by access size. */
static const struct {
	u16 load, store;
	unsigned int size;
} c33_legacy_ops[] = {
	{ 0x2400, 0x3400, 1 },	/* ld.ub, ld.b */
	{ 0x2c00, 0x3800, 2 },	/* ld.uh, ld.h */
	{ 0x3000, 0x3c00, 4 },	/* ld.w, ld.w */
};

/*
 * One attempt on the word at W: 0 when done, -EAGAIN when the reservation
 * was lost, or -EFAULT with *write set when the store faulted. Page
 * faults are disabled, so a fault ends the attempt with the word unchanged.
 */
static int c33_user_atomic(u32 __user *w, unsigned int shift, u32 mask,
			      bool cas, u32 expected, u32 value, u32 *old,
			      bool *write)
{
	register unsigned long addr asm("r5") = (unsigned long)w;
	register unsigned long word asm("r6");
	register unsigned long ok asm("r7");
	int err = 0;

	*write = false;
	c33_fence();
	/* ll.w %r6,[%r5] */
	__asm__ volatile (
		"1:	.short	0xaf56\n"
		"2:\n"
		"	.pushsection .text.fixup,\"ax\"\n"
		"	.balign	2\n"
		"3:	ld.w	%0,%3\n"
		"	xjp	2b\n"
		"	.popsection\n"
		"	.pushsection __ex_table,\"a\"\n"
		"	.balign	4\n"
		"	.long	1b,3b\n"
		"	.popsection\n"
		: "+r" (err), "=r" (word)
		: "r" (addr), "i" (-EFAULT)
		: "memory");
	if (err)
		return err;

	/* cmp compares all of %rE with the zero-extended value. */
	*old = (word >> shift) & mask;
	if (cas && *old != expected) {
		c33_fence();
		return 0;
	}

	word = (word & ~(mask << shift)) | ((value & mask) << shift);
	*write = true;
	/* sc.w %r6,[%r5]; Z is set when the store was made. */
	__asm__ volatile (
		"	ld.w	%2,0\n"
		"1:	.short	0x0556\n"
		"	jrne	2f\n"
		"	ld.w	%2,1\n"
		"2:\n"
		"	.pushsection .text.fixup,\"ax\"\n"
		"	.balign	2\n"
		"3:	ld.w	%0,%4\n"
		"	xjp	2b\n"
		"	.popsection\n"
		"	.pushsection __ex_table,\"a\"\n"
		"	.balign	4\n"
		"	.long	1b,3b\n"
		"	.popsection\n"
		: "+r" (err), "+r" (word), "=&r" (ok)
		: "r" (addr), "i" (-EFAULT)
		: "memory");
	if (err)
		return err;
	if (!ok)
		return -EAGAIN;
	c33_fence();
	return 0;
}

enum c33_atomic64_op { C33_LOAD64, C33_SWAP64, C33_CAS64 };

/* The same for the 8 bytes at P. */
static int c33_user_atomic64(u64 __user *p, enum c33_atomic64_op op,
			     u64 expected, u64 value, u64 *old, bool *write)
{
	register unsigned long addr asm("r5") = (unsigned long)p;
	register u64 seen asm("r6");
	register u64 val asm("r8") = value;
	unsigned long ok;
	int err = 0;

	*write = false;
	c33_fence();
	/* ll.d %r6,[%r5] */
	__asm__ volatile (
		"1:	.short	0xee56\n"
		"2:\n"
		"	.pushsection .text.fixup,\"ax\"\n"
		"	.balign	2\n"
		"3:	ld.w	%0,%3\n"
		"	xjp	2b\n"
		"	.popsection\n"
		"	.pushsection __ex_table,\"a\"\n"
		"	.balign	4\n"
		"	.long	1b,3b\n"
		"	.popsection\n"
		: "+r" (err), "=&r" (seen)
		: "r" (addr), "i" (-EFAULT)
		: "memory");
	if (err)
		return err;

	*old = seen;
	if (op == C33_LOAD64 || (op == C33_CAS64 && seen != expected)) {
		c33_fence();
		return 0;
	}

	*write = true;
	/* sc.d %r8,[%r5]; Z is set when the store was made. */
	__asm__ volatile (
		"	ld.w	%1,0\n"
		"1:	.short	0xef58\n"
		"	jrne	2f\n"
		"	ld.w	%1,1\n"
		"2:\n"
		"	.pushsection .text.fixup,\"ax\"\n"
		"	.balign	2\n"
		"3:	ld.w	%0,%4\n"
		"	xjp	2b\n"
		"	.popsection\n"
		"	.pushsection __ex_table,\"a\"\n"
		"	.balign	4\n"
		"	.long	1b,3b\n"
		"	.popsection\n"
		: "+r" (err), "=&r" (ok)
		: "r" (addr), "r" (val), "i" (-EFAULT)
		: "memory", "cc");
	if (err)
		return err;
	if (!ok)
		return -EAGAIN;
	c33_fence();
	return 0;
}

#ifdef CONFIG_SMP
/* Futexes need the same fault fixups and inter-CPU exclusion as the
 * emulated legacy operations. The caller has disabled page faults.
 */
int futex_atomic_cmpxchg_inatomic(u32 *uval, u32 __user *uaddr,
				 u32 oldval, u32 newval)
{
	bool write;
	int ret;

	if (!access_ok(uaddr, sizeof(*uaddr)) || ((unsigned long)uaddr & 3))
		return -EFAULT;
	do {
		ret = c33_user_atomic(uaddr, 0, ~0U, true, oldval, newval,
				      uval, &write);
	} while (ret == -EAGAIN);
	return ret;
}
#endif

static bool c33_legacy_fault_in(unsigned long addr, bool write, int *code)
{
	struct mm_struct *mm = current->mm;
	struct vm_area_struct *vma;
	bool unlocked = false;
	int ret;

	mmap_read_lock(mm);
	vma = vma_lookup(mm, addr);
	if (!vma) {
		mmap_read_unlock(mm);
		*code = SEGV_MAPERR;
		return false;
	}
	ret = fixup_user_fault(mm, addr, write ? FAULT_FLAG_WRITE : 0,
			       &unlocked);
	mmap_read_unlock(mm);
	*code = SEGV_ACCERR;
	return ret == 0;
}

/*
 * The access failed with -EFAULT. True when the page is now present and
 * the access is to be repeated; false when a signal ends the sequence.
 */
static bool c33_legacy_retry(struct pt_regs *regs, unsigned long addr,
			     bool write)
{
	int code;

	if (!c33_legacy_fault_in(addr, write, &code)) {
		c33_user_signal(SIGSEGV, code, addr, regs);
		return false;
	}
	return !fatal_signal_pending(current);
}

/*
 * The 8-byte sequences. INSN holds the instructions from the psrclr 4 on,
 * and PREV is the one before it.
 */
static bool c33_emulate_legacy_atomic64(struct pt_regs *regs, const u16 *insn,
					u16 prev)
{
	unsigned int lo = insn[1] & 15, hi = insn[3] & 15;
	unsigned int a = (insn[1] >> 4) & 15;
	unsigned int elo = 0, ehi = 0, nlo = 0, nhi = 0, last;
	unsigned long addr = regs->r[a];
	enum c33_atomic64_op op;
	const u16 *st = NULL;
	bool write;
	u64 old;
	int ret;

	if (insn[1] != C33_INSN_LD_W(lo, a) || insn[2] != C33_INSN_EXT_4 ||
	    insn[3] != C33_INSN_LD_W(hi, a))
		return false;

	if ((insn[4] & 0xff0f) == C33_INSN_ST_PSR(0)) {
		op = C33_LOAD64;
		last = 4;
	} else if ((insn[4] & 0xfff0) == C33_INSN_ST_W(a, 0)) {
		op = C33_SWAP64;
		st = insn + 4;
		last = 7;
	} else {
		op = C33_CAS64;
		elo = (insn[4] >> 4) & 15;
		ehi = (insn[6] >> 4) & 15;
		st = insn + 8;
		last = 11;
		if (insn[4] != C33_INSN_CMP(lo, elo) ||
		    insn[5] != C33_INSN_JRNE(6) ||
		    insn[6] != C33_INSN_CMP(hi, ehi) ||
		    insn[7] != C33_INSN_JRNE(4))
			return false;
	}
	if (st) {
		nlo = st[0] & 15;
		nhi = st[2] & 15;
		if (st[0] != C33_INSN_ST_W(a, nlo) || st[1] != C33_INSN_EXT_4 ||
		    st[2] != C33_INSN_ST_W(a, nhi))
			return false;
	}
	if ((insn[last] & 0xff0f) != C33_INSN_ST_PSR(0) ||
	    prev != C33_INSN_LD_PSR((insn[last] >> 4) & 15))
		return false;

	if (addr & 7) {
		c33_user_signal(SIGBUS, BUS_ADRALN, regs->pc, regs);
		return true;
	}
	if (!access_ok((void __user *)addr, 8)) {
		c33_user_signal(SIGSEGV, SEGV_MAPERR, addr, regs);
		return true;
	}

	for (;;) {
		pagefault_disable();
		do {
			ret = c33_user_atomic64((u64 __user *)addr, op,
				(u64)regs->r[ehi] << 32 | regs->r[elo],
				(u64)regs->r[nhi] << 32 | regs->r[nlo],
				&old, &write);
		} while (ret == -EAGAIN);
		pagefault_enable();
		if (!ret)
			break;
		if (!c33_legacy_retry(regs, addr, write))
			return true;
	}

	regs->r[lo] = old;
	regs->r[hi] = old >> 32;
	regs->psr = c33_user_psr(regs->r[(insn[last] >> 4) & 15]);
	regs->pc += 2 * (last + 1);
	return true;
}

bool c33_emulate_legacy_atomic(struct pt_regs *regs)
{
	unsigned long pc = regs->pc;
	u16 insn[12], prev;
	unsigned int d, a, e, n, s, i, size, shift;
	unsigned long addr;
	u32 mask, old;
	bool cas, write;
	int ret;

	if (get_user(insn[0], (u16 __user *)pc) ||
	    insn[0] != C33_INSN_PSRCLR_IE ||
	    get_user(prev, (u16 __user *)(pc - 2)))
		return false;
	for (i = 1; i < ARRAY_SIZE(insn); i++)
		if (get_user(insn[i], (u16 __user *)(pc + 2 * i)))
			insn[i] = 0;

	if (insn[2] == C33_INSN_EXT_4)
		return c33_emulate_legacy_atomic64(regs, insn, prev);

	/* LD %rD,[%rA]: the size, D and A. */
	for (i = 0; i < ARRAY_SIZE(c33_legacy_ops); i++)
		if ((insn[1] & 0xff00) == c33_legacy_ops[i].load)
			break;
	if (i == ARRAY_SIZE(c33_legacy_ops))
		return false;
	size = c33_legacy_ops[i].size;
	d = insn[1] & 15;
	a = (insn[1] >> 4) & 15;

	if (insn[2] == C33_INSN_CMP(d, insn[2] >> 4 & 15) &&
	    insn[3] == C33_INSN_JRNE(2) &&
	    (insn[4] & 0xfff0) == (c33_legacy_ops[i].store | (a << 4)) &&
	    (insn[5] & 0xff0f) == 0xa000) {
		cas = true;
		e = (insn[2] >> 4) & 15;
		n = insn[4] & 15;
		s = (insn[5] >> 4) & 15;
	} else if ((insn[2] & 0xfff0) ==
		   (c33_legacy_ops[i].store | (a << 4)) &&
		   (insn[3] & 0xff0f) == 0xa000) {
		cas = false;
		e = 0;
		n = insn[2] & 15;
		s = (insn[3] >> 4) & 15;
	} else {
		return false;
	}
	if (prev != C33_INSN_LD_PSR(s))
		return false;

	addr = regs->r[a];
	if (addr & (size - 1)) {
		c33_user_signal(SIGBUS, BUS_ADRALN, pc, regs);
		return true;
	}
	if (!access_ok((void __user *)(addr & ~3UL), 4)) {
		c33_user_signal(SIGSEGV, SEGV_MAPERR, addr, regs);
		return true;
	}

	shift = (addr & 3) * 8;
	mask = size == 4 ? ~0U : (1U << (8 * size)) - 1;
	for (;;) {
		pagefault_disable();
		do {
			ret = c33_user_atomic((u32 __user *)(addr & ~3UL),
						 shift, mask, cas, regs->r[e],
						 regs->r[n], &old, &write);
		} while (ret == -EAGAIN);
		pagefault_enable();
		if (!ret)
			break;
		if (!c33_legacy_retry(regs, addr, write))
			return true;
	}

	regs->r[d] = old;
	regs->psr = c33_user_psr(regs->r[s]);
	regs->pc = pc + (cas ? 12 : 8);
	return true;
}
