/* The caller half of ext-callee.c, which prints one line per check. */
#include "dt.h"
#include "ext-types.h"

static u32 seed;

/* Bytes from 1 to 126: a float or double made of them is a number. */
static void fill (void *p, u32 n)
{
	unsigned char *b = p;

	while (n--) {
		seed = seed * 1103515245 + 12345;
		*b++ = (seed >> 16) % 126 + 1;
	}
}

#define V(type, name) type name; fill (&name, sizeof (name))
#define R(type, call) do { type r = call; u32 h = 1; emit (H (r)); } while (0)

int main (void)
{
	int i;

	for (i = 0; i < 3; i++) {
		V (u32, k); V (u32, l); V (u32, m);
		V (v4qi, q); V (v4qi, q2); V (v2hi, s); V (v8qi, o);
		V (v2si, d); V (v2si, e); V (v1di, g);
		V (v2sf, f); V (v4si, x); V (v4si, y);
		V (v8si, w); V (v8si, z);
		V (cf, a); V (cf, b); V (cd, t); V (cd, u); V (ci, n);
		V (cc, c); V (cc, c2);
		struct B1 b1 = { k };
		struct B2 b2 = { l };
		struct B4 b4 = { k, l, m };
		struct B6 b6 = { l, m };
		struct B8 b8 = { k, l, m };
		struct BL bl = { m, l * 0x100000001ll, k };

		emit (v_qi (q, s, k, q2));
		emit (v_even (d, e, k));
		emit (v_odd (k, d, l));
		emit (v_odd2 (k, l, m, o));
		emit (v_after (k, l, g, m));
		emit (v_float (k, f, l));
		emit (v_quad (k, x, l, y));
		emit (v_oct (w, k, z));
		R (v4qi, rv_qi (q, q2));
		R (v2si, rv_si (d, e));
		R (v2sf, rv_sf (f, k));
		R (v4si, rv_quad (x, y));
		R (v2si, rv_odd (k, d));
		emit (c_f (k, a, b));
		emit (c_f3 (k, l, m, a));
		emit (c_d0 (t, k));
		emit (c_d1 (k, t, l));
		emit (c_d3 (k, l, m, t));
		emit (c_dd (t, u, k));
		emit (c_i (c, n, k, c2));
		R (cf, rc_f (a));
		R (cd, rc_d (k, t));
		R (ci, rc_i (n));
		emit (b_1 (b1, b2));
		emit (b_4 (b1, b4, k));
		emit (b_6 (k, b6, l));
		emit (b_8 (k, b8, l));
		emit (b_l (k, bl, l));
		b4 = rb_4 (b4);
		emit (b4.a + b4.b * 3 + b4.c * 5);
		b8 = rb_8 (k, b8);
		emit (b8.a + b8.b * 3 + b8.c * 5);
	}
	emit (b_sizes ());
	return 0;
}
