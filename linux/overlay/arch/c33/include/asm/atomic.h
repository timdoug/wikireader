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

/*
 * ll.d and sc.d are defined for an address aligned to 8 bytes. The ABI
 * aligns s64 to 4. The encodings are fixed to r4, r6 and r8, the even
 * registers of the pairs, and r10 and r11 hold the operand.
 */
typedef struct {
	s64 __aligned(8) counter;
} atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

static __always_inline s64 arch_atomic64_read(const atomic64_t *v)
{
	register const s64 *addr asm("r4") = &v->counter;
	register s64 val asm("r6");

	asm volatile (".short 0xee46"		/* ll.d r6,[r4] */
		      : "=&r" (val) : "r" (addr), "m" (*v));
	return val;
}

#define C33_ATOMIC64(op, low, high)					\
static __always_inline s64 c33_atomic64_##op(s64 i, atomic64_t *v, bool fetch) \
{									\
	register s64 *addr asm("r4") = &v->counter;			\
	register s64 old asm("r6");					\
	register s64 val asm("r8");					\
	register s64 arg asm("r10") = i;				\
									\
	asm volatile ("1: .short 0xee46\n"	/* ll.d r6,[r4] */	\
		      "   ld.w %%r8,%%r6\n"				\
		      "   ld.w %%r9,%%r7\n"				\
		      "   " low " %%r8,%%r10\n"				\
		      "   " high " %%r9,%%r11\n"			\
		      "   .short 0xef48\n"	/* sc.d [r4],r8 */	\
		      "   jrne 1b"					\
		      : "=&r" (old), "=&r" (val)			\
		      : "r" (addr), "r" (arg)				\
		      : "memory", "cc");				\
	return fetch ? old : val;					\
}									\
static __always_inline void arch_atomic64_##op(s64 i, atomic64_t *v)	\
{									\
	c33_atomic64_##op(i, v, false);					\
}									\
static __always_inline s64 arch_atomic64_fetch_##op(s64 i, atomic64_t *v) \
{									\
	return c33_atomic64_##op(i, v, true);				\
}

C33_ATOMIC64(add, "add", "adc")
C33_ATOMIC64(sub, "sub", "sbc")
C33_ATOMIC64(and, "and", "and")
C33_ATOMIC64(or, "or", "or")
C33_ATOMIC64(xor, "xor", "xor")
#undef C33_ATOMIC64

static __always_inline s64 arch_atomic64_add_return(s64 i, atomic64_t *v)
{
	return c33_atomic64_add(i, v, false);
}

static __always_inline s64 arch_atomic64_sub_return(s64 i, atomic64_t *v)
{
	return c33_atomic64_sub(i, v, false);
}

static __always_inline s64 arch_atomic64_xchg(atomic64_t *v, s64 new)
{
	register s64 *addr asm("r4") = &v->counter;
	register s64 old asm("r6");
	register s64 val asm("r8") = new;

	asm volatile ("1: .short 0xee46\n"	/* ll.d r6,[r4] */
		      "   .short 0xef48\n"	/* sc.d [r4],r8 */
		      "   jrne 1b"
		      : "=&r" (old)
		      : "r" (addr), "r" (val)
		      : "memory", "cc");
	return old;
}

static __always_inline s64 arch_atomic64_cmpxchg(atomic64_t *v, s64 old, s64 new)
{
	register s64 *addr asm("r4") = &v->counter;
	register s64 seen asm("r6");
	register s64 val asm("r8") = new;
	register s64 want asm("r10") = old;

	asm volatile ("1: .short 0xee46\n"	/* ll.d r6,[r4] */
		      "   cmp %%r6,%%r10\n"
		      "   jrne 2f\n"
		      "   cmp %%r7,%%r11\n"
		      "   jrne 2f\n"
		      "   .short 0xef48\n"	/* sc.d [r4],r8 */
		      "   jrne 1b\n"
		      "2:"
		      : "=&r" (seen)
		      : "r" (addr), "r" (val), "r" (want)
		      : "memory", "cc");
	return seen;
}

static __always_inline void arch_atomic64_set(atomic64_t *v, s64 i)
{
	arch_atomic64_xchg(v, i);
}

#define arch_atomic64_read		arch_atomic64_read
#define arch_atomic64_set		arch_atomic64_set
#define arch_atomic64_xchg		arch_atomic64_xchg
#define arch_atomic64_cmpxchg		arch_atomic64_cmpxchg

#define arch_atomic64_add_return	arch_atomic64_add_return
#define arch_atomic64_sub_return	arch_atomic64_sub_return

#define arch_atomic64_fetch_add		arch_atomic64_fetch_add
#define arch_atomic64_fetch_sub		arch_atomic64_fetch_sub
#define arch_atomic64_fetch_and		arch_atomic64_fetch_and
#define arch_atomic64_fetch_or		arch_atomic64_fetch_or
#define arch_atomic64_fetch_xor		arch_atomic64_fetch_xor

#define arch_atomic64_add		arch_atomic64_add
#define arch_atomic64_sub		arch_atomic64_sub
#define arch_atomic64_and		arch_atomic64_and
#define arch_atomic64_or		arch_atomic64_or
#define arch_atomic64_xor		arch_atomic64_xor
#endif
#endif
