// Compare binary64 results from the RTL, the integer model in
// emulator/src/c33_float.h and host IEEE arithmetic in round-to-nearest
// mode. Invalid operations, NaN selection and saturating conversions
// follow the binary32 instructions.
//   c33-double [SEED [ROUNDS]]
#include "Vc33Double.h"
#include "c33_float.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static Vc33Double dut;
static unsigned long tests;
static uint64_t state = 0x1c33c0de64;
static unsigned slowest[16];

static uint64_t sample() {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

template <typename T, typename F> static T cast(F from) {
    static_assert(sizeof(T) == sizeof(F), "size");
    T to;
    std::memcpy(&to, &from, sizeof to);
    return to;
}

static bool nan64(uint64_t n) { return (n << 1) > 0xffe0000000000000; }
static bool nan32(uint32_t n) { return (n << 1) > 0xff000000; }

template <typename T> static unsigned order(T f, T g) {
    return f < g ? 9 : f == g ? 2 : f > g ? 0 : 8;
}

static uint64_t expected(unsigned op, uint64_t a, uint64_t b) {
    const uint64_t quiet = 1ull << 51;
    double f = cast<double>(a), g = cast<double>(b);
    uint32_t w = b;
    switch (op) {
    case 4: return order(f, g);
    case 5: return order(cast<float>(uint32_t(a)), cast<float>(w));
    case 8: return cast<uint64_t>(double(int32_t(w)));
    case 9: return cast<uint64_t>(double(w));
    case 10:
        if (nan64(b) || g >= 0x1p31 || g < -0x1p31) return b >> 63 ? 0x80000000 : 0x7fffffff;
        return uint32_t(int32_t(g));
    case 11:
        if (b >> 63) return 0;
        return nan64(b) || g >= 0x1p32 ? 0xffffffff : uint32_t(g);
    case 12:
        if (nan32(w))
            return uint64_t(w >> 31) << 63 | 0x7ff8000000000000 | uint64_t(w & 0x7fffff) << 29;
        return cast<uint64_t>(double(cast<float>(w)));
    case 13:
        if (nan64(b)) return uint32_t(b >> 63 << 31) | 0x7fc00000 | uint32_t(b << 12 >> 41);
        return cast<uint32_t>(float(g));
    }
    if (nan64(a) && !(a & quiet)) return a | quiet;
    if (nan64(b) && !(b & quiet)) return b | quiet;
    if (nan64(a)) return a;
    if (nan64(b)) return b;
    uint64_t n = cast<uint64_t>(op == 0 ? f + g : op == 1 ? f - g : op == 2 ? f * g : f / g);
    return nan64(n) ? 0x7fffffffffffffff : n;
}

static void tick() {
    dut.clk = 0;
    dut.eval();
    dut.clk = 1;
    dut.eval();
}

static void fail(const char *what, unsigned op, uint64_t a, uint64_t b, uint64_t got, uint64_t want) {
    std::fprintf(stderr, "%s op %u (%016llx,%016llx) got %016llx expected %016llx\n", what, op,
                 (unsigned long long)a, (unsigned long long)b, (unsigned long long)got,
                 (unsigned long long)want);
    std::exit(1);
}

static void check(unsigned op, uint64_t a, uint64_t b) {
    bool compare = op == 4 || op == 5;
    uint64_t want = expected(op, a, b);
    uint64_t model = op == 4 ? c33_compare64(a, b) : op == 5 ? c33_compare32(a, b) :
                     c33_binary64(op, a, b);
    if (model != want) fail("model", op, a, b, model, want);
    dut.start = 1;
    // A stalled start repeats. Only the operands of the last one count.
    if ((tests & 31) == 0) {
        dut.a = ~a;
        dut.b = ~b;
        dut.op = op;
        tick();
    }
    dut.a = a;
    dut.b = b;
    dut.op = op;
    tick();
    dut.start = 0;
    dut.a = dut.b = 0;
    dut.op = 7;
    unsigned cycles = 1;
    for (; !dut.done && cycles < 100; ++cycles) tick();
    if ((tests & 63) == 0) tick();
    if (!dut.done) fail("timeout", op, a, b, 0, want);
    uint64_t got = compare ? dut.flags : dut.result;
    if (!compare && op != 10 && op != 11 && op != 13) {
        dut.next = 1;
        tick();
        dut.next = 0;
        dut.eval();
        got |= uint64_t(dut.result) << 32;
    }
    if (got != want) fail("RTL", op, a, b, got, want);
    slowest[op] = std::max(slowest[op], cycles);
    ++tests;
}

static void pair(uint64_t a, uint64_t b) {
    for (unsigned op : {0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13}) check(op, a, b);
}

int main(int argc, char **argv) {
    if (argc > 1) state ^= std::strtoull(argv[1], nullptr, 0) * 0x9e3779b97f4a7c15;
    int rounds = argc > 2 ? std::atoi(argv[2]) : 300000;
    dut.reset = 1;
    tick();
    dut.reset = 0;
    const uint64_t edges[] = {
        0, 1, 2, 3, 0x7ffffffffffff, 0x8000000000000, 0xffffffffffffe, 0xfffffffffffff,
        0x10000000000000, 0x10000000000001, 0x1fffffffffffff, 0x20000000000000,
        0x3690000000000000, 0x3690000000000001, 0x36a0000000000000, 0x380fffffffffffff,
        0x380fffffe0000000, 0x3810000000000000, 0x3ca0000000000000, 0x3cb0000000000000,
        0x3fd5555555555555, 0x3fe0000000000000, 0x3fefffffffffffff, 0x3ff0000000000000,
        0x3ff0000000000001, 0x3ff0000010000000, 0x3ff0000030000000, 0x3fffffffffffffff,
        0x4000000000000000, 0x4008000000000000, 0x41dfffffffc00000, 0x41dfffffffffffff,
        0x41e0000000000000, 0x41e0000000200000, 0x41efffffffe00000, 0x41efffffffffffff,
        0x41f0000000000000, 0x47efffffe0000000, 0x47efffffefffffff, 0x47effffff0000000,
        0x47f0000000000000, 0x7fe0000000000000, 0x7fefffffffffffff, 0x7ff0000000000000,
        0x7ff0000000000001, 0x7ff7ffffffffffff, 0x7ff8000000000001, 0x7fffffffffffffff,
        0x007fffff, 0x00800000, 0x3f800000, 0x7f7fffff, 0x7f800000, 0x7f800001,
        0x7fc00001, 0x80000000, 0x80000001, 0xbf800000, 0xff800000, 0xffffffff
    };
    for (uint64_t a : edges)
        for (uint64_t b : edges)
            for (uint64_t k = 0; k < 4; ++k)
                pair(a ^ (k << 63), b ^ (k >> 1 << 63));
    for (int i = 0; i < rounds; ++i) {
        uint64_t a = sample(), b = sample();
        pair(a, b);
        // Bring the exponents together for sums, and shorten the fractions
        // so that exact ties and exact quotients occur.
        uint64_t c = (a & 0xfff0000000000000) + ((b % 121) << 52) - (60ull << 52);
        uint64_t near = (c & 0xfff0000000000000) | (b & 0xfffffffffffff);
        check(i & 1, a, near);
        check(i & 1, a & ~0ull << (b & 63), near & ~0ull << (a & 63));
        check(1, a, a ^ (b & 0xfffff));
        check(2, a & ~0ull << (b & 63), b & ~0ull << (a & 63));
        check(3, a & ~0ull << (b & 63), b & ~0ull << (a & 63));
        // Subnormal inputs, and results around the subnormal range.
        check(2, a, b & 0x800fffffffffffff);
        check(3, a & 0x800fffffffffffff, b);
        check(i & 1, a & 0x803fffffffffffff, b & 0x803fffffffffffff);
        uint64_t half = (a & 0x800fffffffffffff) | (0x1e0 + (b & 63)) << 52;
        check(2, half, (b & 0x800fffffffffffff) | (0x1e0 + (a & 63)) << 52);
        // Integers and the binary32 range, including subnormals.
        uint64_t whole = (a & 0x800fffffffffffff) | (1020 + b % 40) << 52;
        check(10, 0, whole);
        check(11, 0, whole);
        check(13, 0, (a & 0x800fffffffffffff) | (890 + b % 270) << 52);
        check(13, 0, (a & 0x800fffffe0000000) | (865 + b % 40) << 52 | (b & 1) << 28);
        check(4, a, a ^ (1ull << (b & 63)));
        check(5, a, a ^ (1ull << (b & 31)));
    }
    dut.final();
    std::printf("C33 binary64 matched %lu operations, most clocks:", tests);
    for (unsigned op : {0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13}) std::printf(" %u:%u", op, slowest[op]);
    std::printf("\n");
}
