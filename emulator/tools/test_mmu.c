/*
 * The extended personality of the KV260 core: kv260/MMU.md.
 *
 * PE mode first (the extension stays invisible), then privilege, the
 * banked stack pointer, translation, precise faults, the TLB, ll.w/sc.w, ll.d/sc.d
 * and double faults. Instructions are hand-encoded; the physical memory is
 * a flat 4 MiB RAM.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../src/c33.h"

#define RAM_SIZE  0x400000u
#define TTBR      0x400u
#define HANDLERS  0x8000u          /* vector v at HANDLERS + v * 16 */
#define KCODE     0x1000u
#define KSTACK    0x7000u
#define ROOT1     0x100000u
#define L2_1      0x101000u
#define ROOT2     0x102000u
#define L2_2      0x103000u

/* User window, VA 0x40000000 + page * 0x1000. */
#define UVA(page) (0x40000000u + (page) * 0x1000u)
#define UPA(page) (0x200000u + (page) * 0x1000u)
enum {
	PG_CODE = 0, PG_DATA = 1, PG_STACK2 = 2, PG_HOLE = 3, PG_STACK = 4,
	PG_NOA = 5, PG_NOD = 6, PG_RO = 7, PG_SUPER = 8
};

/* Encodings, from c33-epson-elf-objdump over every halfword. */
#define LDW_R_RB(rd, rb)   (0x3000u | (rb) << 4 | (rd))   /* ld.w %rd,[%rb] */
#define LDW_RB_R(rb, rs)   (0x3c00u | (rb) << 4 | (rs))   /* ld.w [%rb],%rs */
#define LDW_R_RBP(rd, rb)  (0x3100u | (rb) << 4 | (rd))   /* ld.w %rd,[%rb]+ */
#define LDB_RB_R(rb, rs)   (0x3400u | (rb) << 4 | (rs))   /* ld.b [%rb],%rs */
#define PUSHN(n)           (0x0200u | (n))
#define PUSH(r)            (0x0010u | (r))
#define PSRSET(n)          (0xbf40u | (n))
#define PSRCLR(n)          (0xbf80u | (n))
#define LD_SREG_R(s, rs)   (0xa000u | (rs) << 4 | (s))     /* ld.w %sreg,%rs */
#define LD_R_SREG(rd, s)   (0xa400u | (s) << 4 | (rd))     /* ld.w %rd,%sreg */
#define INT(n)             (0x0480u | (n))
#define CALLD_R(r)         (0x0700u | (r))
#define JP(d)              (0x1e00u | ((d) & 0xffu))
#define BSET(rb, bit)      (0xb000u | (rb) << 4 | (bit))
#define EXT(imm)           (0xc000u | (imm))
#define LDI(rd, imm)       (0x6c00u | ((imm) & 0x3fu) << 4 | (rd))
#define RETI 0x04c0u
#define RETD 0x0440u
#define BRK  0x0400u
#define HALT 0x0080u
#define NOP  0x0000u
#define LLW(rd, rb)        (0xaf00u | (rb) << 4 | (rd))
#define SCW(rs, rb)        (0x0500u | (rb) << 4 | (rs))
#define LLD(rd, rb)        (0xee00u | (rb) << 4 | (rd))
#define SCD(rs, rb)        (0xef00u | (rb) << 4 | (rs))
#define TLBI_VA(r)         (0x0300u | (r))
#define TLBI_ALL           0x0320u
#define FENCE              0x0330u

static uint8_t ram[RAM_SIZE];
static struct c33 c;
static int fails;

static uint32_t tr(void *ctx, uint32_t a, unsigned sz)
{
	uint32_t v = 0;
	for (unsigned i = 0; i < sz; i++)
		v |= (uint32_t)ram[(a + i) & (RAM_SIZE - 1)] << (8 * i);
	return v;
}

static void tw(void *ctx, uint32_t a, unsigned sz, uint32_t v)
{
	for (unsigned i = 0; i < sz; i++)
		ram[(a + i) & (RAM_SIZE - 1)] = (uint8_t)(v >> (8 * i));
}

static void put16(uint32_t pa, uint16_t v) { tw(NULL, pa, 2, v); }
static void put32(uint32_t pa, uint32_t v) { tw(NULL, pa, 4, v); }
static uint32_t get32(uint32_t pa) { return tr(NULL, pa, 4); }

static void check(const char *what, uint32_t got, uint32_t want)
{
	printf("%-62s %s\n", what, got == want ? "ok" : "FAIL");
	if (got != want) {
		printf("    got 0x%08x, wanted 0x%08x\n", got, want);
		fails++;
	}
}

static uint32_t handler(unsigned v) { return HANDLERS + v * 16; }
static uint32_t pte(uint32_t pa, uint32_t flags) { return (pa >> 12) << 10 | flags; }

#define KERNEL_FLAGS (PTE_V | PTE_R | PTE_W | PTE_X | PTE_A | PTE_D | PTE_G)
#define URW (PTE_V | PTE_R | PTE_W | PTE_U | PTE_A | PTE_D)

static void map_user(uint32_t l2, unsigned page, uint32_t pa, uint32_t flags)
{
	put32(l2 + page * 4, pte(pa, flags));
}

/* A fresh machine: reset, vectors, the page tables; translation off. */
static void setup(bool extended)
{
	memset(&c, 0, sizeof c);
	memset(ram, 0, sizeof ram);
	c.bus.read = tr;
	c.bus.write = tw;
	c.extended = extended;
	c33_reset(&c, KCODE);
	c.sr[SR_TTBR] = TTBR;
	for (unsigned v = 0; v < 256; v++)
		put32(TTBR + v * 4, handler(v));
	c.sr[SR_SP] = KSTACK;
	c.sp_initialized = true;

	/* Kernel: one global identity megapage over all of RAM. */
	put32(ROOT1 + 0 * 4, pte(0, KERNEL_FLAGS));
	put32(ROOT1 + 0x100 * 4, pte(L2_1, PTE_V));
	map_user(L2_1, PG_CODE, UPA(PG_CODE), PTE_V | PTE_R | PTE_X | PTE_U | PTE_A);
	map_user(L2_1, PG_DATA, UPA(PG_DATA), URW);
	map_user(L2_1, PG_STACK2, UPA(PG_STACK2), URW);
	map_user(L2_1, PG_STACK, UPA(PG_STACK), URW);
	map_user(L2_1, PG_NOA, UPA(PG_NOA), URW & ~PTE_A);
	map_user(L2_1, PG_NOD, UPA(PG_NOD), URW & ~PTE_D);
	map_user(L2_1, PG_RO, UPA(PG_RO), PTE_V | PTE_R | PTE_U | PTE_A);
	map_user(L2_1, PG_SUPER, UPA(PG_SUPER), URW & ~PTE_U);

	/* A second address space: the data page maps elsewhere. */
	put32(ROOT2 + 0 * 4, pte(0, KERNEL_FLAGS));
	put32(ROOT2 + 0x100 * 4, pte(L2_2, PTE_V));
	map_user(L2_2, PG_CODE, UPA(PG_CODE), PTE_V | PTE_R | PTE_X | PTE_U | PTE_A);
	map_user(L2_2, PG_DATA, UPA(0x10), URW);
	c.sr[SR_PTBR] = ROOT1 | 1;
}

static void mmu_on(void) { c.sr[SR_MMUCR] = MMUCR_E; }

/* Enter user mode at pc with the given user stack: the state after reti. */
static void to_user(uint32_t pc, uint32_t usp, uint32_t psr)
{
	c.sp_other = c.sr[SR_SP];
	c.sr[SR_SP] = usp;
	c.sr[SR_PSR] = PSR_U | psr;
	c.pc = pc;
}

static void step(unsigned n)
{
	while (n--)
		c33_step(&c);
}

/* ---- PE mode -------------------------------------------------------- */

static void test_pe_mode(void)
{
	printf("\nPE mode keeps the extension invisible\n");
	setup(false);
	put16(KCODE, LLW(1, 2));
	step(1);
	check("ll.w raises undefined instruction (vector 3)", c.pc, handler(3));
	check("IDIR records the word", c.sr[SR_IDIR] & 0xffff, LLW(1, 2));

	static const uint16_t new_words[] = {
		SCW(1, 2), TLBI_VA(1), TLBI_ALL, FENCE, 0x0310u,
		0x0412u, 0x0674u, 0x07f3u, 0xe6f1u, 0xe713u, 0xe011u,
		0xf012u, 0xf134u, 0xf256u, 0xf378u, 0xf49au, 0xf5bcu,
		0xf6deu, 0xf7f0u, 0xf812u, 0xf934u, 0xfa56u,
		0xfb01u, 0xfc1fu, 0xfd77u, 0xfe59u
	};
	for (unsigned i = 0; i < sizeof new_words / sizeof new_words[0]; i++) {
		setup(false);
		put16(KCODE, new_words[i]);
		step(1);
		char what[80];
		snprintf(what, sizeof what, "0x%04x is undefined", new_words[i]);
		check(what, c.pc, handler(3));
	}

	setup(false);
	c.r[1] = 0xffffffffu;
	put16(KCODE, LD_SREG_R(SR_SOR, 1));
	put16(KCODE + 2, LD_SREG_R(SR_DP, 1));
	put16(KCODE + 4, LD_SREG_R(SR_USP, 1));
	step(3);
	check("writes to unimplemented special registers are NOPs",
	      c.sr[SR_SOR] | c.sr[SR_DP] | c.sp_other, 0);

	setup(false);
	put32(KSTACK - 8, PSR_U | PSR_Z);
	put32(KSTACK - 4, KCODE + 0x100);
	c.sr[SR_SP] = KSTACK - 8;
	put16(KCODE, RETI);
	step(1);
	check("reti masks PSR bit 12", c.sr[SR_PSR], PSR_Z);
	check("reti returns", c.pc, KCODE + 0x100);
}

/* ---- privilege and stacks -------------------------------------------- */

static void test_reset_state(void)
{
	printf("\nextended reset state\n");
	setup(true);
	check("PSR is supervisor", c.sr[SR_PSR], 0);
	check("MMUCR is off", c.sr[SR_MMUCR], 0);
	c.r[1] = 0xffffffffu;
	put16(KCODE, LD_SREG_R(SR_MMUCR, 1));
	put16(KCODE + 2, LD_SREG_R(SR_PSR, 1));
	put16(KCODE + 4, LD_SREG_R(SR_PTBR, 1));
	step(3);
	check("MMUCR keeps only E", c.sr[SR_MMUCR], MMUCR_E);
	check("ld.w %psr leaves U clear", c.sr[SR_PSR] & PSR_U, 0);
	check("PTBR bits 11-8 read as zero", c.sr[SR_PTBR], 0xfffff0ffu);
}

static void test_reti_to_user(void)
{
	printf("\nreti to user mode and back through int\n");
	setup(true);
	put32(KSTACK - 8, PSR_U | PSR_IE);
	put32(KSTACK - 4, UPA(PG_CODE));
	c.sr[SR_SP] = KSTACK - 8;
	c.r[1] = UPA(PG_STACK) + 0x100;
	put16(KCODE, LD_SREG_R(SR_USP, 1));
	put16(KCODE + 2, RETI);
	step(2);
	check("PSR.U set by reti", c.sr[SR_PSR], PSR_U | PSR_IE);
	check("user SP is the USP bank", c.sr[SR_SP], UPA(PG_STACK) + 0x100);
	check("SSP bank holds the popped kernel stack", c.sp_other, KSTACK);

	c.r[1] = 0x12345678;
	put16(UPA(PG_CODE), PUSH(1));
	put16(UPA(PG_CODE) + 2, INT(0));
	step(2);
	check("user push lands on the user stack",
	      get32(UPA(PG_STACK) + 0xfc), 0x12345678);
	check("int 0 enters vector 12", c.pc, handler(12));
	check("handler runs in supervisor mode", c.sr[SR_PSR] & (PSR_U | PSR_IE), 0);
	check("frame is on the kernel stack", c.sr[SR_SP], KSTACK - 8);
	check("frame return PC", get32(KSTACK - 4), UPA(PG_CODE) + 4);
	check("frame PSR keeps U", get32(KSTACK - 8), PSR_U | PSR_IE);
	put16(handler(12), LD_R_SREG(2, SR_USP));
	put16(handler(12) + 2, RETI);
	step(1);
	check("%usp reads the user bank", c.r[2], UPA(PG_STACK) + 0xfc);
	step(1);
	check("reti returns to user mode", c.sr[SR_PSR] & PSR_U, PSR_U);
	check("user SP restored", c.sr[SR_SP], UPA(PG_STACK) + 0xfc);
	check("kernel SP restored", c.sp_other, KSTACK);
}

static void test_privilege(void)
{
	static const struct { const char *name; uint16_t insn; uint32_t r1; } cases[] = {
		{ "psrclr 4", PSRCLR(4), 0 },
		{ "psrset 4", PSRSET(4), 0 },
		{ "ld.w %psr,%r1 changing IE", LD_SREG_R(SR_PSR, 1), 0 },
		{ "ld.w %psr,%r1 changing IL", LD_SREG_R(SR_PSR, 1), PSR_IE | 3u << 8 },
		{ "ld.w %ttbr,%r1", LD_SREG_R(SR_TTBR, 1), 0 },
		{ "ld.w %r1,%ttbr", LD_R_SREG(1, SR_TTBR), 0 },
		{ "ld.w %r1,%ptbr", LD_R_SREG(1, SR_PTBR), 0 },
		{ "ld.w %mmucr,%r1", LD_SREG_R(SR_MMUCR, 1), 0 },
		{ "ld.w %usp,%r1", LD_SREG_R(SR_USP, 1), 0 },
		{ "ld.w %r1,%ssp", LD_R_SREG(1, SR_SSP), 0 },
		{ "ld.w %r1,%cpuid", LD_R_SREG(1, SR_CPUID), 0 },
		{ "reti", RETI, 0 },
		{ "retd", RETD, 0 },
		{ "brk", BRK, 0 },
		{ "halt", HALT, 0 },
		{ "tlbi.all", TLBI_ALL, 0 },
		{ "tlbi.va %r1", TLBI_VA(1), 0 },
	};

	printf("\nprivileged operations from user mode raise vector 5\n");
	for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		setup(true);
		put16(UPA(PG_CODE), cases[i].insn);
		to_user(UPA(PG_CODE), UPA(PG_STACK) + 0x100, PSR_IE);
		c.r[1] = cases[i].r1;
		step(1);
		char what[80];
		snprintf(what, sizeof what, "%s: vector 5, FSR, FAR, state kept", cases[i].name);
		bool ok = c.pc == handler(5) &&
			  c.sr[SR_FSR] == (C33_FAULT_PRIVILEGE | 1u << 6) &&
			  c.sr[SR_FAR] == UPA(PG_CODE) &&
			  get32(KSTACK - 4) == UPA(PG_CODE) &&
			  get32(KSTACK - 8) == (PSR_U | PSR_IE) &&
			  c.sp_other == UPA(PG_STACK) + 0x100 &&
			  c.r[1] == cases[i].r1 && !c.halted;
		check(what, ok, 1);
	}

	printf("\noperations allowed in user mode\n");
	setup(true);
	c.r[1] = 0xabcd0000;
	c.r[2] = PSR_U | PSR_IE | PSR_Z | PSR_C;
	put16(UPA(PG_CODE), PSRSET(1));
	put16(UPA(PG_CODE) + 2, LD_SREG_R(SR_TP, 1));
	put16(UPA(PG_CODE) + 4, LD_R_SREG(3, SR_TP));
	put16(UPA(PG_CODE) + 6, LD_R_SREG(4, SR_PSR));
	put16(UPA(PG_CODE) + 8, LD_SREG_R(SR_PSR, 2));
	put16(UPA(PG_CODE) + 10, FENCE);
	put16(UPA(PG_CODE) + 12, 0x2e45);	/* ld.w %r5,%r4; 4 is %ptbr's number */
	to_user(UPA(PG_CODE), UPA(PG_STACK) + 0x100, PSR_IE);
	step(7);
	check("seven user instructions complete", c.pc, UPA(PG_CODE) + 14);
	check("ld.w %rd,%rs is not a special-register access", c.r[5], PSR_U | PSR_IE | PSR_Z);
	check("%tp written and read in user mode", c.r[3], 0xabcd0000);
	check("PSR readable in user mode", c.r[4], PSR_U | PSR_IE | PSR_Z);
	check("ld.w %psr changes only the flags", c.sr[SR_PSR], PSR_U | PSR_IE | PSR_Z | PSR_C);
}

static void test_interrupt_from_user(void)
{
	printf("\nan interrupt in user mode uses the kernel stack\n");
	setup(true);
	put16(UPA(PG_CODE), NOP);
	to_user(UPA(PG_CODE), 0xdead0000u, PSR_IE);
	c33_raise_irq(&c, 20, 3);
	step(1);
	check("interrupt handler entered", c.pc, handler(20) + 2);
	check("IL set, U and IE clear", c.sr[SR_PSR], 3u << 8);
	check("frame on the kernel stack", get32(KSTACK - 4), UPA(PG_CODE));
	check("any user SP value is harmless", c.sp_other, 0xdead0000u);
}

/* ---- translation ------------------------------------------------------ */

/* Run one user instruction at the start of the code page with the MMU on. */
static void user_insn(uint16_t insn)
{
	setup(true);
	mmu_on();
	put16(UPA(PG_CODE), insn);
	put16(UPA(PG_CODE) + 2, NOP);
	to_user(UVA(PG_CODE), UVA(PG_STACK) + 0x800, PSR_IE);
}

static void expect_fault(const char *what, uint32_t far, unsigned cause,
			 unsigned access, uint32_t ret)
{
	char buf[120];
	snprintf(buf, sizeof buf, "%s: vector 4", what);
	check(buf, c.pc, handler(4));
	snprintf(buf, sizeof buf, "%s: FSR", what);
	check(buf, c.sr[SR_FSR], cause | access << 4 | 1u << 6);
	snprintf(buf, sizeof buf, "%s: FAR", what);
	check(buf, c.sr[SR_FAR], far);
	snprintf(buf, sizeof buf, "%s: saved PC", what);
	check(buf, get32(KSTACK - 4), ret);
}

static void test_translation(void)
{
	printf("\ntranslated loads and stores\n");
	user_insn(LDW_R_RB(1, 2));
	put32(UPA(PG_DATA) + 0x10, 0xcafef00d);
	c.r[2] = UVA(PG_DATA) + 0x10;
	step(1);
	check("user load through a second-level entry", c.r[1], 0xcafef00d);

	user_insn(LDW_RB_R(2, 1));
	c.r[1] = 0x600df00d;
	c.r[2] = UVA(PG_DATA) + 0x20;
	step(1);
	check("user store reaches the physical page", get32(UPA(PG_DATA) + 0x20), 0x600df00d);

	setup(true);
	mmu_on();
	put16(KCODE, LDW_R_RB(1, 2));
	put32(0x3000, 0x11223344);
	c.r[2] = 0x3000;
	step(1);
	check("supervisor code and data through the global megapage", c.r[1], 0x11223344);

	printf("\npage faults\n");
	user_insn(LDW_R_RB(1, 2));
	c.r[1] = 0x5a5a5a5a;
	c.r[2] = UVA(PG_HOLE) + 4;
	step(1);
	expect_fault("second-level entry invalid", UVA(PG_HOLE) + 4,
		     C33_FAULT_LEAF_INVALID, 1, UVA(PG_CODE));
	check("destination register unchanged", c.r[1], 0x5a5a5a5a);

	user_insn(LDW_R_RB(1, 2));
	c.r[2] = 0x80000000u;
	step(1);
	expect_fault("root entry invalid", 0x80000000u, C33_FAULT_ROOT_INVALID, 1, UVA(PG_CODE));

	user_insn(LDW_RB_R(2, 1));
	c.r[2] = UVA(PG_RO);
	step(1);
	expect_fault("store to a read-only page", UVA(PG_RO), C33_FAULT_PERMISSION, 2, UVA(PG_CODE));

	user_insn(LDW_R_RB(1, 2));
	c.r[2] = UVA(PG_SUPER);
	step(1);
	expect_fault("user load from a supervisor page", UVA(PG_SUPER), C33_FAULT_USER, 1, UVA(PG_CODE));

	user_insn(LDW_R_RB(1, 2));
	c.r[2] = UVA(PG_NOA);
	step(1);
	expect_fault("load with A clear", UVA(PG_NOA), C33_FAULT_ACCESSED, 1, UVA(PG_CODE));

	user_insn(LDW_R_RB(1, 2));
	put32(UPA(PG_NOD), 0x77);
	c.r[2] = UVA(PG_NOD);
	step(1);
	check("load with D clear succeeds", c.r[1], 0x77);
	user_insn(LDW_RB_R(2, 1));
	c.r[2] = UVA(PG_NOD);
	step(1);
	expect_fault("store with D clear", UVA(PG_NOD), C33_FAULT_DIRTY, 2, UVA(PG_CODE));

	user_insn(BSET(2, 0));
	c.r[2] = UVA(PG_RO);
	step(1);
	expect_fault("bset on a read-only page checks as a store", UVA(PG_RO),
		     C33_FAULT_PERMISSION, 3, UVA(PG_CODE));

	user_insn(NOP);
	put32(ROOT1 + 0x200 * 4, pte(0x1000, PTE_V | PTE_R | PTE_A));
	put16(UPA(PG_CODE), LDW_R_RB(1, 2));
	c.r[2] = 0x80000000u;
	step(1);
	expect_fault("misaligned megapage", 0x80000000u, C33_FAULT_MEGAPAGE, 1, UVA(PG_CODE));

	user_insn(LDW_R_RB(1, 2));
	put32(ROOT1 + 0x201 * 4, 1u << 30 | PTE_V | PTE_R | PTE_U | PTE_A);
	c.r[2] = 0x80400000u;
	step(1);
	expect_fault("physical address above 32 bits", 0x80400000u, C33_FAULT_PHYSICAL, 1, UVA(PG_CODE));

	printf("\nsupervisor fetch from a user page\n");
	setup(true);
	mmu_on();
	c.pc = UVA(PG_CODE);
	step(1);
	check("vector 4", c.pc, handler(4));
	check("FSR: user page, fetch, supervisor", c.sr[SR_FSR], C33_FAULT_USER);
}

static void test_precise(void)
{
	printf("\nprecise restart (MMU.md 5.4)\n");

	user_insn(LDW_R_RBP(1, 2));
	c.r[1] = 0x1111;
	c.r[2] = UVA(PG_HOLE);
	step(1);
	check("post-increment fault: vector 4", c.pc, handler(4));
	check("post-increment fault: base register unchanged", c.r[2], UVA(PG_HOLE));
	check("post-increment fault: destination unchanged", c.r[1], 0x1111);

	/* pushn %r3 from 0x40004008: two stores land, the third faults. */
	user_insn(PUSHN(3));
	c.sr[SR_SP] = UVA(PG_STACK) + 8;
	put32(UPA(PG_STACK) + 4, 0xaaaaaaaa);
	put32(UPA(PG_STACK) + 0, 0xbbbbbbbb);
	c.r[0] = 0; c.r[1] = 1; c.r[2] = 2; c.r[3] = 3;
	step(1);
	expect_fault("pushn across a page", UVA(PG_HOLE) + 0xffc,
		     C33_FAULT_LEAF_INVALID, 2, UVA(PG_CODE));
	check("pushn: user SP unchanged", c.sp_other, UVA(PG_STACK) + 8);
	check("pushn: first store undone", get32(UPA(PG_STACK) + 4), 0xaaaaaaaa);
	check("pushn: second store undone", get32(UPA(PG_STACK) + 0), 0xbbbbbbbb);

	/* call.d at the end of the code page; the slot is in the data page,
	   which is not executable. */
	user_insn(NOP);
	put16(UPA(PG_CODE) + 0xffe, CALLD_R(1));
	c.pc = UVA(PG_CODE) + 0xffe;
	c.r[1] = UVA(PG_CODE) + 0x100;
	put32(UPA(PG_STACK) + 0x7fc, 0xcccccccc);
	step(2);
	expect_fault("delay slot fetch", UVA(PG_DATA), C33_FAULT_PERMISSION, 0,
		     UVA(PG_CODE) + 0xffe);
	check("call.d: user SP unchanged", c.sp_other, UVA(PG_STACK) + 0x800);
	check("call.d: return address not pushed", get32(UPA(PG_STACK) + 0x7fc), 0xcccccccc);

	user_insn(EXT(0));
	put16(UPA(PG_CODE) + 2, LDW_R_RB(1, 2));
	c.r[2] = UVA(PG_HOLE);
	step(2);
	expect_fault("ext then load", UVA(PG_HOLE), C33_FAULT_LEAF_INVALID, 1, UVA(PG_CODE));

	printf("\nrepair with tlbi.va and retry (MMU.md 5.6)\n");
	user_insn(LDW_R_RB(1, 2));
	put32(UPA(PG_NOA), 0x4242);
	c.r[2] = UVA(PG_NOA);
	put16(handler(4), RETI);
	step(1);
	check("first access faults on A", c.sr[SR_FSR] & 0xf, C33_FAULT_ACCESSED);
	map_user(L2_1, PG_NOA, UPA(PG_NOA), URW);
	step(2);
	check("without tlbi the stale entry faults again", c.pc, handler(4));
	put16(handler(4), TLBI_VA(2));
	put16(handler(4) + 2, RETI);
	step(3);
	check("after tlbi.va the retry loads", c.r[1], 0x4242);
	check("and continues in user mode", c.pc, UVA(PG_CODE) + 2);
}

static void test_asid(void)
{
	printf("\naddress spaces\n");
	user_insn(LDW_R_RB(1, 2));
	put16(UPA(PG_CODE) + 2, LDW_R_RB(3, 2));
	put32(UPA(PG_DATA), 0x1111);
	put32(UPA(0x10), 0x2222);
	c.r[2] = UVA(PG_DATA);
	step(1);
	c.sr[SR_PTBR] = ROOT2 | 2;
	step(1);
	check("ASID 1 loads from its own page", c.r[1], 0x1111);
	check("ASID 2 loads from its own page without a flush", c.r[3], 0x2222);
}

static void test_llsc(void)
{
	printf("\nll.w and sc.w\n");
	setup(true);
	mmu_on();
	put32(0x3000, 5);
	c.r[2] = 0x3000;
	c.r[3] = 9;
	put16(KCODE, LLW(1, 2));
	put16(KCODE + 2, SCW(3, 2));
	step(2);
	check("ll.w loads", c.r[1], 5);
	check("sc.w stores with the reservation", get32(0x3000), 9);
	check("sc.w sets Z on success", c.sr[SR_PSR] & PSR_Z, PSR_Z);

	put16(KCODE + 4, SCW(1, 2));
	step(1);
	check("a second sc.w fails", get32(0x3000), 9);
	check("and clears Z", c.sr[SR_PSR] & PSR_Z, 0);

	setup(true);
	put32(0x3000, 5);
	c.r[2] = 0x3000;
	c.r[3] = 9;
	put16(KCODE, LLW(1, 2));
	put16(KCODE + 2, INT(0));
	put16(KCODE + 4, SCW(3, 2));
	put16(handler(12), RETI);
	step(4);
	check("an exception and reti clear the reservation", get32(0x3000), 5);

	setup(true);
	put32(0x3000, 5);
	c.r[2] = 0x3000;
	c.r[4] = 0x3010;
	put16(KCODE, LLW(1, 2));
	put16(KCODE + 2, SCW(3, 4));
	step(2);
	check("sc.w to another line fails", c.sr[SR_PSR] & PSR_Z, 0);

	setup(true);
	put16(KCODE, EXT(0));
	put16(KCODE + 2, LLW(1, 2));
	step(2);
	check("ext before ll.w is undefined", c.pc, handler(3));

	user_insn(LLW(1, 2));
	put16(UPA(PG_CODE) + 2, SCW(3, 2));
	c.r[2] = UVA(PG_RO);
	step(2);
	expect_fault("sc.w on a read-only page", UVA(PG_RO), C33_FAULT_PERMISSION, 2,
		     UVA(PG_CODE) + 2);
}

static void test_llsc_pair(void)
{
	printf("\nll.d and sc.d\n");
	setup(true);
	mmu_on();
	put32(0x3008, 5);
	put32(0x300c, 6);
	c.r[1] = 0x3008;
	c.r[4] = 9;
	c.r[5] = 10;
	c.r[6] = 0x3008;
	put16(KCODE, LLD(0, 1));
	put16(KCODE + 2, SCD(4, 6));
	put16(KCODE + 4, SCD(0, 6));
	step(1);
	check("ll.d loads the low word", c.r[0], 5);
	check("ll.d loads the high word over the base", c.r[1], 6);
	step(1);
	check("sc.d stores the low word", get32(0x3008), 9);
	check("sc.d stores the high word", get32(0x300c), 10);
	check("sc.d sets Z on success", c.sr[SR_PSR] & PSR_Z, PSR_Z);
	step(1);
	check("a second sc.d fails", get32(0x3008), 9);
	check("and clears Z", c.sr[SR_PSR] & PSR_Z, 0);

	setup(true);
	put32(0x3000, 5);
	c.r[2] = 0x3004;
	put16(KCODE, LLD(0, 2));
	step(1);
	check("ll.d on a word boundary is misaligned", c.pc, handler(6));

	setup(true);
	put16(KCODE, LLD(1, 2));
	step(1);
	check("ll.d with an odd register is undefined", c.pc, handler(3));
	setup(true);
	put16(KCODE, SCD(1, 2));
	step(1);
	check("sc.d with an odd register is undefined", c.pc, handler(3));

	user_insn(LLD(0, 2));
	put16(UPA(PG_CODE) + 2, SCD(4, 2));
	c.r[2] = UVA(PG_RO) + 8;
	step(2);
	expect_fault("sc.d on a read-only page", UVA(PG_RO) + 8, C33_FAULT_PERMISSION, 2,
		     UVA(PG_CODE) + 2);
}

static void test_double_fault(void)
{
	printf("\ndouble faults stop the core (MMU.md 4.5)\n");
	user_insn(INT(0));
	c.sp_other = UVA(PG_HOLE) + 0x10;
	c.r[5] = 0x5555;
	step(1);
	check("unmapped kernel stack: halted", c.halted, 1);
	check("stage 1", c.df_stage, 1);
	check("failing frame address", c.df_address, UVA(PG_HOLE) + 0xc);
	check("recorded vector", c.df_vector, 12);
	check("recorded return PC", c.df_pc, UVA(PG_CODE) + 2);
	check("PSR unchanged", c.sr[SR_PSR], PSR_U | PSR_IE);
	check("registers unchanged", c.r[5], 0x5555);

	user_insn(INT(1));
	put32(TTBR + 13 * 4, UVA(PG_HOLE));
	step(1);
	check("unmapped handler: halted", c.halted, 1);
	check("stage 3", c.df_stage, 3);
	check("failing handler address", c.df_address, UVA(PG_HOLE));
	check("kernel stack untouched", c.sp_other, KSTACK);
}

static void test_cpuid(void)
{
	printf("\ncore number\n");
	setup(true);
	c.sr[SR_CPUID] = 3;
	put16(KCODE, LD_R_SREG(1, SR_CPUID));
	step(1);
	check("CPUID reads as the core number", c.r[1], 3);
}

static void test_zcount(void)
{
	unsigned mismatches = 0;
	for (unsigned i = 0; i < 32; ++i) {
		unsigned rd = i & 15;
		for (unsigned n = 0; n <= 32; ++n) {
			user_insn(0x02e0 | i);
			uint32_t psr = c.sr[SR_PSR] |= 15;
			c.r[rd] = n == 32 ? 0 : i & 16 ? UINT32_MAX << n : UINT32_MAX >> n;
			step(1);
			if (c.r[rd] != n || c.sr[SR_PSR] != psr || c.pc != UVA(PG_CODE) + 2)
				++mismatches;
		}
	}
	check("clz.w and ctz.w on every register and count", mismatches, 0);
	user_insn(0xc000);
	put16(UPA(PG_CODE) + 2, 0x02e4);
	step(2);
	check("prefixed clz.w is undefined", c.pc, handler(3));
}

static void test_reserved_words(void)
{
	static const uint16_t bases[] = {
		0x0060, 0x0070, 0x0160, 0x0170, 0x0260, 0x0270, 0x0360, 0x0370,
		0x01e0, 0x01f0, 0x0380, 0x0390, 0x03d0, 0x03f0, 0x07c0, 0x07e0,
		0xbf60, 0xbf70, 0xbfa0, 0xbfb0, 0x03a0, 0x03b0
	};
	unsigned mismatches = 0;
	for (unsigned i = 0; i < sizeof bases / sizeof *bases; ++i)
		for (unsigned rd = 0; rd < 16; ++rd) {
			user_insn(bases[i] | rd);
			step(1);
			if (c.pc != handler(3) || get32(KSTACK - 4) != UVA(PG_CODE) + 2 ||
			    (c.sr[SR_IDIR] & 0xffff) != (bases[i] | rd))
				++mismatches;
		}
	check("all 352 vacated scalar words trap", mismatches, 0);
}

static void test_fill(void)
{
	unsigned mismatches = 0;
	uint32_t va = UVA(PG_DATA) + 0xff0, pa = UPA(PG_DATA) + 0xff0;

	printf("\nreplicated word stores\n");
	for (unsigned base = 0; base < 16; ++base)
		for (unsigned src = 0; src < 16; ++src) {
			user_insn(0xf800 | (base << 4) | src);
			c.r[src] = 0x39a8f24e;
			c.r[base] = va;
			c.sr[SR_PSR] |= PSR_N | PSR_C | PSR_V;
			uint32_t word = c.r[src], psr = c.sr[SR_PSR];
			put32(pa - 4, 0x31415926);
			put32(pa + 16, 0x27182818);
			step(1);
			if (c.r[base] != va + 16 || c.sr[SR_PSR] != psr ||
			    c.pc != UVA(PG_CODE) + 2 || (src != base && c.r[src] != word) ||
			    get32(pa - 4) != 0x31415926 || get32(pa + 16) != 0x27182818)
				++mismatches;
			for (unsigned off = 0; off < 16; off += 4)
				if (get32(pa + off) != word)
					++mismatches;
		}
	check("all 256 fill.w encodings at page end", mismatches, 0);
	for (unsigned off = 1; off < 16; ++off) {
		user_insn(0xf867);
		c.r[6] = va + off;
		c.r[7] = 0x55aabbcc;
		put32(pa + 12, 0x12345678);
		step(1);
		if (c.pc != handler(6) || get32(KSTACK - 4) != UVA(PG_CODE) ||
		    c.r[6] != va + off || get32(pa + 12) != 0x12345678)
			++mismatches;
	}
	check("misaligned fill.w traps before any store or update", mismatches, 0);
	user_insn(0xf867);
	c.r[6] = UVA(PG_RO);
	c.r[7] = 0x12345678;
	put32(UPA(PG_RO), 0x76543210);
	step(1);
	expect_fault("read-only fill.w", UVA(PG_RO), C33_FAULT_PERMISSION, 2, UVA(PG_CODE));
	check("faulting fill.w preserves memory", get32(UPA(PG_RO)), 0x76543210);
	check("faulting fill.w preserves base", c.r[6], UVA(PG_RO));
}

static void test_copy(void)
{
	unsigned mismatches = 0;
	uint32_t va = UVA(PG_DATA) + 0xff0, pa = UPA(PG_DATA) + 0xff0;

	printf("\naligned line copies\n");
	for (unsigned base = 0; base < 16; ++base)
		for (unsigned delta = 0; delta < 16; ++delta) {
			user_insn(0xf900 | (base << 4) | delta);
			/* Map 2*va as well, for the aliased encodings. */
			put32(ROOT1 + 0x200 * 4, pte(0, URW));
			c.r[delta] = UVA(PG_STACK2) + 0xff0 - va;
			c.r[base] = va;
			c.sr[SR_PSR] |= PSR_N | PSR_Z | PSR_C | PSR_V;
			uint32_t offset = c.r[delta], psr = c.sr[SR_PSR];
			uint32_t dst = delta == base ? (va + va) & 0x3fffff : pa + offset;
			put32(dst - 4, 0x31415926);
			put32(dst + 16, 0x27182818);
			for (unsigned i = 0; i < 4; ++i)
				put32(pa + 4*i, 0x13579bdf + i);
			step(1);
			if (c.r[base] != va + 16 || c.sr[SR_PSR] != psr ||
			    c.pc != UVA(PG_CODE) + 2 || (delta != base && c.r[delta] != offset) ||
			    get32(dst - 4) != 0x31415926 || get32(dst + 16) != 0x27182818)
				++mismatches;
			for (unsigned i = 0; i < 4; ++i)
				if (get32(dst + 4*i) != 0x13579bdf + i)
					++mismatches;
		}
	check("all 256 copy.w encodings at page end", mismatches, 0);
	for (unsigned off = 1; off < 16; ++off)
		for (unsigned dst = 0; dst <= 1; ++dst) {
			user_insn(0xf9a6);
			c.r[10] = va + (dst ? 0 : off);
			c.r[6] = UVA(PG_STACK2) + (dst ? off : 0) - c.r[10];
			put32(UPA(PG_STACK2), 0xaabbccdd);
			step(1);
			if (c.pc != handler(6) || get32(KSTACK - 4) != UVA(PG_CODE) ||
			    c.r[10] != va + (dst ? 0 : off) || get32(UPA(PG_STACK2)) != 0xaabbccdd)
				++mismatches;
		}
	check("either misaligned address traps before access", mismatches, 0);
	user_insn(0xf9a6);
	c.r[10] = UVA(PG_HOLE);
	c.r[6] = UVA(PG_RO) - c.r[10];
	step(1);
	expect_fault("copy.w source fault first", UVA(PG_HOLE), C33_FAULT_LEAF_INVALID, 1, UVA(PG_CODE));
	user_insn(0xf9a6);
	c.r[10] = va;
	c.r[6] = UVA(PG_RO) - va;
	put32(UPA(PG_RO), 0x76543210);
	step(1);
	expect_fault("copy.w store denied", UVA(PG_RO), C33_FAULT_PERMISSION, 2, UVA(PG_CODE));
	check("copy.w fault preserves destination", get32(UPA(PG_RO)), 0x76543210);
	check("copy.w fault preserves base", c.r[10], va);
}

static void test_copy_unaligned(void)
{
	unsigned mismatches = 0;
	const uint32_t edge = UVA(PG_STACK2), tail = UPA(0x10);

	printf("\nunaligned line copies\n");
	for (unsigned base = 0; base < 16; ++base)
		for (unsigned delta = 0; delta < 16; ++delta) {
			/* Include aliased registers and noncontiguous physical pages. */
			user_insn(0xfa00 | (base << 4) | delta);
			map_user(L2_1, PG_STACK2, tail, URW);
			put32(ROOT1 + 0x200 * 4, pte(0, URW));
			unsigned off = delta == base ? 8 : delta;
			uint32_t va = edge - 16 + off;
			uint32_t dst = delta == base ? (va + va) & 0x3fffff : UPA(PG_STACK);
			c.r[delta] = UVA(PG_STACK) - va;
			c.r[base] = va;
			c.sr[SR_PSR] |= PSR_N | PSR_Z | PSR_C | PSR_V;
			uint32_t displacement = c.r[delta], psr = c.sr[SR_PSR];
			for (unsigned i = 0; i < 16; i++) {
				tw(NULL, UPA(PG_DATA) + 0xff0 + i, 1, 0x70 + i);
				tw(NULL, tail + i, 1, 0x80 + i);
			}
			put32(dst - 4, 0x31415926);
			put32(dst + 16, 0x27182818);
			step(1);
			if (c.r[base] != va + 16 || c.sr[SR_PSR] != psr ||
			    c.pc != UVA(PG_CODE) + 2 || (delta != base && c.r[delta] != displacement) ||
			    get32(dst - 4) != 0x31415926 || get32(dst + 16) != 0x27182818)
				++mismatches;
			for (unsigned i = 0; i < 16; i++)
				if (tr(NULL, dst + i, 1) != 0x70 + off + i)
					++mismatches;
		}
	check("all 256 copyu.w encodings and all source offsets", mismatches, 0);
	user_insn(0xfaa6);
	c.r[10] = UVA(PG_HOLE) - 3;
	c.r[6] = UVA(PG_RO) - c.r[10];
	put32(UPA(PG_RO), 0x1234abcd);
	step(1);
	expect_fault("copyu.w second page first", UVA(PG_HOLE) + 12,
		     C33_FAULT_LEAF_INVALID, 1, UVA(PG_CODE));
	check("copyu.w fault preserves destination", get32(UPA(PG_RO)), 0x1234abcd);
	check("copyu.w fault preserves base", c.r[10], UVA(PG_HOLE) - 3);
	user_insn(0xfab6);
	c.r[11] = UVA(PG_HOLE) + 3;
	c.r[6] = 1;
	step(1);
	check("copyu.w destination alignment before source", c.pc, handler(6));
}

static void test_pixels(void)
{
	unsigned mismatches = 0;

	printf("\npacked pixel operations\n");
	for (unsigned op = 0; op < 2; ++op) {
		for (unsigned j = 0; j < 256; ++j) {
			unsigned rs = j >> 4, rd = j & 15;
			user_insn(0xf000 | op << 8 | j);
			c.r[rd] = 0x0123a55a;
			c.r[rs] = 0xdeadff80;
			c.sr[SR_ALR] = 0x7bff0000;
			c.sr[SR_PSR] |= PSR_Z | PSR_V;
			c.resv_valid = true;
			c.resv_line = 0x3000;
			uint32_t psr = c.sr[SR_PSR];
			uint32_t want = op == 0 ? (rs == rd ? 0x6f578040 : 0x0112532d)
					      : (rs == rd ? 0xffffffff : 0xdfd0ffda);
			step(1);
			if (c.r[rd] != want || (rs != rd && c.r[rs] != 0xdeadff80) ||
			    c.sr[SR_ALR] != 0x7bff0000 || c.sr[SR_PSR] != psr ||
			    !c.resv_valid || c.resv_line != 0x3000 || c.pc != UVA(PG_CODE) + 2)
				++mismatches;
		}
	}
	check("all 512 pixel encodings in user mode", mismatches, 0);
}

static void test_crc32(void)
{
	unsigned mismatches = 0;
	for (unsigned j = 0; j < 256; ++j) {
		unsigned rd = j & 15, rs = j >> 4;
		user_insn(0xf200 | j);
		c.r[rd] = 0xffffffff;
		c.r[rs] = 0x34333231; /* "1234" */
		c.sr[SR_PSR] |= PSR_Z | PSR_V;
		c.sr[SR_ALR] = 0x12843234;
		c.sr[SR_AHR] = 0xbda72378;
		c.resv_valid = true;
		c.resv_line = 0x3000;
		uint32_t psr = c.sr[SR_PSR];
		step(1);
		if (c.r[rd] != (rd == rs ? 0 : 0x641c1f5c) ||
		    (rd != rs && c.r[rs] != 0x34333231) ||
		    c.sr[SR_ALR] != 0x12843234 || c.sr[SR_AHR] != 0xbda72378 ||
		    c.sr[SR_PSR] != psr || !c.resv_valid || c.resv_line != 0x3000 ||
		    c.pc != UVA(PG_CODE) + 2)
			++mismatches;
	}
	check("all 256 crc32.w encodings in user mode", mismatches, 0);
}

static void test_scalar_fp(void)
{
	/* 3.0 op 2.0, including the high word of a double as well as the
	 * low word of a single. Poison everything outside the inputs. */
	static const struct {
		uint8_t op;
		uint64_t left, right, answer;
	} arith[] = {
		{0xf4, 0x40400000, 0x40000000, 0x40a00000},
		{0xf5, 0x40400000, 0x40000000, 0x3f800000},
		{0xf6, 0x40400000, 0x40000000, 0x40c00000},
		{0xf7, 0x40400000, 0x40000000, 0x3fc00000},
		{0xe0, 0x4008000000000000, 0x4000000000000000, 0x4014000000000000},
		{0xe1, 0x4008000000000000, 0x4000000000000000, 0x3ff0000000000000},
		{0xe2, 0x4008000000000000, 0x4000000000000000, 0x4018000000000000},
		{0xe3, 0x4008000000000000, 0x4000000000000000, 0x3ff8000000000000},
	};
	unsigned mismatches = 0;
	printf("\nscalar FP in vector registers\n");
	for (unsigned i = 0; i < sizeof arith / sizeof *arith; ++i) {
		for (unsigned rd = 0; rd < 16; ++rd) {
			unsigned rs = (rd + 9) & 15;
			user_insn(arith[i].op << 8 | rs << 4 | rd);
			memset(c.v, 0xa5, sizeof c.v);
			memcpy(&c.v[rd], &arith[i].left, i < 4 ? 4 : 8);
			memcpy(&c.v[rs], &arith[i].right, i < 4 ? 4 : 8);
			union c33_vector src = c.v[rs];
			union c33_vector want = {{0}};
			memcpy(&want, &arith[i].answer, 8);
			c.r[rd] = 0xdeadbeef;
			c.sr[SR_PSR] |= PSR_Z | PSR_V | PSR_VE;
			c.sr[SR_AHR] = 0xa55a1234;
			c.sr[SR_ALR] = 0xabcd4321;
			c.resv_valid = true;
			c.resv_line = 0x3000;
			uint32_t psr = c.sr[SR_PSR];
			step(1);
			if (memcmp(&c.v[rd], &want, 16) || memcmp(&c.v[rs], &src, 16) ||
			    c.r[rd] != 0xdeadbeef ||
			    c.sr[SR_ALR] != 0xabcd4321 || c.sr[SR_AHR] != 0xa55a1234 ||
			    c.sr[SR_PSR] != psr || !c.resv_valid || c.resv_line != 0x3000 ||
			    c.pc != UVA(PG_CODE) + 2)
				++mismatches;
		}
	}
	check("arithmetic, upper lanes, all 16 register numbers", mismatches, 0);

	user_insn(0xe6ff);                         /* itof.s %s15,%r15 */
	c.r[15] = -7u;
	step(1);
	check("scalar FP with VE clear traps", c.pc, handler(5));
	check("user vector-disabled fault", c.sr[SR_FSR], C33_FAULT_VECTOR | 1 << 6);
	check("fault address", c.sr[SR_FAR], UVA(PG_CODE));
	check("retry the instruction", get32(KSTACK - 4), UVA(PG_CODE));
	check("trap leaves the destination intact", c.v[15].w[0], 0);

	static const uint16_t ops[] = {
		0xe6ff, 0xecff, 0xe0ff, 0xfeff, 0xeaf1, 0xedff, 0xfcf3, 0xe7f4,
		0xfb35, 0xfd56, 0xe56f, 0xe81f, 0xe949, 0xeb92, 0xe49f
	};
	user_insn(ops[0]);
	for (unsigned i = 1; i < sizeof ops / sizeof *ops; ++i)
		put16(UPA(PG_CODE) + i * 2, ops[i]);
	c.r[15] = -7u;
	c.sr[SR_PSR] |= PSR_VE;
	step(4);
	check("in-place widening and doubling", c.v[15].w[1], 0xc02c0000);
	step(4);
	check("signed conversion into GPR", c.r[1], -14u);
	check("narrowing clears the high word", c.v[15].w[1], 0);
	check("bitwise move into GPR", c.r[3], 0xc1600000);
	check("truncation into GPR", c.r[4], -14u);
	step(3);
	check("single compares equal after bit moves", c.sr[SR_PSR] & 15, PSR_Z);
	step(4);
	check("unsigned conversion round-trip", c.r[2], -14u);
	check("double comparison", c.sr[SR_PSR] & 15, PSR_C | PSR_N);
}

static void test_divrem(void)
{
	printf("\nunsigned division\n");
	unsigned mismatches = 0;
	for (unsigned rs = 0; rs < 16; ++rs) {
		for (unsigned rd = 0; rd < 16; ++rd) {
			static const uint32_t divisors[] = {0, 1, 3, 0x10001, 0xffffffff};
			for (unsigned i = 0; i < sizeof divisors / sizeof *divisors; ++i) {
				user_insn(0xf300 | rs << 4 | rd);
				c.r[rd] = 0x87654321;
				c.r[rs] = divisors[i];
				c.sr[SR_PSR] |= PSR_Z | PSR_V;
				c.sr[SR_AHR] = 0xa55a1234;
				c.resv_valid = true;
				c.resv_line = 0x3000;
				uint32_t n = c.r[rd], d = c.r[rs], psr = c.sr[SR_PSR];
				step(1);
				if (c.r[rd] != (d ? n / d : 0) ||
				    c.sr[SR_ALR] != (d ? n % d : n) ||
				    (rs != rd && c.r[rs] != d) || c.sr[SR_AHR] != 0xa55a1234 ||
				    c.sr[SR_PSR] != psr || !c.resv_valid ||
				    c.resv_line != 0x3000 || c.pc != UVA(PG_CODE) + 2)
					++mismatches;
			}
		}
	}
	check("all 256 divremu.w encodings in user mode", mismatches, 0);
}

/* Halfwords and words of the extended core at any address of RAM. */
static void test_unaligned(void)
{
	uint32_t second = UVA(PG_DATA) + 0x1000;

	printf("\nunaligned accesses\n");
	user_insn(LDW_R_RBP(1, 2));
	c.r[2] = UVA(PG_DATA) + 0xe;
	put32(UPA(PG_DATA) + 0xc, 0xddccbbaa);
	put32(UPA(PG_DATA) + 0x10, 0x44332211);
	step(1);
	check("a word across two lines", c.r[1], 0x2211ddcc);
	check("postincrement", c.r[2], UVA(PG_DATA) + 0x12);

	user_insn(LDW_R_RBP(1, 2));
	map_user(L2_1, PG_DATA + 1, UPA(PG_STACK), URW);
	c.r[2] = second - 3;
	put32(UPA(PG_DATA) + 0xffc, 0xddccbbaa);
	put32(UPA(PG_STACK), 0x44332211);
	step(1);
	check("a word on two pages", c.r[1], 0x11ddccbb);

	user_insn(LDW_RB_R(2, 1));
	map_user(L2_1, PG_DATA + 1, UPA(PG_STACK), URW & ~PTE_W);
	c.r[1] = 0x12345678;
	c.r[2] = second - 1;
	put32(UPA(PG_DATA) + 0xffc, 0xddccbbaa);
	step(1);
	check("a store to a read-only second page: vector 4", c.pc, handler(4));
	check("FAR is the first byte there", c.sr[SR_FAR], second);
	check("the first page is unchanged", get32(UPA(PG_DATA) + 0xffc), 0xddccbbaa);

	user_insn(LDW_R_RB(1, 2));
	c.r[2] = UVA(PG_DATA) + 2;
	c.no_ram_banks = 1;
	step(1);
	check("outside RAM: vector 6", c.pc, handler(6));
	check("saved PC is the load", get32(KSTACK - 4), UVA(PG_CODE));
}

/* Vector instructions: a pair of halfwords in user mode, with PSR.VE. */
static void vector_pair(uint16_t p, uint16_t insn)
{
	user_insn(EXT(p & 0x1fff));
	put16(UPA(PG_CODE) + 2, 0xf000u | insn);
	c.sr[SR_PSR] |= PSR_VE;
	for (unsigned i = 0; i < 16; i++) {
		c.v[1].b[i] = i * 17;
		c.v[2].b[i] = 255 - i;
	}
}

static void check_vector(const char *what, const union c33_vector *v,
			 uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3)
{
	const uint32_t want[] = {w0, w1, w2, w3};

	for (unsigned i = 0; i < 4; i++)
		if (v->w[i] != want[i]) {
			printf("    word %u: got 0x%08x, wanted 0x%08x\n", i, v->w[i], want[i]);
			check(what, 0, 1);
			return;
		}
	check(what, 0, 0);
}

/* The bytes n to n + 3 of (a * b + a) >> 8 for the registers of vector_pair. */
#define MULA1(n) ((uint32_t)((n) * 17 * (255 - (n)) + (n) * 17) >> 8)
#define MULA(n) (MULA1(n) | MULA1((n) + 1) << 8 | MULA1((n) + 2) << 16 | MULA1((n) + 3) << 24)

static void test_vector(void)
{
	/* %v3 = %v1 op %v2, where %v1 holds 00 11 22 ... ff and %v2 holds
	 * ff fe fd ... f0, the lowest byte first. */
	static const struct {
		const char *name;
		uint16_t p, insn;
		uint32_t want[4];
	} ops[] = {
		{"vadd.b",   0x002, 0x013, {0x2f1f0fff, 0x6f5f4f3f, 0xaf9f8f7f, 0xefdfcfbf}},
		{"vsub.b",   0x042, 0x013, {0x37251301, 0x7f6d5b49, 0xc7b5a391, 0x0ffdebd9}},
		{"vcgt.b",   0x082, 0x013, {0x00000000, 0x00000000, 0x00000000, 0xff000000}},
		{"vmuln.b",  0x222, 0x013, {0x32221100, 0x74645343, 0xb3a39484, 0xf0e1d2c2}},
		{"vadds.b",  0x202, 0x013, {0xffffffff, 0xffffffff, 0xffffffff, 0xffffffff}},
		{"vzipl.b",  0x182, 0x013, {0xfe11ff00, 0xfc33fd22, 0xfa55fb44, 0xf877f966}},
		{"vziph.b",  0x1c2, 0x013, {0xf699f788, 0xf4bbf5aa, 0xf2ddf3cc, 0xf0fff1ee}},
		{"vuzp.b",   0x282, 0x013, {0x66442200, 0xeeccaa88, 0xf9fbfdff, 0xf1f3f5f7}},
		{"vpack.b",  0x2b2, 0x013, {0xffffffff, 0x00000000, 0x00000000, 0x00000000}},
		{"vmula.b",   0x2c2, 0x013, {MULA(0), MULA(4), MULA(8), MULA(12)}},
		{"vzipl.d",   0x1b2, 0x013, {0x33221100, 0x77665544, 0xfcfdfeff, 0xf8f9fafb}},
		{"vandn",    0x272, 0x013, {0x03020100, 0x07060504, 0x0b0a0908, 0x0f0e0d0c}},
		{"valign",   0x232, 0x113, {0x66554433, 0xaa998877, 0xeeddccbb, 0xfdfeffff}},
		{"vsrl.h",   0x044, 0x213, {0x03320110, 0x07760554, 0x0bba0998, 0x0ffe0ddc}},
		{"vsra.w",   0x0a8, 0x213, {0x00332211, 0x00776655, 0xffbbaa99, 0xffffeedd}},
		{"vdupl.w",  0x032, 0x313, {0xbbaa9988, 0xbbaa9988, 0xbbaa9988, 0xbbaa9988}},
	};

	printf("\nvector instructions\n");
	for (unsigned i = 0; i < sizeof ops / sizeof *ops; i++) {
		vector_pair(ops[i].p, ops[i].insn);
		step(2);
		check_vector(ops[i].name, &c.v[3], ops[i].want[0], ops[i].want[1],
			     ops[i].want[2], ops[i].want[3]);
	}

	vector_pair(0x142, 0x113);              /* %v4 holds the indices */
	c.v[4].w[0] = 0x201f0f10;
	c.v[4].w[1] = 0xff000102;
	step(2);
	check_vector("vtbl", &c.v[3], 0x00f0ffff, 0x00001122, 0, 0);

	vector_pair(0x402, 0x013);
	for (unsigned i = 0; i < 4; i++) {
		c.v[1].w[i] = 0x3f800000;       /* 1.0 + 2.0 */
		c.v[2].w[i] = 0x40000000;
	}
	step(2);
	check_vector("vfadd.s", &c.v[3], 0x40400000, 0x40400000, 0x40400000, 0x40400000);

	vector_pair(0x060, 0x314);
	step(2);
	check("vmsk.b", c.r[4], 0xff00);

	/* A load across two pages, then a store that faults on the second. */
	vector_pair(0x1010, 0x823);
	map_user(L2_1, PG_DATA + 1, UPA(PG_STACK), URW);
	c.r[2] = UVA(PG_DATA) + 0xffa;
	put32(UPA(PG_DATA) + 0xff8, 0x44332211);
	put32(UPA(PG_DATA) + 0xffc, 0x88776655);
	put32(UPA(PG_STACK), 0xccbbaa99);
	step(2);
	check_vector("vld.q on two pages", &c.v[3], 0x66554433, 0xaa998877, 0x0000ccbb, 0);
	check("postincrement", c.r[2], UVA(PG_DATA) + 0x100a);

	vector_pair(0x0ff8, 0xc21);
	map_user(L2_1, PG_DATA + 1, UPA(PG_STACK), URW & ~PTE_W);
	c.r[2] = UVA(PG_DATA) + 0x1000;
	put32(UPA(PG_DATA) + 0xffc, 0x88776655);
	step(2);
	check("vst.q to a read-only second page: vector 4", c.pc, handler(4));
	check("saved PC is the prefix", get32(KSTACK - 4), UVA(PG_CODE));
	check("the first page is unchanged", get32(UPA(PG_DATA) + 0xffc), 0x88776655);
	check("exception entry clears VE", c.sr[SR_PSR] & PSR_VE, 0);
	check("the saved PSR has VE", get32(KSTACK - 8) & PSR_VE, PSR_VE);

	vector_pair(0x000, 0x013);
	c.sr[SR_PSR] &= ~PSR_VE;
	step(2);
	check("VE = 0: vector 5", c.pc, handler(5));
	check("CAUSE 10, from user mode", c.sr[SR_FSR], 10 | 1 << 6);
	check("saved PC is the prefix", get32(KSTACK - 4), UVA(PG_CODE));

	vector_pair(0x030, 0x013);
	step(2);
	check("an unlisted operation is undefined", c.pc, handler(3));
	/* One prefix selects a vector instruction even with VE clear.
	 * Groups 4-7 have scalar instructions only. */
	for (unsigned group = 0; group <= 10; group++) {
		user_insn(0xc000);
		put16(UPA(PG_CODE) + 2, 0xf013 | group << 8);
		step(2);
		check("prefix selects SIMD or a reserved group", c.pc,
		      handler(group >= 4 && group <= 7 ? 3 : 5));
		user_insn(0xc000);
		put16(UPA(PG_CODE) + 2, 0xc000);
		put16(UPA(PG_CODE) + 4, 0xf013 | group << 8);
		step(3);
		check("two prefixes never select a scalar operation", c.pc, handler(3));
	}
	vector_pair(-8, 0xb13);
	put32(UPA(PG_STACK) + 0x7f8, 0x87654321);
	put32(UPA(PG_STACK) + 0x7fc, 0x12345678);
	step(2);
	check_vector("vld.d from SP", &c.v[3], 0x87654321, 0x12345678, 0, 0);

	vector_pair(-8, 0xf21);
	put32(UPA(PG_STACK) + 0x7fc, 0x12345678);
	step(2);
	check("vst.w to SP", get32(UPA(PG_STACK) + 0x7f8), 0x33221100);
	check("vst.w preserves the next word", get32(UPA(PG_STACK) + 0x7fc), 0x12345678);

	vector_pair(0, 0xb33);
	step(2);
	check("reserved stack size is undefined", c.pc, handler(3));
	user_insn(0xff13);
	step(1);
	check("unassigned scalar group is undefined", c.pc, handler(3));
}

int main(void)
{
	test_pe_mode();
	test_reset_state();
	test_reti_to_user();
	test_privilege();
	test_interrupt_from_user();
	test_translation();
	test_precise();
	test_asid();
	test_llsc();
	test_llsc_pair();
	test_cpuid();
	test_zcount();
	test_reserved_words();
	test_fill();
	test_copy();
	test_copy_unaligned();
	test_pixels();
	test_divrem();
	test_crc32();
	test_scalar_fp();
	test_double_fault();
	test_unaligned();
	test_vector();
	printf("\n%s (%d failures)\n", fails ? "FAILED" : "all passed", fails);
	return fails != 0;
}
