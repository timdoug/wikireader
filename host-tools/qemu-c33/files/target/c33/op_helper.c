/*
 * Epson C33 helpers
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "accel/tcg/cpu-loop.h"
#include "exec/helper-proto.h"
#include "fpu/softfloat.h"

/* Raise with env->pc already set by the translated code. */
void HELPER(raise)(CPUC33State *env, uint32_t excp)
{
    CPUState *cs = env_cpu(env);

    cs->exception_index = excp;
    cpu_loop_exit(cs);
}

/* Raise at the start of the unit, undoing what the unit changed. */
void HELPER(raise_unit)(CPUC33State *env, uint32_t excp)
{
    CPUState *cs = env_cpu(env);

    cs->exception_index = excp;
    cpu_loop_exit_restore(cs, GETPC());
}

uint32_t HELPER(get_psr)(CPUC33State *env)
{
    return c33_get_psr(env);
}

/*
 * ld.w %psr,%rs: user mode changes the flags; a change to IE or IL is a
 * privilege violation.
 */
void HELPER(set_psr)(CPUC33State *env, uint32_t value)
{
    if ((value ^ env->psr) & (C33_PSR_IE | C33_PSR_IL)) {
        CPUState *cs = env_cpu(env);

        cs->exception_index = C33_EXCP_PRIVILEGE;
        cpu_loop_exit_restore(cs, GETPC());
    }
    c33_set_flags(env, value);
}

/*
 * The FPU (kv260/MMU.md 8.8 and 8.11) rounds to nearest even and has no
 * exception flags. c33_cpu_reset_hold sets the NaN rules.
 */
#define FLOAT_OP(name, op)                                                   \
uint32_t HELPER(name##_s)(CPUC33State *env, uint32_t a, uint32_t b)          \
{                                                                            \
    return float32_##op(a, b, &env->fp_status);                              \
}                                                                            \
uint64_t HELPER(name##_d)(CPUC33State *env, uint64_t a, uint64_t b)          \
{                                                                            \
    return float64_##op(a, b, &env->fp_status);                              \
}

FLOAT_OP(fadd, add)
FLOAT_OP(fsub, sub)
FLOAT_OP(fmul, mul)
FLOAT_OP(fdiv, div)

uint32_t HELPER(itof_s)(CPUC33State *env, uint32_t a)
{
    return int32_to_float32(a, &env->fp_status);
}

uint64_t HELPER(itof_d)(CPUC33State *env, uint32_t a)
{
    return int32_to_float64(a, &env->fp_status);
}

uint64_t HELPER(utof_d)(CPUC33State *env, uint32_t a)
{
    return uint32_to_float64(a, &env->fp_status);
}

/* A NaN converts like an infinity with the same sign. */
uint32_t HELPER(ftoi_s)(CPUC33State *env, uint32_t a)
{
    if (float32_is_any_nan(a)) {
        return float32_is_neg(a) ? INT32_MIN : INT32_MAX;
    }
    return float32_to_int32_round_to_zero(a, &env->fp_status);
}

uint32_t HELPER(ftoi_d)(CPUC33State *env, uint64_t a)
{
    if (float64_is_any_nan(a)) {
        return float64_is_neg(a) ? INT32_MIN : INT32_MAX;
    }
    return float64_to_int32_round_to_zero(a, &env->fp_status);
}

uint32_t HELPER(ftou_d)(CPUC33State *env, uint64_t a)
{
    if (float64_is_neg(a)) {
        return 0;
    }
    if (float64_is_any_nan(a)) {
        return UINT32_MAX;
    }
    return float64_to_uint32_round_to_zero(a, &env->fp_status);
}

uint64_t HELPER(fcvt_d_s)(CPUC33State *env, uint32_t a)
{
    return float32_to_float64(a, &env->fp_status);
}

uint32_t HELPER(fcvt_s_d)(CPUC33State *env, uint64_t a)
{
    return float64_to_float32(a, &env->fp_status);
}

static void set_compare_flags(CPUC33State *env, FloatRelation r)
{
    switch (r) {
    case float_relation_less:
        c33_set_flags(env, C33_PSR_C | C33_PSR_N);
        break;
    case float_relation_equal:
        c33_set_flags(env, C33_PSR_Z);
        break;
    case float_relation_greater:
        c33_set_flags(env, 0);
        break;
    default:
        c33_set_flags(env, C33_PSR_C);
        break;
    }
}

void HELPER(fcmp_s)(CPUC33State *env, uint32_t a, uint32_t b)
{
    set_compare_flags(env, float32_compare_quiet(a, b, &env->fp_status));
}

void HELPER(fcmp_d)(CPUC33State *env, uint64_t a, uint64_t b)
{
    set_compare_flags(env, float64_compare_quiet(a, b, &env->fp_status));
}

/* crc32.w: four bytes of the reflected CRC-32, polynomial 0xedb88320. */
uint32_t HELPER(crc32)(uint32_t crc, uint32_t data)
{
    crc ^= data;
    for (int i = 0; i < 32; i++) {
        crc = (crc >> 1) ^ (crc & 1 ? 0xedb88320u : 0);
    }
    return crc;
}

/* mul8x4: each byte times the low byte of alpha over 255, rounded. */
uint32_t HELPER(mul8x4)(uint32_t a, uint32_t alpha)
{
    uint32_t r = 0;

    for (int i = 0; i < 32; i += 8) {
        r |= (extract32(a, i, 8) * (alpha & 255) + 127) / 255 << i;
    }
    return r;
}

uint32_t HELPER(addsat)(uint32_t a, uint32_t b)
{
    uint32_t r = 0;

    for (int i = 0; i < 32; i += 8) {
        r |= MIN(extract32(a, i, 8) + extract32(b, i, 8), 255u) << i;
    }
    return r;
}

/*
 * The vector instructions that translate.c does not expand inline, with the
 * group, a, d and prefix fields in insn. Sums, differences and products of
 * binary32 lanes come from softfloat, the rest from the model in
 * emulator/src/c33_vector.h.
 */
void HELPER(vector)(CPUC33State *env, uint32_t insn)
{
    unsigned group = extract32(insn, 8, 4), p = extract32(insn, 16, 13);
    unsigned a = extract32(insn, 4, 4), d = extract32(insn, 0, 4);

    if (group == 0 && p >> 4 >= 64 && p >> 4 <= 66) {
        const union c33_vector x = env->v[a], y = env->v[p & 15];

        for (int i = 0; i < 4; i++) {
            env->v[d].w[i] = p >> 4 == 64
                ? float32_add(x.w[i], y.w[i], &env->fp_status)
                : p >> 4 == 65
                ? float32_sub(x.w[i], y.w[i], &env->fp_status)
                : float32_mul(x.w[i], y.w[i], &env->fp_status);
        }
        return;
    }
    c33_vector_op(env->v, env->r, group, p, a, d, true);
}

/* vmsk.b: bit 7 of each byte. */
uint32_t HELPER(vmsk)(CPUC33State *env, uint32_t a)
{
    uint32_t mask = 0;

    for (int i = 0; i < 16; i++) {
        mask |= (uint32_t)(env->v[a].b[i] >> 7) << i;
    }
    return mask;
}
