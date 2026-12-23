#ifndef C33_WINDOW_H
#define C33_WINDOW_H

#include <stdint.h>
#include <string.h>

/*
 * Only the window is Device memory. Use naturally aligned volatile
 * accesses there, and memcpy for the potentially unaligned host buffer.
 * AArch64 LDR/STR Q can issue a full 128-bit HPM0 transfer. The converter
 * splits it into four 32-bit beats on the fabric side.
 * Keep narrower transfers within the caller's range, e.g. a ring index.
 */
typedef uint8_t c33_window_vec __attribute__((vector_size(16), may_alias));

static inline void window_read(const volatile uint8_t *src, uint8_t *dst, uint32_t len)
{
	while (len) {
		if (len >= 16 && !((uintptr_t)src & 15)) {
			do {
				c33_window_vec v = *(const volatile c33_window_vec *)src;
				memcpy(dst, &v, 16);
				src += 16;
				dst += 16;
				len -= 16;
			} while (len >= 16);
		} else if (len >= 8 && !((uintptr_t)src & 7)) {
			uint64_t v = *(const volatile uint64_t *)src;
			memcpy(dst, &v, 8);
			src += 8;
			dst += 8;
			len -= 8;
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
		if (len >= 16 && !((uintptr_t)dst & 15)) {
			do {
				c33_window_vec v;
				memcpy(&v, src, 16);
				*(volatile c33_window_vec *)dst = v;
				src += 16;
				dst += 16;
				len -= 16;
			} while (len >= 16);
		} else if (len >= 8 && !((uintptr_t)dst & 7)) {
			uint64_t v;
			memcpy(&v, src, 8);
			*(volatile uint64_t *)dst = v;
			src += 8;
			dst += 8;
			len -= 8;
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
