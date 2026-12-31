#include "fp-abi.h"

/* All eight FP slots, overflow in both widths, and five integer words.
   Integer argument k must still fit after FP spills to the stack. */
double
slots (int i, float a, double b, int j, float c, double d, double e, int n,
       float f, float g, double h, double x, float y, int k, int t, long long z)
{
  if (i != 9 || j != 10 || n != 11 || k != 12 || t != 13 || z != 0x10000000eLL)
    return -1;
  if (a != 1 || b != 2 || c != 3 || d != 4 || e != 5 ||
      f != 6 || g != 7 || h != 8)
    return -2;
  return x - y;
}

struct single
boxed (int i, struct wide a, struct single b)
{
  return (struct single) { a.x * i + b.x };
}

struct triple
indirect (int i, double a, int j, float b, int k)
{
  return (struct triple) { a - b, i + 2 * j + 4 * k };
}

double
variadic (double a, float b, double last, ...)
{
  __builtin_va_list ap;
  __builtin_va_start (ap, last);
  int n = __builtin_va_arg (ap, int);
  double x = __builtin_va_arg (ap, double);
  __builtin_va_end (ap);
  return a + b * last - n * x;
}

double
across (double (*fn)(double), double x, double y)
{
  for (int i = 0; i < 5; ++i)
    x = fn (x) + y;
  return x;
}

/* Scalar writes destroy the entire physical register. Exercise all
   alias spellings, with a frame beyond the stack displacement range. */
void
overwrite (unsigned i)
{
  volatile char pad[5000];
  pad[i & 4095] = i;
  __asm__ volatile ("fmov.s %%s8,%0\n\t"
                    "itof.d %%d9,%0\n\t"
                    "vdup.w %%v10,%0\n\t"
                    "fmov.d %%d11,%%d9"
                    : : "r" (i) : "s8", "d9", "v10", "v11");
}
