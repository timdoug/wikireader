/* The library half of the C33 Linux ELF ABI test. See run-abi-mmu.sh. */
#include <complex.h>
#include <stdarg.h>
#include <stdatomic.h>

typedef unsigned int u32;
typedef int v2si __attribute__ ((vector_size (8)));
typedef short v2hi __attribute__ ((vector_size (4)));
struct F2 { float a, b; };
struct D1 { double a; };
struct FD { float a; double b; };
union U { double d; unsigned long long l; u32 w[2]; };
struct B { unsigned a : 3, b : 11, c : 18; signed char d; };

_Thread_local int lib_tls = 11;
_Thread_local char lib_tls_pad[100];
static _Thread_local int local_tls = 5;
static _Thread_local double local_tls_d;
int lib_data = 1234;
const char *const lib_names[] = { "zero", "one", "two" };
char lib_big[200000];
static char big_static[100000];
static u32 counter;
extern u32 app_data;                    /* defined by the executable */
extern u32 app_call (u32);
extern int missing (int) __attribute__ ((weak));

float complex cf (float complex a, float complex b) { return a * b; }
double complex cd (double complex a, double complex b) { return a - b * 2; }
v2si vadd (v2si a, v2si b) { return a + b; }
v2hi vsub (v2hi a, v2hi b) { return a - b; }
struct F2 f2 (int k, struct F2 s) { struct F2 r = { s.b * k, s.a }; return r; }
struct D1 d1 (struct D1 s, int k) { s.a *= k; return s; }
struct FD fd (struct FD s) { s.b += s.a; return s; }
union U un (union U u) { u.w[1] ^= 0x80000000; return u; }
struct B bits (struct B b) { b.a++; b.b += b.c; b.d = -b.d; return b; }
_Bool flip (_Bool b) { return !b; }
long double ld (long double x, float y) { return x / y; }
float many (float a, double b, float c, double d, float e, double f)
{
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f;
}
u32 conv (double d, float f, u32 u, int i)
{
  return (u32) d + (u32) f + (int) (i * 0.5f) + (u32) (u * 0.25);
}
int cmps (double a, double b, float c, float d)
{
  return (a < b) | (a <= b) << 1 | (a > b) << 2 | (a >= b) << 3
	 | (a == b) << 4 | (a != b) << 5 | (c < d) << 6 | (c <= d) << 7
	 | (c > d) << 8 | (c >= d) << 9 | (c == d) << 10 | (c != d) << 11
	 | __builtin_isunordered (a, b) << 12 | !(a < b) << 13
	 | !(c >= d) << 14 | __builtin_islessgreater (c, d) << 15;
}
double vsum (int n, va_list ap)
{
  double s = 0;
  while (n--)
    s += va_arg (ap, int) + va_arg (ap, double) + va_arg (ap, long long);
  return s;
}
double lsum (int n, ...)
{
  va_list ap;
  va_start (ap, n);
  double s = vsum (n, ap);
  va_end (ap);
  return s;
}
int tls_bump (int n)
{
  local_tls += n;
  local_tls_d += 0.5;
  lib_tls += local_tls;
  lib_tls_pad[n] = 1;
  return local_tls + (int) (local_tls_d * 2);
}
int *tls_addr (void) { return &lib_tls; }
/* The call goes to the executable, which has a data pointer of its own; the
   accesses after it are to this module's data again. */
u32 through (u32 x)
{
  counter += x;
  u32 r = app_call (counter);
  counter++;
  big_static[counter] = 3;
  lib_big[199999] = 7;
  return r + counter + app_data + big_static[counter] + lib_data;
}
u32 tail (u32 x) { return app_call (x + 1); }
u32 (*callback_ptr (void)) (u32) { return app_call; }
u32 (*own_ptr (void)) (u32) { return through; }
int have_missing (void) { return missing != 0; }
static _Atomic unsigned char a8;
static _Atomic unsigned short a16;
static _Atomic u32 a32;
u32 atomics (u32 n)
{
  u32 r = 0;
  r += atomic_fetch_add (&a8, n);
  r += atomic_fetch_sub (&a16, n) * 3;
  r += atomic_exchange (&a32, n) * 5;
  r += atomic_fetch_xor_explicit (&a32, 0xff, memory_order_relaxed) * 7;
  unsigned char e = n;
  r += atomic_compare_exchange_strong (&a8, &e, 9) * 11;
  u32 e32 = 1;
  r += atomic_compare_exchange_strong (&a32, &e32, 9) * 13 + e32;
  return r + a8 + a16 + a32;
}
u32 divs (int a, int b, u32 c, u32 d)
{
  return a / b * 3 + a % b * 5 + c / d * 7 + c % d * 11 + a / 7 + c / 10;
}
long long lconv (double d, float f, unsigned long long u)
{
  return (long long) d + (long long) f + (unsigned long long) (double) u;
}
