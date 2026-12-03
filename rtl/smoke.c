/* Freestanding compiler smoke test. The reset fixture loads .text at 0x400. */
#include <stdint.h>

__asm__(
    ".text\n"
    ".global _start\n"
    "_start:\n"
    "xld.w %r0,0x2000\n"
    "ld.w %sp,%r0\n"
    "xld.w %r6,0x12345678\n"
    "call smoke\n"
    "xld.w %r0,0x1900\n"
    "ld.w [%r0],%r4\n"
    "slp\n"
);

__attribute__((section(".text.smoke")))
uint32_t smoke(uint32_t seed)
{
    volatile uint32_t words[16];
    uint32_t result = 0;

    for (unsigned i = 0; i < 16; i++) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        words[i] = seed;
    }
    for (unsigned i = 0; i < 16; i++)
        result = result * 31 + (words[i] ^ (i * 17u));

    return result;
}
