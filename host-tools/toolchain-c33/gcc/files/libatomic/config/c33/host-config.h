/* Eight-byte atomics for the C33.
   Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of the GNU Atomic Library (libatomic).

   Libatomic is free software; you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 3 of the License, or
   (at your option) any later version.

   Libatomic is distributed in the hope that it will be useful, but WITHOUT ANY
   WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
   FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
   more details.

   Under Section 7 of GPL version 3, you are granted additional
   permissions described in the GCC Runtime Library Exception, version
   3.1, as published by the Free Software Foundation.

   You should have received a copy of the GNU General Public License and
   a copy of the GCC Runtime Library Exception along with this program;
   see the files COPYING3 and COPYING.RUNTIME respectively.  If not, see
   <http://www.gnu.org/licenses/>.  */

/* An object of eight bytes at an eight-byte boundary is accessed without a
   lock: with ll.d and sc.d on the extended core, and with interrupts masked
   on the others.  An object at any other address is accessed with the lock
   for the address.  A long long has an alignment of only four bytes, so the
   compiler calls these functions and the address is checked here.  LLVM
   emits the same instructions inline.  The fences are in the callers.  */

#undef MAYBE_HAVE_ATOMIC_CAS_8
#define MAYBE_HAVE_ATOMIC_CAS_8 1
#undef FAST_ATOMIC_LDST_8
#define FAST_ATOMIC_LDST_8 1

#include_next <host-config.h>

#if defined(N) && N == 8

static inline UTYPE
c33_load_8 (UTYPE *mptr)
{
  UTYPE oldval;
  UWORD magic;

  if (((uintptr_t) mptr & 7) == 0)
    {
#ifdef __c33mmu__
      UTYPE old;
      __asm__ volatile ("ll.d\t%0,[%1]" : "=&r" (old)
			: "r" (mptr) : "memory");
#else
      register UTYPE old __asm__ ("r4");
      UWORD psr;
      /* The kernel for the extended core emulates this sequence by its
	 shape (arch/c33/kernel/legacy-atomic.c).  */
      __asm__ volatile ("ld.w\t%1,%%psr\n\t"
			"psrclr\t4\n\t"
			"ld.w\t%%r4,[%2]\n\t"
			"ext\t4\n\t"
			"ld.w\t%%r5,[%2]\n\t"
			"ld.w\t%%psr,%1"
			: "=&r" (old), "=&r" (psr)
			: "r" (mptr) : "memory", "cc");
#endif
      return old;
    }

  magic = protect_start (mptr);
  oldval = *mptr;
  protect_end (mptr, magic);
  return oldval;
}

static inline bool
c33_compare_exchange_8 (UTYPE *mptr, UTYPE *eptr, UTYPE newval)
{
  UTYPE expected = *eptr;
  UTYPE oldval;
  UWORD magic;

  if (((uintptr_t) mptr & 7) == 0)
    {
#ifdef __c33mmu__
      UTYPE old;
      __asm__ volatile ("1:\tll.d\t%0,[%1]\n\t"
			"cmp\t%0,%2\n\t"
			"jrne\t2f\n\t"
			"cmp\t%R0,%R2\n\t"
			"jrne\t2f\n\t"
			"sc.d\t%3,[%1]\n\t"
			"jrne\t1b\n"
			"2:"
			: "=&r" (old)
			: "r" (mptr), "r" (expected), "r" (newval)
			: "memory", "cc");
#else
      register UTYPE old __asm__ ("r4");
      register UTYPE new __asm__ ("r8") = newval;
      UWORD elow = expected, ehigh = expected >> 32;
      UWORD psr;
      /* As above.  */
      __asm__ volatile ("ld.w\t%1,%%psr\n\t"
			"psrclr\t4\n\t"
			"ld.w\t%%r4,[%2]\n\t"
			"ext\t4\n\t"
			"ld.w\t%%r5,[%2]\n\t"
			"cmp\t%%r4,%3\n\t"
			"jrne\t1f\n\t"
			"cmp\t%%r5,%4\n\t"
			"jrne\t1f\n\t"
			"ld.w\t[%2],%%r8\n\t"
			"ext\t4\n\t"
			"ld.w\t[%2],%%r9\n"
			"1:\tld.w\t%%psr,%1"
			: "=&r" (old), "=&r" (psr)
			: "r" (mptr), "r" (elow), "r" (ehigh), "r" (new)
			: "memory", "cc");
#endif
      oldval = old;
    }
  else
    {
      magic = protect_start (mptr);
      oldval = *mptr;
      if (oldval == expected)
	*mptr = newval;
      protect_end (mptr, magic);
    }

  if (oldval == expected)
    return true;
  *eptr = oldval;
  return false;
}

/* The generic files build every other operation from this one.  */
# undef atomic_compare_exchange_n
# define atomic_compare_exchange_n(MPTR, EPTR, NEWVAL, WEAK, SM, FM)	\
  c33_compare_exchange_8 (MPTR, EPTR, NEWVAL)

#endif /* N == 8 */
