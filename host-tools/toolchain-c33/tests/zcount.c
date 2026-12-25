/* Compile with and without -mzcount. Exercise the zero case through
 * defined C expressions, since __builtin_clz(0) and __builtin_ctz(0)
 * are undefined even on a core that defines their machine results. */
#include <stdint.h>
#include <stdio.h>

static __attribute__((noipa)) unsigned leading(uint32_t x)
{
    return x ? __builtin_clz(x) : 32;
}

static __attribute__((noipa)) unsigned trailing(uint32_t x)
{
    return x ? __builtin_ctz(x) : 32;
}

int main(void)
{
    unsigned checked = 0;
    uint32_t state = 1;
    for (unsigned i = 0; i <= 32; ++i) {
        uint32_t lo = i == 32 ? 0 : UINT32_MAX >> i;
        uint32_t hi = i == 32 ? 0 : UINT32_MAX << i;
        for (unsigned j = 0; j < 128; ++j) {
            state = 1664525u * state + 1013904223u;
            uint32_t a = (state & lo) | (lo ^ (lo >> 1));
            uint32_t b = (state & hi) | (hi ^ (hi << 1));
            if (leading(a) != i || trailing(b) != i) {
                printf("expected %u for %08x and %08x\n", i, (unsigned)a, (unsigned)b);
                return 1;
            }
            checked += 2;
        }
    }
    printf("zero counts matched %u results\n", checked);
    return 0;
}
