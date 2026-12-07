// Boot the MiSTer build from the WikiReader flash image through Grifo,
// against an SD card image served the way the MiSTer's HPS serves a mounted
// image, an SDRAM model and a monitor on the core's video output.
//
//   mister-test [--run CLOCKS] [--until TEXT] [input options] card.img guest.pgm
//
// The test passes at Grifo's entry, or once --until's text shows on the
// console, or after --run's clocks past that entry. guest.pgm receives the
// last complete frame. Input goes through the core's own paths: --keys
// presses keys on the keyboard, --type sends text to the console UART and
// --taps clicks the mouse at guest dots. Each input starts 100 ms after
// the --*-after marker shows on the console, or after Grifo's entry;
// --type-delay-ms and --tap-delay-ms set that delay for --type and --taps.
#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "Vmister_system.h"

namespace {
constexpr unsigned clock_hz = 60'000'000;
constexpr unsigned clocks_per_uart_bit = (clock_hz + 57600 / 2) / 57600;
constexpr unsigned guest_width = 240, guest_height = 208;
constexpr uint32_t sdram_base = 0x10000000u, sdram_size = 32u << 20;
using System = Vmister_system;

[[noreturn]] void fail(const char *what, uint64_t edge)
{
    std::fprintf(stderr, "SDRAM model: %s at clock %llu\n", what, (unsigned long long)edge);
    std::exit(1);
}

// 256 Mbit x16 SDR SDRAM (4 banks, 8192 rows, 512 columns) at CAS latency
// 2, sampled on each rising CPU clock edge. Each read beat is on the pins
// from just before the rising edge that CAS latency 2 alone puts it at
// until just before the next, so the falling edge between them captures it
// (system.sv). On the board, the SDRAM clock's phase moves that window
// later, keeping the falling edge inside it. The model checks
// the command timing for 60 MHz (tRCD and tRP of two clocks, tRAS of
// three, tRC of four, tWR of two), the refresh interval, and bus
// turnaround.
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
            if (edge - activated[bank] < 3) fail("tRAS violated", edge);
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
        // SDRAM inputs are ignored while CKE is low.
        if (!sys.sd_cke) {
            if (configured) fail("CKE low after initialization", edge);
            command = 0b0111;
        }
        switch (command) {
        case 0b0011: // ACTIVE
            if (!configured) fail("ACTIVE before the mode register is set", edge);
            if (open_row[bank] >= 0) fail("ACTIVE on an open bank", edge);
            if (edge - precharged[bank] < 2) fail("tRP violated", edge);
            if (edge - activated[bank] < 4) fail("tRC violated", edge);
            if (edge - last_refresh < 4) fail("tRC after REFRESH violated", edge);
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
            if (edge - last_refresh < 4) fail("tRC between refreshes violated", edge);
            if (configured) {
                if (edge - last_refresh > longest_refresh_gap)
                    longest_refresh_gap = edge - last_refresh;
                // 8192 refreshes every 64 ms, on average.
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

        uint16_t value = 0xdead;
        if (driving) {
            value = cells[beats.front().cell];
            beats.pop_front();
            // DQM masks read data two clocks later.
            if (dqm[2] & 1) value = uint16_t((value & 0xff00) | 0xee);
            if (dqm[2] & 2) value = uint16_t((value & 0x00ff) | 0xee00);
        }
        sys.sd_dq_in = value;
        if (!beats.empty() && beats.front().edge <= edge) fail("lost read beat", edge);
    }
};

// The HPS side of a mounted image: hps_io's sector interface. A request
// (sd_rd or sd_wr) is acknowledged after a fixed latency, then the 512
// bytes move one each four clocks with sd_ack held, as hps_io writes
// them. Writes stay in memory.
struct Hps {
    static constexpr unsigned latency = 3000; // 50 us
    const uint8_t *image = nullptr;
    uint64_t size = 0;
    std::unordered_map<uint32_t, std::vector<uint8_t>> written;
    enum { IDLE, WAIT, READ, WRITE, DONE } state = IDLE;
    unsigned count = 0, index = 0;
    bool writing = false;
    uint32_t lba = 0;
    std::vector<uint8_t> sector = std::vector<uint8_t>(512);
    unsigned long reads = 0, writes = 0;

    bool open(const char *path)
    {
        int fd = ::open(path, O_RDONLY);
        if (fd < 0) {
            std::perror(path);
            return false;
        }
        struct stat st;
        if (fstat(fd, &st) != 0) {
            ::close(fd);
            return false;
        }
        size = uint64_t(st.st_size);
        void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        ::close(fd);
        if (map == MAP_FAILED) {
            std::perror("mmap");
            return false;
        }
        image = static_cast<const uint8_t *>(map);
        return true;
    }

    void load(uint32_t block)
    {
        auto found = written.find(block);
        if (found != written.end()) {
            sector = found->second;
        } else if ((uint64_t(block) + 1) * 512 <= size) {
            std::memcpy(sector.data(), image + uint64_t(block) * 512, 512);
        } else {
            std::fill(sector.begin(), sector.end(), 0);
        }
    }

    void step(System &sys)
    {
        sys.sd_buff_wr = 0;
        switch (state) {
        case IDLE:
            if (sys.sd_rd || sys.sd_wr) {
                writing = sys.sd_wr;
                lba = sys.sd_lba;
                count = latency;
                state = WAIT;
            }
            break;
        case WAIT:
            if (--count == 0) {
                sys.sd_ack = 1;
                index = 0;
                count = 0;
                if (writing) {
                    sys.sd_buff_addr = 0;
                    state = WRITE;
                } else {
                    load(lba);
                    state = READ;
                }
            }
            break;
        case READ:
            if (count++ % 4 == 0) {
                if (index == 512) {
                    sys.sd_ack = 0;
                    ++reads;
                    state = DONE;
                    break;
                }
                sys.sd_buff_addr = index;
                sys.sd_buff_dout = sector[index];
                sys.sd_buff_wr = 1;
                ++index;
            }
            break;
        case WRITE:
            // The address is set on one clock and the byte read four
            // clocks later, through the RAM's registered address.
            if (++count % 4 == 0) {
                sector[index] = uint8_t(sys.sd_buff_din);
                if (++index == 512) {
                    written[lba] = sector;
                    sys.sd_ack = 0;
                    ++writes;
                    state = DONE;
                    break;
                }
                sys.sd_buff_addr = index;
            }
            break;
        case DONE:
            // sd_card.sv drops sd_rd or sd_wr two clocks after sd_ack rises.
            if (!sys.sd_rd && !sys.sd_wr)
                state = IDLE;
            else if (++count > 64) {
                // A request still held is the next sector of a stream.
                state = IDLE;
            }
            break;
        }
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

// A monitor on the core's video ports: it counts ce_pix pixels and checks
// the 15 kHz timing (384 pixels a line, 262 lines a frame, a 240x208
// active area whose pixels are grey).
struct Monitor {
    std::vector<uint8_t> pixels = std::vector<uint8_t>(guest_width * guest_height);
    std::vector<uint8_t> frame;
    unsigned frames = 0, x = 0, y = 0, column = 0, line = 0;
    bool previous_hblank = true, previous_vblank = true, previous_hsync = false, locked = false;

    void bad(const char *what) const
    {
        std::fprintf(stderr, "video frame %u: %s (column %u, line %u)\n", frames, what, column, line);
        std::exit(1);
    }

    void step(const System &sys)
    {
        if (!sys.ce_pix)
            return;
        ++column;
        if (previous_hsync && !sys.hsync) {
            if (locked && column != 384) bad("line isn't 384 pixels");
            column = 0;
            ++line;
        }
        if (!sys.vblank && previous_vblank) {
            if (locked && line != 262) bad("frame isn't 262 lines");
            line = 0;
            y = 0;
        }
        if (!sys.hblank && !sys.vblank) {
            if (sys.video_r != sys.video_g || sys.video_r != sys.video_b) bad("pixel isn't grey");
            if (x >= guest_width || y >= guest_height) bad("active area too large");
            pixels[y * guest_width + x] = sys.video_g;
            ++x;
        }
        if (sys.hblank && !previous_hblank && !sys.vblank) {
            if (x != guest_width) bad("active line isn't 240 pixels");
            x = 0;
            ++y;
        }
        if (sys.vblank && !previous_vblank) {
            if (y != guest_height) bad("active area isn't 208 lines");
            frame = pixels;
            ++frames;
            locked = true;
        }
        previous_hblank = sys.hblank;
        previous_vblank = sys.vblank;
        previous_hsync = sys.hsync;
    }

    bool shows_image() const
    {
        bool black = false, white = false;
        for (uint8_t v : frame) {
            black |= v == 0;
            white |= v == 255;
        }
        return black && white;
    }

    bool save(const char *path) const
    {
        FILE *file = std::fopen(path, "wb");
        if (!file)
            return false;
        std::fprintf(file, "P5\n%u %u\n255\n", guest_width, guest_height);
        bool ok = std::fwrite(frame.data(), 1, frame.size(), file) == frame.size();
        return std::fclose(file) == 0 && ok;
    }
};

// Keys as hps_io's ps2_key events: bit 10 toggles with each event, bit 9
// is set on a press. A key is held 50 ms, one each 100 ms.
struct Keyboard {
    std::deque<std::pair<uint64_t, uint16_t>> events;

    static uint8_t scan_code(char c)
    {
        static const char letters[] = "abcdefghijklmnopqrstuvwxyz";
        static const uint8_t codes[] = {0x1c, 0x32, 0x21, 0x23, 0x24, 0x2b, 0x34, 0x33, 0x43, 0x3b,
                                        0x42, 0x4b, 0x3a, 0x31, 0x44, 0x4d, 0x15, 0x2d, 0x1b, 0x2c,
                                        0x3c, 0x2a, 0x1d, 0x22, 0x35, 0x1a};
        if (c == ' ') return 0x29;
        if (c == '\n') return 0x5a;
        const char *p = std::strchr(letters, c);
        return p ? codes[p - letters] : 0;
    }

    void type(uint64_t at, const std::string &text)
    {
        for (char c : text) {
            uint8_t code = scan_code(c);
            if (!code) continue;
            events.push_back({at, uint16_t(0x200 | code)});
            events.push_back({at + clock_hz / 20, code});
            at += clock_hz / 10;
        }
    }

    void step(System &sys, uint64_t ticks)
    {
        if (!events.empty() && events.front().first <= ticks) {
            sys.ps2_key = uint16_t(((sys.ps2_key ^ 0x400) & 0x400) | events.front().second);
            events.pop_front();
        }
    }
};

// Taps through hps_io's ps2_mouse events. The model follows the core's
// pointer (half a dot a count, clamped to the image) and moves it to each
// tap's dot with packets of at most 255 counts a millisecond, then presses
// the left button for 100 ms.
static volatile std::sig_atomic_t save_requested = 0;

struct Mouse {
    struct Event { uint64_t at; uint32_t packet; int x, y; };
    std::deque<Event> events;
    int x = 240, y = 208; // the core's reset position, in half dots

    void tap(uint64_t &at, int dot_x, int dot_y)
    {
        int tx = 2 * dot_x + 1, ty = 2 * dot_y + 1;
        while (x != tx || y != ty) {
            int dx = std::max(-255, std::min(255, tx - x));
            int dy = std::max(-255, std::min(255, ty - y));
            x += dx;
            y += dy;
            // Mouse Y counts up the screen.
            int up = -dy;
            uint32_t packet = 0x08 | (dx < 0 ? 0x10 : 0) | (up < 0 ? 0x20 : 0) |
                              (uint32_t(dx & 0xff) << 8) | (uint32_t(up & 0xff) << 16);
            events.push_back({at, packet, x, y});
            at += clock_hz / 1000;
        }
        events.push_back({at, 0x09, x, y});
        at += clock_hz / 10;
        events.push_back({at, 0x08, x, y});
    }

    void step(System &sys, uint64_t ticks)
    {
        if (!events.empty() && events.front().at <= ticks) {
            uint32_t packet = events.front().packet;
            if ((packet ^ sys.ps2_mouse) & 1)
                std::printf("\n[mouse button %s at dot %d,%d, clock %llu]\n", packet & 1 ? "down" : "up",
                            events.front().x / 2, events.front().y / 2, (unsigned long long)ticks);
                std::fflush(stdout);
            sys.ps2_mouse = ((sys.ps2_mouse ^ 0x1000000) & 0x1000000) | packet;
            events.pop_front();
        }
    }
};

// Console input at 57600 baud, one character each 3.3 ms: Grifo and the
// guest shells read the UART without a FIFO deep enough for back-to-back
// characters.
struct Serial {
    std::deque<std::pair<uint64_t, uint8_t>> chars;
    uint64_t start = 0;
    unsigned bit = 10;
    uint8_t byte = 0;

    void type(uint64_t at, const std::string &text)
    {
        for (char c : text) {
            chars.push_back({at, uint8_t(c)});
            at += 200'000;
        }
    }

    void step(System &sys, uint64_t ticks)
    {
        if (bit == 10) {
            sys.uart_rx = 1;
            if (chars.empty() || chars.front().first > ticks)
                return;
            byte = chars.front().second;
            chars.pop_front();
            start = ticks;
            bit = 0;
        }
        unsigned now = unsigned((ticks - start) / clocks_per_uart_bit);
        if (now >= 10) {
            bit = 10;
            sys.uart_rx = 1;
            return;
        }
        bit = now;
        sys.uart_rx = now == 0 ? 0 : now == 9 ? 1 : (byte >> (now - 1)) & 1;
    }
};

// Input started by a console marker (or Grifo's entry when empty).
struct Trigger {
    std::string marker;
    bool fired = false;
};
} // namespace

int main(int argc, char **argv)
{
    uint64_t run_limit = 0;
    const char *until = nullptr;
    std::string keys, type_text, taps;
    Trigger keys_after, type_after, taps_after;
    unsigned tap_spacing_ms = 400, type_delay_ms = 100, tap_delay_ms = 100;
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        std::string option = argv[1];
        if (option == "--run") run_limit = std::strtoull(argv[2], nullptr, 10);
        else if (option == "--until") until = argv[2];
        else if (option == "--keys") keys = argv[2];
        else if (option == "--keys-after") keys_after.marker = argv[2];
        else if (option == "--type") type_text = argv[2];
        else if (option == "--type-after") type_after.marker = argv[2];
        else if (option == "--taps") taps = argv[2];
        else if (option == "--taps-after") taps_after.marker = argv[2];
        else if (option == "--tap-spacing-ms") tap_spacing_ms = unsigned(std::strtoul(argv[2], nullptr, 10));
        else if (option == "--type-delay-ms") type_delay_ms = unsigned(std::strtoul(argv[2], nullptr, 10));
        else if (option == "--tap-delay-ms") tap_delay_ms = unsigned(std::strtoul(argv[2], nullptr, 10));
        else break;
        argc -= 2;
        argv += 2;
    }
    if (argc != 3) {
        std::fputs("usage: mister-test [--run CLOCKS] [--until TEXT]\n"
                   "    [--keys TEXT] [--keys-after MARKER] [--type TEXT] [--type-after MARKER]\n"
                   "    [--type-delay-ms MS] [--taps 'X,Y ...'] [--taps-after MARKER] [--tap-spacing-ms MS]\n"
                   "    [--tap-delay-ms MS]\n"
                   "    card.img guest.pgm\n"
                   "Keys go to the keyboard, typed text to the console UART, taps to the mouse,\n"
                   "each from its marker on the console (from Grifo's entry without one).\n", stderr);
        return 2;
    }
    Keyboard keyboard;
    Serial serial;
    Mouse mouse;
    Console console;
    // Start each requested input once the marker shows, searching the
    // console from where the last search stopped.
    auto fire = [&](Trigger &trigger, bool wanted, size_t from, uint64_t ticks, auto &&start) {
        if (!wanted || trigger.fired)
            return;
        if (!trigger.marker.empty()) {
            size_t back = trigger.marker.size();
            if (console.text.find(trigger.marker, from > back ? from - back : 0) == std::string::npos)
                return;
            std::printf("\n[%s at clock %llu]\n", trigger.marker.c_str(), (unsigned long long)ticks);
        }
        trigger.fired = true;
        start(ticks);
    };
    auto start_keys = [&](uint64_t at) { keyboard.type(at + clock_hz / 10, keys); };
    auto start_type = [&](uint64_t at) { serial.type(at + uint64_t(type_delay_ms) * (clock_hz / 1000), type_text); };
    auto start_taps = [&](uint64_t at) {
        at += uint64_t(tap_delay_ms) * (clock_hz / 1000);
        const char *p = taps.c_str();
        while (*p) {
            char *end;
            long x = std::strtol(p, &end, 10);
            if (end == p || *end != ',') break;
            long y = std::strtol(end + 1, &end, 10);
            mouse.tap(at, int(x), int(y));
            at += uint64_t(tap_spacing_ms) * (clock_hz / 1000);
            p = end;
            while (*p == ' ') ++p;
        }
    };
    size_t trigger_seen = 0;
    // SIGUSR1 saves the latest frame to the output path while the run goes on.
    std::signal(SIGUSR1, [](int) { save_requested = 1; });

    Hps hps;
    if (!hps.open(argv[1]))
        return 2;

    VerilatedContext context;
    System sys(&context);
    Sdram sdram;
    Monitor monitor;
    sys.clk = 0;
    sys.reset_n = 0;
    sys.ps2_key = 0;
    sys.ps2_mouse = 0;
    sys.joystick = 0;
    sys.uart_rx = 1;
    sys.img_mounted = 0;
    sys.img_size = hps.size;
    sys.sd_ack = 0;
    sys.sd_buff_addr = 0;
    sys.sd_buff_dout = 0;
    sys.sd_buff_wr = 0;
    sys.sd_dq_in = 0;

    uint64_t ticks = 0, entered = 0;
    uint64_t limit = 400'000'000;
    uint32_t last_pc = 0;
    bool kernel_started = false;
    size_t until_seen = 0;
    int result = 1;
    while (ticks < limit) {
        if (ticks == 8)
            sys.reset_n = 1;
        // The HPS reports the mounted image once the core runs.
        sys.img_mounted = ticks == 100;
        sdram.step(sys);
        hps.step(sys);
        keyboard.step(sys, ticks);
        mouse.step(sys, ticks);
        serial.step(sys, ticks);
        sys.clk = 1;
        sys.eval();
        sys.clk = 0;
        sys.eval();
        ++ticks;
        console.step(sys.uart_tx);
        monitor.step(sys);
        if (save_requested && !monitor.frame.empty()) {
            save_requested = 0;
            monitor.save(argv[2]);
            std::printf("\n[saved frame %u at clock %llu]\n", monitor.frames, (unsigned long long)ticks);
        }
        if (ticks < 16)
            continue;
        if (!(sys.led_n & 2)) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", last_pc);
            break;
        }
        if (sys.retire_valid) {
            last_pc = sys.retire_pc;
            if (!kernel_started && last_pc >= sdram_base && last_pc < sdram_base + sdram_size) {
                auto entry = console.text.find("EXEC: ");
                unsigned printed = entry == std::string::npos ? 0 :
                    unsigned(std::strtoul(console.text.c_str() + entry + 6, nullptr, 10));
                if (console.text.find("load: kernel.elf") == std::string::npos ||
                    printed != last_pc || hps.reads == 0 || sdram.writes == 0 || sdram.reads == 0) {
                    std::fprintf(stderr, "Boot didn't verify at %08x (announced %08x, %lu SD blocks)\n",
                                 last_pc, printed, hps.reads);
                    break;
                }
                std::printf("\nMBR loader reached Grifo's entry %08x from SD (%lu blocks, %llu clocks, "
                            "%u SDRAM writes and %u reads, %u frames)\n",
                            last_pc, hps.reads, (unsigned long long)ticks,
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
        if (kernel_started && (ticks == entered || console.text.size() != trigger_seen)) {
            fire(keys_after, !keys.empty(), trigger_seen, ticks, start_keys);
            fire(type_after, !type_text.empty(), trigger_seen, ticks, start_type);
            fire(taps_after, !taps.empty(), trigger_seen, ticks, start_taps);
            trigger_seen = console.text.size();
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
        std::fprintf(stderr, "Timed out at PC %08x after %lu SD blocks\n", last_pc, hps.reads);
    std::printf("SDRAM: %u reads, %u writes, %u refreshes, longest refresh gap %llu clocks\n",
                sdram.reads, sdram.writes, sdram.refreshes, (unsigned long long)sdram.longest_refresh_gap);
    std::printf("SD: %lu sectors read, %lu written\n", hps.reads, hps.writes);
    if (!monitor.frame.empty()) {
        if (!monitor.save(argv[2]))
            result = 1;
        std::printf("Video: %u frames, last %s\n", monitor.frames,
                    monitor.shows_image() ? "shows an image" : "is blank");
    }
    sys.final();
    return result;
}
