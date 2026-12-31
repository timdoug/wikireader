// SPDX-License-Identifier: GPL-2.0-only
/* Exercise unsigned C operators and the four 32-bit C33 libgcc entry points,
 * including the C33 convention at zero. Try -static-libgcc and -shared-libgcc.
 * Compare identities in 64 bits so the oracle never needs a divide.
 */
#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

extern uint32_t __udivsi3(uint32_t, uint32_t);
extern uint32_t __umodsi3(uint32_t, uint32_t);
extern int32_t __divsi3(int32_t, int32_t);
extern int32_t __modsi3(int32_t, int32_t);

/* Exercise separate quotient and remainder patterns as well as a combined
 * divide.  Keep all three independent of the calls to the runtime helpers. */
static __attribute__((noinline)) uint32_t quotient(uint32_t a, uint32_t b)
{
    return a / b;
}

static __attribute__((noinline)) uint32_t remainder_u32(uint32_t a, uint32_t b)
{
    return a % b;
}

static __attribute__((noinline)) uint32_t both(uint32_t a, uint32_t b, uint32_t *r)
{
    *r = a % b;
    return a / b;
}

static int check(uint32_t a, uint32_t b)
{
    uint32_t q = __udivsi3(a, b), r = __umodsi3(a, b);
    int32_t n = (int32_t)a, d = (int32_t)b;
    int32_t sq = __divsi3(n, d), sr = __modsi3(n, d);
    int ok = b ? r < b && (uint64_t)q * b + r == a : q == 0 && r == a;

    if (b) {
        uint32_t rem;
        ok &= both(a, b, &rem) == q && rem == r;
        ok &= quotient(a, b) == q && remainder_u32(a, b) == r;
    }
    if (d == 0)
        ok &= sq == 0 && sr == n;
    else if (n == INT32_MIN && d == -1)
        ok &= sq == INT32_MIN && sr == 0;
    else {
        int64_t size = d < 0 ? -(int64_t)d : d;
        ok &= (int64_t)sq * d + sr == n && -size < sr && sr < size &&
              (sr == 0 || (sr < 0) == (n < 0));
    }
    if (!ok)
        printf("division mismatch %08" PRIx32 " / %08" PRIx32
               " unsigned %" PRIu32 " r %" PRIu32 " signed %" PRId32 " r %" PRId32 "\n",
               a, b, q, r, sq, sr);
    return ok;
}

static uint32_t next(void)
{
    static uint32_t x = 42;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static uint64_t now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

enum { COUNT = 512 };
static uint32_t num[COUNT], den[COUNT];

static void bench(const char *name, int repeats)
{
    uint32_t u = 0, s = 0;
    uint64_t a = now();
    for (int j = 0; j < repeats; ++j)
        for (int i = 0; i < COUNT; ++i)
            u += __udivsi3(num[i], den[i]);
    uint64_t b = now();
    for (int j = 0; j < repeats; ++j)
        for (int i = 0; i < COUNT; ++i)
            s += __divsi3((int32_t)num[i], (int32_t)den[i]);
    uint64_t c = now();
    unsigned count = repeats * COUNT;
    printf("division %s unsigned %" PRIu64 " signed %" PRIu64
           " ns/op (%u) sums=%08" PRIx32 ",%08" PRIx32 "\n",
           name, (b - a) / count, (c - b) / count, count, u, s);
}

int main(int argc, char **argv)
{
    static const uint32_t edge[] = {
        0, 1, 2, 3, 7, 16, 255, 256, 65535, 65536, 0x7fffffff, 0x80000000,
        0x80000001, 0xfffffffd, 0xfffffffe, 0xffffffff
    };
    int quick = argc == 2 && !strcmp(argv[1], "--quick");
    if (argc > 1 && !quick)
        return 2;
    int repeats = quick ? 2 : 64;
    for (unsigned i = 0; i < sizeof edge / sizeof *edge; ++i)
        for (unsigned j = 0; j < sizeof edge / sizeof *edge; ++j)
            if (!check(edge[i], edge[j]))
                return 1;
    for (int i = 0; i < (quick ? 1024 : 32768); ++i) {
        uint32_t n = next(), d = next();
        if (!check(n, d >> (i & 31)))
            return 1;
    }
    puts("division identities passed");
    for (int i = 0; i < COUNT; ++i) {
        num[i] = next() & 0xffff;
        den[i] = (next() & 255) + 1;
    }
    bench("16/8", repeats);
    for (int i = 0; i < COUNT; ++i)
        num[i] = next();
    bench("32/8", repeats);
    for (int i = 0; i < COUNT; ++i)
        den[i] = next() | 1;
    bench("32/32", repeats);
    return 0;
}
