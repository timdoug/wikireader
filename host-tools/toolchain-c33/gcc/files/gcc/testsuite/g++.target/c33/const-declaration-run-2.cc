/* The definitions for const-declaration-run.C.  */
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

int start = 5;
constexpr Table S::read_only (3);
const Table S::written_at_start (start);
int S::writable = 1;
const int S::plain[4] = {1, 2, 3, 4};
