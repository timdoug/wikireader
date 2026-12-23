#ifndef C33_WINDOW_H
#define C33_WINDOW_H

#include <stdint.h>
#include <string.h>

/*
 * Only the window is Device memory. Use naturally aligned volatile
 * accesses there, and memcpy for the potentially unaligned host buffer.
 * The HPM0 converter splits an aligned doubleword into two 32-bit beats.
 * Keep narrower transfers within the caller's range, e.g. a ring index.
 */
static inline void window_read(const volatile uint8_t *src, uint8_t *dst, uint32_t len)
{
	while (len) {
		if (len >= 8 && !((uintptr_t)src & 7)) {
			do {
				uint64_t v = *(const volatile uint64_t *)src;
				memcpy(dst, &v, 8);
				src += 8;
				dst += 8;
				len -= 8;
			} while (len >= 8);
		} else if (len >= 4 && !((uintptr_t)src & 3)) {
			uint32_t v = *(const volatile uint32_t *)src;
			memcpy(dst, &v, 4);
			src += 4;
			dst += 4;
			len -= 4;
		} else if (len >= 2 && !((uintptr_t)src & 1)) {
			uint16_t v = *(const volatile uint16_t *)src;
			memcpy(dst, &v, 2);
			src += 2;
			dst += 2;
			len -= 2;
		} else {
			*dst++ = *src++;
			len--;
		}
	}
}

static inline void window_write(volatile uint8_t *dst, const uint8_t *src, uint32_t len)
{
	while (len) {
		if (len >= 8 && !((uintptr_t)dst & 7)) {
			do {
				uint64_t v;
				memcpy(&v, src, 8);
				*(volatile uint64_t *)dst = v;
				src += 8;
				dst += 8;
				len -= 8;
			} while (len >= 8);
		} else if (len >= 4 && !((uintptr_t)dst & 3)) {
			uint32_t v;
			memcpy(&v, src, 4);
			*(volatile uint32_t *)dst = v;
			src += 4;
			dst += 4;
			len -= 4;
		} else if (len >= 2 && !((uintptr_t)dst & 1)) {
			uint16_t v;
			memcpy(&v, src, 2);
			*(volatile uint16_t *)dst = v;
			src += 2;
			dst += 2;
			len -= 2;
		} else {
			*dst++ = *src++;
			len--;
		}
	}
}

#endif
