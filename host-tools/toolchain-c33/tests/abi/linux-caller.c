/* The executable half of the C33 Linux ELF ABI test. See run-abi-mmu.sh. */
#include <complex.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef unsigned int u32;
typedef int v2si __attribute__ ((vector_size (8)));
typedef short v2hi __attribute__ ((vector_size (4)));
struct F2 { float a, b; };
struct D1 { double a; };
struct FD { float a; double b; };
union U { double d; unsigned long long l; u32 w[2]; };
struct B { unsigned a : 3, b : 11, c : 18; signed char d; };

extern _Thread_local int lib_tls;
extern int lib_data;
extern const char *const lib_names[];
extern char lib_big[];
extern float complex cf (float complex, float complex);
extern double complex cd (double complex, double complex);
extern v2si vadd (v2si, v2si);
extern v2hi vsub (v2hi, v2hi);
extern struct F2 f2 (int, struct F2);
extern struct D1 d1 (struct D1, int);
extern struct FD fd (struct FD);
extern union U un (union U);
extern struct B bits (struct B);
extern _Bool flip (_Bool);
extern long double ld (long double, float);
extern float many (float, double, float, double, float, double);
extern u32 conv (double, float, u32, int);
extern int cmps (double, double, float, float);
extern double vsum (int, va_list);
extern double lsum (int, ...);
extern int tls_bump (int);
extern int *tls_addr (void);
extern u32 through (u32);
extern u32 tail (u32);
extern u32 (*callback_ptr (void)) (u32);
extern u32 (*own_ptr (void)) (u32);
extern int have_missing (void);
extern u32 atomics (u32);
extern u32 divs (int, int, u32, u32);
extern long long lconv (double, float, unsigned long long);

u32 app_data = 77;
static u32 app_private = 5;
static char app_big[70000];
static jmp_buf jb;
u32 app_call (u32 x)
{
  app_private += x;
  app_big[69999] = 1;
  if (x == 0xdead)
    longjmp (jb, 3);
  return app_private * 2;
}

static double pass (int n, ...)
{
  va_list ap;
  va_start (ap, n);
  double s = vsum (n, ap);
  va_end (ap);
  return s;
}

static void *thread (void *arg)
{
  lib_tls += 100;
  int r = tls_bump (*(int *) arg);
  return (void *) (long) (r * 1000 + lib_tls);
}

int main (void)
{
  volatile float one = 1;
  volatile double nan_ = NAN;
  int k = one;
  float complex c = cf (1 + 2 * I, 3 * one - I);
  printf ("cf %g %g\n", crealf (c), cimagf (c));
  double complex e = cd (1.5 + 2 * I, 3 * one - 0.25 * I);
  printf ("cd %g %g\n", creal (e), cimag (e));
  v2si v = vadd ((v2si) { k, 2 }, (v2si) { 10, 20 });
  v2hi w = vsub ((v2hi) { k, 2 }, (v2hi) { 10, 20 });
  printf ("vec %d %d %d %d\n", v[0], v[1], w[0], w[1]);
  struct F2 f = f2 (3, (struct F2) { one, 2.5 });
  struct D1 d = d1 ((struct D1) { 1.25 }, 4);
  struct FD g = fd ((struct FD) { 0.5, 2.25 });
  union U u = un ((union U) { 6.5 });
  struct B b = bits ((struct B) { 7, 2000, 200000, 100 });
  printf ("agg %g %g %g %g %g %g %d %d %d %d\n", f.a, f.b, d.a, g.a, g.b, u.d,
	  b.a, b.b, b.c, b.d);
  printf ("bool %d %d ld %Lg many %g conv %u\n", flip (0), flip (k),
	  ld (10, 4), many (1, 2, 3, 4, 5, 6),
	  conv (3e9, 5.75f, 4000000000u, -7));
  printf ("cmp %x %x %x %x\n", cmps (1, 2, 3, 3), cmps (2, 1, 4, 3),
	  cmps (2, 2, one, 3), cmps (nan_, 1, nan_, 2));
  printf ("va %g %g\n", lsum (2, 1, 2.5, 3LL, 4, 5.5, 6000000000LL),
	  pass (1, 7, 8.25, -9LL));
  int t = tls_bump (4);
  printf ("tls %d %d %d\n", t, lib_tls, tls_addr () == &lib_tls);
  pthread_t th;
  void *r;
  pthread_create (&th, 0, thread, &k);
  pthread_join (th, &r);
  printf ("thread %ld %d\n", (long) r, lib_tls);
  u32 t1 = through (9), t2 = through (10), t3 = tail (3);
  printf ("calls %u %u %u %u %d\n", t1, t2, t3, app_private, app_big[69999]);
  printf ("ptr %d %d %d\n", callback_ptr () == app_call,
	  own_ptr () == through, have_missing ());
  printf ("data %d %s %d\n", lib_data, lib_names[k + 1], lib_big[199999]);
  printf ("atomic %u %u\n", atomics (3), atomics (4));
  printf ("div %u %u\n", divs (-1000, 7, 4000000000u, 9),
	  divs (12345, -k, 17, 0x80000001));
  printf ("ll %lld\n", lconv (-5e12, 7e9f, 1ull << 63));
  int j = setjmp (jb);
  if (!j)
    through (0xdead - 19 - 2 * 1);
  printf ("jmp %d\n", j);
  printf ("math %.10g %.10g %.7g\n", sin (k), pow (2.5, k * 3.5), sqrtf (2 * k));
  return 0;
}
