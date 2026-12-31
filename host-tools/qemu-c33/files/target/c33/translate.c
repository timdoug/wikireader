/*
 * Epson C33 translation: the extended core of the KV260 system in user
 * mode.
 *
 * The decoder is wremu's (emulator/c33_forms.h and c33_pe_valid.h, copied
 * in by the build), so the two emulators split every encoding into the
 * same instruction and operands, and this file follows the executor of
 * emulator/src/c33.c case by case.
 *
 * One TCG instruction is one unit (kv260/MMU.md 5.4): up to two ext
 * prefixes and the instruction they extend, and for a delayed branch also
 * the slot instruction with the slot's own prefixes. A fault anywhere in
 * a unit restarts the unit from the first halfword, which is what the
 * kernel and restore_state_to_opc both do, and a translation block never ends inside
 * one.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "tcg/tcg-op.h"
#include "tcg/tcg-op-gvec.h"
#include "qemu/log.h"
#include "qemu/qemu-print.h"
#include "exec/translator.h"
#include "exec/translation-block.h"
#include "exec/target_page.h"
#include "exec/helper-proto.h"
#include "exec/helper-gen.h"
#include "exec/log.h"

#define HELPER_H "helper.h"
#include "exec/helper-info.c.inc"
#undef  HELPER_H

#include "c33_forms.h"
#include "c33_pe_valid.h"

/*
 * Special register numbers, as encoded in ld.w %sreg,%rs and
 * ld.w %rd,%sreg.
 */
enum {
    SR_PSR = 0, SR_SP = 1, SR_ALR = 2, SR_AHR = 3,
    SR_PTBR = 4, SR_FAR = 5, SR_FSR = 6, SR_MMUCR = 7,
    SR_TTBR = 8, SR_TP = 9, SR_IDIR = 10, SR_DBBR = 11,
    SR_CPUID = 12, SR_USP = 13, SR_SSP = 14, SR_PC = 15,
};

/* The longest unit: two prefixes, a branch, two prefixes and the slot. */
#define C33_MAX_UNIT 12

enum branch_kind {
    BRANCH_NONE,
    BRANCH_DIRECT,      /* to dest */
    BRANCH_COND,        /* to dest if cond, otherwise to fall */
    BRANCH_INDIRECT,    /* to target */
};

typedef struct DisasContext {
    DisasContextBase base;

    uint32_t unit_pc;

    /* The instruction being translated. */
    uint32_t at;            /* the address, after the prefixes */
    uint16_t insn;
    const struct c33_form *form;
    unsigned op;
    unsigned n_ext;
    uint32_t ext[2];
    bool in_slot;

    /* A delayed branch before the slot. */
    enum branch_kind branch;
    uint32_t dest, fall;
    TCGv_i32 cond, target;
} DisasContext;

static TCGv_i32 cpu_r[16];
static TCGv_i32 cpu_sp;
static TCGv_i32 cpu_pc;
static TCGv_i32 cpu_alr;
static TCGv_i32 cpu_ahr;
static TCGv_i32 cpu_tp;
static TCGv_i32 cpu_cc_n;
static TCGv_i32 cpu_cc_z;
static TCGv_i32 cpu_cc_c;
static TCGv_i32 cpu_cc_v;
static TCGv_i32 cpu_lock_addr;
static TCGv_i32 cpu_lock_value;
static TCGv_i32 cpu_lock_high;
static TCGv_i32 cpu_unit_sp;

void c33_translate_init(void)
{
    static const char * const regnames[16] = {
        "r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7",
        "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15",
    };
    static const struct {
        TCGv_i32 *var;
        int offset;
        const char *name;
    } globals[] = {
        { &cpu_sp, offsetof(CPUC33State, sp), "sp" },
        { &cpu_pc, offsetof(CPUC33State, pc), "pc" },
        { &cpu_alr, offsetof(CPUC33State, alr), "alr" },
        { &cpu_ahr, offsetof(CPUC33State, ahr), "ahr" },
        { &cpu_tp, offsetof(CPUC33State, tp), "tp" },
        { &cpu_cc_n, offsetof(CPUC33State, cc_n), "cc_n" },
        { &cpu_cc_z, offsetof(CPUC33State, cc_z), "cc_z" },
        { &cpu_cc_c, offsetof(CPUC33State, cc_c), "cc_c" },
        { &cpu_cc_v, offsetof(CPUC33State, cc_v), "cc_v" },
        { &cpu_lock_addr, offsetof(CPUC33State, lock_addr), "lock_addr" },
        { &cpu_lock_value, offsetof(CPUC33State, lock_value), "lock_value" },
        { &cpu_lock_high, offsetof(CPUC33State, lock_high), "lock_high" },
        { &cpu_unit_sp, offsetof(CPUC33State, unit_sp), "unit_sp" },
    };

    for (int i = 0; i < 16; i++) {
        cpu_r[i] = tcg_global_mem_new_i32(tcg_env,
                                          offsetof(CPUC33State, r[i]),
                                          regnames[i]);
    }
    for (size_t i = 0; i < ARRAY_SIZE(globals); i++) {
        *globals[i].var = tcg_global_mem_new_i32(tcg_env, globals[i].offset,
                                                 globals[i].name);
    }
}

/* ---- operands ---------------------------------------------------------- */

static int32_t fld(uint16_t insn, const struct c33_field *f)
{
    int32_t v = (insn >> f->shift) & ((1u << f->width) - 1);

    if (f->is_signed && (v >> (f->width - 1))) {
        v -= (int32_t)1 << f->width;
    }
    return v;
}

static bool pe_encoding_valid(uint16_t insn)
{
    return (c33_pe_valid[insn >> 3] & (1u << (insn & 7))) != 0;
}

/* A base immediate of the given width with the prefixes above it. */
static uint32_t imm_ext(DisasContext *dc, uint32_t base, unsigned width)
{
    uint32_t v;

    if (dc->n_ext == 0) {
        v = base;
    } else if (dc->n_ext == 1) {
        v = (dc->ext[0] << width) | base;
    } else {
        v = (dc->ext[0] << (width + 13)) | (dc->ext[1] << width) | base;
    }
    dc->n_ext = 0;
    return v;
}

/* The same, sign-extended from the composed width. */
static uint32_t imm_ext_s(DisasContext *dc, uint32_t base, unsigned width)
{
    unsigned bits = width + 13 * dc->n_ext;
    uint32_t v = imm_ext(dc, base, width);

    if (bits < 32 && ((v >> (bits - 1)) & 1)) {
        v |= ~((1u << bits) - 1);
    }
    return v;
}

/*
 * A PC-relative displacement in halfwords. With two prefixes, bits 12:3
 * of the first and all of the second sit above the 8-bit field.
 */
static int32_t disp_ext(DisasContext *dc, uint32_t base, unsigned width)
{
    unsigned n = dc->n_ext;
    uint32_t v;
    unsigned bits;

    dc->n_ext = 0;
    if (n == 0) {
        v = base;
        bits = width;
    } else if (n == 1) {
        v = (dc->ext[0] << width) | base;
        bits = width + 13;
    } else {
        v = ((dc->ext[0] >> 3) << 21) | (dc->ext[1] << width) | base;
        bits = 31;
    }
    v &= (1u << bits) - 1;
    if ((v >> (bits - 1)) & 1) {
        v |= ~((1u << bits) - 1);
    }
    return (int32_t)v;
}

/*
 * [%sp+imm]: the short field counts units of the access size, the
 * ext-composed one bytes.
 */
static uint32_t sp_disp(DisasContext *dc, uint32_t base, unsigned width,
                        unsigned size)
{
    unsigned n = dc->n_ext;
    uint32_t v = imm_ext(dc, base, width);

    return n ? v : v * size;
}

/* ---- exceptions -------------------------------------------------------- */

/* Raise excp with env->pc = pc. */
static void gen_raise(DisasContext *dc, unsigned excp, uint32_t pc)
{
    tcg_gen_movi_i32(cpu_pc, pc);
    gen_helper_raise(tcg_env, tcg_constant_i32(excp));
    dc->base.is_jmp = DISAS_NORETURN;
}

/* A privilege violation restarts the unit. */
static void gen_privilege(DisasContext *dc)
{
    gen_helper_raise_unit(tcg_env, tcg_constant_i32(C33_EXCP_PRIVILEGE));
    dc->base.is_jmp = DISAS_NORETURN;
}

/*
 * An undefined instruction is recorded in IDIR, and the saved PC is the
 * next instruction's (C33 PE Core manual 6.3.9).
 */
static void gen_undefined(DisasContext *dc)
{
    TCGv_i32 idir = tcg_temp_new_i32();

    tcg_gen_ld_i32(idir, tcg_env, offsetof(CPUC33State, idir));
    tcg_gen_andi_i32(idir, idir, 0xffff0000u);
    tcg_gen_ori_i32(idir, idir, dc->insn);
    tcg_gen_st_i32(idir, tcg_env, offsetof(CPUC33State, idir));
    gen_raise(dc, C33_EXCP_ILLEGAL, dc->at + 2);
}

/* ---- memory ------------------------------------------------------------ */

static MemOp access_memop(unsigned size, bool sign)
{
    MemOp mop = size == 1 ? MO_8 : size == 2 ? MO_16 : MO_32;

    if (sign) {
        mop |= MO_SIGN;
    }
    /* Any address in RAM (MMU.md 8.2), and a process has nothing else. */
    return mop | MO_LE;
}

static TCGv_i32 gen_load(TCGv_i32 addr, unsigned size, bool sign)
{
    TCGv_i32 v = tcg_temp_new_i32();

    tcg_gen_qemu_ld_i32(v, addr, MMU_USER_IDX, access_memop(size, sign));
    return v;
}

static void gen_store(TCGv_i32 addr, TCGv_i32 v, unsigned size)
{
    tcg_gen_qemu_st_i32(v, addr, MMU_USER_IDX, access_memop(size, false));
}

static TCGv_i32 gen_addr(TCGv_i32 base, uint32_t offset)
{
    TCGv_i32 a = tcg_temp_new_i32();

    tcg_gen_addi_i32(a, base, offset);
    return a;
}

/* ---- flags ------------------------------------------------------------- */

static void gen_nz(TCGv_i32 v)
{
    tcg_gen_mov_i32(cpu_cc_n, v);
    tcg_gen_mov_i32(cpu_cc_z, v);
}

/* and, or, xor and not: N and Z from the result, V cleared, C kept. */
static void gen_logic_flags(TCGv_i32 v)
{
    gen_nz(v);
    tcg_gen_movi_i32(cpu_cc_v, 0);
}

/* dst = a + b with all four flags; dst may be a or b. */
static void gen_add(TCGv_i32 dst, TCGv_i32 a, TCGv_i32 b)
{
    TCGv_i32 zero = tcg_constant_i32(0);
    TCGv_i32 res = tcg_temp_new_i32();
    TCGv_i32 t = tcg_temp_new_i32();

    tcg_gen_add2_i32(res, cpu_cc_c, a, zero, b, zero);
    tcg_gen_xor_i32(cpu_cc_v, res, a);
    tcg_gen_xor_i32(t, a, b);
    tcg_gen_andc_i32(cpu_cc_v, cpu_cc_v, t);
    gen_nz(res);
    tcg_gen_mov_i32(dst, res);
}

/* The flags of a - b, C being the borrow; the difference is returned. */
static TCGv_i32 gen_sub_flags(TCGv_i32 a, TCGv_i32 b)
{
    TCGv_i32 res = tcg_temp_new_i32();
    TCGv_i32 t = tcg_temp_new_i32();

    tcg_gen_sub_i32(res, a, b);
    tcg_gen_setcond_i32(TCG_COND_LTU, cpu_cc_c, a, b);
    tcg_gen_xor_i32(cpu_cc_v, a, b);
    tcg_gen_xor_i32(t, a, res);
    tcg_gen_and_i32(cpu_cc_v, cpu_cc_v, t);
    gen_nz(res);
    return res;
}

/* adc: a + b + C. */
static void gen_adc(TCGv_i32 dst, TCGv_i32 a, TCGv_i32 b)
{
    TCGv_i32 zero = tcg_constant_i32(0);
    TCGv_i32 res = tcg_temp_new_i32();
    TCGv_i32 carry = tcg_temp_new_i32();
    TCGv_i32 t = tcg_temp_new_i32();

    tcg_gen_add2_i32(res, carry, a, zero, cpu_cc_c, zero);
    tcg_gen_add2_i32(res, carry, res, carry, b, zero);
    tcg_gen_xor_i32(cpu_cc_v, res, a);
    tcg_gen_xor_i32(t, a, b);
    tcg_gen_andc_i32(cpu_cc_v, cpu_cc_v, t);
    tcg_gen_mov_i32(cpu_cc_c, carry);
    gen_nz(res);
    tcg_gen_mov_i32(dst, res);
}

/* sbc: a - b - C, C being the borrow out of the whole subtraction. */
static void gen_sbc(TCGv_i32 dst, TCGv_i32 a, TCGv_i32 b)
{
    TCGv_i32 zero = tcg_constant_i32(0);
    TCGv_i32 res = tcg_temp_new_i32();
    TCGv_i32 high = tcg_temp_new_i32();
    TCGv_i32 t = tcg_temp_new_i32();

    tcg_gen_sub2_i32(res, high, a, zero, b, zero);
    tcg_gen_sub2_i32(res, high, res, high, cpu_cc_c, zero);
    tcg_gen_xor_i32(cpu_cc_v, a, b);
    tcg_gen_xor_i32(t, a, res);
    tcg_gen_and_i32(cpu_cc_v, cpu_cc_v, t);
    tcg_gen_andi_i32(cpu_cc_c, high, 1);
    gen_nz(res);
    tcg_gen_mov_i32(dst, res);
}

/* The condition of a jr<cc>, as 0 or 1. */
static TCGv_i32 gen_cond(unsigned op)
{
    TCGv_i32 ret = tcg_temp_new_i32();
    TCGv_i32 t = tcg_temp_new_i32();

    switch (op) {
    case OP_JREQ: case OP_JREQ_D:
        tcg_gen_setcondi_i32(TCG_COND_EQ, ret, cpu_cc_z, 0);
        break;
    case OP_JRNE: case OP_JRNE_D:
        tcg_gen_setcondi_i32(TCG_COND_NE, ret, cpu_cc_z, 0);
        break;
    case OP_JRGT: case OP_JRGT_D:       /* !Z && N == V */
        tcg_gen_xor_i32(t, cpu_cc_n, cpu_cc_v);
        tcg_gen_setcondi_i32(TCG_COND_GE, t, t, 0);
        tcg_gen_setcondi_i32(TCG_COND_NE, ret, cpu_cc_z, 0);
        tcg_gen_and_i32(ret, ret, t);
        break;
    case OP_JRGE: case OP_JRGE_D:       /* N == V */
        tcg_gen_xor_i32(t, cpu_cc_n, cpu_cc_v);
        tcg_gen_setcondi_i32(TCG_COND_GE, ret, t, 0);
        break;
    case OP_JRLT: case OP_JRLT_D:       /* N != V */
        tcg_gen_xor_i32(t, cpu_cc_n, cpu_cc_v);
        tcg_gen_setcondi_i32(TCG_COND_LT, ret, t, 0);
        break;
    case OP_JRLE: case OP_JRLE_D:       /* Z || N != V */
        tcg_gen_xor_i32(t, cpu_cc_n, cpu_cc_v);
        tcg_gen_setcondi_i32(TCG_COND_LT, t, t, 0);
        tcg_gen_setcondi_i32(TCG_COND_EQ, ret, cpu_cc_z, 0);
        tcg_gen_or_i32(ret, ret, t);
        break;
    case OP_JRUGT: case OP_JRUGT_D:     /* !C && !Z */
        tcg_gen_setcondi_i32(TCG_COND_NE, ret, cpu_cc_z, 0);
        tcg_gen_xori_i32(t, cpu_cc_c, 1);
        tcg_gen_and_i32(ret, ret, t);
        break;
    case OP_JRUGE: case OP_JRUGE_D:     /* !C */
        tcg_gen_xori_i32(ret, cpu_cc_c, 1);
        break;
    case OP_JRULT: case OP_JRULT_D:     /* C */
        tcg_gen_mov_i32(ret, cpu_cc_c);
        break;
    case OP_JRULE: case OP_JRULE_D:     /* C || Z */
        tcg_gen_setcondi_i32(TCG_COND_EQ, ret, cpu_cc_z, 0);
        tcg_gen_or_i32(ret, ret, cpu_cc_c);
        break;
    default:
        g_assert_not_reached();
    }
    return ret;
}

/* ---- control transfer -------------------------------------------------- */

static void gen_goto(DisasContext *dc, unsigned n, uint32_t dest)
{
    if (translator_use_goto_tb(&dc->base, dest)) {
        tcg_gen_goto_tb(n);
        tcg_gen_movi_i32(cpu_pc, dest);
        tcg_gen_exit_tb(dc->base.tb, n);
    } else {
        tcg_gen_movi_i32(cpu_pc, dest);
        tcg_gen_lookup_and_goto_ptr();
    }
}

/* Leave the block through the branch recorded in dc. */
static void gen_branch(DisasContext *dc)
{
    TCGLabel *not_taken;

    switch (dc->branch) {
    case BRANCH_DIRECT:
        gen_goto(dc, 0, dc->dest);
        break;
    case BRANCH_COND:
        not_taken = gen_new_label();
        tcg_gen_brcondi_i32(TCG_COND_EQ, dc->cond, 0, not_taken);
        gen_goto(dc, 1, dc->dest);
        gen_set_label(not_taken);
        gen_goto(dc, 0, dc->fall);
        break;
    case BRANCH_INDIRECT:
        tcg_gen_mov_i32(cpu_pc, dc->target);
        tcg_gen_lookup_and_goto_ptr();
        break;
    default:
        g_assert_not_reached();
    }
    dc->branch = BRANCH_NONE;
    dc->base.is_jmp = DISAS_NORETURN;
}

static bool is_delayed(unsigned op)
{
    switch (op) {
    case OP_JREQ_D: case OP_JRNE_D: case OP_JRGT_D: case OP_JRGE_D:
    case OP_JRLT_D: case OP_JRLE_D: case OP_JRUGT_D: case OP_JRUGE_D:
    case OP_JRULT_D: case OP_JRULE_D: case OP_JP_D: case OP_CALL_D:
    case OP_JPR_D: case OP_RET_D:
        return true;
    default:
        return false;
    }
}

/* Instructions that transfer control, which a delay slot excludes. */
static bool is_control(unsigned op)
{
    switch (op) {
    case OP_CALL: case OP_JP: case OP_JPR: case OP_RET: case OP_INT:
    case OP_RETI: case OP_RETD: case OP_BRK:
    case OP_JREQ: case OP_JRNE: case OP_JRGT: case OP_JRGE:
    case OP_JRLT: case OP_JRLE: case OP_JRUGT: case OP_JRUGE:
    case OP_JRULT: case OP_JRULE:
        return true;
    default:
        return is_delayed(op);
    }
}

/*
 * A branch: delayed ones are recorded and taken after the slot, the
 * others at once.
 */
static void do_branch(DisasContext *dc, enum branch_kind kind)
{
    dc->branch = kind;
    if (!is_delayed(dc->op)) {
        gen_branch(dc);
    }
}

/*
 * Before a delayed branch changes the stack pointer, save it, so that a
 * fault in the slot restarts the unit with the old one.
 */
static void save_unit_sp(DisasContext *dc)
{
    if (is_delayed(dc->op)) {
        tcg_gen_mov_i32(cpu_unit_sp, cpu_sp);
        tcg_set_insn_start_param(dc->base.insn_start, 1, C33_UNIT_RESTORE_SP);
    }
}

/* ---- special registers ------------------------------------------------- */

/* ld.w %sreg,%rs */
static void do_write_sreg(DisasContext *dc, unsigned reg, TCGv_i32 v)
{
    switch (reg) {
    case SR_PSR:
        gen_helper_set_psr(tcg_env, v);
        break;
    case SR_SP:
        tcg_gen_andi_i32(cpu_sp, v, ~3u);
        break;
    case SR_ALR:
        tcg_gen_mov_i32(cpu_alr, v);
        break;
    case SR_AHR:
        tcg_gen_mov_i32(cpu_ahr, v);
        break;
    case SR_TP:
        tcg_gen_mov_i32(cpu_tp, v);
        break;
    case SR_IDIR: case SR_DBBR: case SR_PC:
        break;                  /* read-only */
    default:
        gen_privilege(dc);      /* the MMU and the other stack */
        break;
    }
}

/* ld.w %rd,%sreg */
static void do_read_sreg(DisasContext *dc, unsigned reg, TCGv_i32 rd)
{
    switch (reg) {
    case SR_PSR:
        gen_helper_get_psr(rd, tcg_env);
        break;
    case SR_SP:
        tcg_gen_mov_i32(rd, cpu_sp);
        break;
    case SR_ALR:
        tcg_gen_mov_i32(rd, cpu_alr);
        break;
    case SR_AHR:
        tcg_gen_mov_i32(rd, cpu_ahr);
        break;
    case SR_TP:
        tcg_gen_mov_i32(rd, cpu_tp);
        break;
    case SR_IDIR:
        tcg_gen_ld_i32(rd, tcg_env, offsetof(CPUC33State, idir));
        break;
    case SR_DBBR:
        tcg_gen_movi_i32(rd, C33_DBBR);
        break;
    case SR_PC:
        /*
         * Defined only in a delay slot, where it reads the address after
         * the slot instruction (on silicon, an ordinary read gives a stale
         * value).
         */
        if (dc->in_slot) {
            tcg_gen_movi_i32(rd, dc->at + 2);
        } else {
            gen_raise(dc, C33_EXCP_ILLEGAL, dc->at + 2);
        }
        break;
    default:
        gen_privilege(dc);
        break;
    }
}

/* ---- the extended core's own instructions ------------------------------ */

/* A binary64 operand: the even register of a pair and the next one. */
static TCGv_i64 load_pair(unsigned r)
{
    TCGv_i64 v = tcg_temp_new_i64();

    tcg_gen_concat_i32_i64(v, cpu_r[r], cpu_r[r + 1]);
    return v;
}

static void store_pair(unsigned r, TCGv_i64 v)
{
    tcg_gen_extr_i64_i32(cpu_r[r], cpu_r[r + 1], v);
}

/* Binary64, the compares and the conversions (kv260/MMU.md 8.11). */
static bool do_fpu_insn(unsigned op, unsigned rx, unsigned ry)
{
    static void (* const arith[4])(TCGv_i64, TCGv_env, TCGv_i64, TCGv_i64) = {
        gen_helper_fadd_d, gen_helper_fsub_d,
        gen_helper_fmul_d, gen_helper_fdiv_d,
    };
    TCGv_i64 wide;

    switch (op) {
    case 0 ... 3:                                       /* fadd.d-fdiv.d */
        if ((rx | ry) & 1) {
            return false;
        }
        wide = load_pair(rx);
        arith[op](wide, tcg_env, wide, load_pair(ry));
        store_pair(rx, wide);
        return true;
    case 4:                                             /* fcmp.d */
        if ((rx | ry) & 1) {
            return false;
        }
        gen_helper_fcmp_d(tcg_env, load_pair(rx), load_pair(ry));
        return true;
    case 5:                                             /* fcmp.s */
        gen_helper_fcmp_s(tcg_env, cpu_r[rx], cpu_r[ry]);
        return true;
    case 8:                                             /* itof.d */
    case 9:                                             /* utof.d */
    case 12:                                            /* fcvt.d.s */
        if (rx & 1) {
            return false;
        }
        wide = tcg_temp_new_i64();
        if (op == 8) {
            gen_helper_itof_d(wide, tcg_env, cpu_r[ry]);
        } else if (op == 9) {
            gen_helper_utof_d(wide, tcg_env, cpu_r[ry]);
        } else {
            gen_helper_fcvt_d_s(wide, tcg_env, cpu_r[ry]);
        }
        store_pair(rx, wide);
        return true;
    case 10:                                            /* ftoi.d */
    case 11:                                            /* ftou.d */
    case 13:                                            /* fcvt.s.d */
        if (ry & 1) {
            return false;
        }
        wide = load_pair(ry);
        if (op == 10) {
            gen_helper_ftoi_d(cpu_r[rx], tcg_env, wide);
        } else if (op == 11) {
            gen_helper_ftou_d(cpu_r[rx], tcg_env, wide);
        } else {
            gen_helper_fcvt_s_d(cpu_r[rx], tcg_env, wide);
        }
        return true;
    default:
        return false;
    }
}

/*
 * The instructions of kv260/MMU.md 5.7, 7 and 8. Returns false for any
 * other undefined word.
 */
static bool do_ext_insn(DisasContext *dc)
{
    uint16_t insn = dc->insn;
    unsigned opcode = insn >> 8;
    unsigned rx = insn & 0xf, ry = (insn >> 4) & 0xf;

    if (dc->n_ext) {
        return false;           /* prefixed 0xfxxx belongs to SIMD */
    }
    if ((insn & 0xffc0) == 0x0300) {
        unsigned sub = (insn >> 4) & 3;

        if (sub >= 2 && rx) {
            return false;
        }
        if (sub == 3) {
            tcg_gen_mb(TCG_MO_ALL | TCG_BAR_SC);        /* fence */
        } else {
            gen_privilege(dc);                          /* tlbi */
        }
        return true;
    }
    if ((insn & 0xf000) == 0xe000 && (insn & 0xfe00) != 0xee00) {
        return do_fpu_insn(opcode & 0xf, rx, ry);
    }
    if ((opcode & 0xfc) == 0xf4) {                      /* fadd.s, fsub.s, fmul.s, fdiv.s */
        static void (* const arith[4])(TCGv_i32, TCGv_env, TCGv_i32,
                                       TCGv_i32) = {
            gen_helper_fadd_s, gen_helper_fsub_s,
            gen_helper_fmul_s, gen_helper_fdiv_s,
        };

        arith[opcode & 3](cpu_r[rx], tcg_env, cpu_r[rx], cpu_r[ry]);
        return true;
    }
    if ((insn & 0xffe0) == 0x0120) {                    /* itof.s, ftoi.s */
        if (ry & 1) {
            gen_helper_ftoi_s(cpu_r[rx], tcg_env, cpu_r[rx]);
        } else {
            gen_helper_itof_s(cpu_r[rx], tcg_env, cpu_r[rx]);
        }
        return true;
    }
    if ((insn & 0xffe0) == 0x02e0) {                    /* clz.w, ctz.w */
        if (ry & 1) {
            tcg_gen_ctzi_i32(cpu_r[rx], cpu_r[rx], 32);
        } else {
            tcg_gen_clzi_i32(cpu_r[rx], cpu_r[rx], 32);
        }
        return true;
    }
    if (opcode == 0xf3) {                               /* divremu.w %rx,%ry */
        /* A zero divisor gives quotient 0 and the dividend in %alr. */
        TCGv_i32 zero = tcg_constant_i32(0);
        TCGv_i32 num = tcg_temp_new_i32();
        TCGv_i32 den = tcg_temp_new_i32();
        TCGv_i32 safe = tcg_temp_new_i32();
        TCGv_i32 v = tcg_temp_new_i32();

        tcg_gen_mov_i32(num, cpu_r[rx]);
        tcg_gen_mov_i32(den, cpu_r[ry]);
        tcg_gen_movcond_i32(TCG_COND_EQ, safe, den, zero,
                            tcg_constant_i32(1), den);
        tcg_gen_remu_i32(v, num, safe);
        tcg_gen_movcond_i32(TCG_COND_EQ, cpu_alr, den, zero, num, v);
        tcg_gen_divu_i32(v, num, safe);
        tcg_gen_movcond_i32(TCG_COND_EQ, cpu_r[rx], den, zero, zero, v);
        return true;
    }
    if (opcode == 0xf2) {                               /* crc32.w %rx,%ry */
        gen_helper_crc32(cpu_r[rx], cpu_r[rx], cpu_r[ry]);
        return true;
    }
    if (opcode == 0xf0) {                               /* mul8x4 %rx,%ry */
        gen_helper_mul8x4(cpu_r[rx], cpu_r[rx], cpu_r[ry]);
        return true;
    }
    if (opcode == 0xf1) {                               /* addsat.b %rx,%ry */
        gen_helper_addsat(cpu_r[rx], cpu_r[rx], cpu_r[ry]);
        return true;
    }
    if (opcode == 0xf8) {                               /* fill.w [%ry]+,%rx */
        /* An aligned line fits in one target page. Check the stronger
         * alignment on the first word and allow an aliased base. */
        tcg_gen_qemu_st_i32(cpu_r[rx], cpu_r[ry], MMU_USER_IDX,
                            MO_LEUL | MO_ALIGN_16);
        for (unsigned off = 4; off < 16; off += 4) {
            gen_store(gen_addr(cpu_r[ry], off), cpu_r[rx], 4);
        }
        tcg_gen_addi_i32(cpu_r[ry], cpu_r[ry], 16);
        return true;
    }
    if (opcode == 0xf9 || opcode == 0xfa) {
        bool copyu = opcode == 0xfa;
        TCGv_i32 dst = tcg_temp_new_i32();
        TCGv_i32 low = tcg_temp_new_i32();
        TCGv_i32 words[4];
        TCGLabel *aligned = gen_new_label();

        /* Both forms check destination alignment before any access. */
        tcg_gen_add_i32(dst, cpu_r[ry], cpu_r[rx]);
        tcg_gen_andi_i32(low, dst, 15);
        tcg_gen_brcondi_i32(TCG_COND_EQ, low, 0, aligned);
        gen_helper_raise_unit(tcg_env, tcg_constant_i32(C33_EXCP_ALIGNMENT));
        gen_set_label(aligned);
        if (copyu) {
            /* Probe in architectural order. Even if a word straddles
             * pages, the second fault address is the last byte. */
            gen_load(cpu_r[ry], 1, false);
            gen_load(gen_addr(cpu_r[ry], 15), 1, false);
        }
        /* Read both fragments before storing any overlapping bytes. */
        for (unsigned i = 0; i < 4; i++) {
            words[i] = tcg_temp_new_i32();
            tcg_gen_qemu_ld_i32(words[i], gen_addr(cpu_r[ry], 4 * i),
                                MMU_USER_IDX, MO_LEUL |
                                (!copyu && !i ? MO_ALIGN_16 : MO_UNALN));
        }
        for (unsigned i = 0; i < 4; i++) {
            gen_store(gen_addr(dst, 4 * i), words[i], 4);
        }
        tcg_gen_addi_i32(cpu_r[ry], cpu_r[ry], 16);
        return true;
    }
    if ((insn & 0xff00) == 0xaf00) {                    /* ll.w %rx,[%ry] */
        TCGv_i32 addr = tcg_temp_new_i32();
        TCGv_i32 v;

        tcg_gen_mov_i32(addr, cpu_r[ry]);
        v = tcg_temp_new_i32();
        tcg_gen_qemu_ld_i32(v, addr, MMU_USER_IDX, MO_LEUL | MO_ALIGN);
        tcg_gen_mov_i32(cpu_lock_addr, addr);
        tcg_gen_mov_i32(cpu_lock_value, v);
        tcg_gen_mov_i32(cpu_r[rx], v);
        return true;
    }
    if ((insn & 0xff01) == 0xee00) {                    /* ll.d %rx,[%ry] */
        TCGv_i64 v = tcg_temp_new_i64();

        tcg_gen_qemu_ld_i64(v, cpu_r[ry], MMU_USER_IDX, MO_LEUQ | MO_ALIGN);
        tcg_gen_ori_i32(cpu_lock_addr, cpu_r[ry], 1);
        tcg_gen_extr_i64_i32(cpu_lock_value, cpu_lock_high, v);
        store_pair(rx, v);
        return true;
    }
    if ((insn & 0xff01) == 0xef00) {                    /* sc.d %rx,[%ry] */
        /* The same rules as sc.w: a store to the pair that ll.d read is a
         * compare-and-swap, and one elsewhere in the line succeeds. */
        TCGv_i32 addr = tcg_temp_new_i32();
        TCGv_i32 held = tcg_temp_new_i32();
        TCGv_i64 want = tcg_temp_new_i64();
        TCGv_i64 old = tcg_temp_new_i64();
        TCGv_i64 value = load_pair(rx);
        TCGLabel *aligned = gen_new_label();
        TCGLabel *fail = gen_new_label();
        TCGLabel *other_pair = gen_new_label();
        TCGLabel *done = gen_new_label();

        tcg_gen_mov_i32(addr, cpu_r[ry]);
        tcg_gen_andi_i32(held, addr, 7);
        tcg_gen_brcondi_i32(TCG_COND_EQ, held, 0, aligned);
        gen_helper_raise_unit(tcg_env, tcg_constant_i32(C33_EXCP_ALIGNMENT));
        gen_set_label(aligned);
        tcg_gen_xor_i32(held, addr, cpu_lock_addr);
        tcg_gen_brcondi_i32(TCG_COND_GTU, held, 15, fail);
        tcg_gen_brcondi_i32(TCG_COND_NE, held, 1, other_pair);
        tcg_gen_concat_i32_i64(want, cpu_lock_value, cpu_lock_high);
        tcg_gen_atomic_cmpxchg_i64(old, addr, want, value, MMU_USER_IDX,
                                   MO_LEUQ | MO_ALIGN);
        /* cc_z is zero, Z set, when the swap happened. */
        tcg_gen_setcond_i64(TCG_COND_NE, old, old, want);
        tcg_gen_extrl_i64_i32(cpu_cc_z, old);
        tcg_gen_br(done);

        gen_set_label(other_pair);
        tcg_gen_qemu_st_i64(value, addr, MMU_USER_IDX, MO_LEUQ | MO_ALIGN);
        tcg_gen_movi_i32(cpu_cc_z, 0);
        tcg_gen_br(done);

        gen_set_label(fail);
        tcg_gen_movi_i32(cpu_cc_z, 1);

        gen_set_label(done);
        tcg_gen_movi_i32(cpu_lock_addr, -1);
        return true;
    }
    if ((insn & 0xff00) == 0x0500) {                    /* sc.w %rx,[%ry] */
        /*
         * The reservation is a 16-byte line. A store to the reserved word
         * is a compare-and-swap against the value ll.w read; a store
         * elsewhere in the line simply succeeds. Z is set on success.
         */
        TCGv_i32 addr = tcg_temp_new_i32();
        TCGv_i32 line = tcg_temp_new_i32();
        TCGv_i32 held = tcg_temp_new_i32();
        TCGv_i32 old = tcg_temp_new_i32();
        TCGLabel *fail = gen_new_label();
        TCGLabel *other_word = gen_new_label();
        TCGLabel *done = gen_new_label();

        tcg_gen_mov_i32(addr, cpu_r[ry]);
        tcg_gen_andi_i32(line, addr, ~15u);
        tcg_gen_andi_i32(held, cpu_lock_addr, ~15u);
        tcg_gen_brcond_i32(TCG_COND_NE, line, held, fail);
        tcg_gen_brcond_i32(TCG_COND_NE, addr, cpu_lock_addr, other_word);
        tcg_gen_atomic_cmpxchg_i32(old, addr, cpu_lock_value, cpu_r[rx],
                                   MMU_USER_IDX, MO_LEUL | MO_ALIGN);
        /* cc_z is zero, Z set, when the swap happened. */
        tcg_gen_setcond_i32(TCG_COND_NE, cpu_cc_z, old, cpu_lock_value);
        tcg_gen_br(done);

        gen_set_label(other_word);
        tcg_gen_qemu_st_i32(cpu_r[rx], addr, MMU_USER_IDX,
                            MO_LEUL | MO_ALIGN);
        tcg_gen_movi_i32(cpu_cc_z, 0);
        tcg_gen_br(done);

        gen_set_label(fail);
        tcg_gen_movi_i32(cpu_cc_z, 1);

        gen_set_label(done);
        tcg_gen_movi_i32(cpu_lock_addr, -1);
        return true;
    }
    return false;
}

/* ---- vectors (kv260/MMU.md 8.12) ----------------------------------------- */

static uint32_t vofs(unsigned v)
{
    return offsetof(CPUC33State, v) + 16 * v;
}

/* Expand a three-register instruction inline, or return false. */
static bool gen_vector3(unsigned op, uint32_t d, uint32_t a, uint32_t b)
{
    MemOp lane = op & 3;

    switch (op) {
    case 0 ... 2:
        tcg_gen_gvec_add(lane, d, a, b, 16, 16);
        return true;
    case 4 ... 6:
        tcg_gen_gvec_sub(lane, d, a, b, 16, 16);
        return true;
    case 8 ... 10:
        tcg_gen_gvec_cmp(lane == MO_8 ? TCG_COND_GTU : TCG_COND_GT,
                         lane, d, a, b, 16, 16);
        return true;
    case 12 ... 14:
        tcg_gen_gvec_cmp(TCG_COND_EQ, lane, d, a, b, 16, 16);
        return true;
    case 16:
        tcg_gen_gvec_umin(MO_8, d, a, b, 16, 16);
        return true;
    case 17 ... 18:
        tcg_gen_gvec_smin(lane, d, a, b, 16, 16);
        return true;
    case 20:
        tcg_gen_gvec_umax(MO_8, d, a, b, 16, 16);
        return true;
    case 21 ... 22:
        tcg_gen_gvec_smax(lane, d, a, b, 16, 16);
        return true;
    case 32:
        tcg_gen_gvec_usadd(MO_8, d, a, b, 16, 16);
        return true;
    case 33:
        tcg_gen_gvec_ussub(MO_8, d, a, b, 16, 16);
        return true;
    case 35:
        tcg_gen_gvec_mul(MO_16, d, a, b, 16, 16);
        return true;
    case 36:
        tcg_gen_gvec_and(MO_64, d, a, b, 16, 16);
        return true;
    case 37:
        tcg_gen_gvec_or(MO_64, d, a, b, 16, 16);
        return true;
    case 38:
        tcg_gen_gvec_xor(MO_64, d, a, b, 16, 16);
        return true;
    case 39:
        tcg_gen_gvec_andc(MO_64, d, a, b, 16, 16);
        return true;
    default:
        return false;
    }
}

/*
 * vld.q, vld.d, vld.w and the stores. The access comes before the update
 * of the base register, so a fault restarts the instruction.
 */
static void gen_vector_memory(unsigned group, uint32_t p, unsigned a,
                              unsigned d)
{
    bool store = group >= 12, stack = (group & 3) == 3;
    bool after = !stack && (p & 0x1000);
    int32_t disp = stack ? sextract32(p, 0, 13) : sextract32(p, 0, 12);
    TCGv_i32 addr = gen_addr(stack ? cpu_sp : cpu_r[a], after ? 0 : disp);
    uint32_t ofs = vofs(d);

    if (stack || (group & 3) == 0) {
        MemOp mop = MO_128 | MO_LE | MO_ATOM_NONE;
        TCGv_i64 low = tcg_temp_new_i64(), high = tcg_temp_new_i64();
        TCGv_i128 v = tcg_temp_new_i128();

        if (store) {
            tcg_gen_ld_i64(low, tcg_env, ofs);
            tcg_gen_ld_i64(high, tcg_env, ofs + 8);
            tcg_gen_concat_i64_i128(v, low, high);
            tcg_gen_qemu_st_i128(v, addr, MMU_USER_IDX, mop);
        } else {
            tcg_gen_qemu_ld_i128(v, addr, MMU_USER_IDX, mop);
            tcg_gen_extr_i128_i64(low, high, v);
            tcg_gen_st_i64(low, tcg_env, ofs);
            tcg_gen_st_i64(high, tcg_env, ofs + 8);
        }
    } else {
        MemOp mop = (group & 3) == 1 ? MO_LEUQ : MO_LEUL;
        TCGv_i64 v = tcg_temp_new_i64();

        if (store) {
            tcg_gen_ld_i64(v, tcg_env, ofs);
            tcg_gen_qemu_st_i64(v, addr, MMU_USER_IDX, mop);
        } else {
            tcg_gen_qemu_ld_i64(v, addr, MMU_USER_IDX, mop);
            tcg_gen_st_i64(v, tcg_env, ofs);
            tcg_gen_st_i64(tcg_constant_i64(0), tcg_env, ofs + 8);
        }
    }
    if (after) {
        tcg_gen_addi_i32(cpu_r[a], cpu_r[a], disp);
    }
}

/* One prefix, then a halfword from 0xf000 to 0xffff. */
static bool do_vector_insn(DisasContext *dc)
{
    static union c33_vector no_vectors[16];
    static uint32_t no_registers[16];
    unsigned group = (dc->insn >> 8) & 15;
    unsigned a = (dc->insn >> 4) & 15, d = dc->insn & 15;
    uint32_t p = dc->ext[0] & 0x1fff;
    unsigned op, n;

    if ((dc->insn & 0xf000) != 0xf000 || dc->n_ext != 1) {
        return false;
    }
    if (group >= 8) {
        if ((group & 3) == 3 && a) {
            return false;
        }
        gen_vector_memory(group, p, a, d);
        return true;
    }
    if (!c33_vector_op(no_vectors, no_registers, group, p, a, d, false)) {
        return false;
    }
    switch (group) {
    case 0:
        if (gen_vector3(p >> 4, vofs(d), vofs(a), vofs(p & 15))) {
            return true;
        }
        break;
    case 1:
        if (p >> 8 == 0) {                              /* vsel */
            tcg_gen_gvec_bitsel(MO_64, vofs(d), vofs((p >> 4) & 15), vofs(a),
                                vofs(p & 15), 16, 16);
            return true;
        }
        break;
    case 2: {
        MemOp lane = p & 32 ? MO_32 : MO_16;

        n = p & 31;
        switch (p >> 6) {
        case 0:
            tcg_gen_gvec_shli(lane, vofs(d), vofs(a), n, 16, 16);
            break;
        case 1:
            tcg_gen_gvec_shri(lane, vofs(d), vofs(a), n, 16, 16);
            break;
        default:
            tcg_gen_gvec_sari(lane, vofs(d), vofs(a), n, 16, 16);
            break;
        }
        return true;
    }
    case 3:
        op = p >> 4;
        n = 4 * (p & 3);
        switch (op) {
        case 0 ... 2:                                   /* vdup of %ra */
            tcg_gen_gvec_dup_i32(op, vofs(d), 16, 16, cpu_r[a]);
            break;
        case 3:                                         /* vdup of a lane */
            tcg_gen_gvec_dup_mem(MO_32, vofs(d), vofs(a) + n, 16, 16);
            break;
        case 4:                                         /* vins.w */
            tcg_gen_st_i32(cpu_r[a], tcg_env, vofs(d) + n);
            break;
        case 5:                                         /* vget.w */
            tcg_gen_ld_i32(cpu_r[d], tcg_env, vofs(a) + n);
            break;
        default:                                        /* vmsk.b */
            gen_helper_vmsk(cpu_r[d], tcg_env, tcg_constant_i32(a));
            break;
        }
        return true;
    }
    gen_helper_vector(tcg_env, tcg_constant_i32(p << 16 | dc->insn));
    return true;
}

/* ---- one instruction --------------------------------------------------- */

static void translate_one(DisasContext *dc)
{
    const struct c33_form *f = dc->form;
    unsigned op = dc->op;
    unsigned shape = f->shape_id;
    uint16_t insn = dc->insn;
    uint32_t at = dc->at;
    int32_t a = f->nfields > 0 ? fld(insn, &f->f[0]) : 0;
    int32_t b = f->nfields > 1 ? fld(insn, &f->f[1]) : 0;
    TCGv_i32 t, addr, v;

    switch (op) {
    case OP_INVALID:
        if (!do_ext_insn(dc) && !do_vector_insn(dc)) {
            gen_undefined(dc);
        }
        break;

    /*
     * Removed from the PE core or absent from it, and the coprocessor
     * instructions, which this system lacks.
     */
    case OP_DIV0S: case OP_DIV0U: case OP_DIV1: case OP_DIV2S: case OP_DIV3S:
    case OP_MAC: case OP_MIRROR: case OP_SCAN0: case OP_SCAN1:
    case OP_DIV_W: case OP_DIVU_W: case OP_LOOP:
    case OP_MAC_HW: case OP_MAC_W: case OP_MAC1_H: case OP_MAC1_HW:
    case OP_MAC1_W: case OP_MACCLR: case OP_MLT_HW: case OP_REPEAT:
    case OP_RETM: case OP_SAT_B: case OP_SAT_H: case OP_SAT_UB:
    case OP_SAT_UH: case OP_SAT_UW: case OP_SAT_W:
    case OP_LD_C: case OP_DO_C: case OP_LD_CF:
        gen_undefined(dc);
        break;

    case OP_NOP:
        break;

    case OP_HALT: case OP_SLP: case OP_BRK: case OP_RETI: case OP_RETD:
        gen_privilege(dc);
        break;

    case OP_PSRSET:
    case OP_PSRCLR: {
        bool set = op == OP_PSRSET;

        switch (a) {
        case 0:     /* N */
            tcg_gen_movi_i32(cpu_cc_n, set ? -1 : 0);
            break;
        case 1:     /* Z */
            tcg_gen_movi_i32(cpu_cc_z, !set);
            break;
        case 2:     /* V */
            tcg_gen_movi_i32(cpu_cc_v, set ? -1 : 0);
            break;
        case 3:     /* C */
            tcg_gen_movi_i32(cpu_cc_c, set);
            break;
        case 4:     /* IE */
            gen_privilege(dc);
            break;
        default:
            break;  /* "An imm5 of more than 4 is not effective" */
        }
        break;
    }

    /* ---- moves, loads and stores ---- */
    case OP_LD_W:
        switch (shape) {
        case SHAPE_R_I:
            tcg_gen_movi_i32(cpu_r[a], imm_ext_s(dc, b, f->f[1].width));
            return;
        case SHAPE_R_R:
            tcg_gen_mov_i32(cpu_r[a], cpu_r[b]);
            return;
        case SHAPE_R_LRB:
            addr = gen_addr(cpu_r[b], imm_ext(dc, 0, 0));
            tcg_gen_mov_i32(cpu_r[a], gen_load(addr, 4, false));
            return;
        case SHAPE_R_LRBP:
            addr = gen_addr(cpu_r[b], 0);
            v = gen_load(addr, 4, false);
            tcg_gen_addi_i32(cpu_r[b], addr, 4);
            if (a != b) {
                tcg_gen_mov_i32(cpu_r[a], v);
            }
            return;
        case SHAPE_LRB_R:
            gen_store(gen_addr(cpu_r[a], imm_ext(dc, 0, 0)), cpu_r[b], 4);
            return;
        case SHAPE_LRBP_R:
            gen_store(cpu_r[a], cpu_r[b], 4);
            tcg_gen_addi_i32(cpu_r[a], cpu_r[a], 4);
            return;
        case SHAPE_R_LSPPIB:
            addr = gen_addr(cpu_sp, sp_disp(dc, b, f->f[1].width, 4));
            tcg_gen_mov_i32(cpu_r[a], gen_load(addr, 4, false));
            return;
        case SHAPE_LSPPIB_R:
            addr = gen_addr(cpu_sp, sp_disp(dc, a, f->f[0].width, 4));
            gen_store(addr, cpu_r[b], 4);
            return;
        }
        if ((insn & 0xff00) == 0xa000) {
            do_write_sreg(dc, insn & 0xf, cpu_r[(insn >> 4) & 0xf]);
        } else if ((insn & 0xff00) == 0xa400) {
            do_read_sreg(dc, (insn >> 4) & 0xf, cpu_r[insn & 0xf]);
        } else {
            gen_undefined(dc);
        }
        break;

    case OP_LD_B:
    case OP_LD_UB:
    case OP_LD_H:
    case OP_LD_UH: {
        unsigned size = (op == OP_LD_B || op == OP_LD_UB) ? 1 : 2;
        bool sign = op == OP_LD_B || op == OP_LD_H;

        switch (shape) {
        case SHAPE_R_R:
            if (size == 1) {
                if (sign) {
                    tcg_gen_ext8s_i32(cpu_r[a], cpu_r[b]);
                } else {
                    tcg_gen_ext8u_i32(cpu_r[a], cpu_r[b]);
                }
            } else if (sign) {
                tcg_gen_ext16s_i32(cpu_r[a], cpu_r[b]);
            } else {
                tcg_gen_ext16u_i32(cpu_r[a], cpu_r[b]);
            }
            break;
        case SHAPE_R_LRB:
            addr = gen_addr(cpu_r[b], imm_ext(dc, 0, 0));
            tcg_gen_mov_i32(cpu_r[a], gen_load(addr, size, sign));
            break;
        case SHAPE_R_LRBP:
            addr = gen_addr(cpu_r[b], 0);
            v = gen_load(addr, size, sign);
            tcg_gen_addi_i32(cpu_r[b], addr, size);
            if (a != b) {
                tcg_gen_mov_i32(cpu_r[a], v);
            }
            break;
        case SHAPE_LRB_R:
            gen_store(gen_addr(cpu_r[a], imm_ext(dc, 0, 0)), cpu_r[b], size);
            break;
        case SHAPE_LRBP_R:
            gen_store(cpu_r[a], cpu_r[b], size);
            tcg_gen_addi_i32(cpu_r[a], cpu_r[a], size);
            break;
        case SHAPE_R_LSPPIB:
            addr = gen_addr(cpu_sp, sp_disp(dc, b, f->f[1].width, size));
            tcg_gen_mov_i32(cpu_r[a], gen_load(addr, size, sign));
            break;
        case SHAPE_LSPPIB_R:
            addr = gen_addr(cpu_sp, sp_disp(dc, a, f->f[0].width, size));
            gen_store(addr, cpu_r[b], size);
            break;
        default:
            gen_undefined(dc);
            break;
        }
        break;
    }

    /* ---- arithmetic ---- */
    case OP_ADC:
        gen_adc(cpu_r[a], cpu_r[a], cpu_r[b]);
        break;

    case OP_SBC:
        gen_sbc(cpu_r[a], cpu_r[a], cpu_r[b]);
        break;

    case OP_ADD:
        switch (shape) {
        case SHAPE_R_R:
            if (dc->n_ext) {
                /* An ext prefix makes it rd = rs + imm. */
                gen_add(cpu_r[a], cpu_r[b],
                        tcg_constant_i32(imm_ext(dc, 0, 0)));
            } else {
                gen_add(cpu_r[a], cpu_r[a], cpu_r[b]);
            }
            break;
        case SHAPE_R_I:     /* zero-extended */
            gen_add(cpu_r[a], cpu_r[a],
                    tcg_constant_i32(imm_ext(dc, b, f->f[1].width)));
            break;
        case SHAPE_SP_I:    /* words; ext does not apply */
            tcg_gen_addi_i32(cpu_sp, cpu_sp, (uint32_t)a * 4);
            break;
        default:
            gen_undefined(dc);
            break;
        }
        break;

    case OP_SUB:
        switch (shape) {
        case SHAPE_R_R:
            if (dc->n_ext) {
                t = gen_sub_flags(cpu_r[b], tcg_constant_i32(imm_ext(dc, 0, 0)));
            } else {
                t = gen_sub_flags(cpu_r[a], cpu_r[b]);
            }
            tcg_gen_mov_i32(cpu_r[a], t);
            break;
        case SHAPE_R_I:
            t = gen_sub_flags(cpu_r[a],
                              tcg_constant_i32(imm_ext(dc, b, f->f[1].width)));
            tcg_gen_mov_i32(cpu_r[a], t);
            break;
        case SHAPE_SP_I:
            tcg_gen_subi_i32(cpu_sp, cpu_sp, (uint32_t)a * 4);
            break;
        default:
            gen_undefined(dc);
            break;
        }
        break;

    case OP_CMP:
        switch (shape) {
        case SHAPE_R_R:
            if (dc->n_ext) {
                gen_sub_flags(cpu_r[b], tcg_constant_i32(imm_ext(dc, 0, 0)));
            } else {
                gen_sub_flags(cpu_r[a], cpu_r[b]);
            }
            break;
        case SHAPE_R_I:     /* sign-extended */
            gen_sub_flags(cpu_r[a],
                          tcg_constant_i32(imm_ext_s(dc, b, f->f[1].width)));
            break;
        default:
            gen_undefined(dc);
            break;
        }
        break;

    case OP_AND:
    case OP_OR:
    case OP_XOR: {
        TCGv_i32 lhs = cpu_r[a], rhs;

        if (shape == SHAPE_R_R) {
            if (dc->n_ext) {
                /* An ext prefix makes it rd = rs op imm. */
                rhs = tcg_constant_i32(imm_ext(dc, 0, 0));
                lhs = cpu_r[b];
            } else {
                rhs = cpu_r[b];
            }
        } else if (shape == SHAPE_R_I) {
            rhs = tcg_constant_i32(imm_ext_s(dc, b, f->f[1].width));
        } else {
            gen_undefined(dc);
            break;
        }
        if (op == OP_AND) {
            tcg_gen_and_i32(cpu_r[a], lhs, rhs);
        } else if (op == OP_OR) {
            tcg_gen_or_i32(cpu_r[a], lhs, rhs);
        } else {
            tcg_gen_xor_i32(cpu_r[a], lhs, rhs);
        }
        gen_logic_flags(cpu_r[a]);
        break;
    }

    case OP_NOT:
        if (shape == SHAPE_R_R) {
            tcg_gen_not_i32(cpu_r[a], cpu_r[b]);
        } else if (shape == SHAPE_R_I) {
            tcg_gen_movi_i32(cpu_r[a], ~imm_ext_s(dc, b, f->f[1].width));
        } else {
            gen_undefined(dc);
            break;
        }
        gen_logic_flags(cpu_r[a]);
        break;

    /* ---- shifts: N and Z only ---- */
    case OP_SRL:
    case OP_SLL:
    case OP_SRA:
    case OP_SLA:
    case OP_RL:
    case OP_RR: {
        TCGv_i32 n = tcg_temp_new_i32();

        if (shape == SHAPE_R_R) {
            tcg_gen_andi_i32(n, cpu_r[b], 31);
        } else {
            tcg_gen_movi_i32(n, b & 31);
        }
        switch (op) {
        case OP_SRL:
            tcg_gen_shr_i32(cpu_r[a], cpu_r[a], n);
            break;
        case OP_SLL:
        case OP_SLA:
            tcg_gen_shl_i32(cpu_r[a], cpu_r[a], n);
            break;
        case OP_SRA:
            tcg_gen_sar_i32(cpu_r[a], cpu_r[a], n);
            break;
        case OP_RL:
            tcg_gen_rotl_i32(cpu_r[a], cpu_r[a], n);
            break;
        case OP_RR:
            tcg_gen_rotr_i32(cpu_r[a], cpu_r[a], n);
            break;
        }
        gen_nz(cpu_r[a]);
        break;
    }

    /* ---- the stack ---- */
    case OP_PUSHN:
        /* r0..rN, rN highest and r0 at the new [%sp]. */
        for (int i = a; i >= 0; i--) {
            gen_store(gen_addr(cpu_sp, -4 * (a - i + 1)), cpu_r[i], 4);
        }
        tcg_gen_subi_i32(cpu_sp, cpu_sp, 4 * (a + 1));
        break;

    case OP_POPN: {
        TCGv_i32 vals[16];

        for (int i = 0; i <= a; i++) {
            vals[i] = gen_load(gen_addr(cpu_sp, 4 * i), 4, false);
        }
        for (int i = 0; i <= a; i++) {
            tcg_gen_mov_i32(cpu_r[i], vals[i]);
        }
        tcg_gen_addi_i32(cpu_sp, cpu_sp, 4 * (a + 1));
        break;
    }

    case OP_PUSH:
        gen_store(gen_addr(cpu_sp, -4), cpu_r[a], 4);
        tcg_gen_subi_i32(cpu_sp, cpu_sp, 4);
        break;

    case OP_POP:
        v = gen_load(cpu_sp, 4, false);
        tcg_gen_mov_i32(cpu_r[a], v);
        tcg_gen_addi_i32(cpu_sp, cpu_sp, 4);
        break;

    case OP_PUSHS:
        /* %alr alone or %ahr and %alr, with %alr at [%sp]. */
        if ((insn & 0xf) == SR_AHR) {
            gen_store(gen_addr(cpu_sp, -4), cpu_ahr, 4);
            gen_store(gen_addr(cpu_sp, -8), cpu_alr, 4);
            tcg_gen_subi_i32(cpu_sp, cpu_sp, 8);
        } else if ((insn & 0xf) == SR_ALR) {
            gen_store(gen_addr(cpu_sp, -4), cpu_alr, 4);
            tcg_gen_subi_i32(cpu_sp, cpu_sp, 4);
        }
        break;

    case OP_POPS:
        if ((insn & 0xf) == SR_AHR) {
            v = gen_load(cpu_sp, 4, false);
            t = gen_load(gen_addr(cpu_sp, 4), 4, false);
            tcg_gen_mov_i32(cpu_alr, v);
            tcg_gen_mov_i32(cpu_ahr, t);
            tcg_gen_addi_i32(cpu_sp, cpu_sp, 8);
        } else if ((insn & 0xf) == SR_ALR) {
            v = gen_load(cpu_sp, 4, false);
            tcg_gen_mov_i32(cpu_alr, v);
            tcg_gen_addi_i32(cpu_sp, cpu_sp, 4);
        }
        break;

    /* ---- control transfer ---- */
    case OP_CALL:
    case OP_CALL_D:
    case OP_JP:
    case OP_JP_D: {
        enum branch_kind kind;

        if (shape == SHAPE_R) {
            /* A register target's bit 0 reads as 0; ext does not apply. */
            dc->target = tcg_temp_new_i32();
            tcg_gen_andi_i32(dc->target, cpu_r[a], ~1u);
            dc->n_ext = 0;
            kind = BRANCH_INDIRECT;
        } else {
            /* Halfwords from the instruction itself, not the prefixes. */
            dc->dest = at + ((uint32_t)disp_ext(dc, a, f->f[0].width) << 1);
            kind = BRANCH_DIRECT;
        }
        if (op == OP_CALL || op == OP_CALL_D) {
            /* The return address is pushed; call.d returns past the slot. */
            uint32_t ra = op == OP_CALL_D ? at + 4 : at + 2;

            save_unit_sp(dc);
            gen_store(gen_addr(cpu_sp, -4), tcg_constant_i32(ra), 4);
            tcg_gen_subi_i32(cpu_sp, cpu_sp, 4);
        }
        do_branch(dc, kind);
        break;
    }

    case OP_RET:
    case OP_RET_D:
        save_unit_sp(dc);
        dc->target = gen_load(cpu_sp, 4, false);
        tcg_gen_andi_i32(dc->target, dc->target, ~1u);
        tcg_gen_addi_i32(cpu_sp, cpu_sp, 4);
        do_branch(dc, BRANCH_INDIRECT);
        break;

    case OP_JPR:
    case OP_JPR_D:
        dc->target = tcg_temp_new_i32();
        tcg_gen_andi_i32(dc->target, cpu_r[a], ~1u);
        tcg_gen_addi_i32(dc->target, dc->target, at);
        do_branch(dc, BRANCH_INDIRECT);
        break;

    case OP_JREQ: case OP_JREQ_D: case OP_JRNE: case OP_JRNE_D:
    case OP_JRGT: case OP_JRGT_D: case OP_JRGE: case OP_JRGE_D:
    case OP_JRLT: case OP_JRLT_D: case OP_JRLE: case OP_JRLE_D:
    case OP_JRUGT: case OP_JRUGT_D: case OP_JRUGE: case OP_JRUGE_D:
    case OP_JRULT: case OP_JRULT_D: case OP_JRULE: case OP_JRULE_D:
        dc->dest = at + ((uint32_t)disp_ext(dc, a, f->f[0].width) << 1);
        /* Not taken, a delayed one continues two halfwords on. */
        dc->fall = is_delayed(op) ? at + 4 : at + 2;
        dc->cond = gen_cond(op);
        do_branch(dc, BRANCH_COND);
        break;

    /* ---- multiplication ---- */
    case OP_MLT_W:
        tcg_gen_muls2_i32(cpu_alr, cpu_ahr, cpu_r[a], cpu_r[b]);
        break;

    case OP_MLTU_W:
        tcg_gen_mulu2_i32(cpu_alr, cpu_ahr, cpu_r[a], cpu_r[b]);
        break;

    case OP_MLT_H:
    case OP_MLTU_H:
        t = tcg_temp_new_i32();
        if (op == OP_MLT_H) {
            tcg_gen_ext16s_i32(t, cpu_r[a]);
            tcg_gen_ext16s_i32(cpu_alr, cpu_r[b]);
        } else {
            tcg_gen_ext16u_i32(t, cpu_r[a]);
            tcg_gen_ext16u_i32(cpu_alr, cpu_r[b]);
        }
        tcg_gen_mul_i32(cpu_alr, cpu_alr, t);
        break;

    case OP_SWAP:
        tcg_gen_bswap32_i32(cpu_r[a], cpu_r[b]);
        break;

    case OP_SWAPH:      /* the bytes of each halfword */
        t = tcg_temp_new_i32();
        v = tcg_temp_new_i32();
        tcg_gen_shli_i32(t, cpu_r[b], 8);
        tcg_gen_andi_i32(t, t, 0xff00ff00u);
        tcg_gen_shri_i32(v, cpu_r[b], 8);
        tcg_gen_andi_i32(v, v, 0x00ff00ffu);
        tcg_gen_or_i32(cpu_r[a], t, v);
        break;

    /* ---- bits of a byte in memory ---- */
    case OP_BSET:
    case OP_BCLR:
    case OP_BNOT:
    case OP_BTST: {
        uint32_t bit = 1u << (b & 7);

        addr = gen_addr(cpu_r[a], imm_ext(dc, 0, 0));
        v = gen_load(addr, 1, false);
        if (op == OP_BTST) {
            tcg_gen_andi_i32(cpu_cc_z, v, bit);     /* Z only */
            break;
        }
        if (op == OP_BSET) {
            tcg_gen_ori_i32(v, v, bit);
        } else if (op == OP_BCLR) {
            tcg_gen_andi_i32(v, v, ~bit);
        } else {
            tcg_gen_xori_i32(v, v, bit);
        }
        gen_store(addr, v, 1);
        break;
    }

    case OP_INT:
        switch (a & 3) {
        case 0:
            gen_raise(dc, C33_EXCP_SYSCALL, at + 2);
            break;
        case 3:
            gen_raise(dc, C33_EXCP_BREAK, at);
            break;
        default:
            gen_raise(dc, C33_EXCP_TRAP, at + 2);
            break;
        }
        break;

    default:
        qemu_log_mask(LOG_UNIMP, "c33: %s at 0x%08x\n", c33_op_name[op], at);
        gen_undefined(dc);
        break;
    }
}

/*
 * Read the prefixes and the instruction they extend. A third prefix
 * raises the ext exception, with the address of the first prefix as the
 * saved PC.
 */
static bool fetch(DisasContext *dc, CPUC33State *env)
{
    dc->n_ext = 0;
    for (;;) {
        uint32_t pc = dc->base.pc_next;
        uint16_t insn = translator_lduw_end(env, &dc->base, pc, MO_LE);
        const struct c33_form *f = &c33_forms[c33_form_of[insn]];
        unsigned op = pe_encoding_valid(insn) ? f->op : OP_INVALID;

        dc->base.pc_next = pc + 2;
        if (op == OP_EXT) {
            if (dc->n_ext == 2) {
                gen_raise(dc, C33_EXCP_ILLEGAL, pc - 4);
                return false;
            }
            dc->ext[dc->n_ext++] = fld(insn, &f->f[0]);
            continue;
        }
        dc->at = pc;
        dc->insn = insn;
        dc->form = f;
        dc->op = op;
        return true;
    }
}

/* ---- the translator loop ----------------------------------------------- */

static void c33_tr_init_disas_context(DisasContextBase *db, CPUState *cs)
{
    DisasContext *dc = container_of(db, DisasContext, base);

    dc->branch = BRANCH_NONE;
}

static void c33_tr_tb_start(DisasContextBase *db, CPUState *cs)
{
}

static void c33_tr_insn_start(DisasContextBase *db, CPUState *cs)
{
    tcg_gen_insn_start(db->pc_next, 0, 0);
}

static void c33_tr_translate_insn(DisasContextBase *db, CPUState *cs)
{
    DisasContext *dc = container_of(db, DisasContext, base);
    CPUC33State *env = cpu_env(cs);

    dc->unit_pc = db->pc_next;
    dc->in_slot = false;
    if (!fetch(dc, env)) {
        return;
    }
    translate_one(dc);

    if (dc->branch != BRANCH_NONE && db->is_jmp == DISAS_NEXT) {
        /* The slot of a delayed branch. */
        dc->in_slot = true;
        if (fetch(dc, env)) {
            if (is_control(dc->op)) {
                gen_raise(dc, C33_EXCP_ILLEGAL, dc->at + 2);
            } else {
                translate_one(dc);
            }
        }
        if (db->is_jmp == DISAS_NEXT) {
            gen_branch(dc);
        }
        dc->branch = BRANCH_NONE;
    }

    /*
     * Only the first unit of a block may cross into the next page, so
     * stop before a unit that might.
     */
    if (db->is_jmp == DISAS_NEXT &&
        (!translator_is_same_page(db, db->pc_next) ||
         (db->pc_next & ~TARGET_PAGE_MASK) > TARGET_PAGE_SIZE - C33_MAX_UNIT)) {
        db->is_jmp = DISAS_TOO_MANY;
    }
}

static void c33_tr_tb_stop(DisasContextBase *db, CPUState *cs)
{
    DisasContext *dc = container_of(db, DisasContext, base);

    switch (db->is_jmp) {
    case DISAS_NORETURN:
        break;
    case DISAS_TOO_MANY:
        gen_goto(dc, 0, db->pc_next);
        break;
    default:
        g_assert_not_reached();
    }
}

static const TranslatorOps c33_tr_ops = {
    .init_disas_context = c33_tr_init_disas_context,
    .tb_start           = c33_tr_tb_start,
    .insn_start         = c33_tr_insn_start,
    .translate_insn     = c33_tr_translate_insn,
    .tb_stop            = c33_tr_tb_stop,
};

void c33_translate_code(CPUState *cs, TranslationBlock *tb,
                        int *max_insns, vaddr pc, void *host_pc)
{
    DisasContext ctx;

    translator_loop(cs, tb, max_insns, pc, host_pc, &c33_tr_ops, &ctx.base,
                    TCG_TYPE_VA);
}

void c33_cpu_dump_state(CPUState *cs, FILE *f, int flags)
{
    CPUC33State *env = cpu_env(cs);

    qemu_fprintf(f, "PC=%08x SP=%08x PSR=%08x ALR=%08x AHR=%08x TP=%08x\n",
                 env->pc, env->sp, c33_get_psr(env), env->alr, env->ahr,
                 env->tp);
    for (int i = 0; i < 16; i++) {
        qemu_fprintf(f, "R%02d=%08x%c", i, env->r[i], (i % 4) == 3 ? '\n' : ' ');
    }
    for (int i = 0; i < 16; i++) {
        qemu_fprintf(f, "V%02d=%08x:%08x:%08x:%08x%c", i, env->v[i].w[3],
                     env->v[i].w[2], env->v[i].w[1], env->v[i].w[0],
                     (i % 2) ? '\n' : ' ');
    }
}
