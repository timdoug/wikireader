/* Eight-byte atomics of GCC and libatomic: without a lock at a multiple of
   eight, with the lock at any other address, and the alignment of _Atomic
   types (../gcc/ABI.md, "Atomics"). Prints ok.

     c33mmu-linux-musl-gcc -O2 -Wno-nonnull atomic64.c -latomic
     c33-linux-musl-gcc -static -O2 -Wno-nonnull atomic64.c -latomic  */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(X)							\
  do									\
    if (!(X))								\
      {									\
	printf ("atomic64.c:%d: %s\n", __LINE__, #X);			\
	exit (1);							\
      }									\
  while (0)

struct pair { int a, b; };
struct holder { char c; _Atomic uint64_t v; char d; };
struct outer { char c; struct holder h; };

_Static_assert (_Alignof (_Atomic uint64_t) == 8, "_Atomic uint64_t");
_Static_assert (_Alignof (_Atomic double) == 8, "_Atomic double");
_Static_assert (_Alignof (_Atomic struct pair) == 8, "_Atomic struct");
_Static_assert (_Alignof (uint64_t) == 4, "uint64_t");
_Static_assert (offsetof (struct holder, v) == 8, "member");
_Static_assert (sizeof (struct holder) == 24, "record");
_Static_assert (offsetof (struct outer, h) == 8, "nested record");

/* Can be in read-only memory, where a load must not store. */
static const _Atomic uint64_t constant = 0x123456789abcdef0;

static void
check (void *address, int lock_free)
{
  uint64_t *p = address, e;

  CHECK (__atomic_is_lock_free (8, p) == lock_free);
  __atomic_store_n (p, 0x1122334455667788, 5);
  CHECK (__atomic_load_n (p, 5) == 0x1122334455667788);
  CHECK (__atomic_exchange_n (p, 0x1ffffffff, 5) == 0x1122334455667788);
  CHECK (__atomic_fetch_add (p, 1, 5) == 0x1ffffffff);
  CHECK (__atomic_sub_fetch (p, 1, 5) == 0x1ffffffff);
  CHECK (__atomic_fetch_and (p, 0xffffffff0000ffff, 5) == 0x1ffffffff);
  CHECK (__atomic_fetch_or (p, 0x8000000000010000, 5) == 0x10000ffff);
  CHECK (__atomic_xor_fetch (p, ~0ull, 5) == 0x7ffffffefffe0000);
  /* Only the high words differ, then only the low words. */
  e = 0x7fffffeefffe0000;
  CHECK (!__atomic_compare_exchange_n (p, &e, 1, 0, 5, 5));
  CHECK (e == 0x7ffffffefffe0000);
  e = 0x7ffffffefffe0001;
  CHECK (!__atomic_compare_exchange_n (p, &e, 1, 0, 5, 5));
  CHECK (e == 0x7ffffffefffe0000);
  CHECK (__atomic_compare_exchange_n (p, &e, 0xfedcba9876543210, 0, 5, 5));
  CHECK (*p == 0xfedcba9876543210);
}

int
main (void)
{
  static _Alignas (8) uint32_t words[6];
  _Atomic struct pair both;
  struct pair one = { 1, 2 }, two = { 3, 4 }, was;

  words[0] = words[4] = 77;
  check (words + 2, 1);
  CHECK (words[0] == 77 && words[4] == 77);
  check (words + 1, 0);
  CHECK (words[0] == 77 && words[4] == 77);
  CHECK (atomic_load (&constant) == 0x123456789abcdef0);
  CHECK (((uintptr_t) &both & 7) == 0);
  atomic_init (&both, one);
  was = atomic_exchange (&both, two);
  CHECK (was.a == 1 && was.b == 2);
  was = atomic_load (&both);
  CHECK (was.a == 3 && was.b == 4);
  puts ("ok");
  return 0;
}
