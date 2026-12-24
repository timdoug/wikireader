// Compare binary32 bit patterns with host IEEE arithmetic in round-to-nearest
// mode. Invalid operations, NaN selection and saturating conversion follow
// the C33 libgcc ABI instead of the host's NaN and overflow conventions.
#include "Vc33Float.h"
#include "c33_float.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

static Vc33Float dut;
static unsigned tests;
static uint32_t state = 0x1c33c0de;

static uint32_t sample() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static uint32_t bits(float x) {
    uint32_t n;
    std::memcpy(&n, &x, sizeof n);
    return n;
}

static float unpack(uint32_t n) {
    float x;
    std::memcpy(&x, &n, sizeof x);
    return x;
}

static uint32_t expected(unsigned op, uint32_t a, uint32_t b) {
    const uint32_t inf = 0x7f800000, quiet = 0x400000;
    const uint32_t x = a & 0x7fffffff, y = b & 0x7fffffff;
    if (op == 4)
        return bits(static_cast<float>(static_cast<int32_t>(a)));
    if (op == 5) {
        if (x >= 0x4f000000) return a >> 31 ? 0x80000000 : 0x7fffffff;
        return static_cast<uint32_t>(static_cast<int32_t>(unpack(a)));
    }
    if (x > inf && !(a & quiet)) return a | quiet;
    if (y > inf && !(b & quiet)) return b | quiet;
    if (x > inf) return a;
    if (y > inf) return b;
    float f = unpack(a), g = unpack(b);
    uint32_t n = bits(op == 0 ? f + g : op == 1 ? f - g : op == 2 ? f * g : f / g);
    return (n & 0x7fffffff) > inf ? 0x7fffffff : n;
}

static void tick() {
    dut.clk = 0;
    dut.eval();
    dut.clk = 1;
    dut.eval();
}

static void check(unsigned op, uint32_t a, uint32_t b) {
    uint32_t want = expected(op, a, b);
    uint32_t model = c33_binary32(op, a, b);
    if (model != want) {
        std::fprintf(stderr, "model op %u (%08x,%08x) got %08x expected %08x\n",
                     op, a, b, model, want);
        std::exit(1);
    }
    dut.start = 1;
    dut.a = a;
    dut.b = b;
    dut.op = op;
    tick();
    dut.start = 0;
    dut.a = dut.b = 0;
    dut.op = 7;
    unsigned cycles = 0;
    for (; !dut.done && cycles < 64; ++cycles) tick();
    // Stalls can keep execute in the completion state.
    if ((tests & 63) == 0) tick();
    if (!dut.done || dut.result != want) {
        std::fprintf(stderr, "op %u (%08x,%08x) got %08x expected %08x in %u clocks, done=%u\n",
                     op, a, b, dut.result, want, cycles, dut.done);
        std::exit(1);
    }
    ++tests;
}

static void pair(uint32_t a, uint32_t b) {
    for (unsigned op = 0; op < 6; ++op) check(op, a, b);
}

int main() {
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559, "needs binary32");
    dut.reset = 1;
    tick();
    dut.reset = 0;
    dut.start = 1;
    dut.op = 3;
    dut.a = dut.b = 1;
    tick();
    const uint32_t edges[] = {
        0, 1, 2, 3, 7, 0x3fffff, 0x400000, 0x7ffffe, 0x7fffff,
        0x800000, 0x800001, 0xffffff, 0x1000000, 0x1000001, 0x1000003,
        0x33000000, 0x337fffff, 0x33800000, 0x33800001, 0x3eaaaaab,
        0x3effffff, 0x3f000000, 0x3f000001, 0x3f7fffff, 0x3f800000,
        0x3f800001, 0x3fffffff, 0x40000000, 0x40000001, 0x40400000,
        0x4effffff, 0x4f000000, 0x7f000000, 0x7f7fffff, 0x7f800000,
        0x7f800001, 0x7fbfffff, 0x7fc00001, 0x7fffffff
    };
    for (uint32_t a : edges)
        for (uint32_t b : edges)
            for (uint32_t k = 0; k < 4; ++k)
                pair(a | (k << 31), b | ((k >> 1) << 31));
    for (int i = 0; i < 200000; ++i) {
        uint32_t a = sample();
        uint32_t b = sample();
        pair(a, b);
        // Bias extra cases toward cancellation and subnormal inputs.
        check(1, a, a ^ (b & 0x7fffff));
        check(2, a, b & 0x807fffff);
        check(3, a & 0x807fffff, b);
    }
    dut.final();
    std::printf("C33 binary32 matched %u operations\n", tests);
}
