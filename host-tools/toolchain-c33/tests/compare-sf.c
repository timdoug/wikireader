// SPDX-License-Identifier: GPL-2.0-only
/* Compare the C33 compiler and libgcc's single-precision relations with
 * an integer reference. Include unordered inputs and both signs of zero. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define TEST_RELATIONS(x, y) \
    (((x) == (y)) | (((x) != (y)) << 1) | (((x) < (y)) << 2) | \
     (((x) <= (y)) << 3) | (((x) > (y)) << 4) | (((x) >= (y)) << 5))

static __attribute__((noipa)) int zero(float x)
{
    return TEST_RELATIONS(x, 0.0f);
}

static __attribute__((noipa)) int reversed(float x)
{
    return TEST_RELATIONS(-0.0f, x);
}

static __attribute__((noipa)) int variables(float x, float y)
{
    return TEST_RELATIONS(x, y);
}

static float real(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static int reference(uint32_t x, uint32_t y)
{
    int32_t a = x & 0x7fffffff, b = y & 0x7fffffff;
    if (a > 0x7f800000 || b > 0x7f800000)
        return 2;
    if (x >> 31) a = -a;
    if (y >> 31) b = -b;
    return TEST_RELATIONS(a, b);
}

static unsigned pairs;

static int check(uint32_t a, uint32_t b)
{
    float x = real(a);
    if (zero(x) != reference(a, 0) || reversed(x) != reference(0, a) ||
        variables(x, real(b)) != reference(a, b)) {
        printf("comparison mismatch at %08" PRIx32 " %08" PRIx32
               " got %d %d %d expected %d %d %d\n",
               a, b, zero(x), reversed(x), variables(x, real(b)),
               reference(a, 0), reference(0, a), reference(a, b));
        return 1;
    }
    ++pairs;
    return 0;
}

static uint32_t next(void)
{
    static uint32_t s = 0xc3308001;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

int main(void)
{
    static const uint32_t edge[] = {
        0, 1, 2, 0x007fffff, 0x00800000, 0x00800001,
        0x3f7fffff, 0x3f800000, 0x3f800001,
        0x7f7ffffe, 0x7f7fffff, 0x7f800000, 0x7f800001,
        0x7fbfffff, 0x7fc00000, 0x7fc00001, 0x7fffffff
    };
    for (unsigned i = 0; i < sizeof edge / sizeof *edge; ++i)
        for (unsigned j = 0; j < sizeof edge / sizeof *edge; ++j)
            for (unsigned s = 0; s < 4; ++s)
                if (check(edge[i] | (s << 31), edge[j] | ((s >> 1) << 31)))
                    return 1;
    for (unsigned i = 0; i < 32768; ++i) {
        uint32_t a = next(), b = next();
        if (check(a, b) || check(a, a) || check(a, a + 1))
            return 1;
    }
    printf("binary32 comparisons matched %u pairs\n", pairs);
    return 0;
}
