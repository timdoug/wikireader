/* { dg-do run } */
/* { dg-options "-mcore=c33pe -O2" } */

/* Keep the inputs live across an out-of-line division.  Check both
   identities in double precision without dividing in the check.  */
__attribute__ ((noipa)) static unsigned
parts (unsigned x, unsigned y, unsigned *r)
{
  *r = x % y;
  return x / y;
}

__attribute__ ((noipa)) static int
signed_parts (int x, int y, int *q)
{
  *q = x / y;
  return x % y;
}

__attribute__ ((noipa)) static unsigned
sevenths (unsigned x, unsigned *r)
{
  *r = x % 7;
  return x / 7;
}

static unsigned
magnitude (int x)
{
  return x < 0 ? 0u - (unsigned) x : (unsigned) x;
}

static int
check (unsigned x, unsigned y)
{
  unsigned r;
  unsigned q = parts (x, y, &r);
  if (r >= y || (unsigned long long) q * y + r != x)
    return 1;
  q = sevenths (x, &r);
  if (r >= 7 || (unsigned long long) q * 7 + r != x)
    return 1;
  int a = x, b = y, sq;
  if (a == -__INT_MAX__ - 1 && b == -1)
    return 0;
  int sr = signed_parts (a, b, &sq);
  return (magnitude (sr) >= magnitude (b)
          || (sr && (sr < 0) != (a < 0))
          || (long long) sq * b + sr != a);
}

int
main (void)
{
  static const unsigned edge[] = {
    0, 1, 2, 3, 7, 31, 32, 33, 1023, 2048, 65535, 65536, 65537,
    0x7ffffffe, 0x7fffffff, 0x80000000, 0x80000001, -17u, -2u, -1u
  };
  for (unsigned i = 0; i < sizeof edge / sizeof *edge; i++)
    for (unsigned j = 1; j < sizeof edge / sizeof *edge; j++)
      if (check (edge[i], edge[j]))
        return 1;
  unsigned x = 0x62c05ab5u;
  for (unsigned i = 0; i < 1024; i++)
    {
      x = x * 1664525 + 1013904223;
      if (check (x, (x >> (i % 31)) | 1u))
        return 1;
    }
  return 0;
}
