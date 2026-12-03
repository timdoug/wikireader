// Replacement reset ROM. Reproduce the Epson boot handoff to the unmodified MBR.
#include <stdint.h>

__asm__(
    ".text\n"
    ".global _start\n"
    "_start:\n"
    "xld.w %r0,0x83000\n"
    "ld.w %sp,%r0\n"
    "call load_mbr\n"
    "xld.w %r0,0x83000\n"
    "ld.w %sp,%r0\n"
    "xor %r0,%r0\n"
    "jp %r0\n"
    ".text\n"
);

static inline __attribute__((always_inline)) uint8_t spi(uint8_t out)
{
    volatile uint32_t *reg = (volatile uint32_t *)0x301700;
    reg[1] = out;
    while (!(reg[5] & 4))
        ;
    return reg[0];
}

__attribute__((section(".text.boot")))
void load_mbr(void)
{
    volatile uint32_t *ctl = (volatile uint32_t *)0x301708;
    volatile uint8_t *port5 = (volatile uint8_t *)0x30038a;
    volatile uint8_t *ram = (volatile uint8_t *)0;

    // Eight bits, clock idle low, sample on the leading edge, master enable.
    *ctl = (7u << 10) | (2u << 4) | 3u;
    *port5 &= (uint8_t)~4u;
    spi(0x03);
    spi(0);
    spi(0);
    spi(1);
    for (unsigned i = 0; i < 512; ++i)
        ram[i] = spi(0xff);
    *port5 |= 4;
}
