/*
 * Epson C33 helpers
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "qemu/osdep.h"
#include "cpu.h"
#include "accel/tcg/cpu-loop.h"
#include "exec/helper-proto.h"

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
