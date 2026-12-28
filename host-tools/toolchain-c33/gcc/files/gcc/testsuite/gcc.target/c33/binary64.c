/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

double add (double a, double b) { return a + b; }
double sub (double a, double b) { return a - b; }
double mul (double a, double b) { return a * b; }
double quotient (double a, double b) { return a / b; }
double from_int (int a) { return a; }
double from_unsigned (unsigned a) { return a; }
int to_int (double a) { return a; }
unsigned to_unsigned (double a) { return a; }
double widen (float a) { return a; }
float narrow (double a) { return a; }

/* An argument in %r7 and %r8 is moved to a pair.  */
double odd (int n, double a) { return n ? a + a : a; }

/* { dg-final { scan-assembler-times {fadd[.]d[ \t]+%r[0-9]*[02468],%r[0-9]*[02468]\M} 2 } } */
/* { dg-final { scan-assembler-times {fsub[.]d[ \t]+%r[0-9]*[02468],%r[0-9]*[02468]\M} 1 } } */
/* { dg-final { scan-assembler-times {fmul[.]d[ \t]+%r[0-9]*[02468],%r[0-9]*[02468]\M} 1 } } */
/* { dg-final { scan-assembler-times {fdiv[.]d[ \t]+%r[0-9]*[02468],%r[0-9]*[02468]\M} 1 } } */
/* { dg-final { scan-assembler-times {itof[.]d} 1 } } */
/* { dg-final { scan-assembler-times {utof[.]d} 1 } } */
/* { dg-final { scan-assembler-times {ftoi[.]d} 1 } } */
/* { dg-final { scan-assembler-times {ftou[.]d} 1 } } */
/* { dg-final { scan-assembler-times {fcvt[.]d[.]s} 1 } } */
/* { dg-final { scan-assembler-times {fcvt[.]s[.]d} 1 } } */
/* { dg-final { scan-assembler-not {__[a-z]+[sd]f} } } */
