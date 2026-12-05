// The KV260 WikiReader fabric in Verilator, with the board's ARM side
// played by kv260/host/wrhost.c over the simulated AXI-Lite port and the PS
// DDR modelled behind the HP port.
//
// The fabric boots the real flash and card: the reset ROM, the MBR flash,
// Grifo, init.app and the application init.ini names. With reference
// frames the test waits for each one in the captured panel image, typing
// the query and tapping the result through the touch FIFO in between.
//
//   fabric-test [options] card.img output.pgm [keyboard.pgm [search.pgm [article.pgm]]]
//     --query TEXT       query typed on the reader keyboard (apple)
//     --result-row N     result row tapped after the search, 1-5 (2)
//     --clocks N         CPU clocks before giving up
//     --until TEXT       stop when the console shows TEXT
//     --ddr-latency N    AXI clocks from a read address to its data (240 ns:
//                        24 at 100 MHz, 34 on a 140 MHz CPU clock)
//     --type-after MARKER TEXT
//                        type TEXT and Enter on the serial console one
//                        second after the console shows MARKER
//     --taps-after MARKER "X,Y X,Y"
//                        tap the panel at each point, one a second, from one
//                        second after the console shows MARKER
//     --sd-profile       check the SD service counter and print read/write latency
//     --profile-at TEXT  print the cycle profile since the previous mark
//                        when the console shows TEXT
//     --until-frame REF  stop when the captured panel matches REF
//     --profile-every MS print the cycle profile of each MS of guest time
//   The step and profile options repeat, and each runs once. The run ends
//   with the clock of the panel's last change and the profile since the
//   last mark.
#include "Vkv260_wikireader.h"
#include "Vkv260_wikireader___024root.h"
#include "verilated.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "wrhost.h"
extern "C" bool touch_key_pos(char ch, int *x, int *y);

namespace {
#ifndef KV260_CLOCK_HZ
#define KV260_CLOCK_HZ 140000000
#endif
#ifndef KV260_SAME_CLOCK
#define KV260_SAME_CLOCK 0
#endif
constexpr unsigned clock_hz = KV260_CLOCK_HZ;
// Picoseconds per half period of the WikiReader clock and of the 100 MHz
// AXI clock. With KV260_SAME_CLOCK the fabric's AXI master runs on the
// WikiReader clock and the DDR model steps on its edges.
constexpr uint64_t cpu_half = 500'000'000'000ull / clock_hz;
constexpr uint64_t axi_half = KV260_SAME_CLOCK ? ~0ull / 4 : 5000;
// The DDR model's read latency, 240 ns, in AXI clocks.
constexpr unsigned default_latency = KV260_SAME_CLOCK ? (240 * (clock_hz / 1000) + 500'000) / 1'000'000 : 24;
constexpr uint64_t ram_physical = 0x0000'0008'7c00'0000ull;
using Pixels = std::array<uint8_t, WR_WIDTH * WR_HEIGHT>;

bool load_frame(const char *path, Pixels &pixels)
{
    FILE *file = std::fopen(path, "rb");
    if (!file)
        return false;
    unsigned w = 0, h = 0, max = 0;
    bool ok = std::fscanf(file, "P5 %u %u %u", &w, &h, &max) == 3 && w == WR_WIDTH &&
              h == WR_HEIGHT && max == 255 && std::fgetc(file) != EOF &&
              std::fread(pixels.data(), 1, pixels.size(), file) == pixels.size();
    std::fclose(file);
    return ok;
}

bool save_frame(const char *path, const Pixels &pixels)
{
    FILE *file = std::fopen(path, "wb");
    if (!file)
        return false;
    std::fprintf(file, "P5\n%u %u\n255\n", WR_WIDTH, WR_HEIGHT);
    bool ok = std::fwrite(pixels.data(), 1, pixels.size(), file) == pixels.size();
    return std::fclose(file) == 0 && ok;
}

// Each CPU clock is counted once: a retired instruction, the fetch port
// waiting on DDR, a data access waiting on DDR, one waiting on a peripheral
// or DMA, sleep, or other. The execute steps are the core's profile_step.
struct Profile {
    uint64_t cycles = 0, paired = 0, retired = 0, spi = 0, fetch_wait = 0, data_wait = 0;
    uint64_t local_wait = 0, sleeping = 0, ddr_reads = 0, ddr_writes = 0, sd_blocks = 0;
    uint64_t l2_misses = 0, l2_writebacks = 0, l2_reads = 0, l2_writes = 0;
    std::array<uint64_t, 16> steps{};

    void count(unsigned activity, bool retire, unsigned step)
    {
        ++cycles;
        ++steps[step & 15];
        spi += (activity & 16) != 0;
        if (retire)
            ++retired;
        else if (activity & 1)
            ++fetch_wait;
        else if (activity & 2)
            ++data_wait;
        else if (activity & 4)
            ++local_wait;
        else if (activity & 8)
            ++sleeping;
    }

    uint64_t other() const { return cycles - retired - fetch_wait - data_wait - local_wait - sleeping; }

    void report(const char *phase, const Profile &start) const
    {
        uint64_t n = cycles - start.cycles;
        auto pct = [n](uint64_t v) { return n ? 100.0 * double(v) / double(n) : 0.0; };
        std::printf("\n[profile %s: %.1f ms, %llu cycles; retired %.1f%%, ddr_fetch_wait %.1f%%, "
                    "ddr_data_wait %.1f%%, local_wait %.1f%%, sleep %.1f%%, other %.1f%%; "
                    "sd_spi_active %.1f%%; %llu DDR reads, %llu writes, %llu SD blocks; "
                    "L2 %llu reads, %llu writes, %llu misses, %llu writebacks]\n",
                    phase, double(n) / (clock_hz / 1000), (unsigned long long)n,
                    pct(retired - start.retired), pct(fetch_wait - start.fetch_wait),
                    pct(data_wait - start.data_wait), pct(local_wait - start.local_wait),
                    pct(sleeping - start.sleeping), pct(other() - start.other()), pct(spi - start.spi),
                    (unsigned long long)(ddr_reads - start.ddr_reads),
                    (unsigned long long)(ddr_writes - start.ddr_writes),
                    (unsigned long long)(sd_blocks - start.sd_blocks),
                    (unsigned long long)(l2_reads - start.l2_reads),
                    (unsigned long long)(l2_writes - start.l2_writes),
                    (unsigned long long)(l2_misses - start.l2_misses),
                    (unsigned long long)(l2_writebacks - start.l2_writebacks));
        std::printf("[retired words %s: %llu, including %llu paired prefixes]\n", phase,
                    (unsigned long long)(retired - start.retired + paired - start.paired),
                    (unsigned long long)(paired - start.paired));
        static const char *const names[] = {"run", "stack", "jump", "mul_shift", "sequence", "memory",
                                            "port_busy", "redirect_wait", "after_load", "after_redirect",
                                            "starved", "asleep"};
        std::printf("[execute %s:", phase);
        for (unsigned i = 0; i < 12; ++i)
            std::printf(" %s %.1f%%", names[i], pct(steps[i] - start.steps[i]));
        std::printf("]\n");
        std::fflush(stdout);
    }
};

struct Sim {
    Vkv260_wikireader top;
    uint64_t now = 0, next_cpu = cpu_half, next_axi = axi_half;
    uint64_t cpu_clocks = 0;
    std::vector<uint8_t> ram = std::vector<uint8_t>(WR_RAM_SIZE);
    unsigned latency = default_latency;
    uint64_t axi_clocks = 0;
    struct Read { uint64_t due; uint64_t addr; unsigned beats; };
    std::deque<Read> reads;
    std::deque<uint64_t> write_addr;
    unsigned write_beat = 0;
    struct WriteData { std::array<uint32_t, 4> data; uint32_t strb; bool last; };
    std::deque<WriteData> write_data;
    std::deque<uint64_t> responses;
    unsigned ddr_reads = 0, ddr_writes = 0;
    Profile profile;
    bool check_sd_timing = false;
    bool sd_active = false;
    uint64_t sd_start = 0, sd_elapsed = 0;
    std::string console;
    uint32_t last_pc = 0;

    explicit Sim(VerilatedContext *context) : top(context) {}

    uint8_t *guest(uint64_t addr, unsigned bytes)
    {
        if (addr < ram_physical || addr + bytes > ram_physical + WR_RAM_SIZE || (addr & 15)) {
            std::fprintf(stderr, "AXI access outside guest RAM: %llx\n", (unsigned long long)addr);
            std::exit(1);
        }
        return &ram[addr - ram_physical];
    }

    // The HP port's slave side. Transfers are taken from the signals
    // before a rising AXI edge, and the slave's outputs for the next
    // cycle are set after it.
    void axi_before_edge()
    {
        auto &t = top;
        if (t.m_axi_awvalid && t.m_axi_awready) {
            write_addr.push_back(t.m_axi_awaddr);
            ++ddr_writes;
            ++profile.ddr_writes;
        }
        if (t.m_axi_wvalid && t.m_axi_wready) {
            WriteData d;
            for (unsigned i = 0; i < 4; ++i)
                d.data[i] = t.m_axi_wdata[i];
            d.strb = t.m_axi_wstrb;
            d.last = t.m_axi_wlast;
            write_data.push_back(d);
        }
        if (t.m_axi_arvalid && t.m_axi_arready) {
            reads.push_back({axi_clocks + latency, uint64_t(t.m_axi_araddr), unsigned(t.m_axi_arlen) + 1});
            ++ddr_reads;
            ++profile.ddr_reads;
        }
        if (t.m_axi_bvalid && t.m_axi_bready)
            responses.pop_front();
        if (t.m_axi_rvalid && t.m_axi_rready) {
            Read &r = reads.front();
            r.addr += 16;
            // The beats of a burst follow each other.
            r.due = axi_clocks + 1;
            if (--r.beats == 0)
                reads.pop_front();
        }
    }

    void axi_after_edge()
    {
        auto &t = top;
        ++axi_clocks;
        while (!write_addr.empty() && !write_data.empty()) {
            uint8_t *p = guest(write_addr.front() + 16 * write_beat, 16);
            const auto &d = write_data.front();
            for (unsigned i = 0; i < 16; ++i)
                if (d.strb & (1u << i))
                    p[i] = uint8_t(d.data[i / 4] >> (8 * (i % 4)));
            ++write_beat;
            if (d.last) {
                responses.push_back(axi_clocks + 4);
                write_addr.pop_front();
                write_beat = 0;
            }
            write_data.pop_front();
        }
        // Ready signals stall now and then.
        t.m_axi_awready = axi_clocks % 7 != 3;
        t.m_axi_wready = axi_clocks % 5 != 1;
        t.m_axi_arready = axi_clocks % 3 != 0;
        t.m_axi_bvalid = !responses.empty() && responses.front() <= axi_clocks;
        t.m_axi_bresp = 0;
        t.m_axi_rvalid = !reads.empty() && reads.front().due <= axi_clocks;
        t.m_axi_rresp = 0;
        t.m_axi_rlast = !reads.empty() && reads.front().beats == 1;
        if (t.m_axi_rvalid) {
            const uint8_t *p = guest(reads.front().addr, 16);
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t v;
                std::memcpy(&v, p + 4 * i, 4);
                t.m_axi_rdata[i] = v;
            }
        }
    }

    // One step to the next clock edge of either domain.
    void step()
    {
        if (next_axi <= next_cpu) {
            now = next_axi;
            next_axi += axi_half;
            bool rising = !top.axi_clk;
            if (rising)
                axi_before_edge();
            top.axi_clk = !top.axi_clk;
            top.eval();
            if (rising) {
                axi_after_edge();
                top.eval();
            }
        } else {
            now = next_cpu;
            next_cpu += cpu_half;
            bool rising = !top.clk;
            unsigned activity = 0, step = 0;
            if (rising) {
                activity = top.rootp->kv260_wikireader__DOT__profile_activity;
                step = top.rootp->kv260_wikireader__DOT__soc__DOT__soc__DOT__core__DOT__profile_step;
            }
            if (KV260_SAME_CLOCK && rising)
                axi_before_edge();
            top.clk = !top.clk;
            top.eval();
            if (KV260_SAME_CLOCK && rising) {
                axi_after_edge();
                top.eval();
            }
            if (top.clk) {
                ++cpu_clocks;
                if (check_sd_timing) {
                    bool requested = top.rootp->kv260_wikireader__DOT__card__DOT__request;
                    if (requested && !sd_active)
                        sd_start = cpu_clocks;
                    if (!requested && sd_active)
                        sd_elapsed = cpu_clocks - sd_start;
                    sd_active = requested;
                }
                if (top.retire_valid)
                    last_pc = top.retire_pc;
                profile.paired += top.rootp->kv260_wikireader__DOT__soc__DOT__soc__DOT__core__DOT__retire_pair;
                profile.count(activity, top.retire_valid, step);
            }
        }
    }

    void cpu_clock()
    {
        uint64_t target = cpu_clocks + 1;
        while (cpu_clocks < target)
            step();
    }

    // AXI-Lite transactions, one at a time, driven between CPU edges.
    uint32_t lite_read(uint32_t offset)
    {
        top.s_axi_araddr = offset;
        top.s_axi_arvalid = 1;
        top.s_axi_rready = 1;
        for (unsigned i = 0; i < 64; ++i) {
            bool accepted = top.s_axi_arready;
            cpu_clock();
            if (accepted)
                top.s_axi_arvalid = 0;
            if (top.s_axi_rvalid) {
                uint32_t v = top.s_axi_rdata;
                if (check_sd_timing && offset == WR_SD_LAST_CYCLES &&
                    v != std::min<uint64_t>(UINT32_MAX, sd_elapsed)) {
                    std::fprintf(stderr, "SD service counter %u, observed %llu clocks\n",
                                 v, (unsigned long long)sd_elapsed);
                    std::exit(1);
                }
                cpu_clock();
                top.s_axi_rready = 0;
                return v;
            }
        }
        std::fprintf(stderr, "AXI-Lite read %04x timed out\n", offset);
        std::exit(1);
    }

    void lite_write(uint32_t offset, uint32_t value)
    {
        top.s_axi_awaddr = offset;
        top.s_axi_awvalid = 1;
        top.s_axi_wdata = value;
        top.s_axi_wstrb = 15;
        top.s_axi_wvalid = 1;
        top.s_axi_bready = 1;
        for (unsigned i = 0; i < 64; ++i) {
            bool aw = top.s_axi_awready, w = top.s_axi_wready;
            cpu_clock();
            if (aw)
                top.s_axi_awvalid = 0;
            if (w)
                top.s_axi_wvalid = 0;
            if (top.s_axi_bvalid) {
                cpu_clock();
                top.s_axi_bready = 0;
                return;
            }
        }
        std::fprintf(stderr, "AXI-Lite write %04x timed out\n", offset);
        std::exit(1);
    }

    // The captured panel image read straight from the fabric's memory.
    void image(Pixels &pixels)
    {
        const auto &mem = top.rootp->kv260_wikireader__DOT__image;
        uint32_t words[WR_IMAGE_WORDS];
        for (unsigned i = 0; i < WR_IMAGE_WORDS; ++i)
            words[i] = mem[i];
        wrhost_image_grey(words, pixels.data());
    }
};

uint32_t ops_read(void *ctx, uint32_t offset) { return static_cast<Sim *>(ctx)->lite_read(offset); }
void ops_write(void *ctx, uint32_t offset, uint32_t value) { static_cast<Sim *>(ctx)->lite_write(offset, value); }
const wrhost_ops sim_ops = {ops_read, ops_write};

struct Tap { unsigned x, y; };

// A console input or a run of taps, started a second after its marker.
struct Step {
    std::string marker, text;
    std::vector<Tap> taps;
    size_t from = 0;
    bool done = false;
};

bool parse_taps(const char *list, std::vector<Tap> &taps)
{
    unsigned x, y;
    int used;
    while (std::sscanf(list, " %u,%u%n", &x, &y, &used) == 2) {
        if (x >= WR_WIDTH || y >= WR_HEIGHT)
            return false;
        taps.push_back({x, y});
        list += used;
    }
    while (*list == ' ')
        ++list;
    return *list == 0 && !taps.empty();
}
} // namespace

int main(int argc, char **argv)
{
    const char *query = "apple", *until = nullptr;
    unsigned result_row = 2, latency = default_latency;
    uint64_t limit = 0;
    std::vector<Step> steps;
    struct Mark { std::string text; size_t from = 0; bool done = false; };
    std::vector<Mark> marks;
    const char *until_frame = nullptr;
    unsigned profile_every = 0;
    bool profile_sd = false;
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        std::string option = argv[1];
        if (option == "--sd-profile") {
            profile_sd = true;
            --argc;
            ++argv;
            continue;
        }
        if ((option == "--type-after" || option == "--taps-after") && argc > 3) {
            Step step;
            step.marker = argv[2];
            if (option == "--type-after")
                step.text = std::string(argv[3]) + "\n";
            else if (!parse_taps(argv[3], step.taps)) {
                std::fprintf(stderr, "Bad tap list \"%s\"\n", argv[3]);
                return 2;
            }
            steps.push_back(step);
            argc -= 3;
            argv += 3;
            continue;
        }
        if (option == "--query")
            query = argv[2];
        else if (option == "--profile-at")
            marks.push_back({argv[2]});
        else if (option == "--until-frame")
            until_frame = argv[2];
        else if (option == "--profile-every")
            profile_every = unsigned(std::strtoul(argv[2], nullptr, 10));
        else if (option == "--result-row")
            result_row = unsigned(std::strtoul(argv[2], nullptr, 10));
        else if (option == "--clocks")
            limit = std::strtoull(argv[2], nullptr, 10);
        else if (option == "--until")
            until = argv[2];
        else if (option == "--ddr-latency")
            latency = unsigned(std::strtoul(argv[2], nullptr, 10));
        else
            break;
        argc -= 2;
        argv += 2;
    }
    if (argc < 3 || argc > 6 || result_row < 1 || result_row > 5) {
        std::fputs("usage: fabric-test [--query TEXT] [--result-row N] [--clocks N] [--until TEXT] "
                   "[--sd-profile] [--ddr-latency N] [--type-after MARKER TEXT] [--taps-after MARKER \"X,Y ...\"] "
                   "[--profile-at TEXT] [--until-frame REF] [--profile-every MS] "
                   "card.img output.pgm [keyboard.pgm [search.pgm [article.pgm]]]\n", stderr);
        return 2;
    }
    std::array<Pixels, 3> expected;
    unsigned stages = unsigned(argc - 3);
    for (unsigned i = 0; i < stages; ++i)
        if (!load_frame(argv[3 + i], expected[i])) {
            std::fprintf(stderr, "%s: expected a 240x208 binary PGM\n", argv[3 + i]);
            return 2;
        }
    Pixels final_frame{};
    if (until_frame && !load_frame(until_frame, final_frame)) {
        std::fprintf(stderr, "%s: expected a 240x208 binary PGM\n", until_frame);
        return 2;
    }
    std::vector<Tap> taps;
    for (const char *ch = query; *ch; ++ch) {
        int x, y;
        if (!touch_key_pos(*ch, &x, &y)) {
            std::fprintf(stderr, "The reader keyboard can't type 0x%02x\n", unsigned(uint8_t(*ch)));
            return 2;
        }
        taps.push_back({unsigned(x), unsigned(y)});
    }
    if (!limit)
        limit = stages ? 700'000'000ull : 300'000'000ull;

    VerilatedContext context;
    Sim sim(&context);
    sim.latency = latency;
    wrhost host;
    wrhost_init(&host, &sim_ops, &sim);
    if (!wrhost_open_card(&host, argv[1], WR_CARD_VOLATILE))
        return 2;

    auto &t = sim.top;
    t.resetn = 0;
    t.axi_resetn = 0;
    for (unsigned i = 0; i < 16; ++i)
        sim.cpu_clock();
    t.resetn = 1;
    t.axi_resetn = 1;
    for (unsigned i = 0; i < 16; ++i)
        sim.cpu_clock();
    if (!wrhost_present(&host)) {
        std::fputs("The fabric's ID register doesn't read WRKV\n", stderr);
        return 1;
    }
    sim.check_sd_timing = profile_sd;
    if (profile_sd && !wrhost_enable_sd_timing(&host))
        return 1;
    wrhost_start(&host, ram_physical, true);

    Pixels image{}, last{};
    unsigned stage = 0;
    uint64_t stage_clock[3] = {0, 0, 0};
    // Touch events: press and release for each key, then the result.
    struct Event { uint64_t at; unsigned x, y; bool down; };
    std::deque<Event> events;
    constexpr uint64_t spacing = clock_hz / 20;
    uint64_t tapped_clock = 0;
    int result = 1;
    size_t until_from = 0;
    std::string typing;
    uint64_t typing_at = 0, last_change = 0, next_ms = 0;
    uint64_t next_slice = uint64_t(profile_every) * (clock_hz / 1000);
    Profile mark_profile, slice_profile;
    while (sim.cpu_clocks < limit) {
        sim.cpu_clock();
        if (t.irq) {
            uint32_t status = wrhost_status(&host);
            if (status & WR_STATUS_SD)
                wrhost_service_sd(&host);
            if (status & WR_STATUS_CONSOLE) {
                for (int c; (c = wrhost_console_read(&host)) >= 0;) {
                    sim.console += char(c);
                    std::fputc(c, stdout);
                    if (c == '\n')
                        std::fflush(stdout);
                }
            }
        }
        if (!events.empty() && sim.cpu_clocks >= events.front().at) {
            const Event &e = events.front();
            if (wrhost_touch(&host, e.x, e.y, e.down))
                events.pop_front();
        }
        if (until && sim.console.size() > until_from) {
            if (sim.console.find(until, until_from > std::strlen(until) ? until_from - std::strlen(until) : 0) != std::string::npos) {
                std::printf("\nConsole showed \"%s\" after %llu clocks\n", until, (unsigned long long)sim.cpu_clocks);
                result = 0;
                break;
            }
            until_from = sim.console.size();
        }
        // AXI-Lite accesses advance the clock by several cycles at a time,
        // so each check runs at the first clock past its deadline.
        if (sim.cpu_clocks < next_ms)
            continue;
        next_ms = (sim.cpu_clocks / (clock_hz / 1000) + 1) * (clock_hz / 1000);
        if (profile_every && sim.cpu_clocks >= next_slice) {
            next_slice += uint64_t(profile_every) * (clock_hz / 1000);
            char name[32];
            std::snprintf(name, sizeof name, "to %.0f ms", double(sim.cpu_clocks) / (clock_hz / 1000));
            sim.profile.sd_blocks = host.fills;
            sim.profile.l2_misses = sim.top.rootp->kv260_wikireader__DOT__l2_misses;
            sim.profile.l2_writebacks = sim.top.rootp->kv260_wikireader__DOT__l2_writebacks;
            sim.profile.l2_reads = sim.top.rootp->kv260_wikireader__DOT__l2_reads;
            sim.profile.l2_writes = sim.top.rootp->kv260_wikireader__DOT__l2_writes;
            sim.profile.report(name, slice_profile);
            slice_profile = sim.profile;
        }
        for (Mark &mark : marks) {
            if (mark.done)
                continue;
            if (sim.console.find(mark.text, mark.from) == std::string::npos) {
                mark.from = sim.console.size() > mark.text.size() ? sim.console.size() - mark.text.size() : 0;
                continue;
            }
            mark.done = true;
            sim.profile.sd_blocks = host.fills;
            sim.profile.l2_misses = sim.top.rootp->kv260_wikireader__DOT__l2_misses;
            sim.profile.l2_writebacks = sim.top.rootp->kv260_wikireader__DOT__l2_writebacks;
            sim.profile.l2_reads = sim.top.rootp->kv260_wikireader__DOT__l2_reads;
            sim.profile.l2_writes = sim.top.rootp->kv260_wikireader__DOT__l2_writes;
            sim.profile.report(mark.text.c_str(), mark_profile);
            mark_profile = sim.profile;
        }
        for (Step &step : steps) {
            if (step.done)
                continue;
            if (sim.console.find(step.marker, step.from) == std::string::npos) {
                step.from = sim.console.size() > step.marker.size() ? sim.console.size() - step.marker.size() : 0;
                continue;
            }
            step.done = true;
            uint64_t at = sim.cpu_clocks + clock_hz;
            if (!step.text.empty()) {
                typing += step.text;
                typing_at = std::max(typing_at, at);
            }
            for (const Tap &tap : step.taps) {
                events.push_back({at, tap.x, tap.y, true});
                events.push_back({at + clock_hz / 10, tap.x, tap.y, false});
                at += clock_hz;
            }
        }
        // The guest's UART overruns on back-to-back characters at 57600 baud,
        // so typed characters are spaced 3.3 ms apart, the gap of the
        // emulator's X11 runner.
        if (!typing.empty() && sim.cpu_clocks >= typing_at && wrhost_console_write(&host, uint8_t(typing[0]))) {
            typing.erase(0, 1);
            typing_at = sim.cpu_clocks + clock_hz / 300;
        }
        if (wrhost_status(&host) & WR_STATUS_FAULT) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", sim.last_pc);
            break;
        }
        sim.image(image);
        if (image != last) {
            last = image;
            last_change = sim.cpu_clocks;
        }
        if (until_frame && image == final_frame) {
            std::printf("\nThe panel matched %s after %llu clocks, %.1f ms\n", until_frame,
                        (unsigned long long)sim.cpu_clocks, double(sim.cpu_clocks) / (clock_hz / 1000));
            result = 0;
            break;
        }
        if (stage >= stages)
            continue;
        if (image != expected[stage])
            continue;
        // The register path must show the same image.
        uint32_t words[WR_IMAGE_WORDS];
        Pixels through_axi;
        wrhost_image(&host, words);
        wrhost_image_grey(words, through_axi.data());
        if (through_axi != image) {
            std::fputs("The image read over AXI-Lite differs from the capture memory\n", stderr);
            break;
        }
        stage_clock[stage] = sim.cpu_clocks;
        static const char *names[3] = {"keyboard", "search results", "article"};
        uint64_t from = stage == 0 ? 0 : tapped_clock;
        if (stage == 1)
            std::printf("\n[%s match]\n", names[stage]);
        else
            std::printf("\n[%s matches at %llu clocks, %.1f ms after %s; %u DDR reads, %u writes, %llu SD fills]\n",
                        names[stage], (unsigned long long)sim.cpu_clocks,
                        double(sim.cpu_clocks - from) / (clock_hz / 1000),
                        stage == 0 ? "start" : "the tap",
                        sim.ddr_reads, sim.ddr_writes, (unsigned long long)host.fills);
        ++stage;
        if (stage == stages) {
            result = 0;
            break;
        }
        if (stage == 1) {
            uint64_t at = sim.cpu_clocks + spacing;
            for (const Tap &tap : taps) {
                events.push_back({at, tap.x, tap.y, true});
                events.push_back({at + spacing, tap.x, tap.y, false});
                at += 2 * spacing;
            }
        } else if (stage == 2) {
            uint64_t at = sim.cpu_clocks + spacing;
            unsigned y = 23 + 19 * result_row;
            events.push_back({at, 30, y, true});
            events.push_back({at + spacing, 30, y, false});
            tapped_clock = at;
        }
    }
    if (result && sim.cpu_clocks >= limit)
        std::fprintf(stderr, "Timed out at PC %08x after %llu clocks, stage %u, %llu SD fills\n",
                     sim.last_pc, (unsigned long long)sim.cpu_clocks, stage, (unsigned long long)host.fills);
    if (!save_frame(argv[2], last))
        result = 1;
    sim.profile.sd_blocks = host.fills;
            sim.profile.l2_misses = sim.top.rootp->kv260_wikireader__DOT__l2_misses;
            sim.profile.l2_writebacks = sim.top.rootp->kv260_wikireader__DOT__l2_writebacks;
            sim.profile.l2_reads = sim.top.rootp->kv260_wikireader__DOT__l2_reads;
            sim.profile.l2_writes = sim.top.rootp->kv260_wikireader__DOT__l2_writes;
    sim.profile.report("end", mark_profile);
    std::printf("The panel last changed after %llu clocks, %.1f ms\n", (unsigned long long)last_change,
                double(last_change) / (clock_hz / 1000));
    std::printf("AXI errors %u, SD blocks queued %u, written %u\n", sim.lite_read(WR_AXI_ERRORS),
                sim.lite_read(WR_SD_READS), sim.lite_read(WR_SD_WRITES));
    wrhost_report_sd_timing(&host);
    wrhost_close_card(&host);
    sim.top.final();
    return result;
}
