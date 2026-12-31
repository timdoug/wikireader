/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "qemu/osdep.h"
#include "qemu.h"
#include "loader.h"
#include "target_elf.h"


const char *get_elf_cpu_model(uint32_t eflags)
{
    return "any";
}

/* The layout of struct pt_regs, which a core dump copies whole. */
void elf_core_copy_regs(target_elf_gregset_t *r, const CPUC33State *env)
{
    for (int i = 0; i < 16; i++) {
        r->pt.r[i] = tswapal(env->r[i]);
    }
    r->pt.alr = tswapal(env->alr);
    r->pt.ahr = tswapal(env->ahr);
    r->pt.sp = tswapal(env->sp);
    r->pt.vector = 0;
    r->pt.orig_r4 = tswapal(-1);
    r->pt.reserved = 0;
    r->pt.psr = tswapal(c33_get_psr(env));
    r->pt.pc = tswapal(env->pc);
}

/* Use the same full-width layout as the kernel and signal frames. */
void elf_core_copy_fpregs(target_elf_fpregset_t *r, const CPUC33State *env)
{
    QEMU_BUILD_BUG_ON(sizeof(*r) != sizeof(env->v));
    memcpy(r, env->v, sizeof(*r));
}
