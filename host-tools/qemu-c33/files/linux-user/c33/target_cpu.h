/*
 * C33 specific CPU ABI and functions for linux-user
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef C33_TARGET_CPU_H
#define C33_TARGET_CPU_H

/* User space ends at TASK_SIZE, 2 GiB. */
#define MAX_RESERVED_VA(CPU)    0x7ffffffful

static inline void cpu_clone_regs_child(CPUC33State *env, target_ulong newsp,
                                        unsigned flags)
{
    if (newsp) {
        env->sp = newsp;
    }
    env->r[4] = 0;
}

static inline void cpu_clone_regs_parent(CPUC33State *env, unsigned flags)
{
}

static inline void cpu_set_tls(CPUC33State *env, target_ulong newtls)
{
    env->tp = newtls;
}

static inline abi_ulong get_sp_from_cpustate(CPUC33State *env)
{
    return env->sp;
}

#endif
