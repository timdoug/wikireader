// A hidden const variable that a constructor fills in, with a ThinLTO link:
// the initial value is known only after the import of the value from another
// file, and the variable has to stay in the writable data that the importing
// file was compiled for.
//
//   for n in 1 2 3; do
//     clang++ -O2 -fPIC -flto=thin -DPART=$n -c lto-constant.cc -o $n.o
//   done
//   clang++ -flto=thin 1.o 2.o 3.o -o test && ./test
//
// The link failed while GlobalOpt made the variable a constant in .rodata,
// which is not at an unsigned 26-bit offset from __dp.
#pragma GCC visibility push(hidden)

struct Source { static int *const value; };
struct Wrapper { static int *const proto; };
int *get();

#if PART == 1
int main() { return get() != reinterpret_cast<int *>(1); }
#elif PART == 2
int *const Wrapper::proto = Source::value;
int *get() { return Wrapper::proto; }
#else
int *const Source::value = reinterpret_cast<int *>(1);
#endif
