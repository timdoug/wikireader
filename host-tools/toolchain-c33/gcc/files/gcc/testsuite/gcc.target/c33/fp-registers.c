/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

/* The first eight FP argument positions are shared between both widths.
   A callee preserves every lane of %v8 through %v11.  */
extern void opaque (void);

double
add (double x, double y)
{
  return x + y;
}

void
touch_saved (void)
{
  __asm__ volatile ("" : : : "s8", "d9", "v10", "v11");
}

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
/* { dg-final { scan-assembler {fadd[.]d[ \t]+%d0,%d1} } } */
/* { dg-final { scan-assembler-times {vst[.]q[ \t]+\[[^\n]*\],%v(8|9|10|11)\M} 4 } } */
/* { dg-final { scan-assembler-times {vld[.]q[ \t]+%v(8|9|10|11),} 4 } } */
