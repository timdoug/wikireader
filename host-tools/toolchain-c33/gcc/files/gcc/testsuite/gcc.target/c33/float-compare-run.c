/* { dg-do run } */
/* { dg-options "-O2" } */

/* Each comparison of every pair of special and ordinary values, as a branch
   and as a value, against the order computed from the bits.  */

#define INF __builtin_inf ()
#define NAN __builtin_nan ("")
static const double values[] = {
  -INF, -1e300, -2.0, -1.0, -0x1p-140, -0.0, 0.0, 0x1p-140, 0.5, 1.0,
  1.0000001, 2.0, 1e300, INF, NAN, -NAN
};
#define N (sizeof values / sizeof *values)

/* -1, 0 and 1 as usual and 2 for unordered.  */
static __attribute__ ((noinline)) int
order (double a, double b)
{
  union { double d; long long i; } x = { a }, y = { b };
  long long mask = ~0ULL >> 1, inf = 0x7ff0000000000000LL;

  if ((x.i & mask) > inf || (y.i & mask) > inf)
    return 2;
  long long p = x.i < 0 ? -(x.i & mask) : x.i;
  long long q = y.i < 0 ? -(y.i & mask) : y.i;
  return p < q ? -1 : p > q;
}

#define CHECK(COND, WANT)						\
  do									\
    {									\
      int value = (COND) != 0;						\
      int branch = 7;							\
      if (COND)								\
	branch = 1;							\
      else								\
	__asm__ ("" : "+r" (branch));					\
      if (value != (WANT) || branch != ((WANT) ? 1 : 7))		\
	__builtin_abort ();						\
    }									\
  while (0)

#define TEST(NAME, T)							\
  static __attribute__ ((noinline)) void				\
  NAME (T a, T b, int o)						\
  {									\
    CHECK (a < b, o == -1);						\
    CHECK (a <= b, o == -1 || o == 0);					\
    CHECK (a > b, o == 1);						\
    CHECK (a >= b, o == 1 || o == 0);					\
    CHECK (a == b, o == 0);						\
    CHECK (a != b, o != 0);						\
    CHECK (!(a < b), o != -1);						\
    CHECK (!(a <= b), o == 1 || o == 2);				\
    CHECK (!(a > b), o != 1);						\
    CHECK (!(a >= b), o == -1 || o == 2);				\
    CHECK (__builtin_isunordered (a, b), o == 2);			\
    CHECK (!__builtin_isunordered (a, b), o != 2);			\
    CHECK (__builtin_islessgreater (a, b), o == -1 || o == 1);		\
    CHECK (!__builtin_islessgreater (a, b), o == 0 || o == 2);		\
    CHECK (__builtin_isnan (a), order (a, a) == 2);			\
  }									\
  static __attribute__ ((noinline)) void				\
  NAME##_zero (T a, int o)						\
  {									\
    CHECK (a < 0, o == -1);						\
    CHECK (a <= 0, o == -1 || o == 0);					\
    CHECK (a > 0, o == 1);						\
    CHECK (a >= 0, o == 1 || o == 0);					\
    CHECK (a == 0, o == 0);						\
    CHECK (a != 0, o != 0);						\
    CHECK (!(a < 0), o != -1);						\
    CHECK (!(a >= 0), o == -1 || o == 2);				\
  }
TEST (test_double, double)
TEST (test_float, float)

int
main (void)
{
  for (unsigned i = 0; i < N; i++)
    {
      volatile double a = values[i];
      volatile float fa = a;

      test_double_zero (a, order (a, 0));
      test_float_zero (fa, order (fa, 0));
      for (unsigned j = 0; j < N; j++)
	{
	  volatile double b = values[j];
	  volatile float fb = b;

	  test_double (a, b, order (a, b));
	  test_float (fa, fb, order (fa, fb));
	}
    }
  return 0;
}
