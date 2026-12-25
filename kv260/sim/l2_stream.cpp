// Check the L2 against a flat reference memory. Exercise the stream
// output between and during normal requests, including partial stores,
// write-through traffic, and several dirty ways competing for a set.
#include "Vkv260_l2.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <vector>

using Word = std::array<uint32_t, 4>;
constexpr unsigned stride = 1u << 15; // 8192 sets of four 16-byte words
constexpr unsigned banks = 10, span = 256;
constexpr unsigned count = stride * banks;

static void put(VlWide<4> &dst, const Word &src)
{
    for (unsigned i = 0; i < 4; ++i) dst[i] = src[i];
}

static void store(Word &dst, const VlWide<4> &src, unsigned mask)
{
    for (unsigned i = 0; i < 16; ++i) {
        uint32_t m = (mask >> i & 1) ? 255u << (8 * (i % 4)) : 0;
        dst[i / 4] = (dst[i / 4] & ~m) | (src[i / 4] & m);
    }
}

struct Test {
    Vkv260_l2 t;
    std::mt19937 rng;
    std::vector<Word> memory, reference;
    struct Burst { unsigned line, left; };
    struct Write { VlWide<4> data; unsigned mask; bool last; };
    struct Read { Word data; bool last; };
    std::deque<Burst> aw;
    std::deque<Write> w;
    std::deque<Read> r;
    std::deque<unsigned> b;
    unsigned cycles = 0, hits = 0, prefetches = 0, pending = count;

    void fail(const char *reason, unsigned line) const
    {
        std::fprintf(stderr, "%s at line %#x, clock %u\n", reason, line, cycles);
        std::exit(1);
    }

    explicit Test(unsigned seed) : rng(seed), memory(count)
    {
        for (Word &word : memory)
            for (auto &x : word) x = rng();
        reference = memory;
        t.reset = 1;
        t.m_axi_rvalid = 0;
        t.m_axi_rlast = 0;
        t.clk = t.app_cmd_en = t.app_wr_en = 0;
        t.app_cmd = t.app_line = t.app_mask = 0;
        t.ram_base = t.mapped = t.map_write = 0;
        t.wt_first = (banks - 1) * stride;
        t.wt_end = t.wt_first + span;
        t.m_axi_rresp = t.m_axi_bresp = 0;
        tick(0);
        t.reset = 0;
        while (!t.app_cmd_ready) tick(0);
    }

    void check(const char *what, const VlWide<4> &value, unsigned line)
    {
        for (unsigned i = 0; i < 4; ++i)
            if (value[i] != reference[line][i]) fail(what, line);
    }

    bool tick(unsigned probe)
    {
        if (++cycles > 8000000) fail("timeout", probe);
        t.stream_line = probe;
        t.stream_taken = 0;
        unsigned random = rng();
        t.m_axi_awready = (random & 3) != 0;
        t.m_axi_wready = (random & 12) != 0;
        t.m_axi_arready = (random & 48) != 0;
        t.m_axi_bvalid = !b.empty() && b.front() <= cycles;
        if (!t.m_axi_rvalid || t.m_axi_rready)
            t.m_axi_rvalid = !r.empty() && (random & 192);
        if (t.m_axi_rvalid) {
            put(t.m_axi_rdata, r.front().data);
            t.m_axi_rlast = r.front().last;
        }
        t.eval();
        if (!t.reset && t.stream_hit) {
            check("bad stream word", t.stream_data, probe);
            ++hits;
            t.stream_taken = 1;
            t.eval();
        }
        if (t.app_rd_valid) {
            if (pending == count) fail("extra response", probe);
            check("bad demand word", t.app_rdata, pending);
            pending = count;
        }
        if (t.m_axi_rvalid && t.m_axi_rready) r.pop_front();
        if (t.m_axi_bvalid && t.m_axi_bready) b.pop_front();
        if (t.m_axi_arvalid && t.m_axi_arready) {
            unsigned line = t.m_axi_araddr >> 4;
            unsigned n = t.m_axi_arlen + 1;
            if (line + n > count || (line & 255) + n > 256)
                fail("invalid burst", line);
            if (n == 16) ++prefetches;
            // Data may already be in flight when a store arrives.
            for (unsigned i = 0; i < n; ++i) r.push_back({memory[line + i], i + 1 == n});
        }
        if (t.m_axi_awvalid && t.m_axi_awready)
            aw.push_back({unsigned(t.m_axi_awaddr >> 4), unsigned(t.m_axi_awlen) + 1});
        if (t.m_axi_wvalid && t.m_axi_wready)
            w.push_back({t.m_axi_wdata, t.m_axi_wstrb, bool(t.m_axi_wlast)});
        if (!w.empty() && !aw.empty()) {
            Burst &a = aw.front();
            if (a.line >= count || w.front().last != (a.left == 1))
                fail("invalid write", a.line);
            store(memory[a.line++], w.front().data, w.front().mask);
            w.pop_front();
            if (!--a.left) {
                aw.pop_front();
                b.push_back(cycles + 1 + rng() % 16);
            }
        }
        bool accepted = t.app_cmd_en && t.app_cmd_ready;
        if (accepted) {
            if (t.app_wr_en) store(reference[t.app_line], t.app_wdata, ~t.app_mask);
            else pending = t.app_line;
        }
        t.clk = 1;
        t.eval();
        t.clk = 0;
        t.eval();
        return accepted;
    }

    void request(unsigned line, unsigned mask, unsigned probe)
    {
        t.app_cmd_en = 1;
        t.app_line = line;
        t.app_cmd = mask ? 0 : 1;
        t.app_wr_en = mask != 0;
        t.app_mask = (~mask) & 0xffff;
        for (int i = 0; i < 4; ++i) t.app_wdata[i] = rng();
        while (!tick(probe)) {}
        t.app_wr_en = t.app_cmd_en = 0;
        while (pending != count) tick(probe);
    }

    // Make all four ways dirty in two adjacent sets. A trained
    // read can return both missing halves without evicting any of
    // them. If the other half already hits, its DDR copy is stale.
    void dirty_stream(unsigned off, bool reverse, bool resident)
    {
        const unsigned group = 4 * stride + off;
        const unsigned quiet = count - 1;
        const unsigned wanted = reverse ? 4 : 0;
        std::array<unsigned, 8> dirty;
        for (unsigned half : {0u, 4u}) {
            for (unsigned i = 0; i < 4; ++i) {
                unsigned bank = i;
                if (i == 3 && resident && half != wanted) bank = 4;
                unsigned addr = bank * stride + off + half;
                dirty[half + i] = addr;
                request(addr, 0x8421, quiet);
            }
        }
        // Two reads of the preceding set train the direction detector.
        const unsigned prev = reverse ? group + 8 : group - 4;
        request(prev, 0, quiet);
        request(prev + 1, 0, quiet);
        const unsigned wb = t.writebacks;
        const unsigned misses = t.misses;
        request(group + wanted, 0, quiet);
        for (unsigned i = 0; i < 64; ++i) tick(quiet);
        if (t.misses != misses + 1 || t.writebacks != wb)
            fail("stream miss displaced a dirty line", group);
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned word = reverse ? 7 - i : i;
            tick(group + word);
            if (!t.stream_taken && (!resident || (word & 4) == wanted))
                fail("missing stream word after bypass", group + word);
        }
        // Verify that the previous ways remained hot, even the one
        // that shadowed a word in the DDR burst.
        for (unsigned addr : dirty)
            request(addr, 0, quiet);
        if (t.misses != misses + 1 || t.writebacks != wb)
            fail("missing dirty line after bypass", group);
    }

    void run()
    {
        dirty_stream(32, false, false);
        dirty_stream(64, true, false);
        dirty_stream(96, false, true);
        dirty_stream(128, true, true);
        for (unsigned pass = 0; pass < 600; ++pass) {
            unsigned src = (rng() % banks) * stride;
            unsigned dst = (rng() % banks) * stride;
            unsigned skew = rng() % 19;
            bool reverse = rng() & 1;
            for (unsigned i = 0; i < span; ++i) {
                unsigned off = reverse ? span - 1 - i : i;
                unsigned addr = src + off;
                if (pass % 4 == 0) {
                    request(addr, 1 + rng() % 65535, addr);
                } else {
                    // Sequential hits trigger read-ahead. Insert bursts of
                    // writes into and alongside areas about to be read.
                    tick(addr);
                    if (!t.stream_taken || !(rng() % 8)) request(addr, 0, addr);
                    unsigned n = pass % 4 == 2 ? 1 : rng() % 5;
                    for (unsigned j = 0; j < n; ++j) {
                        unsigned pos = (off + skew + j) % span;
                        unsigned target = dst + pos;
                        unsigned mask = rng() % 10 ? 65535 : 1 + rng() % 65535;
                        request(target, mask, rng() % 2 ? target : src + pos);
                    }
                }
            }
        }
        for (unsigned bank = 0; bank < banks; ++bank)
            for (unsigned i = 0; i < span; ++i)
                request(bank * stride + i, 0, bank * stride + i);
        for (unsigned i = 0; i < 80; ++i) tick(i);
        if (pending != count || !b.empty() || !w.empty() || !aw.empty() || !r.empty())
            fail("incomplete transaction", 0);
        if (!t.writebacks || !prefetches || hits < 1000 || t.errors)
            fail("missing coverage or AXI error", 0);
        std::printf("L2 passed %u requests, %u stream hits, %u prefetches, %u writebacks\n",
                    t.reads + t.writes, hits, prefetches, t.writebacks);
    }
};

int main(int argc, char **argv)
{
    Verilated::commandArgs(argc, argv);
    Test test(argc > 1 ? std::strtoul(argv[1], nullptr, 0) : 1);
    test.run();
}
