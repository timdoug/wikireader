// Every kind of vector operation that C33ISelLoweringVector.cpp lowers, on
// pseudorandom input. vector.py builds this file for the extended core and for
// the build machine and compares the results.
typedef signed char s8;
typedef unsigned char u8;
typedef short s16;
typedef unsigned short u16;
typedef int s32;
typedef unsigned u32;
typedef float f32;

template <class T, int N> struct Vec { typedef T type __attribute__((ext_vector_type(N))); };
template <class T, int N> using V = typename Vec<T, N>::type;

static u8 in[256] __attribute__((aligned(4)));
static u8 *out;
static u32 seed = 1;

template <class T> static inline T ld(unsigned at) {
  T t;
  __builtin_memcpy(&t, in + at, sizeof t);
  return t;
}
template <class T> static inline void st(T t) {
  __builtin_memcpy(out, &t, sizeof t);
  out += sizeof t;
}
#ifdef FREESTANDING
extern "C" {
void *memcpy(void *d, const void *s, unsigned n) {
  for (unsigned i = 0; i < n; i++)
    ((volatile u8 *)d)[i] = ((const u8 *)s)[i];
  return d;
}
void *memset(void *d, int c, unsigned n) {
  for (unsigned i = 0; i < n; i++)
    ((volatile u8 *)d)[i] = c;
  return d;
}
int __divsi3(int a, int b) {
  unsigned q = (a < 0 ? 0u - a : a) / (b < 0 ? 0u - b : b);
  return (a ^ b) < 0 ? 0u - q : q;
}
float fminf(float a, float b) { return b != b || a < b ? a : b; }
float fmaxf(float a, float b) { return b != b || a > b ? a : b; }
}
#endif

#define NOINLINE __attribute__((noinline))

template <class T, int N> NOINLINE void integers() {
  typedef V<T, N> W;
  W a = ld<W>(1), b = ld<W>(65), c = ld<W>(130);
  a = c.x > c.y ? a : b;
  st(a + b), st(a - b), st(a * b), st(a & b), st(a | b), st(a ^ b), st(a & ~b);
  st((a & c) | (b & ~c)), st(-a), st(~a);
  // Half of the lanes are equal.
  W e = (b & (c << (sizeof(T) * 8 - 1))) | a;
  st(a == e), st(a != e), st(a < b), st(a <= e), st(a > b), st(a >= e);
  st(a << 3), st(a >> 5), st(a << (b & 7)), st(a >> (b & 7));
  st(__builtin_elementwise_min(a, b)), st(__builtin_elementwise_max(a, b));
  st(__builtin_elementwise_add_sat(a, b)), st(__builtin_elementwise_sub_sat(a, b));
  st(a / (b | 1)), st(a / 10), st(W(c.x)), st(W(3) + W(1000));
  st(a < b ? a - b : c), st((a > 50) & (b < 9));
}

template <class T, class U, int N> NOINLINE void convert() {
  st(__builtin_convertvector((ld<V<T, N>>(3)), V<U, N>));
}
// Values that fit the integer type.
template <class T, int N> NOINLINE void fromFloat() {
  V<f32, N> f = __builtin_convertvector((ld<V<T, N>>(5)), V<f32, N>);
  st(f), st(__builtin_convertvector(f * 0.75f, V<T, N>));
}
template <class T, class U> NOINLINE void integerPairs() {
  convert<T, U, 2>(), convert<T, U, 4>(), convert<T, U, 8>(), convert<T, U, 16>();
}

template <class T, int... M> NOINLINE void shuffle() {
  typedef V<T, sizeof...(M)> W;
  W a = ld<W>(9), b = ld<W>(77);
  st(__builtin_shufflevector(a, b, M...));
  st(__builtin_shufflevector(a, a, M...));
  st(__builtin_shufflevector(a, W(0), M...));
  st(__builtin_shufflevector(W(0), b, M...));
}

template <class T, int N> NOINLINE void elements(u32 i, T x) {
  V<T, N> a = ld<V<T, N>>(i), b = a;
  st(a[0]), st(a[N - 1]), st(a[N / 2]), st(a[i % N]);
  a[1] = x, st(a), a[N - 1] = b[0], st(a);
  b[i % N] = x, st(b);
  V<T, N> c = {x, a[1], b[0]};
  st(c), st(a.lo), st(a.hi);
  V<T, N / 2> d = a.hi;
  V<T, N> e;
  e.lo = d, e.hi = b.lo, st(e);
}

NOINLINE void floats() {
  typedef V<f32, 4> W;
  W a = __builtin_convertvector((ld<V<s16, 4>>(7)), W) * 0.0625f;
  W b = __builtin_convertvector((ld<V<s16, 4>>(99)), W) + 0.5f;
  W r = ld<W>(33), q = ld<W>(50); // any bits, so NaNs and infinities too
  b.x = a.x, r.y = 0.0f / a.x * 0.0f, q.z = r.y;
  st(a + b), st(a - b), st(a * b), st(a / b), st(-a), st(__builtin_elementwise_abs(a));
  st(a == b), st(a != b), st(a < b), st(a <= b), st(a > b), st(a >= b);
  st(r == q), st(r != q), st(r < q), st(r <= q), st(r > q), st(r >= q);
  st(!(r < q)), st(!(r >= q)), st((r < q) | (r > q));
  st(a < b ? a : b), st(a > b ? a : b), st(r < q ? r : q), st(q > r ? r : q);
  st(__builtin_elementwise_minnum(a, b)), st(__builtin_elementwise_maxnum(b, a));
  st(W(1.0f)), st(W(a.y)), st((W){1.0f, 2.0f, 3.0f, 4.0f}), st(a * 255.0f + 0.5f);
}

// The multiply that C33ISelLoweringVector.cpp narrows, and near misses.
NOINLINE void products() {
  typedef V<u16, 16> W;
  W x = __builtin_convertvector((ld<V<u8, 16>>(11)), W);
  W y = __builtin_convertvector((ld<V<u8, 16>>(40)), W);
  W w = ld<W>(60);
#define BYTES(v) st(__builtin_convertvector(v, V<u8, 16>))
  BYTES((x * y + x) >> 8), BYTES((x * y + y) >> 8), BYTES((x * y + w) >> 8);
  BYTES((w * y + w) >> 8), BYTES((x * (y + 1)) >> 8), BYTES((x * (y + 2)) >> 8);
  BYTES((x * y + x) >> 7), BYTES(w - ((x * y + x) >> 8)), BYTES(x + y - (w >> 8));
  BYTES((x * y) >> 8), BYTES(x * y), BYTES(w >> 8), BYTES((x + 300) ^ y);
}

// Values that live across a call, in a frame larger than the reach of a load.
NOINLINE V<s32, 4> callee(V<s32, 4> a, V<f32, 4> b, u32 *big) {
  big[seed % 2000] += a.x;
  return a + __builtin_convertvector(b, V<s32, 4>);
}
NOINLINE void spills(u32 n) {
  typedef V<s32, 4> W;
  u32 big[2000];
  __builtin_memset(big, 1, sizeof big);
  W a = ld<W>(0), b = ld<W>(16), c = ld<W>(32), d = ld<W>(48), s = 0;
  for (u32 i = 0; i < n; i++) {
    s += callee(a ^ b, __builtin_convertvector(c >> 12, V<f32, 4>), big);
    a += b, b ^= c, c -= d, d += s;
  }
  st(a), st(b), st(c), st(d), st(s), st(big[seed % 2000]);
}

extern "C" {
void solid_over(u32 *, int, const u8 *);
void image_over(u32 *, const u32 *, int);
void text_a8(u32 *, const u8 *, int, const u8 *);
void linear_fast(u32 *, const u8 *, int, int, V<s32, 4> *, V<s32, 4> *, int);
void gradient(u32 *, int, const V<f32, 4> *);
void clip_dist(V<f32, 4> *, int, V<f32, 4> *, const float *);
}

NOINLINE void loops() {
  static u32 line[34];
  auto Fill = [](u32 k) {
    for (u32 i = 0; i < 34; i++)
      line[i] = 0x9e3779b9 * (i + k);
  };
  auto Done = [] {
    for (u32 i = 0; i < 34; i++)
      st(line[i]);
  };
  Fill(1), solid_over(line + 1, 32, in), Done();
  Fill(2), image_over(line + 1, (u32 *)(in + 3), 32), Done();
  Fill(3), text_a8(line + 1, in + 5, 32, in + 60), Done();
  V<s32, 4> u = {5, 70, 130, 260}, du = 99;
  Fill(4), linear_fast(line + 1, in, 32, 16, &u, &du, 45), Done();
  V<f32, 4> c[8];
  for (int i = 0; i < 8; i++)
    c[i] = __builtin_convertvector((ld<V<u8, 4>>(i * 4)), V<f32, 4>) * (i < 4 ? 0.0019f : 0.0001f);
  Fill(5), gradient(line + 1, 32, c), Done();
  static const float k[4] = {0.1f, 0.4f, 0.05f, 0.3f};
  Fill(6), clip_dist((V<f32, 4> *)(line + 1), 32, c, k), Done();
}

// Writes the results to a buffer of 1 MiB and returns the byte count.
extern "C" unsigned vectorTest(u8 *results) {
  out = results;
  for (int round = 0; round < 20; round++) {
    for (u8 &b : in)
      seed = seed * 1103515245 + 12345, b = seed >> 16;
    integers<u8, 16>(), integers<s8, 16>(), integers<u16, 8>(), integers<s16, 8>();
    integers<u32, 4>(), integers<s32, 4>(), integers<u16, 16>(), integers<s32, 8>();
    integers<u8, 8>(), integers<s16, 4>(), integers<u8, 4>();
    integerPairs<u8, u16>(), integerPairs<s8, s16>(), integerPairs<u8, u32>();
    integerPairs<s8, s32>(), integerPairs<u16, u32>(), integerPairs<s16, s32>();
    integerPairs<u16, u8>(), integerPairs<u32, u8>(), integerPairs<u32, u16>();
    integerPairs<s32, f32>(), integerPairs<u32, f32>();
    fromFloat<u8, 4>(), fromFloat<s8, 4>(), fromFloat<u16, 4>(), fromFloat<s16, 4>();
    fromFloat<s32, 4>(), fromFloat<u8, 16>(), fromFloat<u16, 8>();
    shuffle<u32, 0, 4, 1, 5>(), shuffle<u32, 2, 6, 3, 7>(), shuffle<u32, 5, 1, 4, 0>();
    shuffle<u32, 2, 2, 2, 2>(), shuffle<u32, 0, 1, 4, 5>(), shuffle<u32, 6, 7, 2, 3>();
    shuffle<u32, 3, 4, 5, 6>(), shuffle<f32, 3, 0, 7, 1>(), shuffle<u32, 1, 2, 3, 0>();
    shuffle<u16, 0, 8, 1, 9, 2, 10, 3, 11>(), shuffle<u16, 1, 3, 5, 7, 9, 11, 13, 15>();
    shuffle<u16, 0, 2, 4, 6, 8, 10, 12, 14>(), shuffle<u16, 7, 7, 7, 7, 0, 0, 0, 0>();
    shuffle<u16, 4, 12, 5, 13, 6, 14, 7, 15>(), shuffle<u16, 3, 3, 3, 3, 3, 3, 3, 3>();
    shuffle<u8, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23>();
    shuffle<u8, 3, 3, 3, 3, 7, 7, 7, 7, 11, 11, 11, 11, 15, 15, 15, 15>();
    shuffle<u8, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20>();
    shuffle<u8, 31, 2, 9, 9, 16, 0, 22, 8, 1, 3, 30, 12, 13, 13, 4, 5>();
    shuffle<u8, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30>();
    elements<u8, 16>(seed % 40, seed), elements<u16, 8>(seed % 40, seed);
    elements<s32, 4>(seed % 40, seed), elements<f32, 4>(4, 1.5f);
    elements<u8, 8>(seed % 40, seed), elements<s16, 4>(seed % 40, seed);
    floats(), products(), spills(5), loops();
  }
  return out - results;
}
#ifdef FREESTANDING
extern "C" void _start(void) { *(u32 *)0x400000 = vectorTest((u8 *)0x400004); }
#endif
