/* { dg-do compile } */
/* { dg-options "-O2 -mno-fdpic -mcore=c33mmu" } */

/* Every floating-point comparison is an fcmp and a branch.  */
#define TESTS(T, S)							\
  int lt##S (T a, T b, int x, int y) { return a < b ? x : y; }		\
  int le##S (T a, T b, int x, int y) { return a <= b ? x : y; }		\
  int eq##S (T a, T b, int x, int y) { return a == b ? x : y; }		\
  int nlt##S (T a, T b, int x, int y) { return !(a < b) ? x : y; }	\
  int nle##S (T a, T b, int x, int y) { return !(a <= b) ? x : y; }	\
  int un##S (T a, T b, int x, int y)					\
    { return __builtin_isunordered (a, b) ? x : y; }			\
  int lg##S (T a, T b, int x, int y)					\
    { return __builtin_islessgreater (a, b) ? x : y; }
TESTS (float, s)
TESTS (double, d)

/* { dg-final { scan-assembler {fcmp[.]s} } } */
/* { dg-final { scan-assembler {fcmp[.]d} } } */
/* { dg-final { scan-assembler-not {__(eq|ne|ge|le|lt|gt|unord)[sd]f2} } } */
