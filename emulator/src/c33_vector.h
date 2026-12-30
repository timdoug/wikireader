/* The vector registers and the register-to-register vector instructions of
 * the extended core (kv260/MMU.md 8.12). Lane 0 is at the lowest address,
 * and the lane types assume a little-endian host. */
#ifndef C33_VECTOR_H
#define C33_VECTOR_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "c33_float.h"

union c33_vector {
	uint8_t  b[16];
	uint16_t h[8];
	uint32_t w[4];
};

static inline uint32_t c33_clamp(int32_t v, int32_t low, int32_t high)
{
	return v < low ? low : v > high ? high : v;
}

/* Run the instruction with the prefix p and the fields group, a and d.
 * Returns false for an undefined one. Registers change only if commit is
 * set, so a first call can check the encoding. */
static inline bool c33_vector_op(union c33_vector v[16], uint32_t r[16],
				 unsigned group, unsigned p, unsigned a,
				 unsigned d, bool commit)
{
	const union c33_vector x = v[a], y = v[p & 15];
	const union c33_vector zero = {{0}};
	union c33_vector z = zero;
	unsigned op, n, i;

#define EACH(lanes, expr) for (i = 0; i < (lanes); i++) expr
#define SH(lane) ((int16_t)(lane))
#define SW(lane) ((int32_t)(lane))
	switch (group) {
	case 0:
		op = p >> 4;
		switch (op) {
		case 0:  EACH(16, z.b[i] = x.b[i] + y.b[i]); break;
		case 1:  EACH(8, z.h[i] = x.h[i] + y.h[i]); break;
		case 2:  EACH(4, z.w[i] = x.w[i] + y.w[i]); break;
		case 4:  EACH(16, z.b[i] = x.b[i] - y.b[i]); break;
		case 5:  EACH(8, z.h[i] = x.h[i] - y.h[i]); break;
		case 6:  EACH(4, z.w[i] = x.w[i] - y.w[i]); break;
		case 8:  EACH(16, z.b[i] = -(x.b[i] > y.b[i])); break;
		case 9:  EACH(8, z.h[i] = -(SH(x.h[i]) > SH(y.h[i]))); break;
		case 10: EACH(4, z.w[i] = -(SW(x.w[i]) > SW(y.w[i]))); break;
		case 12: EACH(16, z.b[i] = -(x.b[i] == y.b[i])); break;
		case 13: EACH(8, z.h[i] = -(x.h[i] == y.h[i])); break;
		case 14: EACH(4, z.w[i] = -(x.w[i] == y.w[i])); break;
		case 16: EACH(16, z.b[i] = x.b[i] < y.b[i] ? x.b[i] : y.b[i]); break;
		case 17: EACH(8, z.h[i] = SH(x.h[i]) < SH(y.h[i]) ? x.h[i] : y.h[i]); break;
		case 18: EACH(4, z.w[i] = SW(x.w[i]) < SW(y.w[i]) ? x.w[i] : y.w[i]); break;
		case 20: EACH(16, z.b[i] = x.b[i] > y.b[i] ? x.b[i] : y.b[i]); break;
		case 21: EACH(8, z.h[i] = SH(x.h[i]) > SH(y.h[i]) ? x.h[i] : y.h[i]); break;
		case 22: EACH(4, z.w[i] = SW(x.w[i]) > SW(y.w[i]) ? x.w[i] : y.w[i]); break;
		case 24: case 28:       /* vzipl.b, vziph.b */
			n = op == 28 ? 8 : 0;
			EACH(16, z.b[i] = (i & 1 ? y : x).b[n + i / 2]);
			break;
		case 25: case 29:
			n = op == 29 ? 4 : 0;
			EACH(8, z.h[i] = (i & 1 ? y : x).h[n + i / 2]);
			break;
		case 26: case 30:
			n = op == 30 ? 2 : 0;
			EACH(4, z.w[i] = (i & 1 ? y : x).w[n + i / 2]);
			break;
		case 27: z.w[0] = x.w[0]; z.w[1] = x.w[1]; z.w[2] = y.w[0]; z.w[3] = y.w[1]; break;
		case 31: z.w[0] = x.w[2]; z.w[1] = x.w[3]; z.w[2] = y.w[2]; z.w[3] = y.w[3]; break;
		case 32: EACH(16, z.b[i] = c33_clamp(x.b[i] + y.b[i], 0, 255)); break;
		case 33: EACH(16, z.b[i] = c33_clamp(x.b[i] - y.b[i], 0, 255)); break;
		case 34: EACH(16, z.b[i] = (x.b[i] * y.b[i] + 127) / 255); break;
		case 35: EACH(8, z.h[i] = (uint32_t)x.h[i] * y.h[i]); break;
		case 36: EACH(4, z.w[i] = x.w[i] & y.w[i]); break;
		case 37: EACH(4, z.w[i] = x.w[i] | y.w[i]); break;
		case 38: EACH(4, z.w[i] = x.w[i] ^ y.w[i]); break;
		case 39: EACH(4, z.w[i] = x.w[i] & ~y.w[i]); break;
		case 40: EACH(16, z.b[i] = (i & 8 ? y : x).b[(i & 7) * 2]); break;
		case 41: EACH(8, z.h[i] = (i & 4 ? y : x).h[(i & 3) * 2]); break;
		case 42: EACH(8, z.h[i] = c33_clamp(SW((i & 4 ? y : x).w[i & 3]), -32768, 32767)); break;
		case 43: EACH(16, z.b[i] = c33_clamp(SH((i & 8 ? y : x).h[i & 7]), 0, 255)); break;
		case 44: EACH(16, z.b[i] = (x.b[i] * y.b[i] + x.b[i]) >> 8); break;
		case 64: case 65: case 66:
			EACH(4, z.w[i] = c33_binary32(op & 3, x.w[i], y.w[i]));
			break;
		/* C (8) and N (1) of the comparison are both set for less than. */
		case 68: EACH(4, z.w[i] = c33_compare32(x.w[i], y.w[i]) == 9 ? x.w[i] : y.w[i]); break;
		case 69: EACH(4, z.w[i] = c33_compare32(x.w[i], y.w[i]) == 0 ? x.w[i] : y.w[i]); break;
		case 72: EACH(4, z.w[i] = -(c33_compare32(x.w[i], y.w[i]) == 2)); break;
		case 73: EACH(4, z.w[i] = -(c33_compare32(x.w[i], y.w[i]) == 0)); break;
		case 74: EACH(4, z.w[i] = -!(c33_compare32(x.w[i], y.w[i]) & 8)); break;
		case 76: case 77:       /* vitof.s, vftoi.s */
			if (p & 15)
				return false;
			EACH(4, z.w[i] = c33_binary32(4 + (op & 1), x.w[i], 0));
			break;
		default:
			return false;
		}
		break;
	case 1: {
		const union c33_vector m = v[p >> 4 & 15];

		n = p >> 4 & 15;
		switch (p >> 8) {
		case 0:                 /* vsel */
			EACH(4, z.w[i] = (x.w[i] & m.w[i]) | (y.w[i] & ~m.w[i]));
			break;
		case 1:                 /* vtbl */
			EACH(16, z.b[i] = m.b[i] > 31 ? 0 :
			     (m.b[i] & 16 ? y : x).b[m.b[i] & 15]);
			break;
		case 2:                 /* valign */
			EACH(16, z.b[i] = (i + n > 15 ? y : x).b[(i + n) & 15]);
			break;
		default:
			return false;
		}
		break;
	}
	case 2:
		op = p >> 5;
		n = p & 31;
		if (op > 5 || (!(op & 1) && n > 15))
			return false;
		switch (op) {
		case 0: EACH(8, z.h[i] = x.h[i] << n); break;
		case 1: EACH(4, z.w[i] = x.w[i] << n); break;
		case 2: EACH(8, z.h[i] = x.h[i] >> n); break;
		case 3: EACH(4, z.w[i] = x.w[i] >> n); break;
		case 4: EACH(8, z.h[i] = SH(x.h[i]) >> n); break;
		case 5: EACH(4, z.w[i] = SW(x.w[i]) >> n); break;
		}
		break;
	case 3:
		op = p >> 4;
		n = p & 15;
		if (op > 6 || (op >= 3 && op <= 5 ? n > 3 : n > 0))
			return false;
		switch (op) {
		case 0: EACH(16, z.b[i] = r[a]); break;
		case 1: EACH(8, z.h[i] = r[a]); break;
		case 2: EACH(4, z.w[i] = r[a]); break;
		case 3: EACH(4, z.w[i] = x.w[n]); break;
		case 4: z = v[d]; z.w[n] = r[a]; break;
		case 5: z.w[0] = x.w[n]; break;
		case 6: EACH(16, z.w[0] |= (uint32_t)(x.b[i] >> 7) << i); break;
		}
		if (op >= 5) {          /* vget.w, vmsk.b */
			if (commit)
				r[d] = z.w[0];
			return true;
		}
		break;
	default:
		return false;
	}
#undef EACH
#undef SH
#undef SW
	if (commit)
		v[d] = z;
	return true;
}

#endif
