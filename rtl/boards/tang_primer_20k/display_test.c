// A C33 program that draws to the real firmware's one-bit LCD framebuffer layout.
#include <stdint.h>

__asm__(
    ".text\n"
    ".global _start\n"
    "_start:\n"
    "xld.w %r0,0x84800\n"
    "ld.w %sp,%r0\n"
    "call display_test\n"
    "halt\n"
);

__attribute__((section(".text.display_test")))
void display_test(void)
{
    volatile uint32_t *const framebuffer = (volatile uint32_t *)0x00080000;
    volatile uint32_t *const lcd = (volatile uint32_t *)0x00301a00;
    for (unsigned y = 0; y < 208; y++) {
        for (unsigned word = 0; word < 8; word++) {
            uint32_t pixels = ((y >> 4) ^ word) & 1 ? UINT32_C(0xf0f0f0f0) : 0;
            if (y == 0 || y == 207)
                pixels = UINT32_MAX;
            framebuffer[y * 8 + word] = pixels;
        }
    }
    for (unsigned word = 0; word < 16; word++)
        framebuffer[208 * 8 + word] = word & 2 ? UINT32_MAX : 0;

    lcd[0x64 / 4] = 1;            // IRAM: move the written framebuffer into area 0
    lcd[0x70 / 4] = 0x00002000;   // MADD
    lcd[0x80 / 4] = 0x00003a00;   // SADD
    lcd[0x88 / 4] = UINT32_C(0x80000000) | (51u << 16) | 2;  // SSP
    lcd[0x8c / 4] = (58u << 16) | 3;                          // SEP
    lcd[0x74 / 4] = 8;            // MLADD
    lcd[0x04 / 4] = 3;            // PS: drive the panel
}
