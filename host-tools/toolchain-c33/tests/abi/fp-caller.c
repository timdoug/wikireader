#include "fp-abi.h"
#include "fp-saved.h"

static double
twice (double x)
{
  return x + x;
}

int
main (void)
{
  if (slots (9, 1, 2, 10, 3, 4, 5, 11, 6, 7, 8, 14.5, 1.25f,
             12, 13, 0x10000000eLL) != 13.25)
    return 1;
  if (boxed (3, (struct wide) { 1.25 }, (struct single) { 0.5f }).x != 4.25f)
    return 2;
  struct triple t = indirect (1, 6.25, 2, 1.5f, 3);
  if (t.x != 4.75 || t.tag != 17)
    return 3;
  if (variadic (1.25, 2.5f, 3.5, 4, 0.75) != 7)
    return 4;
  if (across (twice, 1.0, 0.5) != 47.5)
    return 5;
  return saved (overwrite) ? 0 : 6;
}
