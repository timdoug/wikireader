/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_ATOMIC_H
#define _ASM_C33_ATOMIC_H

#ifndef CONFIG_SMP
#include <asm-generic/atomic.h>
#else
#include <linux/compiler.h>
#include <linux/types.h>
#include <asm/cmpxchg.h>
#include <asm/barrier.h>

/*
 * One ALU instruction between ll.w and sc.w. sc.w sets Z when the store
 * was performed. A store to the line from another CPU, an exception and
 * a return from one all drop the reservation, and the sequence starts
 * again. The encodings are fixed to r4, r5 and r6.
 */
#define C33_ATOMIC(op, insn)						\
static __always_inline int c33_atomic_##op(int i, atomic_t *v, bool fetch) \
{									\
	register int *addr asm("r4") = &v->counter;			\
	register int old asm("r5");					\
	register int val asm("r6");					\
									\
	asm volatile ("1: .short 0xaf45\n"	/* ll.w r5,[r4] */	\
		      "   ld.w %%r6,%%r5\n"				\
		      "   " insn " %%r6,%3\n"				\
		      "   .short 0x0546\n"	/* sc.w [r4],r6 */	\
		      "   jrne 1b"					\
		      : "=&r" (old), "=&r" (val)			\
		      : "r" (addr), "r" (i)				\
		      : "memory", "cc");				\
	return fetch ? old : val;					\
}									\
static __always_inline void arch_atomic_##op(int i, atomic_t *v)	\
{									\
	c33_atomic_##op(i, v, false);					\
}									\
static __always_inline int arch_atomic_fetch_##op(int i, atomic_t *v)	\
{									\
	return c33_atomic_##op(i, v, true);				\
}

C33_ATOMIC(add, "add")
C33_ATOMIC(sub, "sub")
C33_ATOMIC(and, "and")
C33_ATOMIC(or, "or")
C33_ATOMIC(xor, "xor")
#undef C33_ATOMIC

static __always_inline int arch_atomic_add_return(int i, atomic_t *v)
{
	return c33_atomic_add(i, v, false);
}

static __always_inline int arch_atomic_sub_return(int i, atomic_t *v)
{
	return c33_atomic_sub(i, v, false);
}

#define arch_atomic_add_return		arch_atomic_add_return
#define arch_atomic_sub_return		arch_atomic_sub_return

#define arch_atomic_fetch_add		arch_atomic_fetch_add
#define arch_atomic_fetch_sub		arch_atomic_fetch_sub
#define arch_atomic_fetch_and		arch_atomic_fetch_and
#define arch_atomic_fetch_or		arch_atomic_fetch_or
#define arch_atomic_fetch_xor		arch_atomic_fetch_xor

#define arch_atomic_add			arch_atomic_add
#define arch_atomic_sub			arch_atomic_sub
#define arch_atomic_and			arch_atomic_and
#define arch_atomic_or			arch_atomic_or
#define arch_atomic_xor			arch_atomic_xor

#define arch_atomic_read(v)		READ_ONCE((v)->counter)
#define arch_atomic_set(v, i)		WRITE_ONCE(((v)->counter), (i))
#endif
#endif
