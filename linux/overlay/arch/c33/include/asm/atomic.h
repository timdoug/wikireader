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
 * again. Only fetch operations need a copy of the old value. Early
 * clobbers keep the address and operand intact on every retry.
 */
#define C33_ATOMIC(op, insn)						\
static __always_inline int c33_atomic_##op(int i, atomic_t *v, bool fetch) \
{									\
	int old, val;							\
									\
	if (!fetch) {							\
		asm volatile ("1: ll.w %0,[%1]\n"			\
			      "   " insn " %0,%2\n"			\
			      "   sc.w %0,[%1]\n"			\
			      "   jrne 1b"				\
			      : "=&r" (val)				\
			      : "r" (&v->counter), "r" (i)		\
			      : "memory", "cc");			\
		return val;						\
	}								\
	asm volatile ("1: ll.w %0,[%2]\n"				\
		      "   ld.w %1,%0\n"					\
		      "   " insn " %1,%3\n"				\
		      "   sc.w %1,[%2]\n"				\
		      "   jrne 1b"					\
		      : "=&r" (old), "=&r" (val)			\
		      : "r" (&v->counter), "r" (i)			\
		      : "memory", "cc");				\
	return old;							\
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
 * aligns s64 to 4. Each s64 operand names the even register of its pair.
 * %R selects the high word.
 */
typedef struct {
	s64 __aligned(8) counter;
} atomic64_t;

#define ATOMIC64_INIT(i)	{ (i) }

static __always_inline s64 arch_atomic64_read(const atomic64_t *v)
{
	s64 val;

	asm volatile ("ll.d %0,[%1]"
		      : "=&r" (val) : "r" (&v->counter), "m" (*v));
	return val;
}

#define C33_ATOMIC64(op, low, high)					\
static __always_inline s64 c33_atomic64_##op(s64 i, atomic64_t *v, bool fetch) \
{									\
	s64 old, val;							\
									\
	if (!fetch) {							\
		asm volatile ("1: ll.d %0,[%1]\n"			\
			      "   " low " %0,%2\n"			\
			      "   " high " %R0,%R2\n"			\
			      "   sc.d %0,[%1]\n"			\
			      "   jrne 1b"				\
			      : "=&r" (val)				\
			      : "r" (&v->counter), "r" (i)		\
			      : "memory", "cc");			\
		return val;						\
	}								\
	asm volatile ("1: ll.d %0,[%2]\n"				\
		      "   ld.w %1,%0\n"					\
		      "   ld.w %R1,%R0\n"				\
		      "   " low " %1,%3\n"				\
		      "   " high " %R1,%R3\n"				\
		      "   sc.d %1,[%2]\n"				\
		      "   jrne 1b"					\
		      : "=&r" (old), "=&r" (val)			\
		      : "r" (&v->counter), "r" (i)			\
		      : "memory", "cc");				\
	return old;							\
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
	s64 old;

	asm volatile ("1: ll.d %0,[%1]\n"
		      "   sc.d %2,[%1]\n"
		      "   jrne 1b"
		      : "=&r" (old)
		      : "r" (&v->counter), "r" (new)
		      : "memory", "cc");
	return old;
}

static __always_inline s64 arch_atomic64_cmpxchg(atomic64_t *v, s64 old, s64 new)
{
	s64 seen;

	asm volatile ("1: ll.d %0,[%1]\n"
		      "   cmp %0,%3\n"
		      "   jrne 2f\n"
		      "   cmp %R0,%R3\n"
		      "   jrne 2f\n"
		      "   sc.d %2,[%1]\n"
		      "   jrne 1b\n"
		      "2:"
		      : "=&r" (seen)
		      : "r" (&v->counter), "r" (new), "r" (old)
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
