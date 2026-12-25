/* { dg-do run } */
/* { dg-options "-Oz" } */

/* Check the final cursor, extensions, overlapping copies and strides
   that differ from the width of the memory operand.  */
#define DEFINE(NAME, T)						\
  __attribute__((noipa)) static const T *				\
  NAME (int *dst, const T *src, unsigned len)			\
  {									\
    do									\
      *dst++ = *src++;							\
    while (--len);							\
    return src;								\
  }

DEFINE (bytes, signed char)
DEFINE (halves, unsigned short)
DEFINE (words, int)

__attribute__((noipa)) static const unsigned char *
copy (unsigned char *dst, const unsigned char *src, unsigned len)
{
  do
    *dst++ = *src++;
  while (--len);
  return src;
}

__attribute__((noipa)) static const unsigned char *
every_other (int *dst, const unsigned char *src, unsigned len)
{
  do
    {
      *dst++ = *src;
      src += 2;
    }
  while (--len);
  return src;
}

int
main (void)
{
  signed char s[256];
  unsigned short h[256];
  int w[256], d[256];
  unsigned char b[514];
  for (int i = 0; i < 256; ++i)
    {
      s[i] = i - 128;
      h[i] = i * 257;
      w[i] = i * 65537;
      b[2 * i] = i;
      b[2 * i + 1] = 255 - i;
    }
  if (bytes (d, s, 256) != s + 256)
    __builtin_abort ();
  for (int i = 0; i < 256; ++i)
    if (d[i] != i - 128)
      __builtin_abort ();
  if (halves (d, h, 256) != h + 256)
    __builtin_abort ();
  for (int i = 0; i < 256; ++i)
    if (d[i] != i * 257)
      __builtin_abort ();
  if (words (d, w, 256) != w + 256)
    __builtin_abort ();
  for (int i = 0; i < 256; ++i)
    if (d[i] != i * 65537)
      __builtin_abort ();
  if (every_other (d, b + 1, 256) != b + 513)
    __builtin_abort ();
  for (int i = 0; i < 256; ++i)
    if (d[i] != 255 - i)
      __builtin_abort ();
  for (int n = 1; n <= 256; ++n)
    {
      b[0] = n - 1;
      b[n + 1] = 17;
      if (copy (b + 1, b, n) != b + n || b[n + 1] != 17)
	__builtin_abort ();
      for (int i = 1; i <= n; ++i)
	if (b[i] != n - 1)
	  __builtin_abort ();
    }
  return 0;
}
