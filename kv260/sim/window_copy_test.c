/* The ARM window helpers must work even when the host and the guest
 * addresses have unrelated alignment. Compare the untouched bytes too. */
#include "../arm/c33-window.h"
#include <stdio.h>

int main(void)
{
	_Alignas(16) uint8_t guest[96], host[96], expected[96];

	for (unsigned g = 0; g < 16; g++) {
		for (unsigned h = 0; h < 16; h++) {
			for (unsigned n = 0; n <= 80; n++) {
				for (unsigned i = 0; i < sizeof guest; i++)
					guest[i] = i * 3 + n;
				memset(host, 0xa5, sizeof host);
				memset(expected, 0xa5, sizeof expected);
				memcpy(expected + h, guest + g, n);
				window_read(guest + g, host + h, n);
				if (memcmp(host, expected, sizeof host)) {
					fprintf(stderr, "read failed g=%u h=%u n=%u\n", g, h, n);
					return 1;
				}
				memset(guest, 0x5a, sizeof guest);
				memset(expected, 0x5a, sizeof expected);
				memcpy(expected + g, host + h, n);
				window_write(guest + g, host + h, n);
				if (memcmp(guest, expected, sizeof guest)) {
					fprintf(stderr, "write failed g=%u h=%u n=%u\n", g, h, n);
					return 1;
				}
			}
		}
	}
	puts("ARM window copies passed");
	return 0;
}
