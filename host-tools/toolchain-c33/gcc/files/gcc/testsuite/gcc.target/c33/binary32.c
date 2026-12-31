/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

#if !defined(__c33mmu__) || defined(__NO_FPU__)
#error "incorrect target macros"
#endif

float add (float a, float b) { return a + b; }
float sub (float a, float b) { return a - b; }
float mul (float a, float b) { return a * b; }
float quotient (float a, float b) { return a / b; }
float from_int (int a) { return a; }
int to_int (float a) { return a; }

/* { dg-final { scan-assembler-times {fadd[.]s[ \t]+%s[0-9]+,%s[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-times {fsub[.]s[ \t]+%s[0-9]+,%s[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-times {fmul[.]s[ \t]+%s[0-9]+,%s[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-times {fdiv[.]s[ \t]+%s[0-9]+,%s[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-times {itof[.]s[ \t]+%s[0-9]+,%r[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-times {ftoi[.]s[ \t]+%r[0-9]+,%s[0-9]+\M} 1 } } */
/* { dg-final { scan-assembler-not {__[a-z]+[sd]f} } } */
