/* { dg-do compile } */
/* { dg-options "-mcore=c33pe -O2" } */

/* Both orders should share the quotient call.  */
unsigned
parts (unsigned x, unsigned y, unsigned *r)
{
  *r = x % y;
  return x / y;
}

int
signed_parts (int x, int y, int *q)
{
  *q = x / y;
  return x % y;
}

/* A constant remainder should be cheap enough to compute inline.  */
unsigned
sevenths (unsigned x, unsigned *r)
{
  *r = x % 7;
  return x / 7;
}

/* { dg-final { scan-assembler-times {call([.]d)?[ \t]+__udivsi3} 1 } } */
/* { dg-final { scan-assembler-times {call([.]d)?[ \t]+__divsi3} 1 } } */
/* { dg-final { scan-assembler-not "__u?modsi3" } } */
