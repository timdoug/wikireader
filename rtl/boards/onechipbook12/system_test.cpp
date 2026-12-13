// Boot the OneChipBook-12 build from the WikiReader flash in its EPCS model
// through Grifo, against an SD card image, an SDRAM model and a VGA monitor.
//
//   onechipbook12-test [--run CLOCKS] [--until TEXT] card.img guest.pgm [screen.pgm]
//
// The test passes at Grifo's entry, or once --until's text shows on the
// console or after --run's clocks past that entry. guest.pgm receives the
// last complete frame's 240x208 guest image and screen.pgm the full
// 1024x768 frame.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "Vonechipbook12_system.h"
#include "Vonechipbook12_system___024root.h"
extern "C" {
#include "mem.h"
#include "sdcard.h"
}

namespace {
constexpr unsigned clock_hz = 42'954'545;
constexpr unsigned clocks_per_uart_bit = (clock_hz + 57600 / 2) / 57600;
constexpr unsigned screen_width = 1024, screen_height = 768;
constexpr unsigned guest_width = 240, guest_height = 208;
constexpr unsigned guest_left = 152, guest_top = 72;
using System = Vonechipbook12_system;

[[noreturn]] void fail(const char *what, uint64_t edge)
{
    std::fprintf(stderr, "SDRAM model: %s at clock %llu\n", what, (unsigned long long)edge);
    std::exit(1);
}

// 256 Mbit x16 SDR SDRAM (4 banks, 8192 rows, 512 columns) at CAS latency
// 2, sampled on each rising CPU clock edge. It checks the command timing
// the controller depends on at 42.95 MHz: tRCD, tRP, tRAS and tWR of two
// clocks, the refresh interval, and bus turnaround.
struct Sdram {
    std::vector<uint16_t> cells = std::vector<uint16_t>(size_t(1) << 24, 0x5a5a);
    struct Beat { uint64_t edge; uint32_t cell; };
    std::deque<Beat> beats;
    int open_row[4] = {-1, -1, -1, -1};
    uint64_t activated[4]{}, precharged[4]{}, written[4]{};
    uint64_t edge = 0, last_refresh = 0, longest_refresh_gap = 0;
    unsigned dqm[3]{3, 3, 3};
    unsigned refreshes = 0, reads = 0, writes = 0;
    bool configured = false;

    uint32_t cell(unsigned bank, unsigned column) const
    {
        return (uint32_t(bank) * 8192 + uint32_t(open_row[bank])) * 512 + column;
    }

    void drop_beats_from(uint64_t first)
    {
        while (!beats.empty() && beats.back().edge >= first)
            beats.pop_back();
    }

    void close(unsigned bank)
    {
        if (open_row[bank] >= 0) {
            if (edge - activated[bank] < 2) fail("tRAS violated", edge);
            if (edge - written[bank] < 2) fail("tWR violated", edge);
        }
        open_row[bank] = -1;
        precharged[bank] = edge;
    }

    // Called before each rising edge with the pins as the FPGA drives them.
    void step(System &sys)
    {
        ++edge;
        dqm[2] = dqm[1];
        dqm[1] = dqm[0];
        dqm[0] = sys.sd_dqm;
        bool driving = !beats.empty() && beats.front().edge == edge;
        if (driving && sys.sd_dq_oe) fail("both ends drive the data bus", edge);

        unsigned command = (sys.sd_cs_n_ram << 3) | (sys.sd_ras_n << 2) | (sys.sd_cas_n << 1) | sys.sd_we_n;
        unsigned bank = sys.sd_ba, a = sys.sd_a;
        // The SDRAM ignores its inputs while CKE is low.
        if (!sys.sd_cke) {
            if (configured) fail("CKE low after initialization", edge);
            command = 0b0111;
        }
        switch (command) {
        case 0b0011: // ACTIVE
            if (!configured) fail("ACTIVE before the mode register is set", edge);
            if (open_row[bank] >= 0) fail("ACTIVE on an open bank", edge);
            if (edge - precharged[bank] < 2) fail("tRP violated", edge);
            open_row[bank] = int(a & 0x1fff);
            activated[bank] = edge;
            break;
        case 0b0101: { // READ
            if (open_row[bank] < 0) fail("READ on a closed bank", edge);
            if (edge - activated[bank] < 2) fail("tRCD violated", edge);
            drop_beats_from(edge + 2);
            unsigned column = a & 0x1ff;
            for (unsigned k = 0; k < 8; ++k)
                beats.push_back({edge + 2 + k, cell(bank, (column & ~7u) | ((column + k) & 7))});
            ++reads;
            break;
        }
        case 0b0100: { // WRITE, single location
            if (open_row[bank] < 0) fail("WRITE on a closed bank", edge);
            if (edge - activated[bank] < 2) fail("tRCD violated", edge);
            if (!sys.sd_dq_oe) fail("WRITE without data", edge);
            drop_beats_from(edge);
            uint16_t &c = cells[cell(bank, a & 0x1ff)];
            uint16_t keep = (sys.sd_dqm & 1 ? 0x00ff : 0) | (sys.sd_dqm & 2 ? 0xff00 : 0);
            c = uint16_t((c & keep) | (sys.sd_dq_out & ~keep));
            written[bank] = edge;
            ++writes;
            break;
        }
        case 0b0110: // BURST TERMINATE: the beat after this edge is the last.
            drop_beats_from(edge + 2);
            break;
        case 0b0010: // PRECHARGE
            if (a & 0x400) {
                for (unsigned b = 0; b < 4; ++b)
                    close(b);
            } else {
                close(bank);
            }
            drop_beats_from(edge + 2);
            break;
        case 0b0001: // AUTO REFRESH
            for (unsigned b = 0; b < 4; ++b)
                if (open_row[b] >= 0) fail("REFRESH with an open bank", edge);
            if (configured) {
                if (edge - last_refresh > longest_refresh_gap)
                    longest_refresh_gap = edge - last_refresh;
                // 8192 refreshes every 64 ms.
                if (edge - last_refresh > clock_hz / 1000 * 64 / 8192 * 2)
                    fail("refresh interval too long", edge);
            }
            last_refresh = edge;
            ++refreshes;
            break;
        case 0b0000: // LOAD MODE REGISTER
            if (refreshes < 2) fail("mode set before two refreshes", edge);
            if (a != 0x223) fail("unexpected mode register value", edge);
            configured = true;
            break;
        default:
            break;
        }

        if (driving) {
            uint16_t value = cells[beats.front().cell];
            beats.pop_front();
            // DQM masks read data two clocks later.
            if (dqm[2] & 1) value = uint16_t((value & 0xff00) | 0xee);
            if (dqm[2] & 2) value = uint16_t((value & 0x00ff) | 0xee00);
            sys.sd_dq_in = value;
        } else {
            sys.sd_dq_in = 0xdead;
        }
        if (!beats.empty() && beats.front().edge <= edge) fail("lost read beat", edge);
    }
};

struct Card {
    sdcard device{};
    unsigned bits = 0;
    uint8_t input = 0, output = 0xff;
    bool previous_clock = false, previous_select_n = true;

    uint8_t coming()
    {
        if (device.receiving || device.collecting)
            return 0xff;
        sdcard copy = device;
        return sd_spi_exchange(&copy, 0xff);
    }

    void step(System &sys)
    {
        if (sys.sd_cs_n) {
            if (!previous_select_n)
                sd_spi_deselect(&device);
            bits = 0;
            input = 0;
            output = 0xff;
            sys.sd_miso = 1;
    sys.ps2_clk = 1;
    sys.ps2_data = 1;
        } else {
            if (previous_select_n)
                output = coming();
            if (sys.sd_clk && !previous_clock) {
                input = uint8_t((input << 1) | sys.sd_mosi);
                if (++bits == 8) {
                    sd_spi_exchange(&device, input);
                    output = coming();
                    bits = 0;
                }
            } else if ((!sys.sd_clk && previous_clock) || previous_select_n) {
                sys.sd_miso = (output >> (7 - bits)) & 1;
            }
        }
        previous_clock = sys.sd_clk;
        previous_select_n = sys.sd_cs_n;
    }
};

struct Console {
    std::string text;
    unsigned elapsed = 0, bits = 0;
    uint8_t byte = 0;
    bool receiving = false, previous_tx = true;

    void step(bool tx)
    {
        if (!receiving) {
            if (previous_tx && !tx) {
                receiving = true;
                elapsed = clocks_per_uart_bit + clocks_per_uart_bit / 2;
                bits = 0;
                byte = 0;
            }
        } else if (--elapsed == 0) {
            if (bits < 8) {
                byte |= uint8_t(tx << bits++);
                elapsed = clocks_per_uart_bit;
            } else {
                if (!tx) {
                    std::fputs("UART stop bit missing\n", stderr);
                    std::exit(1);
                }
                text += char(byte);
                std::fputc(byte, stdout);
                if (byte == '\n')
                    std::fflush(stdout);
                receiving = false;
            }
        }
        previous_tx = tx;
    }
};

// A VGA monitor locked to the syncs. Active video starts 296 pixel clocks
// after HSYNC falls (the sync and the back porch), on the line after the
// 35th HSYNC from VSYNC's fall.
struct Monitor {
    static constexpr int unlocked = -1000;
    std::vector<uint8_t> pixels = std::vector<uint8_t>(screen_width * screen_height);
    std::vector<uint8_t> frame;
    unsigned frames = 0;
    int line = unlocked;
    unsigned column = 0;
    bool previous_hs = true, previous_vs = true, complete = false;

    bool step(const System &sys)
    {
        bool updated = false;
        if (previous_vs && !sys.vga_vs) {
            if (complete) {
                if (!check())
                    std::exit(1);
                frame = pixels;
                ++frames;
                updated = true;
            }
            complete = false;
            line = -35;
        }
        if (previous_hs && !sys.vga_hs) {
            column = 0;
            if (line != unlocked)
                ++line;
        }
        int x = int(column) - 296;
        if (line >= 0 && line < int(screen_height) && x >= 0 && x < int(screen_width)) {
            unsigned grey = sys.vga_g;
            if (sys.vga_r != grey || sys.vga_b != grey) {
                std::fputs("VGA output isn't grey\n", stderr);
                std::exit(1);
            }
            pixels[line * screen_width + x] = uint8_t(grey * 255 / 63);
            if (line == int(screen_height) - 1 && x == int(screen_width) - 1)
                complete = true;
        }
        ++column;
        previous_hs = sys.vga_hs;
        previous_vs = sys.vga_vs;
        return updated;
    }

    // Each guest dot covers three by three pixels and the border is black.
    bool check() const
    {
        for (unsigned y = 0; y < screen_height; ++y)
            for (unsigned x = 0; x < screen_width; ++x) {
                bool inside = x >= guest_left && x < guest_left + 3 * guest_width &&
                              y >= guest_top && y < guest_top + 3 * guest_height;
                uint8_t value = pixels[y * screen_width + x];
                uint8_t expected = inside ?
                    pixels[(guest_top + 3 * ((y - guest_top) / 3)) * screen_width +
                           guest_left + 3 * ((x - guest_left) / 3)] : 0;
                if (value != expected) {
                    std::fprintf(stderr, "VGA frame %u: pixel %u,%u is %u, expected %u\n",
                                 frames, x, y, value, expected);
                    return false;
                }
            }
        return true;
    }

    bool shows_image() const
    {
        if (frame.empty())
            return false;
        bool black = false, white = false;
        for (unsigned y = 0; y < guest_height; ++y)
            for (unsigned x = 0; x < guest_width; ++x) {
                uint8_t v = frame[(guest_top + 3 * y) * screen_width + guest_left + 3 * x];
                black |= v == 0;
                white |= v == 255;
            }
        return black && white;
    }

    bool save_guest(const char *path) const
    {
        FILE *file = std::fopen(path, "wb");
        if (!file)
            return false;
        std::fprintf(file, "P5\n%u %u\n255\n", guest_width, guest_height);
        bool ok = true;
        for (unsigned y = 0; y < guest_height; ++y)
            for (unsigned x = 0; x < guest_width; ++x)
                ok &= std::fputc(frame[(guest_top + 3 * y) * screen_width + guest_left + 3 * x], file) != EOF;
        return std::fclose(file) == 0 && ok;
    }

    bool save_screen(const char *path) const
    {
        FILE *file = std::fopen(path, "wb");
        if (!file)
            return false;
        std::fprintf(file, "P5\n%u %u\n255\n", screen_width, screen_height);
        bool ok = std::fwrite(frame.data(), 1, frame.size(), file) == frame.size();
        return std::fclose(file) == 0 && ok;
    }
};
} // namespace

int main(int argc, char **argv)
{
    uint64_t run_limit = 0;
    const char *until = nullptr;
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        std::string option = argv[1];
        if (option == "--run")
            run_limit = std::strtoull(argv[2], nullptr, 10);
        else if (option == "--until")
            until = argv[2];
        else
            break;
        argc -= 2;
        argv += 2;
    }
    if (argc < 3 || argc > 4) {
        std::fputs("usage: onechipbook12-test [--run CLOCKS] [--until TEXT] card.img guest.pgm [screen.pgm]\n", stderr);
        return 2;
    }

    mem memory{};
    Card card;
    if (!mem_init(&memory) || !sd_attach(&memory, &card.device, argv[1], nullptr, nullptr, true))
        return 2;
    sd_volatile_writes(&card.device);

    VerilatedContext context;
    System sys(&context);
    Sdram sdram;
    Console console;
    Monitor monitor;
    sys.clk = 0;
    sys.pclk = 0;
    sys.reset_n = 0;
    sys.buttons = 0;
    sys.uart_rx = 1;
    sys.touch_rx = 1;
    sys.sd_miso = 1;
    sys.sd_dq_in = 0;

    // CPU and pixel clocks in the board's 2:3 ratio: half periods of 6 and
    // 4 time units, the pixel edges offset by one so the two never meet.
    uint64_t cpu_edge = 0, pixel_edge = 1, ticks = 0, entered = 0;
    uint64_t limit = 400'000'000;
    uint32_t last_pc = 0;
    // Clocks in each core state and words retired after Grifo's entry.
    uint64_t state_clocks[32] = {}, retired = 0;
    // Clocks issuing (3) and awaiting (4) data, by internal RAM, I/O and SDRAM.
    uint64_t memory_clocks[2][3] = {};
    // SDRAM data reads that miss (0) and hit (1) the data cache.
    uint64_t read_lookups[2] = {};
    uint64_t fetch_wait[16] = {};
    uint64_t redirects[16] = {};
    // Memory instructions by SP-relative (bit 1) and store (bit 0).
    uint64_t memory_ops[4] = {};
    // Issue clocks of loads (0) and stores (1) by region.
    uint64_t issue_clocks[2][3] = {};
    // Execute steps of ext prefixes.
    uint64_t ext_steps = 0;
    bool kernel_started = false;
    size_t until_seen = 0;
    int result = 1;
    while (ticks < limit) {
        if (pixel_edge < cpu_edge) {
            sys.pclk = !sys.pclk;
            sys.eval();
            if (sys.pclk)
                monitor.step(sys);
            pixel_edge += 4;
            continue;
        }
        if (!sys.clk) {
            if (ticks == 8)
                sys.reset_n = 1;
            sdram.step(sys);
        }
        sys.clk = !sys.clk;
        sys.eval();
        cpu_edge += 6;
        if (!sys.clk)
            continue;
        ++ticks;
        card.step(sys);
        console.step(sys.uart_tx);
        if (ticks < 16)
            continue;
        if (!(sys.led_n & 2)) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", last_pc);
            break;
        }
        if (kernel_started) {
            unsigned step = sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_state & 31;
            ++state_clocks[step];
            if (step == 3 || step == 4) {
                uint32_t address = sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_addr;
                int region = address >= 0x10000000 ? 2 : (address >> 20) == 3 ? 1 : 0;
                ++memory_clocks[step - 3][region];
                if (step == 3)
                    ++issue_clocks[sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_mem & 1][region];
            }
            retired += sys.retire_valid;
            unsigned lookup = sys.rootp->onechipbook12_system__DOT__soc__DOT__sdram__DOT__profile_lookup;
            ++redirects[sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_redirect & 15];
            if (step == 1 || step == 30 || step == 31)
                ++fetch_wait[sys.rootp->onechipbook12_system__DOT__soc__DOT__sdram__DOT__profile_sdram & 15];
            if (lookup & 2)
                ++read_lookups[lookup & 1];
            unsigned mem = sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_mem;
            if (mem & 4)
                ++memory_ops[mem & 3];
            ext_steps += sys.rootp->onechipbook12_system__DOT__soc__DOT__fabric__DOT__core__DOT__profile_ext;
        }
        if (sys.retire_valid) {
            last_pc = sys.retire_pc;
            if (!kernel_started && last_pc >= SDRAM_BASE && last_pc < SDRAM_BASE + SDRAM_SIZE) {
                auto entry = console.text.find("EXEC: ");
                unsigned printed = entry == std::string::npos ? 0 :
                    unsigned(std::strtoul(console.text.c_str() + entry + 6, nullptr, 10));
                if (console.text.find("load: kernel.elf") == std::string::npos ||
                    printed != last_pc || card.device.blocks_read == 0 ||
                    sdram.writes == 0 || sdram.reads == 0) {
                    std::fprintf(stderr, "Boot didn't verify at %08x (announced %08x, %lu SD blocks)\n",
                                 last_pc, printed, card.device.blocks_read);
                    break;
                }
                std::printf("\nMBR loader reached Grifo's entry %08x from SD (%lu blocks, %llu clocks, "
                            "%u SDRAM writes and %u reads, %u frames)\n",
                            last_pc, card.device.blocks_read, (unsigned long long)ticks,
                            sdram.writes, sdram.reads, monitor.frames);
                kernel_started = true;
                entered = ticks;
                until_seen = console.text.size();
                if (!run_limit && !until) {
                    result = 0;
                    break;
                }
                if (run_limit)
                    limit = ticks + run_limit;
            }
        }
        if (kernel_started && until && console.text.size() != until_seen) {
            size_t from = until_seen > std::strlen(until) ? until_seen - std::strlen(until) : 0;
            until_seen = console.text.size();
            if (console.text.find(until, from) != std::string::npos) {
                std::printf("\nConsole showed \"%s\" %llu clocks after Grifo's entry\n",
                            until, (unsigned long long)(ticks - entered));
                result = 0;
                break;
            }
        }
        if (kernel_started && run_limit && ticks == limit) {
            std::printf("\nRan %llu clocks past Grifo's entry\n", (unsigned long long)run_limit);
            result = 0;
        }
    }
    if (result && ticks >= limit)
        std::fprintf(stderr, "Timed out at PC %08x after %lu SD commands\n", last_pc, card.device.commands);
    if (retired) {
        uint64_t total = 0;
        for (uint64_t c : state_clocks)
            total += c;
        std::printf("Core after Grifo's entry: %llu words in %llu clocks (%.2f a word); clocks by state:",
                    (unsigned long long)retired, (unsigned long long)total, double(total) / double(retired));
        for (int i = 0; i < 32; ++i)
            if (state_clocks[i])
                std::printf(" %d:%.1f%%", i, 100.0 * double(state_clocks[i]) / double(total));
        std::printf("\n");
        std::printf("Fetch stream switches per 100 words:");
        for (int i = 1; i < 16; ++i)
            if (redirects[i])
                std::printf(" %x:%.2f", i, 100.0 * double(redirects[i]) / double(retired));
        std::printf("\n");
        std::printf("Fetch waits by SDRAM state:");
        for (int i = 0; i < 16; ++i)
            if (fetch_wait[i])
                std::printf(" %x:%.1f%%", i, 100.0 * double(fetch_wait[i]) / double(total));
        std::printf("\n");
        std::printf("Memory steps (issue/await clocks): internal %.1f%%/%.1f%%, I/O %.1f%%/%.1f%%, "
                    "SDRAM %.1f%%/%.1f%%\n",
                    100.0 * memory_clocks[0][0] / total, 100.0 * memory_clocks[1][0] / total,
                    100.0 * memory_clocks[0][1] / total, 100.0 * memory_clocks[1][1] / total,
                    100.0 * memory_clocks[0][2] / total, 100.0 * memory_clocks[1][2] / total);
        std::printf("SDRAM data reads: %llu hits, %llu misses\n",
                    (unsigned long long)read_lookups[1], (unsigned long long)read_lookups[0]);
        std::printf("Issue clocks: loads %llu/%llu/%llu, stores %llu/%llu/%llu (internal/I/O/SDRAM)\n",
                    (unsigned long long)issue_clocks[0][0], (unsigned long long)issue_clocks[0][1],
                    (unsigned long long)issue_clocks[0][2], (unsigned long long)issue_clocks[1][0],
                    (unsigned long long)issue_clocks[1][1], (unsigned long long)issue_clocks[1][2]);
        std::printf("ext prefixes: %llu execute steps\n", (unsigned long long)ext_steps);
        std::printf("Memory instructions: %llu loads and %llu stores by register, "
                    "%llu loads and %llu stores relative to SP\n",
                    (unsigned long long)memory_ops[0], (unsigned long long)memory_ops[1],
                    (unsigned long long)memory_ops[2], (unsigned long long)memory_ops[3]);
    }
    std::printf("SDRAM: %u reads, %u writes, %u refreshes, longest refresh gap %llu clocks\n",
                sdram.reads, sdram.writes, sdram.refreshes, (unsigned long long)sdram.longest_refresh_gap);
    if (!monitor.frame.empty()) {
        if (!monitor.save_guest(argv[2]) || (argc == 4 && !monitor.save_screen(argv[3])))
            result = 1;
        std::printf("VGA: %u frames, last %s\n", monitor.frames,
                    monitor.shows_image() ? "shows an image" : "is blank");
    }
    sys.final();
    sd_close(&card.device);
    mem_free(&memory);
    return result;
}
