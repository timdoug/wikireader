/*
 * Epson C33 (S1C33) CPU emulator.
 *
 * Fixed 16-bit instructions. Wider immediates are built by up to two `ext`
 * prefix instructions, each carrying 13 bits:
 *
 *     imm = (ext1 << (W + 13)) | (ext2 << W) | base_field
 *
 * where W is the base instruction's own immediate width and ext1 is the
 * first prefix encountered (most significant). Verified against real
 * firmware: ext 0x23f; ext 0x1fff; ld.w %r15,0x3c -> 0x11fffffc.
 */

#ifndef C33_H
#define C33_H

#include <stdint.h>
#include <stdbool.h>

#include "mem.h"
#include "frontend.h"

/* Special register file, indices as encoded in ld.w %sreg,%rN (0xa00N). */
enum c33_sreg {
	SR_PSR = 0, SR_SP = 1, SR_ALR = 2, SR_AHR = 3,
	SR_LCO = 4, SR_LSA = 5, SR_LEA = 6, SR_SOR = 7,
	SR_TTBR = 8, SR_DP = 9, SR_IDIR = 10, SR_DBBR = 11,
	SR_RSVD12 = 12, SR_USP = 13, SR_SSP = 14, SR_PC = 15,
	SR_COUNT = 16
};

/*
 * PSR flags, as documented in the C33 PE Core manual's psrset entry: the
 * imm5 bit number takes "values 0, 1, 2, 3, and 4 representing bits
 * 0 (N), 1 (Z), 2 (V), 3 (C), and 4 (IE)".
 */
#define PSR_N  (1u << 0)
#define PSR_Z  (1u << 1)
#define PSR_V  (1u << 2)
#define PSR_C  (1u << 3)
#define PSR_IE (1u << 4)
/* IL[3:0], bits 11-8: the interrupt level currently being serviced. */
#define PSR_IL_SHIFT 8
#define PSR_IL_MASK  (0xfu << PSR_IL_SHIFT)

/*
 * The extended personality of the KV260 core (kv260/MMU.md). PE mode, the
 * default, is the C33 PE; c->extended selects the extension at reset.
 * The new special registers reuse numbers the PE leaves unimplemented.
 */
#define PSR_U        (1u << 12)   /* user mode */
#define SR_PTBR      SR_LCO       /* root table address, ASID */
#define SR_FAR       SR_LSA       /* fault address */
#define SR_FSR       SR_LEA       /* fault status */
#define SR_MMUCR     SR_SOR       /* bit 0: translation on */
#define SR_TP        SR_DP        /* user thread pointer */
#define SR_CPUID     SR_RSVD12    /* features above the low 16-bit core number */
#define C33_CPUID_ALIGN (1u << 16)
#define C33_CPUID_FILL  (1u << 17)
#define C33_CPUID_COPY  (1u << 18)
#define C33_CPUID_COPYU (1u << 19)
#define C33_CPUID_PIXEL (1u << 20)
#define C33_CPUID_DIVREM (1u << 21)
#define C33_CPUID_BINARY32 (1u << 22)
#define C33_CPUID_PACK565 (1u << 23)
#define C33_CPUID_CRC32 (1u << 24)
#define C33_CPUID_COPY565 (1u << 25)
#define C33_CPUID_ZCOUNT (1u << 26)
#define MMUCR_E      1u
#define C33_VECTOR_PAGE_FAULT 4
#define C33_VECTOR_PRIVILEGE  5
/* FSR.CAUSE values. */
enum c33_fault_cause {
	C33_FAULT_ROOT_INVALID = 1, C33_FAULT_LEAF_INVALID = 2,
	C33_FAULT_PERMISSION = 3, C33_FAULT_USER = 4, C33_FAULT_ACCESSED = 5,
	C33_FAULT_DIRTY = 6, C33_FAULT_MEGAPAGE = 7, C33_FAULT_PRIVILEGE = 8,
	C33_FAULT_PHYSICAL = 9
};
/* Sv32 page table entry bits. */
#define PTE_V (1u << 0)
#define PTE_R (1u << 1)
#define PTE_W (1u << 2)
#define PTE_X (1u << 3)
#define PTE_U (1u << 4)
#define PTE_G (1u << 5)
#define PTE_A (1u << 6)
#define PTE_D (1u << 7)
#define C33_TLB_SIZE 256u
#define C33_UNDO_SIZE 32u

struct c33_tlb_entry {
	uint32_t vpn;       /* virtual address >> 12 */
	uint32_t ppn;       /* physical address >> 12 */
	uint8_t  flags;     /* PTE bits 7-0; G also set from a global table */
	uint8_t  asid;
	bool     valid;
};

/* Registers restored when an instruction unit faults (MMU.md 5.4). */
struct c33_unit_state {
	uint32_t r[16];
	uint32_t sr[16];
	uint32_t pc;
	uint32_t sp_other;
	uint32_t resv_line;
	bool     resv_valid;
};

struct c33;

/* Bus callbacks; the memory map lives outside the core. */
struct c33_bus {
	uint32_t (*read)(void *ctx, uint32_t addr, unsigned size);
	void     (*write)(void *ctx, uint32_t addr, unsigned size, uint32_t val);
	/*
	 * Optional: direct host pointer for a mapped address, with the bounds
	 * of its region. Lets the fetch path skip the indirect call and the
	 * region search while the PC stays inside one region, which is nearly
	 * always. Leave NULL and everything still works, just slower.
	 */
	uint8_t *(*region)(void *ctx, uint32_t addr, uint32_t *base, uint32_t *len);
	/* Timing callbacks return total delay from @now. They may advance the
	 * shared CPU clock while processing events; that progress is included
	 * in the delay, not an additional charge. */
	uint64_t (*wait)(void *ctx, enum mem_access access, uint32_t addr,
			 unsigned size, uint64_t now);
	/* Optional specialized timing for a 16-bit instruction fetch. */
	uint64_t (*fetch_wait)(void *ctx, uint32_t addr, uint64_t now);
	void     *fetch_wait_ctx;
	void     *ctx;
	/* Settle asynchronous devices at data request/response and after a
	 * fetch wait, before sampling memory. Either kind of wait may pass
	 * a DMA completion since the outer loop polled.
	 * Interrupt acceptance remains at instruction boundaries. */
	void     (*before_data)(void *ctx);
	void     *before_data_ctx;
};

struct c33 {
	uint32_t r[16];
	uint32_t sr[SR_COUNT];
	uint32_t pc;

	/* Where the fetcher would have gone next if nothing had jumped, so a
	   control transfer can be recognised without enumerating opcodes --
	   returns, interrupts and delay slots all fall out of it. */
	uint32_t fetch_seq;

	/* ext prefix accumulator */
	uint32_t ext[2];
	unsigned n_ext;

	/* pending delay-slot branch (.d instruction variants) */
	bool     delay_pending;
	uint32_t delay_target;

	/*
	 * Region caches below are dropped whenever *region_epoch changes; the
	 * memory map bumps it when the SDRAM controller changes its decoded
	 * size, which moves the alias windows the pointers describe. The
	 * pointer itself is wiring and lives past the reset barrier: when it
	 * was up here, a power-on reset in the window zeroed it, the caches
	 * were never dropped again, and grifo's suspend code read stale
	 * copies of its stack through the old 16 MB alias window.
	 */
	unsigned region_epoch_seen;
	/* cached fetch region: [fetch_lo, fetch_hi) maps to fetch_ptr */
	uint8_t *fetch_ptr;
	uint32_t fetch_lo, fetch_hi;
	/* same, for data reads; kept separate since code and data differ */
	uint8_t *data_ptr;
	uint32_t data_lo, data_hi;
	/* last instruction word fetched, for diagnostics */
	uint16_t last_insn;

	/* diagnostics: how often each form silently discarded ext prefixes */
	uint32_t ext_dropped[256];
	unsigned long syscalls;
	/* where the in-flight syscall resumes, so its result can be logged */
	uint32_t sysret_pc;
	unsigned sysret_num;

	/* pending hardware interrupt, delivered once PSR.IE allows it */
	unsigned long misaligned_hits;
	bool     sleeping;           /* in HALT, waiting for an interrupt */
	unsigned long sleep_cycles;
	bool     sp_initialized;     /* NMI is masked until SP is first loaded */
	bool     nmi_pending;
	bool     nmi_active;         /* multiple NMI exceptions are prohibited */
	bool     irq_pending;
	unsigned irq_vector;
	unsigned irq_priority;
	unsigned long irqs_masked;
	unsigned long opcount[256];
	unsigned long irqs_taken;
	unsigned long nmis_taken;
	uint32_t cur_pc;   /* address of the instruction being executed */
	/* Halfwords the fetch from A0 RAM has run ahead of execution, up to
	   model.fetch_ahead, none after a jump: two arrive in each cycle the
	   bus is left to the fetch (it is 32 bits wide) and each instruction
	   takes one.  An ext prefix with one in hand costs nothing; without,
	   it takes its cycle. */
	int fetch_ahead;
	unsigned touches;
	uint64_t step_stall;	/* memory waits in this instruction */
	uint64_t step_clk0;
	uint32_t seq_next;
	/* Experimental local frontend. Keep all scheduler state above reset's
	 * barrier; its mapped-word callback is reconnected when initialized. */
	struct frontend frontend;
	bool frontend_valid, frontend_step, frontend_code_dirty;
	unsigned frontend_epoch;
	uint32_t frontend_next_pc;
	uint64_t frontend_issue, frontend_core, frontend_extra;
	uint64_t frontend_data_end, frontend_seen_clk;
	bool     access_fault; /* current memory access took an exception */
	bool     debug_mode;   /* brk/debug exception active until retd */

	/*
	 * Extended personality state (kv260/MMU.md); untouched in PE mode.
	 * sr[SR_SP] is always the stack pointer of the current mode and
	 * sp_other the other bank, so existing code keeps using sr[SR_SP].
	 */
	uint32_t sp_other;
	bool     debug_u;      /* PSR.U latched by debug entry */
	bool     resv_valid;   /* ll.w reservation */
	uint32_t resv_line;    /* physical address of the reserved line */
	bool     mmu_bypass;   /* physical access inside a translated step */
	bool     rmw_access;   /* bset/bclr/bnot: check as a store first */
	bool     unit_fault;   /* the current unit raised vector unit_vector */
	unsigned unit_vector;
	uint32_t unit_return;  /* saved PC for that exception */
	uint32_t unit_pc;      /* first instruction of the current unit */
	struct c33_unit_state unit;
	unsigned undo_count;
	struct { uint32_t addr, value; unsigned size; } undo[C33_UNDO_SIZE];
	struct c33_tlb_entry tlb[C33_TLB_SIZE];
	unsigned long tlb_misses;
	/* Terminal double fault (MMU.md 4.5): the record the ARM side reads. */
	bool     double_fault;
	uint32_t df_pc, df_psr, df_address;
	unsigned df_vector, df_stage;
	uint64_t cycles;      /* instructions retired */
	uint64_t clk;         /* MCLK cycles, per the manual's CLK lines */
	bool     halted;
	const char *fault;   /* non-NULL once the CPU has faulted */
	uint32_t fault_pc;

	/*
	 * Everything below this point is host-side wiring, not machine state:
	 * where the bus goes, which diagnostics are on, and the buffers they
	 * write into. c33_reset clears the fields above and leaves these
	 * alone, so powering the device off and on again does not unplug the
	 * emulator from itself.
	 *
	 * Add new fields on the correct side of the barrier: above it to have
	 * reset clear them, below it to have them survive.
	 */
	char     reset_barrier__[0];

	/* Personality input sampled at reset: false is the C33 PE, true the
	   extended core of kv260/MMU.md. A board input, so reset keeps it. */
	bool     extended;
	/* The 256 MiB regions without RAM, one bit each. An unaligned
	   access there raises vector 6. A board input as well. */
	uint16_t no_ram_banks;

	struct c33_bus bus;
	const unsigned *region_epoch;
	/* Optional: asks the interrupt controller whether a cause is still
	   enabled, so a request cancelled before it is taken is dropped. */
	bool   (*irq_enabled)(void *ctx, unsigned vector);
	/* Optional interrupt-controller arbitration for simultaneous causes. */
	bool   (*irq_poll)(void *ctx, unsigned *vector, unsigned *priority);
	void    *irq_ctx;
	/* SoC clock logic decides whether slp auto-wakes for a clock switch. */
	bool   (*slp_auto_wake)(void *ctx);
	void    *slp_ctx;
	/* log each grifo syscall (int 1) by name as it is issued */
	bool     trace_syscalls;
	bool     profile;            /* count executed instructions per opcode */
	/* Executed instructions per 1K of address space, for finding hot code. */
	bool     pc_profile;
	unsigned long *pcbuckets;
	uint32_t      *pcsample;     /* a real PC seen in each bucket */
	/* MCLK cycles charged per bucket, and the share spent waiting for
	   the instruction fetch, so a hot loop can be told from a stalled one. */
	uint64_t      *pcclk;
	uint64_t      *pcfetch;
	uint64_t      *pcrows;       /* SDRAM row activations per bucket */
	const uint64_t *row_counter; /* the controller's activation count */
	/* Lowest stack pointer seen inside DSTRAM (0x84000..0x84800), for the
	   reader's private sequence-loop stack; ~0 if never there. */
	uint32_t sp_low_dstram;
};

void     c33_reset(struct c33 *c, uint32_t entry);
/* Request a hardware interrupt; taken when PSR.IE is set. */
void     c33_raise_irq(struct c33 *c, unsigned vector, unsigned priority);
/* Stop the machine, the way a board does when something outside the core
   has been made unusable. `why` is kept for the run summary. */
void     c33_fault(struct c33 *c, const char *why);
void     c33_raise_nmi(struct c33 *c);
/* Print the executed-opcode histogram gathered under c->profile. */
void     c33_dump_profile(const struct c33 *c, FILE *out);
/*
 * One bucket per instruction slot, over 2 MB of SDRAM -- enough to span
 * the kernel at 0x10000000 and the application at 0x10040000 without
 * aliasing -- and another 2 MB for the internal RAMs, since applications
 * now run hot code from A0 RAM and IVRAM.  64-byte buckets were too coarse to attribute anything on this
 * target: mini-libc's memchr, delay_us and delay_loop are about 30 bytes
 * each and sit next to each other, so a single bucket covered all three and
 * the profile named whichever came first.  That is how a busy-wait in the
 * SD driver came out looking like memchr in one build and delay_us in the
 * other.  72 MB of host memory is a small price for a profile you can
 * attribute to a function and believe.
 */
#define C33_PCBUCKET_SHIFT 1
/* 2-byte buckets over 2 MB of SDRAM and, separately, 2 MB of internal
   address space: bit 28 of the address selects the half, so code running
   from A0 RAM, IVRAM or DSTRAM never shares a bucket with the kernel or
   an application at the same SDRAM offset. */
#define C33_PCBUCKETS      (1u << 21)
#define C33_PCBUCKET(at)   ((((at) >> C33_PCBUCKET_SHIFT) & ((1u << 20) - 1)) | \
			    (((at) >> 8) & (1u << 20)))
void     c33_dump_pcprofile(const struct c33 *c, FILE *out);
/* Every non-empty bucket as "address count", for diffing two runs offline.
   The top-12 summary answers "what is hot"; this answers "what changed",
   which is the question when comparing two compilers on the same source. */
void     c33_dump_pcprofile_full(const struct c33 *c, FILE *out);
/* Execute one instruction (an ext prefix counts as one). */
void     c33_step(struct c33 *c);

struct c33_functional_memory {
    struct mem *mem;
    uint64_t deadline;
    bool boundary;
};

/* Execute the same ISA using functional timing for canonical SDRAM.
 * Called only inside a scheduler slice with settled devices and IRQs.
 */
void c33_step_functional(struct c33 *c, struct c33_functional_memory *fast);

/* Human-readable single-instruction disassembly, for tracing. */
#include <stdio.h>
void     c33_report_dropped_ext(const struct c33 *c, FILE *out);
void     c33_disasm(const struct c33 *c, uint32_t addr, char *buf, size_t len);

static inline uint32_t c33_psr(const struct c33 *c) { return c->sr[SR_PSR]; }

#endif /* C33_H */
