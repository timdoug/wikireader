// Boot the native board fabric against an SD card image and a DDR3 port model.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "Vwikireader_primer20k_stock_soc.h"
#include "Vwikireader_primer20k_stock_soc___024root.h"
#include "../board_test.h"
extern "C" {
#include "touch.h"
#ifdef PRIMER_ETHERNET_SIM
#include "ethernet.h"
#endif
}

namespace {
constexpr unsigned panel_width = 480, panel_height = 272;
constexpr unsigned guest_width = 240, guest_height = 208;
constexpr unsigned clock_hz = 60'000'000;
constexpr unsigned clocks_per_uart_bit = (clock_hz + 57600 / 2) / 57600;
#ifdef PRIMER_OPEN_DDR3_SIM
constexpr unsigned ram_bytes = SDRAM_SIZE_128M;
// Half-period ratio for the 60 MHz CPU and 97.875 MHz DDR3 clocks.
constexpr uint64_t cpu_half_period = 261, app_half_period = 160;
#else
constexpr unsigned ram_bytes = SDRAM_SIZE;
// Half-period ratio for the 60 MHz CPU and 99.5625 MHz DDR3 app clocks.
constexpr uint64_t cpu_half_period = 531, app_half_period = 320;
#endif
using Pixels = std::array<uint8_t, guest_width * guest_height>;

struct CycleProfile {
    unsigned cycles = 0, retired = 0, spi = 0, ddr_reads = 0;
    unsigned fetch_wait = 0, data_wait = 0, local_wait = 0, sleeping = 0;
    unsigned long blocks = 0;
    std::array<unsigned, 16> steps{};

    void count(unsigned activity, bool retire, unsigned step)
    {
        ++cycles;
        ++steps[step];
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

    unsigned other() const
    {
        return cycles - retired - fetch_wait - data_wait - local_wait - sleeping;
    }

    void report(const char *phase, const CycleProfile &start) const
    {
        std::printf("Profile %s cycles=%u retired=%u ddr_fetch_wait=%u ddr_data_wait=%u "
                    "local_wait=%u sleep=%u other=%u sd_spi_active=%u sd_blocks=%lu ddr_reads=%u\n",
                    phase, cycles - start.cycles, retired - start.retired,
                    fetch_wait - start.fetch_wait, data_wait - start.data_wait,
                    local_wait - start.local_wait, sleeping - start.sleeping,
                    other() - start.other(), spi - start.spi, blocks - start.blocks,
                    ddr_reads - start.ddr_reads);
        static const char *const names[] = {"run", "stack", "jump", "mul_shift", "sequence", "memory",
                                            "port_busy", "redirect_wait", "after_load", "after_redirect",
                                            "starved", "asleep"};
        std::printf("Execute %s", phase);
        for (unsigned i = 0; i < 12; ++i)
            std::printf(" %s=%u", names[i], steps[i] - start.steps[i]);
        std::printf("\n");
        std::fflush(stdout);
    }
};

bool load_frame(const char *path, Pixels &pixels)
{
    FILE *file = std::fopen(path, "rb");
    if (!file)
        return false;
    char header[32];
    const std::string expected = "P5\n240 208\n255\n";
    bool ok = std::fread(header, 1, expected.size(), file) == expected.size() &&
        expected == std::string(header, expected.size()) &&
        std::fread(pixels.data(), 1, pixels.size(), file) == pixels.size() &&
        std::fgetc(file) == EOF;
    return std::fclose(file) == 0 && ok;
}

struct Panel {
    Pixels pixels{}, frame{};
    unsigned active = 0;
    bool previous_clock = false, previous_vsync = true;
    bool captured = false;

    bool step(const Vwikireader_primer20k_stock_soc &soc)
    {
        bool updated = false;
        if (soc.lcd_dclk && !previous_clock) {
            if (previous_vsync && !soc.lcd_vs) {
                if (active == panel_width * panel_height) {
                    auto bounds = std::minmax_element(pixels.begin(), pixels.end());
                    if (*bounds.first != *bounds.second) {
                        frame = pixels;
                        captured = true;
                        updated = true;
                    }
                }
                active = 0;
            }
            if (soc.lcd_de) {
                unsigned x = active % panel_width, y = active / panel_width;
                ++active;
                if (x >= 120 && x < 360 && y >= 32 && y < 240)
                    pixels[(y - 32) * guest_width + x - 120] = soc.lcd_g ? 255 : 0;
            }
            previous_vsync = soc.lcd_vs;
        }
        previous_clock = soc.lcd_dclk;
        return updated;
    }

    bool save(const char *path) const
    {
        if (!captured)
            return false;
        FILE *file = std::fopen(path, "wb");
        if (!file)
            return false;
        std::fprintf(file, "P5\n%u %u\n255\n", guest_width, guest_height);
        bool ok = std::fwrite(frame.data(), 1, frame.size(), file) == frame.size();
        return std::fclose(file) == 0 && ok;
    }
};

// Read the guest image straight from internal RAM, the way the LCD
// controller addresses it. The C33 reference timings poll the frame
// buffer this way, without the panel's scan-out delay.
bool guest_image(const Vwikireader_primer20k_stock_soc &soc, Pixels &pixels)
{
    const auto &r = *soc.rootp;
    uint32_t ps = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__ps;
    uint32_t iram = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__iram;
    uint32_t madd = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__madd;
    uint32_t mladd = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__mladd;
    uint32_t sadd = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__sadd;
    uint32_t ssp = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__ssp;
    uint32_t sep = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__lcd__DOT__sep;
    const auto &ram = r.wikireader_primer20k_stock_soc__DOT__soc__DOT__inferred_ram__DOT__ram;
    if ((ps & 3) != 3)
        return false;
    bool area0 = iram & 1;
    for (unsigned y = 0; y < guest_height; ++y) {
        for (unsigned x = 0; x < guest_width; ++x) {
            unsigned column = x / 32, row = y;
            unsigned x0 = ssp & 0x3ff, y0 = (ssp >> 16) & 0x3ff, x1 = sep & 0x3ff, y1 = (sep >> 16) & 0x3ff;
            bool pip = (ssp >> 31) && column >= x0 && column <= x1 && y >= y0 && y <= y1;
            unsigned stride = pip ? x1 - x0 + 1 : (mladd & 0x3ff) ? mladd & 0x3ff : 8;
            uint32_t base = pip ? sadd : madd;
            if (pip) {
                row -= y0;
                column -= x0;
            }
            uint32_t address = base + 4 * (row * stride + column) + ((x >> 3) & 3);
            int word = -1;
            if (address < 0x2000)
                word = address >> 2;
            else if (area0 && address < 0x5000)
                word = address >> 2;
            else if (!area0 && address >= 0x80000 && address < 0x83000)
                word = 2048 + ((address - 0x80000) >> 2);
            else if (address >= 0x84000 && address < 0x84800)
                word = 5120 + ((address - 0x84000) >> 2);
            bool black = base && word >= 0 &&
                ((ram[word] >> (8 * (address & 3) + 7 - (x & 7))) & 1);
            pixels[y * guest_width + x] = black ? 0 : 255;
        }
    }
    return true;
}

// Model the GT911's ID and first-contact registers on the open-drain I2C bus.
struct TouchPanel {
    enum class Transfer { idle, receive, send };
    struct Key { uint16_t x, y; };
    static constexpr unsigned event_spacing = clock_hz / 20;
    // Clocks between a scripted press and its release, and to the next press.
    unsigned spacing = event_spacing;
    std::vector<Key> keys;
    Transfer transfer = Transfer::idle;
    uint64_t start_tick = 0;
    unsigned event = 0, command_byte = 0, bits = 0;
    unsigned query_tick = 0, article_tick = 0, article_press = 0, article_events = 0;
    uint16_t result_y = 61;
    uint16_t address = 0, x = 0, y = 0;
    uint8_t byte = 0, status = 0;
    bool previous_scl = true, previous_sda = true, sda_low = false;
    bool read_after_ack = false;

    uint8_t read() const
    {
        switch (address) {
        case 0x8140: return '9';
        case 0x8141: case 0x8142: return '1';
        case 0x814e: return status;
        case 0x8150: return uint8_t(x);
        case 0x8151: return uint8_t(x >> 8);
        case 0x8152: return uint8_t(y);
        case 0x8153: return uint8_t(y >> 8);
        default: return 0;
        }
    }

    bool receive()
    {
        switch (command_byte++) {
        case 0:
            read_after_ack = byte == 0xbb;
            return byte == 0xba || read_after_ack;
        case 1: address = uint16_t(byte) << 8; break;
        case 2: address |= byte; break;
        default:
            if (address++ == 0x814e && byte == 0)
                status = 0;
            break;
        }
        return true;
    }

    void step(Vwikireader_primer20k_stock_soc &soc, uint64_t tick)
    {
        // Keep each sample stable until the host acknowledges it by clearing status.
        if (start_tick && !status && event < 2 * keys.size() &&
            tick >= start_tick + uint64_t(event) * spacing) {
            x = keys[event / 2].x;
            y = keys[event / 2].y;
            if (event == 2 * (keys.size() - 1))
                query_tick = unsigned(tick);
            status = (event++ & 1) ? 0x80 : 0x81;
        }
        if (article_tick && event == 2 * keys.size() && !status && article_events < 2 &&
            tick >= article_tick + article_events * event_spacing) {
            x = 120 + 30;
            y = 32 + result_y;
            if (article_events == 0)
                article_press = unsigned(tick);
            status = article_events++ ? 0x80 : 0x81;
        }

        bool scl = !soc.touch_scl_low, sda = !soc.touch_sda_low;
        if (scl && previous_scl && sda != previous_sda) {
            transfer = sda ? Transfer::idle : Transfer::receive;
            command_byte = bits = byte = 0;
            read_after_ack = sda_low = false;
        } else if (scl && !previous_scl) {
            if (transfer == Transfer::receive && bits < 8)
                byte = uint8_t((byte << 1) | sda);
            if (transfer == Transfer::send && bits == 8 && sda)
                transfer = Transfer::idle;
            ++bits;
        } else if (!scl && previous_scl) {
            if (bits == 8 && transfer == Transfer::receive)
                sda_low = receive();
            if (bits == 9) {
                bits = byte = 0;
                sda_low = false;
                if (transfer == Transfer::send)
                    ++address;
                else if (read_after_ack)
                    transfer = Transfer::send;
                read_after_ack = false;
            }
            if (transfer == Transfer::send)
                sda_low = bits < 8 && ((read() >> (7 - bits)) & 1) == 0;
        }
        soc.touch_scl_in = scl;
        soc.touch_sda_in = sda && !sda_low;
        previous_scl = scl;
        previous_sda = sda;
    }
};

// Types text into the console's receive pin, 8N1 at the console's bit rate.
struct Typist {
    std::string text;
    size_t next = 0;
    uint64_t start_tick = 0;
    unsigned bit = 0, elapsed = 0;
    bool sending = false;
    uint16_t frame = 0;

    void step(Vwikireader_primer20k_stock_soc &soc, uint64_t tick)
    {
        if (sending) {
            if (++elapsed == clocks_per_uart_bit) {
                elapsed = 0;
                if (++bit == 10) {
                    sending = false;
                    // Leave the guest time to take each character.
                    start_tick = tick + clock_hz / 300;
                } else {
                    soc.uart_rx = (frame >> bit) & 1;
                }
            }
        } else if (start_tick && tick >= start_tick && next < text.size()) {
            frame = uint16_t(0x200 | (uint8_t(text[next++]) << 1));
            sending = true;
            bit = elapsed = 0;
            soc.uart_rx = 0;
        }
    }
};

struct Ddr3 {
    mem &memory;
#ifdef PRIMER_OPEN_DDR3_SIM
    // Model the memory at the controller/PHY boundary. Decode actual ACT/CAS
    // commands, apply the four byte enables and return four DFI words per BL8.
    unsigned writes = 0, reads = 0, refreshes = 0, training_reads = 0;
    unsigned row[8]{}, active = 0, read_beat = 0, write_beat = 4, read_pipe = 0;
    std::deque<uint32_t> read_queue;
    uint32_t write_addr = 0;

    void prepare(Vwikireader_primer20k_stock_soc &soc, unsigned)
    {
        soc.calibrated = training_reads >= 8;
        soc.valid = (read_pipe >> 1) & 1;
        soc.last = soc.valid && read_beat == 3;
        if (soc.valid) {
            if (read_queue.empty()) fail("read beat without a READ command");
            soc.rdata = mem_read(&memory, read_queue.front() + 4 * read_beat++, 4);
            if (read_beat == 4) {
                read_beat = 0;
                read_queue.pop_front();
            }
        }
    }

    static void fail(const char *msg)
    {
        std::fprintf(stderr, "Open DDR3 simulation: %s\n", msg);
        std::exit(1);
    }

    void accept(const Vwikireader_primer20k_stock_soc &soc)
    {
        read_pipe = ((read_pipe << 1) | soc.rden) & 3;
        if (soc.wren) {
            if (write_beat >= 4) fail("unexpected write beat");
            for (unsigned byte = 0; byte < 4; ++byte)
                if (soc.enables & (1u << byte))
                    mem_write(&memory, write_addr + 4 * write_beat + byte, 1, soc.wdata >> (8 * byte));
            ++write_beat;
        }
        if (!soc.cke || soc.cs_n) return;
        unsigned command = (soc.ras_n << 2) | (soc.cas_n << 1) | soc.we_n;
        unsigned bit = 1u << soc.bank;
        switch (command) {
        case 1: // REF
            if (active) fail("refresh with an active bank");
            ++refreshes;
            break;
        case 3: // ACT
            if (active & bit) fail("ACT on an active bank");
            row[soc.bank] = soc.addr;
            active |= bit;
            break;
        case 4: // WRITE
        case 5: { // READ
            if (!(active & bit) || !(soc.addr & 1024) || (soc.addr & 7))
                fail("invalid auto-precharged BL8 command");
            uint32_t offset = (((row[soc.bank] * 8 + soc.bank) * 1024) + (soc.addr & 1023)) * 2;
            if (offset >= ram_bytes) fail("CAS outside guest memory");
            active &= ~bit;
            if (command == 4) {
                if (write_beat != 4) fail("incomplete write burst");
                write_addr = SDRAM_BASE + offset;
                write_beat = 0;
                ++writes;
            } else {
                if (read_queue.size() >= 2) fail("incomplete read burst");
                read_queue.push_back(SDRAM_BASE + offset);
                if (soc.align) ++training_reads;
                else ++reads;
            }
            break;
        }
        }
    }
#else
    uint32_t read_addr = 0;
    // Application clocks from a read command to the data, 5 unless
    // PRIMER_DDR3_READ_CLOCKS is set.
    unsigned read_clocks = std::getenv("PRIMER_DDR3_READ_CLOCKS") ?
        unsigned(std::strtoul(std::getenv("PRIMER_DDR3_READ_CLOCKS"), nullptr, 10)) : 5;
    unsigned read_delay = 0, writes = 0, reads = 0;

    void prepare(Vwikireader_primer20k_stock_soc &soc, unsigned tick)
    {
        soc.app_calibrated = tick >= 5400;
        soc.app_cmd_ready = tick % 5 != 2;
        soc.app_wr_ready = tick % 7 != 3;
        soc.app_rd_valid = read_delay && --read_delay == 0;
        if (soc.app_rd_valid)
            for (unsigned word = 0; word < 4; ++word)
                soc.app_rdata[word] = mem_read(&memory, read_addr + 4 * word, 4);
    }

    void accept(const Vwikireader_primer20k_stock_soc &soc)
    {
        if (!soc.app_cmd_en)
            return;
        unsigned bank = soc.app_addr >> 24;
        unsigned row = (soc.app_addr >> 10) & 0x3fff;
        unsigned column = soc.app_addr & 0x3ff;
        if (!soc.app_calibrated || !soc.app_cmd_ready || bank > 1 || row >= 8192 ||
            (column & 7) || soc.app_cmd > 1) {
            std::fputs("Invalid DDR3 command\n", stderr);
            std::exit(1);
        }
        // The 1 Gbit x16 chip has 8192 rows and 1024 columns in each bank.
        uint32_t addr = SDRAM_BASE + 2 * ((bank * 8192 + row) * 1024 + column);
        if (soc.app_cmd == 0) {
            if (!soc.app_wr_en || !soc.app_wr_ready) {
                std::fputs("DDR3 write data didn't handshake with its command\n", stderr);
                std::exit(1);
            }
            for (unsigned byte = 0; byte < 16; ++byte)
                if (!(soc.app_mask & (1u << byte)))
                    mem_write(&memory, addr + byte, 1, soc.app_wdata[byte / 4] >> (8 * (byte % 4)));
            ++writes;
        } else {
            if (read_delay || soc.app_wr_en) {
                std::fputs("Unexpected overlapping DDR3 transaction\n", stderr);
                std::exit(1);
            }
            read_addr = addr;
            read_delay = read_clocks;
            ++reads;
        }
    }
#endif
};
#ifdef PRIMER_ETHERNET_SIM
// The RTL8201F of the Dock: the MDIO registers of a PHY at address 1 with
// the link up, and RMII frames to and from the user-mode network of wremu
// (ethernet.c), which answers DHCP and reaches the host at 10.0.2.2.
struct RmiiPhy {
    uint16_t regs[32] = {0x3100, 0x786d, 0x001c, 0xc816, 0x01e1, 0x45e1};
    unsigned ones = 0, count = 0;
    uint32_t shift = 0;
    uint16_t header = 0, data = 0;
    bool framed = false, drive = false, out = true, last_mdc = false;

    std::deque<std::vector<uint8_t>> inbound;
    std::vector<uint8_t> pairs, sent;
    size_t pair_at = 0;
    unsigned gap = 0, nibble = 0, partial = 0;
    bool synced = false;
    uint64_t now = 0;
    unsigned to_guest = 0, from_guest = 0, bad_crc = 0;

    static uint32_t crc32(const uint8_t *bytes, size_t len)
    {
        uint32_t crc = 0xffffffffu;
        for (size_t i = 0; i < len; ++i) {
            crc ^= bytes[i];
            for (int bit = 0; bit < 8; ++bit)
                crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
        }
        return ~crc;
    }

    static void receive(void *ctx, const uint8_t *frame, size_t len)
    {
        auto &phy = *static_cast<RmiiPhy *>(ctx);
        if (len >= 14 && len <= 1514)
            phy.inbound.emplace_back(frame, frame + len);
    }

    void start()
    {
        if (!ethernet_net_start(receive, this, &now))
            std::exit(2);
    }

    // The management bus, at each CPU clock. The PHY takes each bit on the
    // rising edge of MDC and drives the turnaround and the data of a read
    // after the edges that follow the header.
    void management(Vwikireader_primer20k_stock_soc &soc)
    {
        bool mdc = soc.eth_mdc;
        bool rising = mdc && !last_mdc;
        last_mdc = mdc;
        if (!rising)
            return;
        bool bit = soc.eth_mdio_drive ? soc.eth_mdio_out : drive ? out : true;
        if (!framed) {
            if (bit) {
                ++ones;
            } else {
                framed = ones >= 32;
                count = 1;
                shift = 0;
                ones = 0;
            }
        } else {
            shift = shift << 1 | bit;
            ++count;
            if (count == 14)
                header = shift & 0x3fff;
            bool mine = ((header >> 5) & 31) == 1;
            unsigned reg = header & 31;
            if (count >= 15 && ((header >> 10) & 3) == 2 && mine) {
                if (count == 15) {
                    data = regs[reg];
                    drive = true;
                    out = false;
                } else if (count < 32) {
                    out = data >> 15;
                    data = uint16_t(data << 1 | 1);
                } else {
                    drive = false;
                }
            }
            if (count == 32) {
                if (((header >> 10) & 3) == 1 && mine && (reg == 0 || reg > 3))
                    regs[reg] = reg == 0 ? (shift & 0x7dff) : (shift & 0xffff);
                framed = false;
                ones = 0;
            }
        }
        soc.eth_mdio_in = drive ? out : true;
    }

    // The receive pins, set on the falling edge of the reference clock:
    // 31 preamble pairs, the start pair, the frame padded to 60 bytes and
    // the CRC, then a gap of 12 byte times.
    void drive_receive(Vwikireader_primer20k_stock_soc &soc)
    {
        if (pair_at == pairs.size() && gap)
            --gap;
        if (pair_at == pairs.size() && !gap && !inbound.empty()) {
            std::vector<uint8_t> frame = std::move(inbound.front());
            inbound.pop_front();
            if (frame.size() < 60)
                frame.resize(60, 0);
            uint32_t crc = crc32(frame.data(), frame.size());
            for (int i = 0; i < 4; ++i)
                frame.push_back(uint8_t(crc >> (8 * i)));
            pairs.assign(31, 1);
            pairs.push_back(3);
            for (uint8_t byte : frame)
                for (int i = 0; i < 4; ++i)
                    pairs.push_back((byte >> (2 * i)) & 3);
            pair_at = 0;
            gap = 48;
            ++to_guest;
        }
        bool busy = pair_at < pairs.size();
        soc.eth_crs_dv = busy;
        soc.eth_rxd = busy ? pairs[pair_at++] : 0;
        soc.eth_rx_er = 0;
    }

    // The transmit pins, taken on the rising edge of the reference clock.
    void take_transmit(const Vwikireader_primer20k_stock_soc &soc)
    {
        if (soc.eth_tx_en) {
            if (!synced) {
                synced = soc.eth_txd == 3;
            } else {
                partial |= soc.eth_txd << (2 * nibble);
                if (++nibble == 4) {
                    sent.push_back(uint8_t(partial));
                    partial = 0;
                    nibble = 0;
                }
            }
            return;
        }
        if (synced) {
            if (nibble || sent.size() < 64 || crc32(sent.data(), sent.size()) != 0x2144df1cu) {
                ++bad_crc;
            } else {
                ethernet_net_send(sent.data(), unsigned(sent.size() - 4));
                ++from_guest;
            }
        }
        sent.clear();
        synced = false;
        nibble = 0;
        partial = 0;
    }
};
#endif
} // namespace

int main(int argc, char **argv)
{
    const char *query = "apple";
    // --run keeps the guest going after kernel entry for a number of CPU
    // clocks, or until --until's text appears on the console.
    uint64_t run_limit = 0;
    const char *until = nullptr, *type_after = nullptr, *taps_after = nullptr, *trace_after = nullptr;
    Typist typist;
    TouchPanel touch;
    while (argc > 2) {
        std::string option = argv[1];
        if (option == "--query") {
            query = argv[2];
        } else if (option == "--result-row") {
            char *end;
            long row = std::strtol(argv[2], &end, 10);
            if (*end || row < 1 || row > 5) {
                std::fputs("The search result row must be between 1 and 5\n", stderr);
                return 2;
            }
            touch.result_y = uint16_t(23 + 19 * row);
        } else if (option == "--run") {
            run_limit = std::strtoull(argv[2], nullptr, 10);
        } else if (option == "--until") {
            until = argv[2];
        } else if (option == "--type") {
            // Text for the console, sent once --type-after's text shows.
            typist.text = argv[2];
        } else if (option == "--trace-after") {
            trace_after = argv[2];
        } else if (option == "--type-after") {
            type_after = argv[2];
        } else if (option == "--taps") {
            // Guest coordinates "x,y x,y ...", tapped once --taps-after's
            // text shows on the console.
            const char *at = argv[2];
            while (*at) {
                char *end;
                long x = std::strtol(at, &end, 10);
                long y = *end == ',' ? std::strtol(end + 1, &end, 10) : -1;
                if (x < 0 || x >= 240 || y < 0 || y >= 208) {
                    std::fputs("Taps are x,y pairs inside 240x208\n", stderr);
                    return 2;
                }
                touch.keys.push_back({uint16_t(120 + x), uint16_t(32 + y)});
                at = *end ? end + 1 : end;
            }
        } else if (option == "--taps-after") {
            taps_after = argv[2];
        } else if (option == "--tap-spacing-ms") {
            touch.spacing = unsigned(std::strtoul(argv[2], nullptr, 10)) * (clock_hz / 1000);
        } else {
            break;
        }
        argc -= 2;
        argv += 2;
    }
    if (argc < 3 || argc > 6) {
        std::fputs("usage: primer-stock-test [--query TEXT] [--result-row N] [--run CLOCKS [--until TEXT]] card.img output.pgm "
                   "[keyboard.pgm [typed.pgm [article.pgm]]]\n", stderr);
        return 2;
    }
    bool check_ui = argc >= 4, check_touch = argc >= 5, check_article = argc == 6;
    if (check_touch) {
        if (!*query) {
            std::fputs("The search query must contain at least one key\n", stderr);
            return 2;
        }
        for (const char *ch = query; *ch; ++ch) {
            int x, y;
            if (!touch_key_pos(*ch, &x, &y)) {
                std::fprintf(stderr, "The reader keyboard can't type byte 0x%02x\n", unsigned(uint8_t(*ch)));
                return 2;
            }
            touch.keys.push_back({uint16_t(120 + x), uint16_t(32 + y)});
        }
    }
    Pixels keyboard, typed, article;
    if ((check_ui && !load_frame(argv[3], keyboard)) ||
        (check_touch && !load_frame(argv[4], typed)) ||
        (check_article && !load_frame(argv[5], article))) {
        std::fputs("Expected 240×208 binary PGM reference images\n", stderr);
        return 2;
    }
    constexpr unsigned first_keyboard_pixel = 126 * guest_width;
    if (check_article && (article == keyboard ||
        std::equal(typed.begin() + first_keyboard_pixel, typed.end(), article.begin() + first_keyboard_pixel))) {
        std::fputs("The article reference still shows the search keyboard\n", stderr);
        return 2;
    }
    mem memory{};
    SpiCard<Vwikireader_primer20k_stock_soc> card;
    if (!mem_init_with_sdram(&memory, ram_bytes) || !sd_attach(&memory, &card.device, argv[1], nullptr, nullptr, true))
        return 2;
    // The image stays untouched: guest writes are kept in memory.
    sd_volatile_writes(&card.device);

    VerilatedContext context;
    Vwikireader_primer20k_stock_soc soc(&context);
    Ddr3 ddr{memory};
    Console console{clocks_per_uart_bit};
    Panel panel;
    CycleProfile profile, from_tap;
    soc.app_clk = 0;
    soc.reset_n = 0;
    soc.buttons = 0;
    soc.uart_rx = 1;
    soc.touch_rx = 1;
    soc.touch_scl_in = 1;
    soc.touch_sda_in = 1;
    soc.sd_miso = 1;
    soc.eth_mdio_in = 1;
#ifdef PRIMER_ETHERNET_SIM
    RmiiPhy phy;
    phy.start();
#endif

    // Sample boot and article latency every millisecond. The search
    // repaint follows a UI timer, so only check its scanned pixels.
    unsigned keyboard_tick = 0, article_image_tick = 0;
    Pixels image;
    uint32_t last_pc = 0;
    std::array<uint32_t, 48> recent_pc{};
    size_t recent_at = 0;
    bool rom_reported = false;
    std::array<uint32_t, 64> region_from{}, region_to{};
    std::array<uint64_t, 64> region_tick{};
    size_t region_at = 0;
    bool kernel_started = false;
    int result = 1;
    uint64_t limit = run_limit ? run_limit : check_ui ? 660'000'000 : 220'000'000;
    size_t until_seen = 0;
    // Offset the app clock so its edges always fall between CPU edges.
    uint64_t app_edge = 1;
    unsigned app_tick = 0;
#ifdef PRIMER_ETHERNET_SIM
    // The 50 MHz reference clock of the PHY, on edges of its own.
    constexpr uint64_t eth_half_period = cpu_half_period * 6 / 5;
    uint64_t eth_edge = 2;
#endif
    auto advance_app = [&](uint64_t cpu_edge) {
        for (;;) {
#ifdef PRIMER_ETHERNET_SIM
            if (eth_edge < cpu_edge && eth_edge <= app_edge) {
                if (soc.eth_clk)
                    phy.drive_receive(soc);
                soc.eth_clk = !soc.eth_clk;
                soc.eval();
                if (soc.eth_clk)
                    phy.take_transmit(soc);
                eth_edge += eth_half_period;
                continue;
            }
#endif
            if (app_edge >= cpu_edge)
                break;
            if (!soc.app_clk) {
                ddr.prepare(soc, app_tick++);
                soc.eval();
                ddr.accept(soc);
            }
            soc.app_clk = !soc.app_clk;
            soc.eval();
            app_edge += app_half_period;
        }
    };
    // The stock UI checks finish well inside 32 bits of clocks, and their
    // reports use the narrow count.
    for (uint64_t wide_tick = 0; wide_tick != limit; ++wide_tick) {
        unsigned tick = unsigned(wide_tick);
        soc.clk = 0;
        if (wide_tick == 8)
            soc.reset_n = 1;
        soc.eval();
        uint64_t cpu_rising = wide_tick * (2 * cpu_half_period) + cpu_half_period;
        advance_app(cpu_rising);
        unsigned activity = soc.profile_activity;
        unsigned step = soc.rootp->wikireader_primer20k_stock_soc__DOT__soc__DOT__core__DOT__profile_step;
        soc.clk = 1;
        soc.eval();
        card.step(soc);
        touch.step(soc, wide_tick);
        typist.step(soc, wide_tick);
        console.step(soc.uart_tx);
#ifdef PRIMER_ETHERNET_SIM
        phy.management(soc);
        phy.now = wide_tick;
        if (wide_tick % 30000 == 0)
            ethernet_net_poll(0);
#endif
        bool new_frame = panel.step(soc);
        advance_app(cpu_rising + cpu_half_period);
        if (wide_tick != 0)
            profile.count(activity, soc.retire_valid, step);
        if (touch.article_press == tick || new_frame || !kernel_started) {
            profile.blocks = card.device.blocks_read;
            profile.ddr_reads = ddr.reads;
        }
        if (touch.article_press == tick)
            from_tap = profile;
        if (check_ui && kernel_started && tick % (clock_hz / 1000) == 0) {
            if (touch.article_press && !article_image_tick && guest_image(soc, image) && image == article)
                article_image_tick = tick;
            else if (!touch.query_tick && !keyboard_tick && guest_image(soc, image) && image == keyboard)
                keyboard_tick = tick;
        }
        if (wide_tick < 16)
            continue;
        if (!(soc.led_n & 2)) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", last_pc);
            break;
        }
        if (soc.retire_valid) {
            // A guest that returns to the boot ROM after kernel entry has
            // reset itself: show how it got there.
            recent_pc[recent_at++ % recent_pc.size()] = soc.retire_pc;
            if (run_limit && kernel_started && !rom_reported && (soc.retire_pc >> 16) == 0x00c0) {
                rom_reported = true;
                std::printf("\n[guest entered the boot ROM at %llu cycles; retired PCs, oldest first:", (unsigned long long)wide_tick);
                for (size_t i = 0; i < recent_pc.size(); ++i)
                    std::printf(" %08x", recent_pc[(recent_at + i) % recent_pc.size()]);
                std::printf("]\n");
            }
            // Moves between 64 KiB regions, for --trace-after.
            if ((soc.retire_pc >> 16) != (last_pc >> 16)) {
                region_from[region_at % region_from.size()] = last_pc;
                region_to[region_at % region_from.size()] = soc.retire_pc;
                region_tick[region_at++ % region_from.size()] = wide_tick;
            }
            last_pc = soc.retire_pc;
            if (!kernel_started && last_pc >= SDRAM_BASE && last_pc < SDRAM_BASE + ram_bytes) {
                auto entry = console.text.find("EXEC: ");
                unsigned printed = entry == std::string::npos ? 0 :
                    std::strtoul(console.text.c_str() + entry + 6, nullptr, 10);
                if (console.text.find("load: kernel.elf") == std::string::npos ||
                    printed != last_pc || card.device.blocks_read == 0 ||
                    ddr.writes == 0 || ddr.reads == 0 || !panel.captured) {
                    std::fprintf(stderr, "Boot didn't verify at %08x (announced %08x, %lu SD blocks, frame %d)\n",
                                 last_pc, printed, card.device.blocks_read, panel.captured);
                    break;
                }
                std::printf("\nStock loader reached kernel entry %08x from SD (%lu blocks, %u cycles, %u DDR3 writes and %u reads)\n",
                            last_pc, card.device.blocks_read, tick, ddr.writes, ddr.reads);
                profile.report("loader", {});
                kernel_started = true;
                // Console text from before kernel entry doesn't count for the markers.
                until_seen = console.text.size();
                if (!check_ui && !run_limit) {
                    result = 0;
                    break;
                }
            }
        }
        if (run_limit && kernel_started) {
            auto shown = [&](const char *text) {
                size_t from = until_seen > std::strlen(text) ? until_seen - std::strlen(text) : 0;
                return console.text.find(text, from) != std::string::npos;
            };
            bool grew = console.text.size() != until_seen;
            if (grew && type_after && shown(type_after)) {
                std::printf("\n[typing starts at %llu cycles]\n", (unsigned long long)wide_tick);
                typist.start_tick = wide_tick + clock_hz;
                type_after = nullptr;
            }
            if (grew && taps_after && shown(taps_after)) {
                std::printf("\n[taps start at %llu cycles]\n", (unsigned long long)wide_tick);
                touch.start_tick = wide_tick + clock_hz / 2;
                taps_after = nullptr;
            }
            if (grew && trace_after && shown(trace_after)) {
                std::printf("\n[moves between 64 KiB regions before \"%s\", oldest first]\n", trace_after);
                for (size_t i = 0; i < region_from.size(); ++i) {
                    size_t at = (region_at + i) % region_from.size();
                    std::printf("  %llu: %08x -> %08x\n", (unsigned long long)region_tick[at], region_from[at], region_to[at]);
                }
                trace_after = nullptr;
            }
            if (grew) {
                bool done = until && shown(until);
                until_seen = console.text.size();
                if (done) {
                    std::printf("\nConsole showed \"%s\" after %llu cycles\n", until, (unsigned long long)wide_tick);
                    profile.report("run", {});
                    result = 0;
                    break;
                }
            }
            if (wide_tick == limit - 1 && !until) {
                profile.report("run", {});
                result = 0;
                break;
            }
        }
        if (kernel_started && new_frame) {
            if (touch.article_press && panel.frame == article) {
                std::printf("Stock article screen matches after tapping the result for %s "
                            "(%u cycles from tap, %u total, %u DDR3 reads)\n",
                            query, tick - touch.article_press, tick, ddr.reads);
                std::printf("Frame buffer held the article %u cycles after the tap\n",
                            article_image_tick - touch.article_press);
                profile.report("article", from_tap);
                result = 0;
                break;
            }
            if (touch.query_tick && !touch.article_tick && panel.frame == typed) {
                std::printf("Stock search screen matches after typing %s on the GT911 panel\n", query);
                if (!check_article) {
                    result = 0;
                    break;
                }
                touch.article_tick = tick + TouchPanel::event_spacing;
            }
            if (!touch.start_tick && panel.frame == keyboard) {
                std::printf("Stock search keyboard matches the reference framebuffer "
                            "(%u cycles, %u DDR3 reads)\n", tick, ddr.reads);
                std::printf("Frame buffer held the keyboard after %u cycles\n", keyboard_tick);
                profile.report("boot", {});
                if (!check_touch) {
                    result = 0;
                    break;
                }
                touch.start_tick = tick + TouchPanel::event_spacing;
            }
        }
        if (wide_tick == limit - 1)
            std::fprintf(stderr, "Boot timed out at PC %08x after %lu SD commands (sleeping %d)\n",
                         last_pc, card.device.commands, !(soc.led_n & 1));
    }
    if (panel.captured && !panel.save(argv[2]))
        result = 1;
#ifdef PRIMER_ETHERNET_SIM
    std::printf("Ethernet PHY: %u frames from the guest, %u to the guest, %u with a bad CRC or length\n",
                phy.from_guest, phy.to_guest, phy.bad_crc);
#endif
    soc.final();
    sd_close(&card.device);
    mem_free(&memory);
    return result;
}
