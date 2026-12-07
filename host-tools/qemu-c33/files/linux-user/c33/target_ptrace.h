/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef C33_TARGET_PTRACE_H
#define C33_TARGET_PTRACE_H

/* linux/arch/c33/include/uapi/asm/ptrace.h */
struct target_user_pt_regs {
    abi_ulong r[16];
    abi_ulong alr;
    abi_ulong ahr;
    abi_ulong sp;
    abi_ulong vector;
    abi_ulong orig_r4;
    abi_ulong reserved;
    abi_ulong psr;
    abi_ulong pc;
};

#endif /* C33_TARGET_PTRACE_H */
