/*
 * Types and functions of ext-callee.c and ext-caller.c. The orders of the
 * arguments put the 8-byte vectors at even and odd registers, complex values
 * past %r9, and vectors with BLKmode between scalars.
 */
typedef unsigned int u32;
typedef signed char v4qi __attribute__ ((vector_size (4)));
typedef signed char v8qi __attribute__ ((vector_size (8)));
typedef short v2hi __attribute__ ((vector_size (4)));
typedef int v2si __attribute__ ((vector_size (8)));
typedef long long v1di __attribute__ ((vector_size (8)));
typedef float v2sf __attribute__ ((vector_size (8)));
typedef int v4si __attribute__ ((vector_size (16)));
typedef int v8si __attribute__ ((vector_size (32)));
typedef _Complex float cf;
typedef _Complex double cd;
typedef _Complex int ci;
typedef _Complex char cc;

struct B1 { unsigned a : 3; };
struct B2 { short a : 9; };
struct B4 { char a; int b : 5; unsigned c : 18; };
struct B6 { char a : 4; int : 0; char b; };
struct B8 { unsigned char a : 7; unsigned short b : 12; unsigned c : 22; };
struct BL { char a; long long b : 40; int c : 9; };

u32 hash (u32, const void *, u32);
#define H(x) hash (h, &x, sizeof (x))
/* The hash of up to four arguments. */
#define H1(a) ({ u32 h = 1; h = H (a); h; })
#define H2(a, b) ({ u32 h = H1 (a); h = H (b); h; })
#define H3(a, b, c) ({ u32 h = H2 (a, b); h = H (c); h; })
#define H4(a, b, c, d) ({ u32 h = H3 (a, b, c); h = H (d); h; })

#define FUNCTIONS(F) \
F (u32, v_qi, H4 (a, b, c, d), v4qi a, v2hi b, u32 c, v4qi d) \
F (u32, v_even, H3 (a, b, c), v2si a, v2si b, u32 c) \
F (u32, v_odd, H3 (a, b, c), u32 a, v2si b, u32 c) \
F (u32, v_odd2, H4 (a, b, c, d), u32 a, u32 b, u32 c, v8qi d) \
F (u32, v_after, H4 (a, b, c, d), u32 a, u32 b, v1di c, u32 d) \
F (u32, v_float, H3 (a, b, c), u32 a, v2sf b, u32 c) \
F (u32, v_quad, H4 (a, b, c, d), u32 a, v4si b, u32 c, v4si d) \
F (u32, v_oct, H3 (a, b, c), v8si a, u32 b, v8si c) \
F (v4qi, rv_qi, a + b, v4qi a, v4qi b) \
F (v2si, rv_si, a - b, v2si a, v2si b) \
F (v2sf, rv_sf, a, v2sf a, u32 b) \
F (v4si, rv_quad, a ^ b, v4si a, v4si b) \
F (v2si, rv_odd, a, u32 b, v2si a) \
F (u32, c_f, H3 (a, b, c), u32 a, cf b, cf c) \
F (u32, c_f3, H4 (a, b, c, d), u32 a, u32 b, u32 c, cf d) \
F (u32, c_d0, H2 (a, b), cd a, u32 b) \
F (u32, c_d1, H3 (a, b, c), u32 a, cd b, u32 c) \
F (u32, c_d3, H4 (a, b, c, d), u32 a, u32 b, u32 c, cd d) \
F (u32, c_dd, H3 (a, b, c), cd a, cd b, u32 c) \
F (u32, c_i, H4 (a, b, c, d), cc a, ci b, u32 c, cc d) \
F (cf, rc_f, -a, cf a) \
F (cd, rc_d, -b, u32 a, cd b) \
F (ci, rc_i, a + 1, ci a) \
F (u32, b_1, a.a * 7 + b.a, struct B1 a, struct B2 b) \
F (u32, b_4, a.a + b.a * 3 + b.b * 5 + b.c * 7 + c, struct B1 a, struct B4 b, u32 c) \
F (u32, b_6, b.a + b.b * 9 + a * 5 + c, u32 a, struct B6 b, u32 c) \
F (u32, b_8, b.a + b.b * 9 + b.c * 5 + a + c, u32 a, struct B8 b, u32 c) \
F (u32, b_l, b.a + (u32) b.b + (u32) (b.b >> 32) * 9 + b.c * 5 + a + c, u32 a, struct BL b, u32 c) \
F (struct B4, rb_4, a, struct B4 a) \
F (struct B8, rb_8, b, u32 a, struct B8 b) \
F (u32, b_sizes, sizeof (struct B1) + 16 * sizeof (struct B2) + 256 * sizeof (struct B4) \
   + 4096 * sizeof (struct B6) + 65536 * sizeof (struct B8) + (sizeof (struct BL) << 20), void)

#define DECLARE(ret, name, expr, ...) extern ret name (__VA_ARGS__);
FUNCTIONS (DECLARE)
