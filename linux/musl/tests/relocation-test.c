// SPDX-License-Identifier: GPL-2.0-only
/* A function descriptor pointer can be unaligned, notably in .eh_frame.
 * Exercise each alignment with both a shared function and an absent weak
 * function. memcpy deliberately avoids unaligned C word accesses.
 *
 * Under the C33 Linux ELF ABI the words are plain function addresses.
 * .eh_frame holds PC-relative offsets there, and the dynamic linker stores
 * relocated words with word stores, so each pair is word-aligned. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#ifdef __FDPIC__
#define PAIR ".long funcdesc(puts),funcdesc(missing_function)\n.byte 0\n"
#define STRIDE 9
#else
#define PAIR ".long puts,missing_function\n"
#define STRIDE 8

/* Consecutive R_C33_32 relocations can share a symbol resolution.
 * Each destination still gets its own addend, even for a weak symbol. */
extern const uintptr_t repeated[];
__asm__(".weak missing_function\n.section .data\n.balign 4\n"
        ".global repeated\nrepeated:\n"
        ".long puts,puts+4,puts-8,puts+1\n"
        ".long missing_function,missing_function+16\n.text\n");
#endif

extern void missing_function(void) __attribute__((weak));
extern const unsigned char descriptors[];
__asm__(".weak missing_function\n.section .data\n.balign 4\n"
        ".global descriptors\ndescriptors:\n"
        PAIR PAIR PAIR PAIR ".text\n");

int main(void)
{
#ifndef __FDPIC__
        uintptr_t base = (uintptr_t)puts;
        if (repeated[0] != base || repeated[1] != base + 4 ||
            repeated[2] != base - 8 || repeated[3] != base + 1 ||
            repeated[4] != 0 || repeated[5] != 16)
                return 1;
#endif
        for (unsigned i = 0; i < 4; i++) {
                int (*function)(const char *);
                void (*missing)(void);
                memcpy(&function, descriptors + STRIDE * i, sizeof(function));
                memcpy(&missing, descriptors + STRIDE * i + 4, sizeof(missing));
                if (function != puts || missing || function("descriptor OK") < 0)
                        return 1;
        }
        puts("RELOCATION PASS");
        return 0;
}
