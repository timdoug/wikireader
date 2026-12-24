/* Single-precision soft float for the C33: integer fast paths in front of
   soft-fp.

   Copyright (C) 2026 Free Software Foundation, Inc.

This file is part of GCC.

GCC is free software; you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free
Software Foundation; either version 3, or (at your option) any later
version.

GCC is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or
FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License
for more details.

Under Section 7 of GPL version 3, you are granted additional
permissions described in the GCC Runtime Library Exception, version
3.1, as published by the Free Software Foundation.

You should have received a copy of the GNU General Public License and
a copy of the GCC Runtime Library Exception along with this program;
see the files COPYING3 and COPYING.RUNTIME respectively. If not, see
<http://www.gnu.org/licenses/>. */

/* The general soft-fp routines unpack each operand into a class and
   fields, and pack and round the result through a switch on the classes:
   about a hundred instructions for a multiply, and five cycles an
   instruction from SDRAM. Here the common case, normal operands and a
   normal result, is done on the bits: the product of the mantissas is one
   mltu.w, the sum takes six guard bits, and the result is rounded to
   nearest even, which is the only rounding mode, without exceptions.
   Zeros are handled where the result is exact. Every other case
   (subnormal operands or results, overflow, infinities and NaNs) is passed
   on to soft-fp, compiled here under another name, so the results are the
   ones soft-fp gives. */

#ifndef C33_SFP_FAST_TEST
#define __addsf3 __c33_sfp_addsf3
#define __subsf3 __c33_sfp_subsf3
#define __mulsf3 __c33_sfp_mulsf3
#define __divsf3 __c33_sfp_divsf3
#define __eqsf2 __c33_sfp_eqsf2
#define __nesf2 __c33_sfp_nesf2
#define __lesf2 __c33_sfp_lesf2
#define __ltsf2 __c33_sfp_ltsf2
#define __gesf2 __c33_sfp_gesf2
#define __gtsf2 __c33_sfp_gtsf2
#define __fixsfsi __c33_sfp_fixsfsi
#define __floatsisf __c33_sfp_floatsisf
#include "soft-fp/addsf3.c"
#include "soft-fp/subsf3.c"
#include "soft-fp/mulsf3.c"
#include "soft-fp/divsf3.c"
#include "soft-fp/eqsf2.c"
#include "soft-fp/lesf2.c"
#include "soft-fp/gesf2.c"
#include "soft-fp/fixsfsi.c"
#include "soft-fp/floatsisf.c"
#undef __addsf3
#undef __subsf3
#undef __mulsf3
#undef __divsf3
#undef __eqsf2
#undef __nesf2
#undef __lesf2
#undef __ltsf2
#undef __gesf2
#undef __gtsf2
#undef __fixsfsi
#undef __floatsisf

SFtype __addsf3 (SFtype, SFtype);
SFtype __subsf3 (SFtype, SFtype);
SFtype __mulsf3 (SFtype, SFtype);
SFtype __divsf3 (SFtype, SFtype);
CMPtype __eqsf2 (SFtype, SFtype);
CMPtype __nesf2 (SFtype, SFtype);
CMPtype __lesf2 (SFtype, SFtype);
CMPtype __ltsf2 (SFtype, SFtype);
CMPtype __gesf2 (SFtype, SFtype);
CMPtype __gtsf2 (SFtype, SFtype);
SItype __fixsfsi (SFtype);
SFtype __floatsisf (SItype);
#endif

union c33_sf
{
  SFtype f;
  USItype u;
};

static inline USItype
sf_bits (SFtype f)
{
  union c33_sf x;
  x.f = f;
  return x.u;
}

static inline SFtype
sf_from (USItype u)
{
  union c33_sf x;
  x.u = u;
  return x.f;
}

/* The bits of a NaN that the fast paths never produce: the result of
   sf_add when the operands go to soft-fp. */
#define SF_SLOW 0xffffffffu

/* EXP - 1 < 254: a normal number, neither zero nor subnormal nor
   infinite nor a NaN. Every SDRAM fetch of a taken branch costs some
   twenty cycles, so the normal case is the one laid out to fall
   through. */
#define SF_NORMAL(EXP) ((USItype) (EXP) - 1 < 254)
#define SF_LIKELY(X) __builtin_expect (!!(X), 1)
#define SF_UNLIKELY(X) __builtin_expect (!!(X), 0)

/* A NaN: an exponent of all ones and a nonzero mantissa. */
#define SF_NAN(U) (((U) << 1) > 0xff000000u)

/* Inlined into both callers: a call between them would cost two more
   landings. Apart from the operands that go to soft-fp, a result that
   cancels to zero, and a cancellation of more than one bit, the path has
   no taken branch: the operands are ordered with a mask, the sticky bit
   and the rounding are arithmetic, and the mantissa, implicit bit
   included, is added to the exponent less one, so that a carry out of
   the rounding moves into the exponent. */
static inline __attribute__ ((always_inline)) USItype
sf_add (USItype ua, USItype ub)
{
  USItype a = ua & 0x7fffffff, b = ub & 0x7fffffff;
  USItype ea = a >> 23, eb = b >> 23;
  USItype t, d, ma, mb, lost, m, inc;
  SItype e;

  if (SF_UNLIKELY (!SF_NORMAL (ea) || !SF_NORMAL (eb)))
    {
      /* x + 0 is x for any normal x. */
      if (b == 0 && SF_NORMAL (ea))
	return ua;
      if (a == 0 && SF_NORMAL (eb))
	return ub;
      return SF_SLOW;
    }
  /* |a| < |b| swaps the operands; both magnitudes are below 2^31. */
  t = (ua ^ ub) & (USItype) ((SItype) (a - b) >> 31);
  ua ^= t;
  ub ^= t;
  ea = (ua >> 23) & 0xff;
  eb = (ub >> 23) & 0xff;
  /* The implicit bit at bit 29, and six guard bits below the mantissa. */
  ma = ((ua & 0x7fffff) | 0x800000) << 6;
  mb = ((ub & 0x7fffff) | 0x800000) << 6;
  e = ea;
  d = ea - eb;
  if (SF_UNLIKELY (d > 31))
    d = 31;
  lost = mb & ((1u << d) - 1);
  mb = (mb >> d) | ((lost | -lost) >> 31);
  if (((ua ^ ub) & 0x80000000u) == 0)
    {
      USItype c;
      ma += mb;
      c = ma >> 30;
      ma = (ma >> c) | (ma & c);
      e += c;
    }
  else
    {
      USItype c;
      ma -= mb;
      c = (ma >> 29) ^ 1;
      ma <<= c;
      e -= c;
      if (SF_UNLIKELY (ma < 1u << 29))
	{
	  if (ma == 0)
	    return 0;
	  while (ma < 1u << 21)
	    {
	      ma <<= 8;
	      e -= 8;
	    }
	  while (ma < 1u << 29)
	    {
	      ma <<= 1;
	      e--;
	    }
	}
    }
  m = ma >> 6;
  inc = ((ma & 63) + (m & 1) + 31) >> 6;
  if (SF_UNLIKELY (!SF_NORMAL (e)))
    return SF_SLOW;
  return (ua & 0x80000000u) + (((USItype) e - 1) << 23) + m + inc;
}

#ifdef C33_BINARY32_DISPATCH
/* Linux advertises binary32 through AT_HWCAP.  Statically linked
   soft-fp is also used in DSOs such as Mesa.  Keep the software
   routines available before constructors and in early bootstrap.  */
extern unsigned long getauxval (unsigned long) __attribute__ ((weak));
static int have_binary32;

static void __attribute__ ((constructor))
c33_init_binary32 (void)
{
  if (getauxval)
    {
      /* The bootstrap headers can predate HWCAP_C33_BINARY32.  */
      unsigned long caps = getauxval (16 /* AT_HWCAP */);
      have_binary32 = (caps & (1UL << 6)) != 0;
    }
}

/* rd is also the first argument and the result register.  The
   binary operations read r7.  Use halfwords for older assemblers.  */
#define SF_BINARY(INSN)                                         \
  do                                                            \
    {                                                           \
      if (SF_LIKELY (have_binary32))                            \
        {                                                       \
          register SFtype x __asm__ ("r6") = a;                 \
          register SFtype y __asm__ ("r7") = b;                 \
          __asm__ (".short " #INSN : "+r" (x) : "r" (y));       \
          return x;                                             \
        }                                                       \
    }                                                           \
  while (0)
#else
#define SF_BINARY(INSN) ((void) 0)
#endif

SFtype
__addsf3 (SFtype a, SFtype b)
{
  SF_BINARY (0x0076); /* fadd.s %r6,%r7 */
  USItype r = sf_add (sf_bits (a), sf_bits (b));
  if (SF_LIKELY (r != SF_SLOW))
    return sf_from (r);
  return __c33_sfp_addsf3 (a, b);
}

SFtype
__subsf3 (SFtype a, SFtype b)
{
  SF_BINARY (0x0176); /* fsub.s %r6,%r7 */
  USItype r = sf_add (sf_bits (a), sf_bits (b) ^ 0x80000000u);
  if (SF_LIKELY (r != SF_SLOW))
    return sf_from (r);
  return __c33_sfp_subsf3 (a, b);
}

SFtype
__mulsf3 (SFtype a, SFtype b)
{
  SF_BINARY (0x0276); /* fmul.s %r6,%r7 */
  USItype ua = sf_bits (a), ub = sf_bits (b);
  USItype ea = (ua >> 23) & 0xff, eb = (ub >> 23) & 0xff;
  USItype sign = (ua ^ ub) & 0x80000000u;

  if (SF_LIKELY (SF_NORMAL (ea) && SF_NORMAL (eb)))
    {
      /* The product of two 24-bit mantissas, from 2^46 up to 2^48; c is 1
	 from 2^47, and the 24 bits of the result are those from bit 23 + c,
	 with the rounding and its carry done as in sf_add. */
      UDItype p = (UDItype) ((ua & 0x7fffff) | 0x800000)
		  * ((ub & 0x7fffff) | 0x800000);
      USItype lo = (USItype) p, hi = (USItype) (p >> 32);
      USItype c = hi >> 15, sh = 23 + c;
      USItype m = (hi << (9 - c)) | (lo >> sh);
      USItype inc = ((lo & ((1u << sh) - 1)) + (m & 1) + (1u << (sh - 1)) - 1)
		    >> sh;
      SItype e = (SItype) (ea + eb) - 127 + (SItype) c;

      if (SF_LIKELY (SF_NORMAL (e)))
	return sf_from (sign + (((USItype) e - 1) << 23) + m + inc);
    }
  /* Zero times a finite number is a zero. */
  else if (((ua << 1) == 0 && eb != 255) || ((ub << 1) == 0 && ea != 255))
    return sf_from (sign);
  return __c33_sfp_mulsf3 (a, b);
}

/* The quotient of the mantissas comes from a reciprocal: a line through
   the ends of 1/B for B from 1/2 to 1, good to 4 bits, and three Newton
   steps x(2 - Bx) with mltu.w, each doubling the bits. The quotient from
   it is within a few units of the truth, and the remainder of the exact
   division, computed modulo 2^32, corrects it and rounds it. */
SFtype
__divsf3 (SFtype a, SFtype b)
{
  SF_BINARY (0x0376); /* fdiv.s %r6,%r7 */
  USItype ua = sf_bits (a), ub = sf_bits (b);
  USItype ea = (ua >> 23) & 0xff, eb = (ub >> 23) & 0xff;
  USItype sign = (ua ^ ub) & 0x80000000u;

  if (SF_LIKELY (SF_NORMAL (ea) && SF_NORMAL (eb)))
    {
      USItype ma = (ua & 0x7fffff) | 0x800000;
      USItype mb = (ub & 0x7fffff) | 0x800000;
      SItype e = (SItype) (ea - eb) + 127;
      USItype x, q, r;
      int i;

      if (ma < mb)
	{
	  ma <<= 1;
	  e--;
	}
      if (mb == 0x800000)
	q = ma, r = 0;
      else
	{
	  /* x is 1/B with 31 fraction bits, B being mb / 2^24, from just
	     over 1/2 to 1: 48/17 - 32/17 B, then x (2 - B x). */
	  x = (USItype) (6063607085ull - (((UDItype) mb * 4042404723u) >> 24));
	  for (i = 0; i < 3; i++)
	    {
	      USItype t = (USItype) (((UDItype) mb * x) >> 24);
	      x = (USItype) (((UDItype) x * (0u - t)) >> 31);
	    }
	  /* ma 2^23 / mb is ma x / 2^32. */
	  q = (USItype) (((UDItype) ma * x) >> 32);
	  r = (ma << 23) - q * mb;
	  while ((SItype) r < 0)
	    {
	      q--;
	      r += mb;
	    }
	  while (r >= mb)
	    {
	      q++;
	      r -= mb;
	    }
	}
      /* Up when 2r + (q & 1) > mb: above half, or half and odd. */
      q += (mb - 2 * r - (q & 1)) >> 31;
      if (SF_LIKELY (SF_NORMAL (e)))
	return sf_from (sign + (((USItype) e - 1) << 23) + q);
    }
  /* Zero divided by a finite nonzero number is a zero. */
  else if ((ua << 1) == 0 && SF_NORMAL (eb))
    return sf_from (sign);
  return __c33_sfp_divsf3 (a, b);
}

/* Floats ordered as signed integers: the two zeros are both 0. */
static inline SItype
sf_key (USItype u)
{
  USItype n = (USItype) ((SItype) u >> 31);
  return (SItype) (((u & 0x7fffffff) ^ n) - n);
}

static inline CMPtype
sf_cmp (USItype ua, USItype ub)
{
  SItype ka = sf_key (ua), kb = sf_key (ub);
  return ka < kb ? -1 : ka > kb;
}

CMPtype
__eqsf2 (SFtype a, SFtype b)
{
  USItype ua = sf_bits (a), ub = sf_bits (b);
  if (SF_UNLIKELY (SF_NAN (ua) || SF_NAN (ub)))
    return __c33_sfp_eqsf2 (a, b);
  return sf_key (ua) != sf_key (ub);
}

CMPtype
__nesf2 (SFtype a, SFtype b)
{
  return __eqsf2 (a, b);
}

CMPtype
__lesf2 (SFtype a, SFtype b)
{
  USItype ua = sf_bits (a), ub = sf_bits (b);
  if (SF_UNLIKELY (SF_NAN (ua) || SF_NAN (ub)))
    return __c33_sfp_lesf2 (a, b);
  return sf_cmp (ua, ub);
}

CMPtype
__ltsf2 (SFtype a, SFtype b)
{
  return __lesf2 (a, b);
}

CMPtype
__gesf2 (SFtype a, SFtype b)
{
  USItype ua = sf_bits (a), ub = sf_bits (b);
  if (SF_UNLIKELY (SF_NAN (ua) || SF_NAN (ub)))
    return __c33_sfp_gesf2 (a, b);
  return sf_cmp (ua, ub);
}

CMPtype
__gtsf2 (SFtype a, SFtype b)
{
  return __gesf2 (a, b);
}

SItype
__fixsfsi (SFtype a)
{
#ifdef C33_BINARY32_DISPATCH
  if (SF_LIKELY (have_binary32))
    {
      register USItype x __asm__ ("r6") = sf_bits (a);
      __asm__ (".short 0x0136" : "+r" (x)); /* ftoi.s %r6 */
      return (SItype) x;
    }
#endif
  USItype ua = sf_bits (a);
  USItype ea = (ua >> 23) & 0xff;
  USItype m, r;

  /* Below 1, zeros and subnormals included, the result is 0. From 2^31
     up, and for infinities and NaNs, soft-fp saturates. */
  if (ea < 127)
    return 0;
  if (SF_UNLIKELY (ea > 157))
    return __c33_sfp_fixsfsi (a);
  m = (ua & 0x7fffff) | 0x800000;
  r = ea >= 150 ? m << (ea - 150) : m >> (150 - ea);
  return (ua & 0x80000000u) ? -(SItype) r : (SItype) r;
}

SFtype
__floatsisf (SItype i)
{
#ifdef C33_BINARY32_DISPATCH
  if (SF_LIKELY (have_binary32))
    {
      register USItype x __asm__ ("r6") = (USItype) i;
      __asm__ (".short 0x0126" : "+r" (x)); /* itof.s %r6 */
      return sf_from (x);
    }
#endif
  USItype sign, u, m, rem;
  SItype e;

  if (i == 0)
    return 0;
  sign = i < 0 ? 0x80000000u : 0;
  u = i < 0 ? -(USItype) i : (USItype) i;
  e = 127 + 31;
  while (u < 1u << 24)
    {
      u <<= 8;
      e -= 8;
    }
  while (!(u & 0x80000000u))
    {
      u <<= 1;
      e--;
    }
  m = u >> 8;
  rem = u & 0xff;
  if (rem > 0x80 || (rem == 0x80 && (m & 1)))
    {
      m++;
      if (m == 0x1000000)
	{
	  m >>= 1;
	  e++;
	}
    }
  return sf_from (sign | ((USItype) e << 23) | (m & 0x7fffff));
}
