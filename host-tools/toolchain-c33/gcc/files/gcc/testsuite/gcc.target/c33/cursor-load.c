/* { dg-do compile } */
/* { dg-options "-mcore=c33pe -Oz" } */

/* The output can alias the input, including a distance of one byte.
   Preserve the loop order and return the advanced source cursor.  */
const unsigned char *
copy (unsigned char *dst, const unsigned char *src, unsigned len)
{
  do
    *dst++ = *src++;
  while (--len);
  return src;
}

const signed char *
copy_signed (signed char *dst, const signed char *src, unsigned len)
{
  do
    *dst++ = *src++;
  while (--len);
  return src;
}

/* { dg-final { scan-assembler {ld[.]ub[ \t]+%r[0-9]+,\[%r[0-9]+\]\+} } } */
/* { dg-final { scan-assembler {ld[.]b[ \t]+%r[0-9]+,\[%r[0-9]+\]\+} } } */
