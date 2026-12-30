// A hidden const object of a class with a constructor: the file that
// declares it cannot tell whether it is in .rodata or in .data.
//
//   clang++ -O2 -fPIC -c const-declaration.cc -o a.o
//   clang++ -O2 -fPIC -DDEFINE -c const-declaration.cc -o b.o
//   clang++ a.o b.o -o test && ./test
//
// The link failed while the declaration was taken to be in writable data,
// at an unsigned 26-bit offset from __dp.
#pragma GCC visibility push(hidden)

extern int start;

struct Table {
	unsigned char v[8];
	constexpr Table(int step) : v{} {
		for (int i = 0; i < 8; i++)
			v[i] = i * step;
	}
};

struct S {
	static const Table read_only;
	static const Table written_at_start;
	static int writable;
	static const int plain[4];
};

#ifdef DEFINE
int start = 5;
constexpr Table S::read_only(3);
const Table S::written_at_start(start);
int S::writable = 1;
const int S::plain[4] = {1, 2, 3, 4};
#else
int main(int argc, char **)
{
	return S::read_only.v[argc] != 3 || S::written_at_start.v[argc] != 5 ||
	       S::writable != 1 || S::plain[argc] != 2;
}
#endif
