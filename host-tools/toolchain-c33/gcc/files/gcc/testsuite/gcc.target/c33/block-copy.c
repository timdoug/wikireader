/* { dg-do compile } */
/* { dg-options "-mcore=c33pe -O2" } */

/* Eight aligned words fit the speed threshold.  Six arbitrary bytes
   must use byte loads and stores, even on a CPU with word increments.  */
struct words { unsigned x[8]; };

void
copy_words (struct words *d, const struct words *s)
{
  *d = *s;
}

void
copy_bytes (void *d, const void *s)
{
  __builtin_memcpy (d, s, 6);
}

/* { dg-final { scan-assembler-not "memcpy" } } */
/* { dg-final { scan-assembler {ld[.]w[ \t]+%r[0-9]+,\[%r[0-9]+\]\+} } } */
/* { dg-final { scan-assembler {ld[.]w[ \t]+\[%r[0-9]+\]\+,%r} } } */
/* { dg-final { scan-assembler {ld[.]b[ \t]+\[%r[0-9]+\]\+,%r} } } */
