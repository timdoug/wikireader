/* { dg-do compile } */
/* { dg-options "-O2" } */

int signed_imm (int x, int a, int b) { return x < -40000000 ? a : b; }
int small_imm (int x, int a, int b) { return x != 10000 ? a : b; }
int unsigned_imm (unsigned x, int a, int b) { return x > 0x8a000000u ? a : b; }

/* { dg-final { scan-assembler-times {xcmp[ \t]+%r[0-9]+,-?[0-9]} 3 } } */
