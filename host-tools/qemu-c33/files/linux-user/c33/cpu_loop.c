/*
 * qemu user cpu loop for the Epson C33's extended core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu.h"
#include "user-internals.h"
#include "user/cpu_loop.h"
#include "signal-common.h"

/*
 * The interrupt-masking atomics of PE-core code, which the kernel performs
 * on a privilege violation at their psrclr 4 (linux/arch/c33/kernel/
 * legacy-atomic.c):
 *
 *      ld.w    %rS,%psr                ld.w    %rS,%psr
 *      psrclr  4                       psrclr  4
 *      LD      %rD,[%rA]               LD      %rD,[%rA]
 *      cmp     %rD,%rE                 ST      [%rA],%rN
 *      jrne    1f                      ld.w    %psr,%rS
 *      ST      [%rA],%rN
 * 1:   ld.w    %psr,%rS
 *
 * and the same with two word accesses for 8 bytes; see
 * emulate_legacy_atomic64().
 *
 * Returns false for any other privileged instruction.
 */
#define INSN_PSRCLR_IE  0xbf84
#define INSN_LD_PSR(s)  (0xa400 | (s))
#define INSN_CMP(d, e)  (0x2a00 | ((e) << 4) | (d))
#define INSN_JRNE(n)    (0x1a00 | (n))
#define INSN_EXT_4      0xc004
#define INSN_LD_W(d, a) (0x3000 | ((a) << 4) | (d))
#define INSN_ST_W(a, n) (0x3c00 | ((a) << 4) | (n))

static const struct {
    uint16_t load, store;
    unsigned size;
} legacy_ops[] = {
    { 0x2400, 0x3400, 1 },  /* ld.ub, ld.b */
    { 0x2c00, 0x3800, 2 },  /* ld.uh, ld.h */
    { 0x3000, 0x3c00, 4 },  /* ld.w, ld.w */
};

/*
 * After the ld.w %rS,%psr in PREV and the psrclr 4 in insn[0]:
 *
 *      ld.w %rD,[%rA]; ext 4; ld.w %rH,[%rA]
 *      cmp %rD,%rE; jrne 1f; cmp %rH,%rF; jrne 1f      (compare-and-swap)
 *      ld.w [%rA],%rN; ext 4; ld.w [%rA],%rM           (not for a load)
 * 1:   ld.w %psr,%rS
 */
static bool emulate_legacy_atomic64(CPUC33State *env, const uint16_t *insn,
                                    uint16_t prev)
{
    unsigned lo = insn[1] & 15, hi = insn[3] & 15, a = (insn[1] >> 4) & 15;
    unsigned next = 4, nlo = 0, nhi = 0, s;
    abi_ulong addr = env->r[a];
    uint32_t expect[2] = { 0 }, old[2];
    bool cas, store;

    if (insn[1] != INSN_LD_W(lo, a) || insn[3] != INSN_LD_W(hi, a)) {
        return false;
    }
    cas = (insn[4] & 0xff0f) == INSN_CMP(lo, 0);
    if (cas) {
        unsigned elo = (insn[4] >> 4) & 15, ehi = (insn[6] >> 4) & 15;

        if (insn[5] != INSN_JRNE(6) || insn[6] != INSN_CMP(hi, ehi) ||
            insn[7] != INSN_JRNE(4)) {
            return false;
        }
        expect[0] = env->r[elo];
        expect[1] = env->r[ehi];
        next = 8;
    }
    store = (insn[next] & 0xfff0) == INSN_ST_W(a, 0);
    if (store) {
        nlo = insn[next] & 15;
        nhi = insn[next + 2] & 15;
        if (insn[next + 1] != INSN_EXT_4 ||
            insn[next + 2] != INSN_ST_W(a, nhi)) {
            return false;
        }
        next += 3;
    }
    s = (insn[next] >> 4) & 15;
    if ((cas && !store) || (insn[next] & 0xff0f) != 0xa000 ||
        prev != INSN_LD_PSR(s)) {
        return false;
    }

    if (addr & 7) {
        force_sig_fault(TARGET_SIGBUS, TARGET_BUS_ADRALN, env->pc);
        return true;
    }
    start_exclusive();
    if (get_user_u32(old[0], addr) || get_user_u32(old[1], addr + 4)) {
        end_exclusive();
        force_sig_fault(TARGET_SIGSEGV, TARGET_SEGV_MAPERR, addr);
        return true;
    }
    /* The 8 bytes are in one page, so both stores fault or neither does. */
    if (store && (!cas || (old[0] == expect[0] && old[1] == expect[1])) &&
        (put_user_u32(env->r[nlo], addr) ||
         put_user_u32(env->r[nhi], addr + 4))) {
        end_exclusive();
        force_sig_fault(TARGET_SIGSEGV, TARGET_SEGV_ACCERR, addr);
        return true;
    }
    end_exclusive();

    env->r[lo] = old[0];
    env->r[hi] = old[1];
    c33_set_flags(env, env->r[s]);
    env->pc += 2 * (next + 1);
    return true;
}

static bool emulate_legacy_atomic(CPUC33State *env)
{
    abi_ulong pc = env->pc, addr, word;
    uint16_t insn[12], prev;
    unsigned d, a, e, n, s, i, size, shift;
    uint32_t mask, cur, old;
    bool cas;

    if (get_user_u16(insn[0], pc) || insn[0] != INSN_PSRCLR_IE ||
        get_user_u16(prev, pc - 2)) {
        return false;
    }
    for (i = 1; i < ARRAY_SIZE(insn); i++) {
        if (get_user_u16(insn[i], pc + 2 * i)) {
            insn[i] = 0;
        }
    }
    if (insn[2] == INSN_EXT_4) {
        return emulate_legacy_atomic64(env, insn, prev);
    }

    for (i = 0; i < ARRAY_SIZE(legacy_ops); i++) {
        if ((insn[1] & 0xff00) == legacy_ops[i].load) {
            break;
        }
    }
    if (i == ARRAY_SIZE(legacy_ops)) {
        return false;
    }
    size = legacy_ops[i].size;
    d = insn[1] & 15;
    a = (insn[1] >> 4) & 15;

    if (insn[2] == INSN_CMP(d, (insn[2] >> 4) & 15) &&
        insn[3] == INSN_JRNE(2) &&
        (insn[4] & 0xfff0) == (legacy_ops[i].store | (a << 4)) &&
        (insn[5] & 0xff0f) == 0xa000) {
        cas = true;
        e = (insn[2] >> 4) & 15;
        n = insn[4] & 15;
        s = (insn[5] >> 4) & 15;
    } else if ((insn[2] & 0xfff0) == (legacy_ops[i].store | (a << 4)) &&
               (insn[3] & 0xff0f) == 0xa000) {
        cas = false;
        e = 0;
        n = insn[2] & 15;
        s = (insn[3] >> 4) & 15;
    } else {
        return false;
    }
    if (prev != INSN_LD_PSR(s)) {
        return false;
    }

    addr = env->r[a];
    if (addr & (size - 1)) {
        force_sig_fault(TARGET_SIGBUS, TARGET_BUS_ADRALN, pc);
        return true;
    }
    word = addr & ~3u;
    shift = (addr & 3) * 8;
    mask = size == 4 ? ~0u : (1u << (8 * size)) - 1;

    start_exclusive();
    if (get_user_u32(cur, word)) {
        end_exclusive();
        force_sig_fault(TARGET_SIGSEGV, TARGET_SEGV_MAPERR, addr);
        return true;
    }
    old = (cur >> shift) & mask;
    if (!cas || old == env->r[e]) {
        cur = (cur & ~(mask << shift)) | ((env->r[n] & mask) << shift);
        if (put_user_u32(cur, word)) {
            end_exclusive();
            force_sig_fault(TARGET_SIGSEGV, TARGET_SEGV_ACCERR, addr);
            return true;
        }
    }
    end_exclusive();

    env->r[d] = old;
    c33_set_flags(env, env->r[s]);
    env->pc = pc + (cas ? 12 : 8);
    return true;
}

void cpu_loop(CPUC33State *env)
{
    CPUState *cs = env_cpu(env);
    int trapnr;
    abi_long ret;

    for (;;) {
        cpu_exec_start(cs);
        trapnr = cpu_exec(cs);
        cpu_exec_end(cs);
        qemu_process_cpu_events(cs);

        switch (trapnr) {
        case C33_EXCP_SYSCALL:
            /* The ll.w reservation is cleared on exception entry. */
            env->lock_addr = -1;
            /* int 0: the number in %r4, arguments %r6-%r11, result %r4. */
            if (env->r[4] == TARGET_NR_c33_set_tls) {
                env->tp = env->r[6];
                env->r[4] = 0;
                break;
            }
            ret = do_syscall(env, env->r[4],
                             env->r[6], env->r[7], env->r[8],
                             env->r[9], env->r[10], env->r[11], 0, 0);
            if (ret == -QEMU_ERESTARTSYS) {
                env->pc -= 2;
            } else if (ret != -QEMU_ESIGRETURN && ret != -QEMU_ESETPC) {
                env->r[4] = ret;
            }
            break;
        case C33_EXCP_TRAP:
            force_sig_fault(TARGET_SIGSEGV, TARGET_SEGV_MAPERR, env->pc);
            break;
        case C33_EXCP_BREAK:
        case EXCP_DEBUG:
            force_sig_fault(TARGET_SIGTRAP, TARGET_TRAP_BRKPT, env->pc);
            break;
        case C33_EXCP_ILLEGAL:
            force_sig_fault(TARGET_SIGILL, TARGET_ILL_ILLOPC, env->pc);
            break;
        case C33_EXCP_ALIGNMENT:
            force_sig_fault(TARGET_SIGBUS, TARGET_BUS_ADRALN, env->pc);
            break;
        case C33_EXCP_PRIVILEGE:
            env->lock_addr = -1;
            if (!emulate_legacy_atomic(env)) {
                force_sig_fault(TARGET_SIGILL, TARGET_ILL_PRVOPC, env->pc);
            }
            break;
        case EXCP_INTERRUPT:
            /* The pending cpu work was processed above. */
            break;
        case EXCP_ATOMIC:
            cpu_exec_step_atomic(cs);
            break;
        default:
            g_assert_not_reached();
        }
        process_pending_signals(env);
    }
}

void init_main_thread(CPUState *cs, struct image_info *info)
{
    CPUArchState *env = cpu_env(cs);

    env->pc = info->entry;
    env->sp = info->start_stack;
}
