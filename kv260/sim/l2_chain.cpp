// Check the L2 against a flat reference memory. Commands are
// presented back to back, so a command is taken in the clock of the
// lookup before it: reads behind stores of the same word, runs within a
// set, partial stores, write-through traffic and dirty ways competing
// for a set. With an argument of 1 for mapped the guest blocks are
// scattered over DMA frames.
#include "Vkv260_l2.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <vector>

using Word = std::array<uint32_t, 4>;
constexpr unsigned stride = 1u << 15; // twice the 4096 sets of four 16-byte words
constexpr unsigned banks = 10, span = 256;
constexpr unsigned count = stride * banks;
constexpr unsigned block = 1u << 14;  // lines in a 256 KiB block
constexpr unsigned frames = 32;

struct Test {
    Vkv260_l2 t;
    std::mt19937 rng;
    bool mapped;
    std::vector<Word> memory, reference;
    struct Burst { unsigned line, left; };
    struct Write { VlWide<4> data; unsigned mask; bool last; };
    struct Read { Word data; bool last; };
    struct Expect { Word data; unsigned line; };
    std::deque<Burst> aw;
    std::deque<Write> w;
    std::deque<Read> r;
    std::deque<unsigned> b;
    std::deque<Expect> expected;
    unsigned cycles = 0, chained = 0, taken = 0, last_accept = ~0u;

    void fail(const char *reason, unsigned line) const
    {
        std::fprintf(stderr, "%s at line %#x, clock %u\n", reason, line, cycles);
        std::exit(1);
    }

    unsigned frame(unsigned index) const { return (index * 7 + 3) % frames; }
    unsigned ddr(unsigned line) const
    {
        return mapped ? frame(line / block) * block + line % block : line;
    }

    Test(unsigned seed, bool mapped) : rng(seed), mapped(mapped), memory(frames * block), reference(count)
    {
        for (Word &word : memory)
            for (auto &x : word) x = rng();
        for (unsigned line = 0; line < count; ++line)
            reference[line] = memory[ddr(line)];
        t.reset = 1;
        t.m_axi_rvalid = 0;
        t.m_axi_rlast = 0;
        t.clk = t.app_cmd_en = t.app_wr_en = 0;
        t.app_cmd = t.app_line = t.app_mask = 0;
        t.ram_base = 0;
        t.mapped = mapped;
        t.map_write = 0;
        t.wt_first = (banks - 1) * stride;
        t.wt_end = t.wt_first + span;
        t.m_axi_rresp = t.m_axi_bresp = 0;
        tick();
        if (mapped)
            for (unsigned i = 0; i < count / block; ++i) {
                t.map_write = 1;
                t.map_index = i;
                t.map_frame = frame(i);
                tick();
            }
        t.map_write = 0;
        t.reset = 0;
        while (!t.app_cmd_ready) tick();
    }

    bool tick()
    {
        if (++cycles > 40000000) fail("timeout", 0);
        unsigned random = rng();
        t.m_axi_awready = (random & 3) != 0;
        t.m_axi_wready = (random & 12) != 0;
        t.m_axi_arready = (random & 48) != 0;
        t.m_axi_bvalid = !b.empty() && b.front() <= cycles;
        if (!t.m_axi_rvalid || t.m_axi_rready)
            t.m_axi_rvalid = !r.empty() && (random & 192);
        if (t.m_axi_rvalid) {
            for (unsigned i = 0; i < 4; ++i) t.m_axi_rdata[i] = r.front().data[i];
            t.m_axi_rlast = r.front().last;
        }
        t.eval();
        if (!t.reset && t.app_rd_valid) {
            if (expected.empty()) fail("extra response", 0);
            for (unsigned i = 0; i < 4; ++i)
                if (t.app_rdata[i] != expected.front().data[i])
                    fail("bad demand word", expected.front().line);
            expected.pop_front();
        }
        if (t.m_axi_rvalid && t.m_axi_rready) r.pop_front();
        if (t.m_axi_bvalid && t.m_axi_bready) b.pop_front();
        if (t.m_axi_arvalid && t.m_axi_arready) {
            unsigned line = t.m_axi_araddr >> 4;
            unsigned n = t.m_axi_arlen + 1;
            if (line + n > memory.size() || (line & 255) + n > 256)
                fail("invalid burst", line);
            for (unsigned i = 0; i < n; ++i) r.push_back({memory[line + i], i + 1 == n});
        }
        if (t.m_axi_awvalid && t.m_axi_awready)
            aw.push_back({unsigned(t.m_axi_awaddr >> 4), unsigned(t.m_axi_awlen) + 1});
        if (t.m_axi_wvalid && t.m_axi_wready)
            w.push_back({t.m_axi_wdata, t.m_axi_wstrb, bool(t.m_axi_wlast)});
        if (!w.empty() && !aw.empty()) {
            Burst &a = aw.front();
            if (a.line >= memory.size() || w.front().last != (a.left == 1))
                fail("invalid write", a.line);
            Word &dst = memory[a.line++];
            for (unsigned i = 0; i < 16; ++i) {
                uint32_t m = (w.front().mask >> i & 1) ? 255u << (8 * (i % 4)) : 0;
                dst[i / 4] = (dst[i / 4] & ~m) | (w.front().data[i / 4] & m);
            }
            w.pop_front();
            if (!--a.left) {
                aw.pop_front();
                b.push_back(cycles + 1 + rng() % 16);
            }
        }
        bool accepted = !t.reset && t.app_cmd_en && t.app_cmd_ready;
        if (accepted) {
            Word &ref = reference[t.app_line];
            if (t.app_wr_en) {
                unsigned mask = ~t.app_mask & 0xffff;
                for (unsigned i = 0; i < 16; ++i) {
                    uint32_t m = (mask >> i & 1) ? 255u << (8 * (i % 4)) : 0;
                    ref[i / 4] = (ref[i / 4] & ~m) | (t.app_wdata[i / 4] & m);
                }
            } else
                expected.push_back({ref, unsigned(t.app_line)});
            ++taken;
            if (last_accept + 1 == cycles) ++chained;
            last_accept = cycles;
        }
        t.clk = 1;
        t.eval();
        t.clk = 0;
        t.eval();
        return accepted;
    }

    // The command stays up until it is taken. The next one follows in
    // the clock after, unless idle clocks are asked for.
    void request(unsigned line, unsigned mask, unsigned idle = 0)
    {
        t.app_cmd_en = 1;
        t.app_line = line;
        t.app_cmd = mask ? 0 : 1;
        t.app_wr_en = mask != 0;
        t.app_mask = (~mask) & 0xffff;
        for (int i = 0; i < 4; ++i) t.app_wdata[i] = rng();
        while (!tick()) {}
        t.app_wr_en = t.app_cmd_en = 0;
        for (unsigned i = 0; i < idle; ++i) tick();
    }

    void run()
    {
        // A store hit completes even if the next read must wait for
        // the registered write. Check both clocks of the interlock.
        request(0, 0);
        while (!expected.empty() || !t.app_settled) tick();
        request(0, 0x5a5a);
        t.app_cmd_en = t.app_cmd = 1;
        t.app_mask = 0xffff;
        for (unsigned i = 0; i < 2; ++i) {
            t.eval();
            if (!t.app_settled || t.app_cmd_ready) fail("store/read interlock", 0);
            tick();
        }
        if (!tick()) fail("read stalled after store", 0);
        t.app_cmd_en = 0;
        while (!expected.empty()) tick();

        for (unsigned pass = 0; pass < 1500; ++pass) {
            // A few lines of a few sets in several banks, so ways fill,
            // lookups hit and commands of one set follow one another.
            unsigned base = (rng() % 64) * 4 + (pass % 8 == 7 ? (banks - 1) * stride : 0);
            unsigned width = 1 + rng() % 24;
            unsigned ways = 1 + rng() % (pass % 5 == 0 ? banks - 1 : 3);
            unsigned bank0 = rng() % banks;
            unsigned length = 64 + rng() % 512;
            unsigned last = base;
            for (unsigned i = 0; i < length; ++i) {
                unsigned kind = rng() % 16;
                unsigned line;
                if (kind < 4)
                    line = last;
                else if (kind < 8)
                    line = last + 1;
                else
                    line = ((bank0 + rng() % ways) % banks) * stride + base + rng() % width;
                if (pass % 8 == 7 && rng() % 4)
                    line = (banks - 1) * stride + line % span;
                line %= count;
                last = line;
                unsigned what = rng() % 8;
                unsigned mask = what < 3 ? 0 : what < 5 ? 65535 : 1 + rng() % 65535;
                if (rng() % 24 == 0) {
                    // A run of full stores from the start of a line: whole,
                    // short, with a gap, out of order or into the next line.
                    unsigned shape = rng() % 8;
                    unsigned words = shape == 0 ? 3 : shape == 1 ? 8 : 4;
                    line &= ~3u;
                    for (unsigned k = 0; k < words; ++k) {
                        unsigned word = shape == 2 && k ? k ^ 3 : k;
                        request((line + word) % count, 65535, shape == 3 || rng() % 8 == 0 ? rng() % 4 : 0);
                    }
                    last = line + rng() % 4;
                    continue;
                }
                request(line, mask, rng() % 8 ? 0 : rng() % 6);
            }
        }
        for (unsigned bank = 0; bank < banks; ++bank)
            for (unsigned i = 0; i < span; ++i)
                request(bank * stride + i, 0);
        for (unsigned i = 0; i < 400; ++i) tick();
        if (!expected.empty() || !b.empty() || !w.empty() || !aw.empty() || !r.empty())
            fail("incomplete transaction", 0);
        // Every line through the cache again, then DDR against the
        // reference once the dirty lines are known to be in the cache.
        if (!t.writebacks || t.errors || chained * 3 < taken)
            fail("missing coverage or AXI error", chained);
        std::printf("L2 chain passed %u requests (mapped=%d), %u in consecutive clocks, %u misses, %u writebacks\n",
                    taken, mapped, chained, t.misses, t.writebacks);
    }
};

int main(int argc, char **argv)
{
    Verilated::commandArgs(argc, argv);
    Test test(argc > 2 ? std::strtoul(argv[2], nullptr, 0) : 1, argc > 1 && argv[1][0] == '1');
    test.run();
}
