#include "fp-abi.h"

static double
twice (double x)
{
  return x + x;
}

/* Verify the upper lanes too. Keep other FP work out of this function. */
__attribute__ ((noinline)) static int
saved (void)
{
  unsigned before[16], after[16];
  for (int i = 0; i < 16; ++i)
    before[i] = 0xff00 + i;
  __asm__ volatile ("vld.q %%v8,[%0]\n\tvld.q %%v9,[%0+16]\n\t"
                    "vld.q %%v10,[%0+32]\n\tvld.q %%v11,[%0+48]"
                    : : "r" (before) : "memory", "v8", "v9", "v10", "v11");
  overwrite (7);
  __asm__ volatile ("vst.q [%0],%%v8\n\tvst.q [%0+16],%%v9\n\t"
                    "vst.q [%0+32],%%v10\n\tvst.q [%0+48],%%v11"
                    : : "r" (after) : "memory");
  for (int i = 0; i < 16; ++i)
    if (before[i] != after[i])
      return 0;
  return 1;
}

int
main (void)
{
  if (slots (9, 1, 2, 10, 3, 4, 5, 11, 6, 7, 8, 14.5, 1.25f,
             12, 13, 0x10000000eLL) != 13.25)
    return 1;
  if (boxed (3, (struct wide) { 1.25 }, (struct single) { 0.5f }).x != 4.25f)
    return 2;
  struct triple t = indirect (1, 6.25, 2, 1.5f, 3);
  if (t.x != 4.75 || t.tag != 17)
    return 3;
  if (variadic (1.25, 2.5f, 3.5, 4, 0.75) != 7)
    return 4;
  if (across (twice, 1.0, 0.5) != 47.5)
    return 5;
  return saved () ? 0 : 6;
}
