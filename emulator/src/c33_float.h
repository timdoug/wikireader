/* Binary32 and binary64 on C33 general registers. Keep the host rounding mode, NaN
 * conventions and treatment of subnormals out of the instruction model.
 * The intermediate binary32 significand has the units bit at 55, with 32
 * extra bits for rounding to nearest even. */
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
	const uint32_t invalid = 0x7fc00000, quiet = 0x400000;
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

/* The binary64 model needs a 128-bit integer, which 32-bit compilers lack. */
#ifdef __SIZEOF_INT128__
/* Bit 63 of m has the weight 2**(e - 1023). Higher bits can be set. */
static inline uint64_t c33_pack_double(uint64_t sign, int e, unsigned __int128 m)
{
	if (!m)
		return 0;
	uint64_t high = m >> 64;
	int top = high ? 127 - __builtin_clzll(high) : 63 - __builtin_clzll((uint64_t)m);
	e += top - 63;
	/* Keep 53 bits, a guard bit and a jammed bit below them. */
	if (e >= 2047)
		return sign | 0x7ff0000000000000;
	int drop = top - 54 + (e <= 0 ? 1 - e : 0);
	uint64_t sig;
	if (drop >= 128)
		sig = 1;
	else if (drop > 0)
		sig = (uint64_t)(m >> drop) | ((m & (((unsigned __int128)1 << drop) - 1)) != 0);
	else
		sig = (uint64_t)m << -drop;
	unsigned low = sig & 3;
	sig = (sig >> 2) + (low == 3 || (low == 2 && (sig & 4)));
	return sign | (((uint64_t)((e <= 0 ? 1 : e) - 1) << 52) + sig);
}

/* The operations of the 0xe000 group, numbered by bits 11-8. The unary
 * ones read b. Narrow results are in the low word. */
static inline uint64_t c33_binary64(unsigned op, uint64_t a, uint64_t b)
{
	const uint64_t sign = 1ull << 63, inf = 0x7ff0000000000000;
	const uint64_t invalid = 0x7ff8000000000000, quiet = 1ull << 51, frac = (1ull << 52) - 1;
	uint64_t x = a & ~sign, y = b & ~sign;
	uint64_t sx = a & sign, sy = b & sign;
	uint32_t w = b;

	switch (op) {
	case 8:  /* itof.d */
		if (w >> 31)
			return c33_pack_double(sign, 1023 + 63, -w);
		/* fall through */
	case 9:  /* utof.d */
		return c33_pack_double(0, 1023 + 63, w);
	case 10: /* ftoi.d and ftou.d truncate toward zero and saturate. */
	case 11: {
		uint64_t limit = op == 10 ? 0x41e0000000000000 : 0x41f0000000000000;
		if (op == 11 && sy)
			return 0;
		if (y >= limit)
			return op == 11 ? 0xffffffff : sy ? 0x80000000 : 0x7fffffff;
		if (y < 0x3ff0000000000000)
			return 0;
		w = ((y & frac) | (frac + 1)) >> (1075 - (y >> 52));
		return sy ? (uint32_t)-w : w;
	}
	case 12: { /* fcvt.d.s */
		uint64_t s = (uint64_t)(w >> 31) << 63, f = w & 0x7fffff;
		int e = (w >> 23) & 255;
		if (e == 255)
			return s | inf | f << 29 | (f ? quiet : 0);
		if (!e && !f)
			return s;
		return c33_pack_double(s, (e ? e : 1) + 896, (e ? f | 0x800000 : f) << 40);
	}
	case 13: /* fcvt.s.d */
		w = (uint32_t)(sy >> 32);
		if (y > inf)
			return w | 0x7fc00000 | (uint32_t)((y & frac) >> 29);
		if (y == inf)
			return w | 0x7f800000;
		if (!(y >> 52)) /* below half of the smallest binary32 */
			return w;
		{
			int e = (int)(y >> 52) - 896;
			uint64_t m = (y & frac) | (frac + 1);
			if (e < -30)
				return w;
			return c33_pack_float(w, e, m << 3);
		}
	}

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
		uint64_t t = x;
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
	int ex = x >> 52, ey = y >> 52;
	x = (x & frac) | (ex ? frac + 1 : 0);
	y = (y & frac) | (ey ? frac + 1 : 0);
	ex += !ex;
	ey += !ey;
	if (op < 2) {
		unsigned __int128 hi = (unsigned __int128)x << 64, lo = (unsigned __int128)y << 64;
		int n = ex - ey;
		if (n >= 118)
			lo = 1;
		else if (n)
			lo = (lo >> n) | ((lo & (((unsigned __int128)1 << n) - 1)) != 0);
		return c33_pack_double(sx, ex - 53, sx == sy ? hi + lo : hi - lo);
	}
	if (op == 2)
		return c33_pack_double(sx ^ sy, ex + ey - 1064, (unsigned __int128)x * y);
	/* Normalize the divisor and dividend so the quotient keeps 64 bits. */
	int nx = __builtin_clzll(x), ny = __builtin_clzll(y);
	x <<= nx;
	y <<= ny;
	unsigned __int128 num = (unsigned __int128)x << 63;
	uint64_t q = num / y;
	return c33_pack_double(sx ^ sy, ex - nx - ey + ny + 1022,
			       (unsigned __int128)q << 1 | (num % y != 0));
}

/* PSR bits C, V, Z and N of fcmp.d. An unordered result sets only C. */
static inline unsigned c33_compare64(uint64_t a, uint64_t b)
{
	const uint64_t sign = 1ull << 63, inf = 0x7ff0000000000000;
	uint64_t x = a & ~sign, y = b & ~sign;

	if (x > inf || y > inf)
		return 8;
	if (a == b || !(x | y))
		return 2;
	if ((a ^ b) & sign ? !!(a & sign) : (x < y) != !!(a & sign))
		return 9;
	return 0;
}

/* fcmp.s. Widening is exact and keeps the order. */
static inline unsigned c33_compare32(uint32_t a, uint32_t b)
{
	return c33_compare64(c33_binary64(12, 0, a), c33_binary64(12, 0, b));
}
#endif
#endif
