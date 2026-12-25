/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _ASM_C33_CMPXCHG_H
#define _ASM_C33_CMPXCHG_H

#ifndef CONFIG_SMP
#include <asm-generic/cmpxchg.h>
#else
#include <linux/build_bug.h>
#include <linux/compiler.h>
#include <asm-generic/cmpxchg-local.h>

/*
 * The PE compiler emits interrupt-masked atomics. Encode ll.w and sc.w
 * ourselves so a store from another CPU can force a retry. The data port
 * is in order and doesn't retire a later access ahead of a pending store.
 */
static __always_inline unsigned long
c33_cmpxchg_word(volatile unsigned long *p, unsigned long old, unsigned long new)
{
	register volatile unsigned long *addr asm("r4") = p;
	register unsigned long seen asm("r5");
	register unsigned long val asm("r6") = new;

	asm volatile ("1: .short 0xaf45\n"	/* ll.w r5,[r4] */
		      "   cmp %%r5,%3\n"
		      "   jrne 2f\n"
		      "   .short 0x0546\n"	/* sc.w [r4],r6 */
		      "   jrne 1b\n"
		      "2:"
		      : "=&r" (seen)
		      : "r" (addr), "r" (val), "r" (old)
		      : "memory", "cc");
	return seen;
}

static __always_inline unsigned long
c33_exchange(volatile void *ptr, unsigned long old, unsigned long new,
	     unsigned int size, bool compare)
{
	volatile unsigned long *p = (void *)((unsigned long)ptr & ~3UL);
	unsigned int shift = ((unsigned long)ptr & 3) * 8;
	unsigned long mask = ~0UL >> (32 - size * 8);
	unsigned long before, seen, val;

	if (size == 4 && compare)
		return c33_cmpxchg_word(p, old, new);

	/* A ticket unlock can change just the low half. Retry if the
	 * adjoining bytes changed, preserving their most recent values.
	 */
	before = READ_ONCE(*p);
	for (;;) {
		val = (before >> shift) & mask;
		if (compare && val != (old & mask))
			return val;
		seen = c33_cmpxchg_word(p, before, (before & ~(mask << shift)) |
						  ((new & mask) << shift));
		if (seen == before)
			return val;
		before = seen;
	}
}

#define __c33_exchange(p, old, new, check) ({				\
	BUILD_BUG_ON(sizeof(*(p)) != 1 && sizeof(*(p)) != 2 &&		\
		     sizeof(*(p)) != 4);					\
	(__typeof__(*(p))) c33_exchange((volatile void *)(p),		\
		(unsigned long)(old), (unsigned long)(new), sizeof(*(p)), check); \
})
#define arch_cmpxchg(p, o, n)		__c33_exchange(p, o, n, true)
#define arch_xchg(p, n)			__c33_exchange(p, 0, n, false)
#define arch_cmpxchg_local		arch_cmpxchg
#define arch_cmpxchg64_local(p, o, n)	__generic_cmpxchg64_local(p, o, n)
#endif
#endif
