/*
 * Emulation of Linux signals for the Epson C33's extended core
 *
 * The frame is linux/arch/c33/kernel/signal.c's: the handler is entered
 * with %sp at the frame, whose first word is the handler's return
 * address, the sigreturn page; %r6 is the signal, %r7 the siginfo and %r8
 * the ucontext. The handler's ret pops that word, so at rt_sigreturn the
 * frame is four bytes below %sp.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu.h"
#include "user-internals.h"
#include "signal-common.h"
#include "linux-user/trace.h"
#include "qemu/plugin.h"

struct target_sigcontext {
    abi_ulong r[16];
    abi_ulong alr;
    abi_ulong ahr;
    abi_ulong sp;
    abi_ulong psr;
    abi_ulong pc;
};

struct target_ucontext {
    abi_ulong tuc_flags;
    abi_ulong tuc_link;
    target_stack_t tuc_stack;
    struct target_sigcontext tuc_mcontext;
    target_sigset_t tuc_sigmask;
};

/*
 * The vector registers, above the frame that the kernel describes in
 * asm/sigcontext.h. qemu saves them in every frame.
 */
#define TARGET_UC_C33_VECTOR 1

struct target_rt_sigframe {
    abi_ulong return_address;
    struct target_siginfo info;
    struct target_ucontext uc;
    uint16_t retcode[4];
    abi_ulong vector[16][4];
};

/* ext 2; ld.w %r4,0xb (rt_sigreturn, 139); int 0; nop */
static const uint16_t sigreturn_code[4] = { 0xc002, 0x6cb4, 0x0480, 0x0000 };

QEMU_BUILD_BUG_ON(TARGET_NR_rt_sigreturn != 139);

static void setup_sigcontext(struct target_sigcontext *sc, CPUC33State *env)
{
    for (int i = 0; i < 16; i++) {
        __put_user(env->r[i], &sc->r[i]);
    }
    __put_user(env->alr, &sc->alr);
    __put_user(env->ahr, &sc->ahr);
    __put_user(env->sp, &sc->sp);
    __put_user(c33_get_psr(env), &sc->psr);
    __put_user(env->pc, &sc->pc);
}

static void restore_sigcontext(CPUC33State *env, struct target_sigcontext *sc)
{
    abi_ulong psr;

    for (int i = 0; i < 16; i++) {
        __get_user(env->r[i], &sc->r[i]);
    }
    __get_user(env->alr, &sc->alr);
    __get_user(env->ahr, &sc->ahr);
    __get_user(env->sp, &sc->sp);
    __get_user(psr, &sc->psr);
    __get_user(env->pc, &sc->pc);
    /* Only the flags come from the frame. */
    c33_set_psr(env, (psr & C33_PSR_FLAGS) | C33_PSR_USER);
}

/*
 * The frame starts where a call puts the return address: the word
 * above it, the siginfo, is 16-byte aligned.
 */
static abi_ulong get_sigframe(struct target_sigaction *ka, CPUC33State *env,
                              size_t frame_size)
{
    abi_ulong sp = target_sigsp(get_sp_from_cpustate(env), ka);

    return ((sp - frame_size + 4) & ~15u) - 4;
}

void setup_rt_frame(int sig, struct target_sigaction *ka,
                    target_siginfo_t *info,
                    target_sigset_t *set, CPUC33State *env)
{
    abi_ulong frame_addr;
    struct target_rt_sigframe *frame;
    /* The exception callback runs with the interrupted state. */
    qemu_plugin_vcpu_exception_cb(env_cpu(env), env->pc);

    frame_addr = get_sigframe(ka, env, sizeof(*frame));
    trace_user_setup_rt_frame(env, frame_addr);
    if (!lock_user_struct(VERIFY_WRITE, frame, frame_addr, 0)) {
        goto give_sigsegv;
    }

    for (int i = 0; i < 4; i++) {
        __put_user(sigreturn_code[i], &frame->retcode[i]);
    }
    __put_user(default_rt_sigreturn, &frame->return_address);
    if (ka->sa_flags & TARGET_SA_SIGINFO) {
        frame->info = *info;
    }
    __put_user(TARGET_UC_C33_VECTOR, &frame->uc.tuc_flags);
    memcpy(frame->vector, env->v, sizeof(frame->vector));
    __put_user(0, &frame->uc.tuc_link);
    target_save_altstack(&frame->uc.tuc_stack, env);
    setup_sigcontext(&frame->uc.tuc_mcontext, env);
    for (int i = 0; i < TARGET_NSIG_WORDS; i++) {
        __put_user(set->sig[i], &frame->uc.tuc_sigmask.sig[i]);
    }
    unlock_user_struct(frame, frame_addr, 1);

    env->pc = ka->_sa_handler;
    env->sp = frame_addr;
    env->r[6] = sig;
    env->r[7] = frame_addr + offsetof(struct target_rt_sigframe, info);
    env->r[8] = frame_addr + offsetof(struct target_rt_sigframe, uc);
    return;

give_sigsegv:
    unlock_user_struct(frame, frame_addr, 1);
    force_sigsegv(sig);
}

long do_rt_sigreturn(CPUC33State *env)
{
    abi_ulong frame_addr = env->sp - offsetof(struct target_rt_sigframe, info);
    struct target_rt_sigframe *frame;
    abi_ulong flags;
    sigset_t set;

    trace_user_do_rt_sigreturn(env, frame_addr);
    if ((frame_addr + 4) & 15) {
        goto badframe;
    }
    if (!lock_user_struct(VERIFY_READ, frame, frame_addr, 1)) {
        goto badframe;
    }

    target_to_host_sigset(&set, &frame->uc.tuc_sigmask);
    set_sigmask(&set);
    restore_sigcontext(env, &frame->uc.tuc_mcontext);
    __get_user(flags, &frame->uc.tuc_flags);
    if (flags & TARGET_UC_C33_VECTOR) {
        memcpy(env->v, frame->vector, sizeof(frame->vector));
    }
    target_restore_altstack(&frame->uc.tuc_stack, env);

    unlock_user_struct(frame, frame_addr, 0);
    return -QEMU_ESIGRETURN;

badframe:
    force_sig(TARGET_SIGSEGV);
    return -QEMU_ESIGRETURN;
}

void setup_sigtramp(abi_ulong sigtramp_page)
{
    uint16_t *tramp = lock_user(VERIFY_WRITE, sigtramp_page, 8, 0);

    assert(tramp != NULL);
    for (int i = 0; i < 4; i++) {
        __put_user(sigreturn_code[i], &tramp[i]);
    }
    default_rt_sigreturn = sigtramp_page;
    unlock_user(tramp, sigtramp_page, 8);
}
