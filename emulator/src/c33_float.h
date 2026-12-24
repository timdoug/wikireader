/* Binary32 on C33 general registers. Keep the host rounding mode, NaN
 * conventions and treatment of subnormals out of the instruction model.
 * The intermediate significand has its units bit at 55, with 32 extra
 * bits for rounding to nearest even. */
#ifndef C33_FLOAT_H
#define C33_FLOAT_H

#include <stdint.h>

static inline uint64_t c33_shift_jam(uint64_t v, unsigned n)
{
	if (n >= 64)
		return v != 0;
	uint64_t r = v >> n;
	return r | ((r << n) != v);
}

static inline uint32_t c33_pack_float(uint32_t sign, int e, uint64_t m)
{
	if (!m)
		return 0;
	int shift = __builtin_clzll(m) - 8;
	e -= shift;
	if (e >= 255)
		return sign | 0x7f800000;
	m = shift >= 0 ? m << shift : c33_shift_jam(m, -shift);
	if (e <= 0) {
		m = c33_shift_jam(m, 1 - e);
		e = 1;
	}
	uint32_t sig = m >> 32, low = m;
	if (low > 0x80000000 || (low == 0x80000000 && (sig & 1)))
		++sig;
	/* The leading bit supplies one unit of exponent on a normal. */
	return sign | (((uint32_t)(e - 1) << 23) + sig);
}

static inline uint32_t c33_binary32(unsigned op, uint32_t a, uint32_t b)
{
	const uint32_t sign = 0x80000000, inf = 0x7f800000;
	const uint32_t invalid = 0x7fffffff, quiet = 0x400000;
	uint32_t x = a & ~sign, y = b & ~sign;
	uint32_t sx = a & sign, sy = b & sign;
	if (op == 4) { /* itof.s */
		uint32_t mag = sx ? -a : a;
		return c33_pack_float(sx, 158, (uint64_t)mag << 24);
	}
	if (op == 5) { /* ftoi.s truncates toward zero and saturates. */
		if (x >= 0x4f000000)
			return sx ? sign : sign - 1;
		if (x < 0x3f800000)
			return 0;
		uint32_t mag = ((x & 0x7fffff) | 0x800000) << 7;
		mag >>= 157 - (x >> 23);
		return sx ? -mag : mag;
	}

	/* C33 soft-fp selects the first signaling NaN, otherwise the
	 * first quiet one. Subtraction leaves the payload sign alone. */
	if (x > inf && !(a & quiet))
		return a | quiet;
	if (y > inf && !(b & quiet))
		return b | quiet;
	if (x > inf)
		return a;
	if (y > inf)
		return b;
	if (op == 1)
		sy ^= sign;
	if (op < 2 && x < y) {
		uint32_t t = x;
		x = y;
		y = t;
		t = sx;
		sx = sy;
		sy = t;
	}
	if (op < 2) {
		if (x == inf)
			return y == inf && sx != sy ? invalid : sx | inf;
		if (!y)
			return x ? sx | x : sx & sy;
	} else if (op == 2) {
		if (x == inf || y == inf)
			return !x || !y ? invalid : (sx ^ sy) | inf;
		if (!x || !y)
			return sx ^ sy;
	} else {
		if ((!x && !y) || (x == inf && y == inf))
			return invalid;
		if (x == inf || !y)
			return (sx ^ sy) | inf;
		if (!x || y == inf)
			return sx ^ sy;
	}

	int ex = x >> 23, ey = y >> 23;
	x &= 0x7fffff;
	y &= 0x7fffff;
	if (!ex) {
		int shift = __builtin_clz(x) - 8;
		x <<= shift;
		ex = 1 - shift;
	} else {
		x |= 0x800000;
	}
	if (!ey) {
		int shift = __builtin_clz(y) - 8;
		y <<= shift;
		ey = 1 - shift;
	} else {
		y |= 0x800000;
	}
	if (op < 2) {
		uint64_t hi = (uint64_t)x << 32;
		uint64_t lo = c33_shift_jam((uint64_t)y << 32, ex - ey);
		return c33_pack_float(sx, ex, sx == sy ? hi + lo : hi - lo);
	}
	if (op == 2)
		return c33_pack_float(sx ^ sy, ex + ey - 127, (uint64_t)x * y << 9);
	uint64_t num = (uint64_t)x << 32;
	uint64_t q = ((num / y) << 23) | (num % y != 0);
	return c33_pack_float(sx ^ sy, ex - ey + 127, q);
}
#endif
