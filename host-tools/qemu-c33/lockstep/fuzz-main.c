/*
 * Calls fuzz(), fuzz.py's random instructions, on a 16 KiB buffer and
 * prints a checksum of it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <stdio.h>

void fuzz(unsigned char *buffer);

static unsigned char buffer[16384] __attribute__((aligned(16)));

int main(void)
{
    unsigned sum = 0;

    for (unsigned i = 0; i < sizeof buffer; i++) {
        buffer[i] = i * 7;
    }
    fuzz(buffer);
    for (unsigned i = 0; i < sizeof buffer; i++) {
        sum = sum * 31 + buffer[i];
    }
    printf("fuzz: buffer checksum %08x\n", sum);
    return 0;
}
