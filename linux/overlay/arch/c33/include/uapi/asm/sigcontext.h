/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_ASM_C33_SIGCONTEXT_H
#define _UAPI_ASM_C33_SIGCONTEXT_H

struct sigcontext {
	unsigned long r[16];
	unsigned long alr;
	unsigned long ahr;
	unsigned long sp;
	unsigned long psr;
	unsigned long pc;
};

/*
 * Set in uc_flags if the interrupted thread has vector registers. A struct
 * c33_vector_state follows at UC_C33_VECTOR_OFFSET bytes from the end of struct
 * ucontext in the kernel, and rt_sigreturn restores the registers from it.
 */
#define UC_C33_VECTOR		1
#define UC_C33_VECTOR_OFFSET	8

#endif
