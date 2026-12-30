/* Eight-byte atomics on _Atomic objects, which are aligned to eight bytes.
   Each operation carries or compares across the two words. torture.py and
   torture-mmu.py run this with the GCC sources. */
void abort (void);

typedef unsigned long long u64;
#define CHECK(X) do { if (!(X)) abort (); } while (0)
#define NOINLINE __attribute__((noinline))

struct pair { int a, b; };
struct holder { char c; _Atomic u64 v; char d; };

_Static_assert (_Alignof (_Atomic u64) == 8, "_Atomic long long");
_Static_assert (_Alignof (_Atomic double) == 8, "_Atomic double");
_Static_assert (_Alignof (_Atomic struct pair) == 8, "_Atomic struct");
_Static_assert (_Alignof (u64) == 4, "long long");
_Static_assert (__builtin_offsetof (struct holder, v) == 8, "member");
_Static_assert (sizeof (struct holder) == 24, "holder");

NOINLINE static u64 load (_Atomic u64 *p)
{ return __c11_atomic_load (p, __ATOMIC_SEQ_CST); }
NOINLINE static void store (_Atomic u64 *p, u64 v)
{ __c11_atomic_store (p, v, __ATOMIC_SEQ_CST); }
NOINLINE static u64 swap (_Atomic u64 *p, u64 v)
{ return __c11_atomic_exchange (p, v, __ATOMIC_ACQ_REL); }
NOINLINE static u64 add (_Atomic u64 *p, u64 v)
{ return __c11_atomic_fetch_add (p, v, __ATOMIC_RELAXED); }
NOINLINE static u64 sub (_Atomic u64 *p, u64 v)
{ return __c11_atomic_fetch_sub (p, v, __ATOMIC_SEQ_CST); }
NOINLINE static u64 and (_Atomic u64 *p, u64 v)
{ return __c11_atomic_fetch_and (p, v, __ATOMIC_ACQUIRE); }
NOINLINE static u64 or (_Atomic u64 *p, u64 v)
{ return __c11_atomic_fetch_or (p, v, __ATOMIC_RELEASE); }
NOINLINE static u64 xor (_Atomic u64 *p, u64 v)
{ return __c11_atomic_fetch_xor (p, v, __ATOMIC_SEQ_CST); }
NOINLINE static int cas (_Atomic u64 *p, u64 *e, u64 n)
{ return __c11_atomic_compare_exchange_strong (p, e, n, __ATOMIC_SEQ_CST,
					       __ATOMIC_RELAXED); }
/* The address, new value and old value in other registers. */
NOINLINE static u64 moved (int a, int b, _Atomic u64 *p, u64 v)
{ return __c11_atomic_exchange (p, v + a, __ATOMIC_SEQ_CST) + b; }

NOINLINE static void
check (struct holder *h)
{
  _Atomic u64 *p = &h->v;
  u64 e;

  h->c = 0x55;
  h->d = 0x66;
  store (p, 0x1122334455667788);
  CHECK (load (p) == 0x1122334455667788);
  CHECK (swap (p, 0x00000001ffffffff) == 0x1122334455667788);
  CHECK (add (p, 1) == 0x00000001ffffffff);
  CHECK (sub (p, 1) == 0x0000000200000000);
  CHECK (and (p, 0xffffffff0000ffff) == 0x00000001ffffffff);
  CHECK (or (p, 0x8000000000010000) == 0x000000010000ffff);
  CHECK (xor (p, 0xffffffffffffffff) == 0x800000010001ffff);
  CHECK (load (p) == 0x7ffffffefffe0000);

  /* Only the high words differ, then only the low words. */
  e = 0x7fffffeefffe0000;
  CHECK (!cas (p, &e, 1) && e == 0x7ffffffefffe0000);
  e = 0x7ffffffefffe0001;
  CHECK (!cas (p, &e, 1) && e == 0x7ffffffefffe0000);
  CHECK (load (p) == 0x7ffffffefffe0000);
  CHECK (cas (p, &e, 0xfedcba9876543210) && e == 0x7ffffffefffe0000);
  CHECK (moved (1, 2, p, 0xffffffff) == 0xfedcba9876543212);
  CHECK (load (p) == 0x100000000);
  CHECK (h->c == 0x55 && h->d == 0x66);
}

NOINLINE static double
half (_Atomic double *p)
{
  double old = __c11_atomic_load (p, __ATOMIC_SEQ_CST), new;
  do
    new = old / 2;
  while (!__c11_atomic_compare_exchange_weak (p, &old, new, __ATOMIC_SEQ_CST,
					      __ATOMIC_SEQ_CST));
  return old;
}

static struct holder global;
static _Atomic double number = 3.0;

int
main (void)
{
  struct holder local;
  _Atomic struct pair both;
  struct pair one = { 1, 2 }, two = { 3, 4 }, was;

  check (&global);
  check (&local);
  CHECK (half (&number) == 3.0);
  CHECK (half (&number) == 1.5);
  __c11_atomic_init (&both, one);
  was = __c11_atomic_exchange (&both, two, __ATOMIC_SEQ_CST);
  CHECK (was.a == 1 && was.b == 2);
  was = __c11_atomic_load (&both, __ATOMIC_SEQ_CST);
  CHECK (was.a == 3 && was.b == 4);
  return 0;
}
