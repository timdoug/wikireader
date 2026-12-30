/* Locals aligned to more than the 16 bytes that a call keeps %sp to: in a
   function that calls, with outgoing stack arguments and a variable-length
   array, and in a leaf. The low bits are read through an asm, which clang
   cannot fold. torture.py and torture-mmu.py run this with the GCC sources. */
void abort (void);

static unsigned long
low_bits (volatile void *p, unsigned long align)
{
  unsigned long v;
  __asm__ ("ld.w %0,%1" : "=r" (v) : "r" (p));
  return v & (align - 1);
}

__attribute__((noinline)) static int
take (volatile void *p, int a, int b, int c, int d, int e, int f)
{
  __asm__ volatile ("" : : "r" (p) : "memory");
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f;
}

#define TEST(ALIGN, SIZE)						\
struct s##ALIGN { _Alignas (ALIGN) unsigned char c[SIZE]; };		\
__attribute__((noinline)) static unsigned long				\
caller##ALIGN (int n)							\
{									\
  struct s##ALIGN t = { { 1, 2, 3 } }, u = t;				\
  int near = n;								\
  volatile char array[n];						\
  array[n - 1] = 7;							\
  if (take (&t, 1, 2, 3, 4, 5, 6) + take (&u, n, 0, 0, 0, 0, 1) != 97 + n) \
    abort ();								\
  if (u.c[2] != 3 || t.c[0] != 1 || array[n - 1] != 7 || near != n)	\
    abort ();								\
  return low_bits (&t, ALIGN) | low_bits (&u, ALIGN);			\
}									\
__attribute__((noinline)) static unsigned long				\
leaf##ALIGN (int x)							\
{									\
  volatile struct s##ALIGN t;						\
  t.c[SIZE - 1] = x;							\
  return low_bits (&t, ALIGN) | (t.c[SIZE - 1] != x);			\
}

TEST (16, 16)
TEST (32, 32)
TEST (64, 192)
TEST (4096, 4096)

int
main (void)
{
  for (int i = 1; i < 66; i++)
    {
      volatile char pad[4 * i];
      pad[0] = 0;
      if (caller16 (i) | caller32 (i) | caller64 (i) | caller4096 (i)
	  | leaf16 (i) | leaf32 (i) | leaf64 (i) | leaf4096 (i))
	abort ();
    }
  return 0;
}
