/*
 * Epson C33 virtual CPU header: the extended core of the KV260 system
 * (kv260/MMU.md) in user mode, which is what Linux programs run on.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef C33_CPU_H
#define C33_CPU_H

#include "cpu-qom.h"
#include "exec/cpu-common.h"
#include "fpu/softfloat-types.h"
#include "c33_vector.h"

struct C33CPUClass {
    CPUClass parent_class;

    DeviceRealize parent_realize;
    ResettablePhases parent_phases;
};

/* PSR bits. */
#define C33_PSR_N   (1u << 0)
#define C33_PSR_Z   (1u << 1)
#define C33_PSR_V   (1u << 2)
#define C33_PSR_C   (1u << 3)
#define C33_PSR_IE  (1u << 4)
#define C33_PSR_IL  (0xfu << 8)
#define C33_PSR_U   (1u << 12)
#define C33_PSR_VE  (1u << 13)
#define C33_PSR_FLAGS (C33_PSR_N | C33_PSR_Z | C33_PSR_V | C33_PSR_C)

/*
 * The PSR of every user-mode program: interrupts on, level 0, user and the
 * vector unit on, which the kernel sets at the first vector instruction.
 */
#define C33_PSR_USER (C33_PSR_IE | C33_PSR_U | C33_PSR_VE)

/*
 * Exceptions for the linux-user loop. env->pc holds the PC the kernel
 * saves for each: the instruction after int 0, int 1 and int 2 and after
 * an undefined instruction, int 3 itself, the first prefix of a third ext
 * and the first instruction of the unit for a privileged one.
 */
enum {
    C33_EXCP_SYSCALL = 1,   /* int 0 */
    C33_EXCP_TRAP,          /* int 1 and int 2: SIGSEGV */
    C33_EXCP_BREAK,         /* int 3: SIGTRAP */
    C33_EXCP_ILLEGAL,       /* undefined instruction or a third ext */
    C33_EXCP_PRIVILEGE,     /* privileged in user mode */
    C33_EXCP_ALIGNMENT,     /* unaligned line destination */
};

/* User mode has one address space and one MMU index. */
#define MMU_USER_IDX 0

/* The fixed reset value of DBBR (C33 PE Core manual). */
#define C33_DBBR 0x00060000u

typedef struct CPUArchState {
    uint32_t r[16];
    uint32_t sp;
    uint32_t pc;
    uint32_t alr;
    uint32_t ahr;
    uint32_t tp;            /* %dp in the PE core, the thread pointer */

    /*
     * The flags, kept in the form the instructions produce them: N is
     * bit 31 of cc_n, Z is set when cc_z is zero, C is cc_c (0 or 1),
     * and V is bit 31 of cc_v.
     */
    uint32_t cc_n;
    uint32_t cc_z;
    uint32_t cc_c;
    uint32_t cc_v;
    uint32_t psr;           /* IE, IL, U and VE; the flags are above */

    uint32_t idir;          /* the low half is the last undefined word */

    uint32_t lock_addr;     /* ll.w reservation; bit 0 is set by ll.d */
    uint32_t lock_value;
    uint32_t lock_high;     /* the high word ll.d read */

    /*
     * The stack pointer at the start of a unit that changes %sp before the
     * delay slot (call.d, ret.d): a fault in the slot restarts the unit
     * from this.
     */
    uint32_t unit_sp;

    float_status fp_status;

    union c33_vector v[16] QEMU_ALIGNED(16);

    /* Fields up to this point are cleared by a CPU reset */
    struct {} end_reset_fields;
} CPUC33State;

struct ArchCPU {
    CPUState parent_obj;

    CPUC33State env;
};

/* insn_start parameter 1: restore sp from unit_sp. */
#define C33_UNIT_RESTORE_SP 1

static inline uint32_t c33_get_psr(const CPUC33State *env)
{
    return env->psr
        | ((env->cc_n >> 31) ? C33_PSR_N : 0)
        | (env->cc_z == 0 ? C33_PSR_Z : 0)
        | ((env->cc_v >> 31) ? C33_PSR_V : 0)
        | (env->cc_c ? C33_PSR_C : 0);
}

static inline void c33_set_flags(CPUC33State *env, uint32_t psr)
{
    env->cc_n = psr & C33_PSR_N ? -1u : 0;
    env->cc_z = !(psr & C33_PSR_Z);
    env->cc_v = psr & C33_PSR_V ? -1u : 0;
    env->cc_c = !!(psr & C33_PSR_C);
}

static inline void c33_set_psr(CPUC33State *env, uint32_t psr)
{
    c33_set_flags(env, psr);
    env->psr = psr & (C33_PSR_IE | C33_PSR_IL | C33_PSR_U |
                      C33_PSR_VE);
}

void c33_cpu_dump_state(CPUState *cs, FILE *f, int flags);
int c33_cpu_gdb_read_register(CPUState *cs, GByteArray *buf, int reg);
int c33_cpu_gdb_write_register(CPUState *cs, uint8_t *buf, int reg);
void c33_cpu_register_gdb_regs(CPUState *cs);
void c33_translate_init(void);
void c33_translate_code(CPUState *cs, TranslationBlock *tb,
                        int *max_insns, vaddr pc, void *host_pc);

#define CPU_RESOLVING_TYPE TYPE_C33_CPU

#endif /* C33_CPU_H */
