/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_ASM_C33_PTRACE_H
#define _UAPI_ASM_C33_PTRACE_H

/*
 * A tracee's registers, as PTRACE_GETREGSET and PTRACE_SETREGSET move them
 * (NT_PRSTATUS) and as a core dump's pr_reg holds them.  vector is the trap
 * that entered the kernel and orig_r4 the system call number, -1 outside a
 * call, which may be changed at a syscall-entry stop.  A write leaves
 * vector and reserved as they were and keeps only the PSR's condition
 * flags.
 */
struct user_pt_regs {
	unsigned long r[16];
	unsigned long alr;
	unsigned long ahr;
	unsigned long sp;
	unsigned long vector;
	unsigned long orig_r4;
	unsigned long reserved;
	unsigned long psr;
	unsigned long pc;
};

/*
 * The vector registers of the extended core, %v0 to %v15, lane 0 first.
 * PTRACE_GETREGSET and PTRACE_SETREGSET move them with NT_C33_VECTOR, and a
 * core dump has a note of that type. A thread that has not executed a
 * vector instruction has neither: the read fails with ENODATA, and a write
 * gives the thread vector registers.
 */
struct c33_vector_state {
	unsigned long v[16][4];
};

#define NT_C33_VECTOR	0xc33
#define NN_C33_VECTOR	"LINUX"

/*
 * FDPIC: PTRACE_GETFDPIC reads the address of a process's load map, its own
 * (PTRACE_GETFDPIC_EXEC) or its interpreter's (PTRACE_GETFDPIC_INTERP).
 * 31 and 32 are PTRACE_SYSEMU and PTRACE_SYSEMU_SINGLESTEP.
 */
#define PTRACE_GETFDPIC		33
#define PTRACE_GETFDPIC_EXEC	0
#define PTRACE_GETFDPIC_INTERP	1

/* Read/write the TLS base as a word at DATA; ADDR must be zero. */
#define PTRACE_GET_THREAD_AREA	25
#define PTRACE_SET_THREAD_AREA	26

#endif
