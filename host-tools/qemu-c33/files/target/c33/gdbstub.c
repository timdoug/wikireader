/*
 * Epson C33 gdb server stub
 *
 * The core registers follow GDB's org.gnu.gdb.c33.core feature: r0-r15,
 * sp, alr, ahr, psr and pc. The thread pointer and the vector registers are
 * in separate features.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/gdbstub.h"
#include "gdbstub/helpers.h"

enum {
    C33_GDB_SP = 16,
    C33_GDB_ALR,
    C33_GDB_AHR,
    C33_GDB_PSR,
    C33_GDB_PC,
};

int c33_cpu_gdb_read_register(CPUState *cs, GByteArray *mem_buf, int n)
{
    CPUC33State *env = cpu_env(cs);

    if (n < 16) {
        return gdb_get_reg32(mem_buf, env->r[n]);
    }
    switch (n) {
    case C33_GDB_SP:
        return gdb_get_reg32(mem_buf, env->sp);
    case C33_GDB_ALR:
        return gdb_get_reg32(mem_buf, env->alr);
    case C33_GDB_AHR:
        return gdb_get_reg32(mem_buf, env->ahr);
    case C33_GDB_PSR:
        return gdb_get_reg32(mem_buf, c33_get_psr(env));
    case C33_GDB_PC:
        return gdb_get_reg32(mem_buf, env->pc);
    }
    return 0;
}

int c33_cpu_gdb_write_register(CPUState *cs, uint8_t *mem_buf, int n)
{
    CPUC33State *env = cpu_env(cs);
    uint32_t value = ldl_le_p(mem_buf);

    if (n < 16) {
        env->r[n] = value;
        return 4;
    }
    switch (n) {
    case C33_GDB_SP:
        env->sp = value & ~3u;
        break;
    case C33_GDB_ALR:
        env->alr = value;
        break;
    case C33_GDB_AHR:
        env->ahr = value;
        break;
    case C33_GDB_PSR:
        /* A user program sets the flags only. */
        c33_set_flags(env, value);
        break;
    case C33_GDB_PC:
        env->pc = value & ~1u;
        break;
    default:
        return 0;
    }
    return 4;
}

static int c33_gdb_read_tp(CPUState *cs, GByteArray *mem_buf, int n)
{
    return n == 0 ? gdb_get_reg32(mem_buf, cpu_env(cs)->tp) : 0;
}

static int c33_gdb_write_tp(CPUState *cs, uint8_t *mem_buf, int n)
{
    if (n != 0) {
        return 0;
    }
    cpu_env(cs)->tp = ldl_le_p(mem_buf);
    return 4;
}

static int c33_gdb_read_vector(CPUState *cs, GByteArray *mem_buf, int n)
{
    if (n >= 16) {
        return 0;
    }
    g_byte_array_append(mem_buf, cpu_env(cs)->v[n].b, 16);
    return 16;
}

static int c33_gdb_write_vector(CPUState *cs, uint8_t *mem_buf, int n)
{
    if (n >= 16) {
        return 0;
    }
    memcpy(cpu_env(cs)->v[n].b, mem_buf, 16);
    return 16;
}

void c33_cpu_register_gdb_regs(CPUState *cs)
{
    gdb_register_coprocessor(cs, c33_gdb_read_tp, c33_gdb_write_tp,
                             gdb_find_static_feature("c33-tp.xml"));
    gdb_register_coprocessor(cs, c33_gdb_read_vector, c33_gdb_write_vector,
                             gdb_find_static_feature("c33-vector.xml"));
}
