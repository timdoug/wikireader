// SPDX-License-Identifier: GPL-2.0
/* Exercise the kernel's .iram.text division code in a C33 Linux process.
 * See the objcopy command in README.md. Check by reconstruction so the
 * compiler can't turn the reference calculation into the code under test.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

extern uint32_t kernel_div(uint32_t n, uint32_t d);
extern uint32_t kernel_mod(uint32_t n, uint32_t d);
extern uint32_t kernel_div64(uint64_t *n, uint32_t d);

static uint32_t next(void)
{
	static uint32_t x = 0x46de315d;
	x = x * 1664525 + 1013904223;
	return x;
}

static void check(uint64_t n, uint32_t d)
{
	uint32_t lo = n, hi = n >> 32;
	uint32_t q = kernel_div(lo, d), r = kernel_mod(lo, d);
	uint64_t w = n;
	uint32_t rem = kernel_div64(&w, d);

	if (d) {
		/* Reconstruct the 96-bit product plus remainder in two
		 * parts, so a wrong high quotient can't wrap unnoticed. */
		uint64_t low = (uint64_t)(uint32_t)w * d + rem;
		uint64_t high = (w >> 32) * d + (low >> 32);
		if (r < d && (uint64_t)q * d + r == lo &&
		    rem < d && (uint32_t)low == lo && high == hi)
			return;
	} else if (!q && r == lo && w == lo && rem == hi) {
		return;
	}
	fprintf(stderr, "div failed for 0x%08x%08x / 0x%08x\n", hi, lo, d);
	exit(1);
}

int main(void)
{
	for (int b = 0; b < 32; ++b) {
		for (int off = -1; off <= 1; ++off) {
			uint32_t d = (1u << b) + off;
			for (int a = 0; a < 64; ++a)
				for (int i = -1; i <= 1; ++i)
					check((1ULL << a) + i, d);
			check(UINT64_MAX, d);
			for (int i = 0; i < 64; ++i)
				check(((uint64_t)next() << 32) | i, d);
		}
	}
	for (int i = 0; i < 150000; ++i) {
		uint64_t n = (uint64_t)next() << 32;
		n |= next();
		check(n, next() >> (i & 31));
	}
	puts("DIV PASS");
	return 0;
}
