/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu -mbinary32" } */

#if !defined(__C33_BINARY32__) || defined(__NO_FPU__)
#error "incorrect binary32 target macros"
#endif

float add (float a, float b) { return a + b; }
float sub (float a, float b) { return a - b; }
float mul (float a, float b) { return a * b; }
float quotient (float a, float b) { return a / b; }
float from_int (int a) { return a; }
int to_int (float a) { return a; }
double wide (double a, double b) { return a + b; }

/* { dg-final { scan-assembler-times {fadd[.]s[ \t]+%r[0-9]+,%r[67]} 1 } } */
/* { dg-final { scan-assembler-times {fsub[.]s[ \t]+%r[0-9]+,%r[67]} 1 } } */
/* { dg-final { scan-assembler-times {fmul[.]s[ \t]+%r[0-9]+,%r[67]} 1 } } */
/* { dg-final { scan-assembler-times {fdiv[.]s[ \t]+%r[0-9]+,%r[67]} 1 } } */
/* { dg-final { scan-assembler-times {itof[.]s[ \t]+%r[0-9]+} 1 } } */
/* { dg-final { scan-assembler-times {ftoi[.]s[ \t]+%r[0-9]+} 1 } } */
/* { dg-final { scan-assembler-not {__(add|sub|mul|div)sf3|__floatsisf|__fixsfsi} } } */
/* { dg-final { scan-assembler "__adddf3" } } */
