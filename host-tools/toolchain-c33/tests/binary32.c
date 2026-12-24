// SPDX-License-Identifier: GPL-2.0-only
/* Check the six libgcc routines independently of hardware dispatch.
 * The integer model is tested against host IEEE arithmetic by test-mmu. */
#define _POSIX_C_SOURCE 200809L
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/auxv.h>
#include <time.h>
#include "../../../emulator/src/c33_float.h"

extern float __addsf3(float, float);
extern float __subsf3(float, float);
extern float __mulsf3(float, float);
extern float __divsf3(float, float);
extern float __floatsisf(int32_t);
extern int32_t __fixsfsi(float);

static uint32_t bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

static float real(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static const char *const names[] = {
    "addsf3", "subsf3", "mulsf3", "divsf3", "floatsisf", "fixsfsi"
};

static int check(uint32_t a, uint32_t b)
{
    float x = real(a), y = real(b);
    const uint32_t answers[] = {
        bits(__addsf3(x, y)), bits(__subsf3(x, y)),
        bits(__mulsf3(x, y)), bits(__divsf3(x, y)),
        bits(__floatsisf((int32_t)a)), (uint32_t)__fixsfsi(x),
    };
    for (unsigned op = 0; op < 6; ++op) {
        uint32_t ref = c33_binary32(op, a, b);
        if (answers[op] != ref) {
            printf("%s(%08" PRIx32 ",%08" PRIx32 ") got %08" PRIx32
                   " expected %08" PRIx32 "\n", names[op], a, b, answers[op], ref);
            return 1;
        }
    }
    return 0;
}

static uint32_t next(void)
{
    static uint32_t s = 0x3c33c33;
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

static uint64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void bench(void)
{
    enum { N = 256, RUNS = 257 };
    uint32_t a[N], b[N];
    for (unsigned i = 0; i < N; ++i) {
        a[i] = 0x40000000 | (next() & 0x81ffffff);
        b[i] = 0x3c000000 | (next() & 0x83ffffff);
    }
    /* Use normal inputs in the magnitude range of the Mesa vertex path.
     * Include the two input loads and the checksum in each time. */
#define TIME(OP, EXPR) do { \
        uint32_t sum = 0; \
        uint64_t start = now(); \
        for (unsigned k = 0; k < RUNS; ++k) \
            for (unsigned j = 0; j < N; ++j) \
                sum += (EXPR); \
        uint64_t elapsed = now() - start; \
        printf("%s %" PRIu64 " ns/op sum=%08" PRIx32 "\n", \
               names[OP], elapsed / (N * RUNS), sum); \
    } while (0)
    TIME(0, bits(__addsf3(real(a[j]), real(b[j]))));
    TIME(1, bits(__subsf3(real(a[j]), real(b[j]))));
    TIME(2, bits(__mulsf3(real(a[j]), real(b[j]))));
    TIME(3, bits(__divsf3(real(a[j]), real(b[j]))));
    TIME(4, bits(__floatsisf((int32_t)a[j])));
    TIME(5, (uint32_t)__fixsfsi(real(a[j])));
#undef TIME
}

int main(int argc, char **argv)
{
    const uint32_t edge[] = {
        0, 1, 2, 3, 0x3fffff, 0x400000, 0x7fffff, 0x800000, 0x800001,
        0xffffff, 0x1000001, 0x1000003, 0x33800000, 0x33800001,
        0x3f000000, 0x3f7fffff, 0x3f800000, 0x3f800001, 0x40000000,
        0x40400000, 0x4effffff, 0x4f000000, 0x7f7fffff, 0x7f800000,
        0x7f800001, 0x7fc00001, 0x7fffffff
    };
    printf("AT_HWCAP=0x%lx\n", getauxval(AT_HWCAP));
    if (argc == 2 && !strcmp(argv[1], "--bench")) {
        bench();
        return 0;
    }
    if (argc != 1)
        return 2;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof edge / sizeof *edge; ++i)
        for (unsigned j = 0; j < sizeof edge / sizeof *edge; ++j)
            for (unsigned k = 0; k < 4; ++k) {
                if (check(edge[i] | (k << 31), edge[j] | ((k >> 1) << 31)))
                    return 1;
                ++n;
            }
    for (unsigned i = 0; i < 32768; ++i) {
        uint32_t a = next();
        if (check(a, next()))
            return 1;
        ++n;
    }
    printf("binary32 libgcc matched %u results\n", 6 * n);
    return 0;
}
