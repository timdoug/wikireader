/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

/* Every register has both views. A call clobbers them all.  */
extern void opaque (void);

double
across_call (double x, float y)
{
  float single = y + 1.0f;
  double wide = x * x;
  opaque ();
  return wide + single;
}

void
update (double *x, const double *y)
{
  *x += *y;
}

float
inline_add (float a, float b)
{
  __asm__ ("fadd.s %0,%1" : "+f" (a) : "f" (b) : "v0", "d1", "s2");
  return a;
}

/* { dg-final { scan-assembler {vld[.]d[ \t]+%v[0-9]+,} } } */
/* { dg-final { scan-assembler {vst[.]d[ \t]+\[.*\],%v[0-9]+} } } */
/* { dg-final { scan-assembler {fadd[.]s[ \t]+%s[0-9]+,%s[0-9]+} } } */
