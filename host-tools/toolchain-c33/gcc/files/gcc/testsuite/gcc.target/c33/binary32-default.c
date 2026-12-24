/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

#if defined(__C33_BINARY32__) || !defined(__NO_FPU__)
#error "binary32 should require an explicit opt-in"
#endif

float add (float a, float b) { return a + b; }
int to_int (float a) { return a; }

/* { dg-final { scan-assembler "__addsf3" } } */
/* { dg-final { scan-assembler "__fixsfsi" } } */
/* { dg-final { scan-assembler-not {(fadd|ftoi)[.]s} } } */
