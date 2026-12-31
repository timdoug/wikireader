// SPDX-License-Identifier: GPL-2.0-only
/* Checksums of double and float results over special and pseudorandom
 * operands. Build the file for the C33 and for the build machine: the two
 * outputs are equal on a correct compiler, library and FPU. On the C33 each
 * operation of libgcc is also compared with the inline instruction. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint64_t bits(double x)
{
    uint64_t u;
    memcpy(&u, &x, 8);
    return x != x ? 0x7ff8000000000000 : u; /* one pattern for every NaN */
}

static uint64_t fbits(float x)
{
    uint32_t u;
    memcpy(&u, &x, 4);
    return x != x ? 0x7fc00000 : u;
}

static double real(uint64_t u)
{
    double x;
    memcpy(&x, &u, 8);
    return x;
}

static float freal(uint32_t u)
{
    float x;
    memcpy(&x, &u, 4);
    return x;
}

static uint64_t next(void)
{
    static uint64_t s = 0x3c33c333c33c33;
    s ^= s << 13;
    s ^= s >> 7;
    s ^= s << 17;
    return s;
}

static const uint64_t edge[] = {
    0, 1, 0xfffffffffffff, 0x10000000000000, 0x10000000000001,
    0x36a0000000000000, 0x36a0000000000001, 0x3800000000000000,
    0x380fffffe0000000, 0x380ffffff0000000, 0x3ca0000000000000,
    0x3cb0000000000000, 0x3fe0000000000000, 0x3fefffffffffffff,
    0x3ff0000000000000, 0x3ff0000000000001, 0x3ff0000010000000,
    0x3ff0000030000000, 0x4000000000000000, 0x4008000000000000,
    0x41dfffffffc00000, 0x41e0000000000000, 0x41efffffffe00000,
    0x41f0000000000000, 0x433fffffffffffff, 0x43dfffffffffffff,
    0x43e0000000000000, 0x43efffffffffffff, 0x47efffffe0000000,
    0x47efffffefffffff, 0x47effffff0000000, 0x7fefffffffffffff,
    0x7ff0000000000000, 0x7ff8000000000000,
};
#define EDGES (sizeof edge / sizeof *edge)

/* Half of the operands are near each other, so that sums cancel. */
static uint64_t operand(uint64_t other)
{
    uint64_t r = next();

    switch (r & 7) {
    case 0:
        return edge[(r >> 8) % EDGES] ^ (r & 0x80) << 56;
    case 1:
        return other ^ (next() & 0x800fffffffffffff);
    case 2:
        return other ^ (r >> 3 & 0x801);
    case 3:
        return next();
    default:
        return (next() & 0x800fffffffffffff) | (0x3e0 + (r >> 8 & 63)) << 52;
    }
}

static uint64_t sum;
static unsigned results;

static void mix(uint64_t v)
{
    sum = (sum ^ v) * 0x100000001b3;
    sum ^= sum >> 29;
    ++results;
}

static __attribute__((noinline)) void arithmetic(double a, double b)
{
    mix(bits(a + b));
    mix(bits(a - b));
    mix(bits(a * b));
    mix(bits(a / b));
    mix(bits(-a));
    mix(bits(__builtin_fabs(b)));
    mix(fbits((float)a));
}

static __attribute__((noinline)) void single(float a, float b)
{
    mix(fbits(a + b));
    mix(fbits(a - b));
    mix(fbits(a * b));
    mix(fbits(a / b));
    mix(bits(a));
}

static __attribute__((noinline)) void compare(double a, double b)
{
    mix((a < b) | (a <= b) << 1 | (a > b) << 2 | (a >= b) << 3 |
        (a == b) << 4 | (a != b) << 5 | !!__builtin_isunordered(a, b) << 6 |
        !!__builtin_islessgreater(a, b) << 7 | !(a < b) << 8 | !(a >= b) << 9);
}

static __attribute__((noinline)) void fcompare(float a, float b)
{
    mix((a < b) | (a <= b) << 1 | (a > b) << 2 | (a >= b) << 3 |
        (a == b) << 4 | (a != b) << 5 | !!__builtin_isunordered(a, b) << 6 |
        !!__builtin_islessgreater(a, b) << 7 | (a < 0) << 8 | (b >= 0) << 9 |
        (a == 0) << 10);
}

static __attribute__((noinline)) void from_integer(uint64_t v)
{
    mix(bits((int32_t)v));
    mix(bits((uint32_t)v));
    mix(bits((int64_t)v));
    mix(bits(v));
    mix(fbits((int32_t)v));
    mix(fbits((uint32_t)v));
    mix(fbits((int64_t)v));
    mix(fbits(v));
}

/* C defines the conversions in the range of the integer type only. */
static __attribute__((noinline)) void to_integer(double a)
{
    float f = a;

    if (a > -2147483649.0 && a < 2147483648.0)
        mix((int32_t)a);
    if (a > -1 && a < 4294967296.0)
        mix((uint32_t)a);
    if (a > -0x1p63 && a < 0x1p63)
        mix((int64_t)a);
    if (a > -1 && a < 0x1p64)
        mix((uint64_t)a);
    if (f >= -0x1p31f && f < 0x1p31f)
        mix((int32_t)f);
    if (f > -1 && f < 0x1p32f)
        mix((uint32_t)f);
    if (f > -0x1p63f && f < 0x1p63f)
        mix((int64_t)f);
    if (f > -1 && f < 0x1p64f)
        mix((uint64_t)f);
}

/* A double after one word arrives in %r7 and %r8, and one after three
 * words on the stack. */
static __attribute__((noinline)) double odd(int n, double a, double b)
{
    return n & 1 ? a * n + b : b * n - a;
}

static __attribute__((noinline)) double late(int i, int j, int k, double a, int l)
{
    return a * (i + j) + (k - l);
}

/* Keep several independent doubles live across a loop. */
static __attribute__((noinline)) double pressure(const double *v)
{
    double a = v[0], b = v[1], c = v[2], d = v[3], e = v[4], f = v[5];
    double g = v[6], h = v[7], s = 0;

    for (int i = 0; i < 4; ++i) {
        s += a * b + c * d + e * f + g * h;
        a -= h; b += a; c -= b; d += c; e -= d; f += e; g -= f; h += g;
    }
    return s + a + b + c + d + e + f + g + h;
}

#ifdef __c33__
#define OPERATIONS(X) \
    X(__adddf3, double, double, +) X(__subdf3, double, double, -) \
    X(__muldf3, double, double, *) X(__divdf3, double, double, /) \
    X(__addsf3, float, float, +) X(__subsf3, float, float, -) \
    X(__mulsf3, float, float, *) X(__divsf3, float, float, /)
#define DECLARE(NAME, TYPE, RET, OP) extern RET NAME(TYPE, TYPE);
OPERATIONS(DECLARE)
extern int __ltdf2(double, double), __ledf2(double, double);
extern int __gtdf2(double, double), __gedf2(double, double);
extern int __eqdf2(double, double), __unorddf2(double, double);
extern int __ltsf2(float, float), __gesf2(float, float);
static unsigned wrong;

static __attribute__((noinline)) void library(double a, double b)
{
    float af = a, bf = b;
#define SAME(NAME, TYPE, RET, OP) do { \
        TYPE x = sizeof(TYPE) == 4 ? (TYPE)af : (TYPE)a; \
        TYPE y = sizeof(TYPE) == 4 ? (TYPE)bf : (TYPE)b; \
        RET p = NAME(x, y), q = x OP y; \
        wrong += (p == p || q == q) && memcmp(&p, &q, sizeof p); \
    } while (0);
    OPERATIONS(SAME)
    wrong += (__ltdf2(a, b) < 0) != (a < b);
    wrong += (__ledf2(a, b) <= 0) != (a <= b);
    wrong += (__gtdf2(a, b) > 0) != (a > b);
    wrong += (__gedf2(a, b) >= 0) != (a >= b);
    wrong += (__eqdf2(a, b) == 0) != (a == b);
    wrong += !!__unorddf2(a, b) != !!__builtin_isunordered(a, b);
    wrong += (__ltsf2(af, bf) < 0) != (af < bf);
    wrong += (__gesf2(af, bf) >= 0) != (af >= bf);
}
#endif

static void group(const char *name)
{
    printf("%-12s %8u results %016" PRIx64 "\n", name, results, sum);
    results = 0;
    sum = 0;
}

int main(void)
{
    enum { ROUNDS = 20000 };
    double last[8] = { 0 };

#define EACH(CALL) do { \
        for (unsigned i = 0; i < 2 * EDGES; ++i) \
            for (unsigned j = 0; j < 2 * EDGES; ++j) { \
                double a = real(edge[i / 2] ^ (uint64_t)(i & 1) << 63); \
                double b = real(edge[j / 2] ^ (uint64_t)(j & 1) << 63); \
                CALL; \
            } \
        for (unsigned i = 0; i < ROUNDS; ++i) { \
            uint64_t u = operand(next()); \
            double a = real(u), b = real(operand(u)); \
            CALL; \
        } \
    } while (0)
    EACH(arithmetic(a, b));
    group("double");
    EACH(single(a, b));
    group("float");
    EACH(compare(a, b); fcompare(a, b));
    group("compare");
    EACH(to_integer(a); to_integer(b));
    group("to integer");
    for (unsigned i = 0; i < ROUNDS; ++i) {
        uint64_t v = next() >> (i & 63);
        from_integer(v);
        from_integer(-v);
        from_integer(((uint64_t)1 << (i & 63)) + (int)(i / 64 % 5) - 2);
        single(freal(next()), freal(next()));
    }
    group("from integer");
    EACH(mix(bits(odd(bits(b) & 7, a, b)));
         mix(bits(late(3, 4, 5, a, 6)));
         memmove(last, last + 1, sizeof last - sizeof *last);
         last[7] = a;
         mix(bits(pressure(last))));
    group("registers");
#ifdef __c33__
    EACH(library(a, b));
    if (wrong) {
        printf("libgcc: %u differences\n", wrong);
        return 1;
    }
#endif
    return 0;
}
