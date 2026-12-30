/* A const object of a class with a constructor is in .rodata or in .data.
   The declaration does not show which.  */
/* { dg-do run } */
/* { dg-options "-O2 -fPIC" } */
/* { dg-additional-sources "const-declaration-run-2.cc" } */

#pragma GCC visibility push(hidden)

struct Table
{
  unsigned char v[8];
  constexpr Table (int step) : v{}
  {
    for (int i = 0; i < 8; i++)
      v[i] = i * step;
  }
};

struct S
{
  static const Table read_only;
  static const Table written_at_start;
  static int writable;
  static const int plain[4];
};

int
main (int argc, char **)
{
  if (S::read_only.v[argc] != 3 * argc
      || S::written_at_start.v[argc] != 5 * argc
      || S::writable != 1
      || S::plain[argc] != argc + 1)
    __builtin_abort ();
  return 0;
}
