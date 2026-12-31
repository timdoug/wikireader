/* Verify the upper lanes too. Keep other FP work out of this function. */
__attribute__ ((noinline)) static int
saved (void (*change) (unsigned))
{
  unsigned before[16], after[16];
  for (int i = 0; i < 16; ++i)
    before[i] = 0xff00 + i;
  __asm__ volatile ("vld.q %%v8,[%0]\n\tvld.q %%v9,[%0+16]\n\t"
                    "vld.q %%v10,[%0+32]\n\tvld.q %%v11,[%0+48]"
                    : : "r" (before) : "memory", "v8", "v9", "v10", "v11");
  change (7);
  __asm__ volatile ("vst.q [%0],%%v8\n\tvst.q [%0+16],%%v9\n\t"
                    "vst.q [%0+32],%%v10\n\tvst.q [%0+48],%%v11"
                    : : "r" (after) : "memory");
  for (int i = 0; i < 16; ++i)
    if (before[i] != after[i])
      return 0;
  return 1;
}
