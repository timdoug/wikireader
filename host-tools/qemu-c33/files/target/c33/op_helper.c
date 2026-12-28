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
 * The FPU (kv260/MMU.md 8.6 and 8.13) rounds to nearest even and has no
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

static uint32_t blend_pixel(uint32_t dst, uint32_t pen, uint32_t alpha)
{
    static const uint8_t low[3] = { 0, 5, 11 }, size[3] = { 5, 6, 5 };
    uint32_t out = 0;

    for (int i = 0; i < 3; i++) {
        uint32_t d = extract32(dst, low[i], size[i]);
        uint32_t bg = d << (8 - size[i]) | d >> (2 * size[i] - 8);
        uint32_t fg = extract32(pen, 8 * i, 8);
        uint32_t mix = (fg * alpha + 127) / 255 +
                       (bg * (255 - alpha) + 127) / 255;

        out |= mix >> (8 - size[i]) << low[i];
    }
    return out;
}

/* blend565: two pixels, two alpha bytes and the pen in %alr. */
uint32_t HELPER(blend565)(uint32_t dst, uint32_t mask, uint32_t pen)
{
    return blend_pixel(dst & 0xffff, pen, extract32(mask, 0, 8)) |
           blend_pixel(dst >> 16, pen, extract32(mask, 8, 8)) << 16;
}

uint32_t HELPER(addsat)(uint32_t a, uint32_t b)
{
    uint32_t r = 0;

    for (int i = 0; i < 32; i += 8) {
        r |= MIN(extract32(a, i, 8) + extract32(b, i, 8), 255u) << i;
    }
    return r;
}
