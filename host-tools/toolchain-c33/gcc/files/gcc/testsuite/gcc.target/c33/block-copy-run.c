/* { dg-do run } */
/* { dg-options "-mcore=c33pe -O2" } */

/* A postincrement in the copy must leave each live base usable,
   both later in the same iteration and on the next trip around.  */
struct words { unsigned x[8]; };

__attribute__((noipa)) static unsigned
copy_loop (struct words *d, struct words *s, int count)
{
  unsigned sum = 0;
  for (int i = 0; i < count; i++)
    {
      *d = *s;
      __asm__ volatile ("" : : "r" (d), "r" (s) : "memory");
      sum += d->x[0] + d->x[7];
      s->x[0] += 2;
      s->x[7]++;
      d->x[3] = 17;
    }
  return sum;
}

__attribute__((noipa)) static void *
copy_bytes (void *d, const void *s)
{
  return __builtin_memcpy (d, s, 7);
}

__attribute__((noipa)) static void
copy_shorts (unsigned short *d, const unsigned short *s)
{
  __builtin_memcpy (__builtin_assume_aligned (d, 2),
		    __builtin_assume_aligned (s, 2), 10);
}

int
main (void)
{
  struct words src = {{1, 2, 3, 4, 5, 6, 7, 8}}, dst;
  if (copy_loop (&dst, &src, 4) != 54 || src.x[0] != 9 || src.x[7] != 12
      || dst.x[0] != 7 || dst.x[3] != 17 || dst.x[7] != 11)
    __builtin_abort ();

  unsigned short s[9], d[9];
  for (int i = 0; i < 9; i++)
    {
      s[i] = 0xa589 + i * 513;
      d[i] = 0;
    }
  copy_shorts (d + 1, s + 3);
  for (int i = 0; i < 9; i++)
    if (d[i] != (i >= 1 && i < 6 ? s[i + 2] : 0))
      __builtin_abort ();

  unsigned char *p = (unsigned char *) d, *q = (unsigned char *) s;
  for (unsigned int i = 0; i < sizeof d; i++)
    p[i] = 0x5b;
  for (unsigned int i = 0; i < 4; i++)
    {
      if (copy_bytes (p + 1, q + i) != p + 1)
	__builtin_abort ();
      for (unsigned int j = 0; j < sizeof d; j++)
	if (p[j] != (j && j < 8 ? q[i + j - 1] : 0x5b))
	  __builtin_abort ();
    }
  return 0;
}
