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
//     --ddr-latency N    AXI clocks from a read address to its data (24)
//     --type-after MARKER TEXT
//                        type TEXT and Enter on the serial console one
//                        second after the console shows MARKER
//     --taps-after MARKER "X,Y X,Y"
//                        tap the panel at each point, one a second, from one
//                        second after the console shows MARKER
//   The two step options repeat, and each step runs once.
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
constexpr unsigned clock_hz = 60'000'000;
// Picoseconds per half period: the CPU at 60 MHz, the AXI side at 100 MHz.
constexpr uint64_t cpu_half = 8333, axi_half = 5000;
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

struct Sim {
    Vkv260_wikireader top;
    uint64_t now = 0, next_cpu = cpu_half, next_axi = axi_half;
    uint64_t cpu_clocks = 0;
    std::vector<uint8_t> ram = std::vector<uint8_t>(WR_RAM_SIZE);
    unsigned latency = 24;
    uint64_t axi_clocks = 0;
    struct Read { uint64_t due; uint64_t addr; };
    std::deque<Read> reads;
    std::deque<uint64_t> write_addr;
    struct WriteData { std::array<uint32_t, 4> data; uint32_t strb; };
    std::deque<WriteData> write_data;
    std::deque<uint64_t> responses;
    unsigned ddr_reads = 0, ddr_writes = 0;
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
        if (t.m_axi_awvalid && t.m_axi_awready)
            write_addr.push_back(t.m_axi_awaddr);
        if (t.m_axi_wvalid && t.m_axi_wready) {
            WriteData d;
            for (unsigned i = 0; i < 4; ++i)
                d.data[i] = t.m_axi_wdata[i];
            d.strb = t.m_axi_wstrb;
            write_data.push_back(d);
        }
        if (t.m_axi_arvalid && t.m_axi_arready)
            reads.push_back({axi_clocks + latency, uint64_t(t.m_axi_araddr)});
        if (t.m_axi_bvalid && t.m_axi_bready)
            responses.pop_front();
        if (t.m_axi_rvalid && t.m_axi_rready) {
            reads.pop_front();
            ++ddr_reads;
        }
    }

    void axi_after_edge()
    {
        auto &t = top;
        ++axi_clocks;
        while (!write_addr.empty() && !write_data.empty()) {
            uint8_t *p = guest(write_addr.front(), 16);
            const auto &d = write_data.front();
            for (unsigned i = 0; i < 16; ++i)
                if (d.strb & (1u << i))
                    p[i] = uint8_t(d.data[i / 4] >> (8 * (i % 4)));
            responses.push_back(axi_clocks + 4);
            write_addr.pop_front();
            write_data.pop_front();
            ++ddr_writes;
        }
        // Ready signals stall now and then.
        t.m_axi_awready = axi_clocks % 7 != 3;
        t.m_axi_wready = axi_clocks % 5 != 1;
        t.m_axi_arready = axi_clocks % 3 != 0;
        t.m_axi_bvalid = !responses.empty() && responses.front() <= axi_clocks;
        t.m_axi_bresp = 0;
        t.m_axi_rvalid = !reads.empty() && reads.front().due <= axi_clocks;
        t.m_axi_rresp = 0;
        t.m_axi_rlast = 1;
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
            top.clk = !top.clk;
            top.eval();
            if (top.clk) {
                ++cpu_clocks;
                if (top.retire_valid)
                    last_pc = top.retire_pc;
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
    unsigned result_row = 2, latency = 24;
    uint64_t limit = 0;
    std::vector<Step> steps;
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        std::string option = argv[1];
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
                   "[--ddr-latency N] [--type-after MARKER TEXT] [--taps-after MARKER \"X,Y ...\"] "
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
    wrhost_start(&host, ram_physical, true);

    Pixels image{}, last{};
    unsigned stage = 0;
    uint64_t stage_clock[3] = {0, 0, 0};
    // Touch events: press and release for each key, then the result.
    struct Event { uint64_t at; unsigned x, y; bool down; };
    std::deque<Event> events;
    constexpr uint64_t spacing = clock_hz / 20;
    uint64_t typed_clock = 0, tapped_clock = 0;
    int result = 1;
    size_t until_from = 0;
    std::string typing;
    uint64_t typing_at = 0;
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
        if (sim.cpu_clocks % (clock_hz / 1000))
            continue;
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
            typing_at = sim.cpu_clocks + 200'000;
        }
        if (wrhost_status(&host) & WR_STATUS_FAULT) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", sim.last_pc);
            break;
        }
        sim.image(image);
        if (image != last)
            last = image;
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
        uint64_t from = stage == 0 ? 0 : stage == 1 ? typed_clock : tapped_clock;
        std::printf("\n[%s matches at %llu clocks, %.1f ms after %s; %u DDR reads, %u writes, %llu SD fills]\n",
                    names[stage], (unsigned long long)sim.cpu_clocks,
                    double(sim.cpu_clocks - from) / (clock_hz / 1000),
                    stage == 0 ? "start" : stage == 1 ? "the last key" : "the tap",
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
            typed_clock = at - 2 * spacing;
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
    std::printf("AXI errors %u, SD blocks queued %u, written %u\n", sim.lite_read(WR_AXI_ERRORS),
                sim.lite_read(WR_SD_READS), sim.lite_read(WR_SD_WRITES));
    wrhost_close_card(&host);
    sim.top.final();
    return result;
}
