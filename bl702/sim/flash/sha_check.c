#include <stdio.h>
#include <stdlib.h>
#include "sha256.h"
int main(void)
{
    static uint8_t buf[200000];
    for (int i = 0; i < (int)sizeof(buf); i++) buf[i] = (uint8_t)(i * 2654435761u >> 13);
    size_t lens[] = { 0, 1, 55, 56, 63, 64, 65, 4096, 199999 };
    for (int i = 0; i < 9; i++) {
        struct sha256 s; uint8_t out[32];
        sha256_init(&s);
        /* feed in odd pieces to exercise the buffering */
        size_t done = 0, step = 7;
        while (done < lens[i]) { size_t k = lens[i] - done < step ? lens[i] - done : step; sha256_update(&s, buf + done, k); done += k; step = step * 3 % 1000 + 1; }
        sha256_final(&s, out);
        printf("%zu ", lens[i]);
        for (int j = 0; j < 32; j++) printf("%02x", out[j]);
        printf("\n");
    }
    return 0;
}
