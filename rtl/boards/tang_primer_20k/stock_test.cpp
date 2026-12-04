// Boot the native board fabric against an SD card image and a DDR3 port model.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "Vwikireader_primer20k_stock_soc.h"
extern "C" {
#include "sdcard.h"
#include "touch.h"
}

namespace {
constexpr unsigned panel_width = 480, panel_height = 272;
constexpr unsigned guest_width = 240, guest_height = 208;
constexpr unsigned clocks_per_uart_bit = 469;
// Half-period ratio for the Dock's 27 MHz CPU and 99.5625 MHz DDR3 app clocks.
constexpr uint64_t cpu_half_period = 118, app_half_period = 32;
using Pixels = std::array<uint8_t, guest_width * guest_height>;

struct CycleProfile {
    unsigned cycles = 0, retired = 0, spi = 0, ddr_reads = 0;
    unsigned fetch_wait = 0, data_wait = 0, local_wait = 0, sleeping = 0;
    unsigned long blocks = 0;

    void count(unsigned activity, bool retire)
    {
        ++cycles;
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

struct Card {
    sdcard device{};
    unsigned bits = 0;
    uint8_t input = 0, output = 0xff;
    bool previous_clock = false, previous_select_n = true;

    void step(Vwikireader_primer20k_stock_soc &soc)
    {
        if (soc.sd_cs_n) {
            if (!previous_select_n)
                sd_spi_deselect(&device);
            bits = 0;
            input = 0;
            output = 0xff;
            soc.sd_miso = 1;
        } else if (soc.sd_clk && !previous_clock) {
            input = uint8_t((input << 1) | soc.sd_mosi);
            if (++bits == 8) {
                // The next byte carries the card's response. The extra idle
                // byte before a command response is within the SPI protocol.
                output = sd_spi_exchange(&device, input);
                bits = 0;
            }
        } else if ((!soc.sd_clk && previous_clock) || previous_select_n) {
            soc.sd_miso = (output >> (7 - bits)) & 1;
        }
        previous_clock = soc.sd_clk;
        previous_select_n = soc.sd_cs_n;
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

// Model the GT911's ID and first-contact registers on the open-drain I2C bus.
struct TouchPanel {
    enum class Transfer { idle, receive, send };
    struct Key { uint16_t x, y; };
    static constexpr unsigned event_spacing = 1'350'000;
    std::vector<Key> keys;
    Transfer transfer = Transfer::idle;
    unsigned start_tick = 0, event = 0, command_byte = 0, bits = 0;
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

    void step(Vwikireader_primer20k_stock_soc &soc, unsigned tick)
    {
        // Keep each sample stable until the host acknowledges it by clearing status.
        if (start_tick && !status && event < 2 * keys.size() &&
            tick >= start_tick + event * event_spacing) {
            x = keys[event / 2].x;
            y = keys[event / 2].y;
            if (event == 2 * (keys.size() - 1))
                query_tick = tick;
            status = (event++ & 1) ? 0x80 : 0x81;
        }
        if (article_tick && event == 2 * keys.size() && !status && article_events < 2 &&
            tick >= article_tick + article_events * event_spacing) {
            x = 120 + 30;
            y = 32 + result_y;
            if (article_events == 0)
                article_press = tick;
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

struct Ddr3 {
    mem &memory;
    uint32_t read_addr = 0;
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
            read_delay = 5;
            ++reads;
        }
    }
};
} // namespace

int main(int argc, char **argv)
{
    const char *query = "apple";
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
        } else {
            break;
        }
        argc -= 2;
        argv += 2;
    }
    if (argc < 3 || argc > 6) {
        std::fputs("usage: primer-stock-test [--query TEXT] [--result-row N] card.img output.pgm "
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
    Card card;
    if (!mem_init(&memory) || !sd_attach(&memory, &card.device, argv[1], nullptr, nullptr, true))
        return 2;

    VerilatedContext context;
    Vwikireader_primer20k_stock_soc soc(&context);
    Ddr3 ddr{memory};
    Console console;
    Panel panel;
    CycleProfile profile, from_key, from_tap;
    soc.app_clk = 0;
    soc.reset_n = 0;
    soc.buttons = 0;
    soc.uart_rx = 1;
    soc.touch_rx = 1;
    soc.touch_scl_in = 1;
    soc.touch_sda_in = 1;
    soc.sd_miso = 1;

    uint32_t last_pc = 0;
    bool kernel_started = false;
    int result = 1;
    unsigned limit = check_ui ? 300'000'000 : 100'000'000;
    // Offset the app clock so its edges always fall between CPU edges.
    uint64_t app_edge = 1;
    unsigned app_tick = 0;
    auto advance_app = [&](uint64_t cpu_edge) {
        while (app_edge < cpu_edge) {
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
    for (unsigned tick = 0; tick != limit; ++tick) {
        soc.clk = 0;
        if (tick == 8)
            soc.reset_n = 1;
        soc.eval();
        uint64_t cpu_rising = uint64_t(tick) * (2 * cpu_half_period) + cpu_half_period;
        advance_app(cpu_rising);
        unsigned activity = soc.profile_activity;
        soc.clk = 1;
        soc.eval();
        card.step(soc);
        touch.step(soc, tick);
        console.step(soc.uart_tx);
        bool new_frame = panel.step(soc);
        advance_app(cpu_rising + cpu_half_period);
        if (tick != 0)
            profile.count(activity, soc.retire_valid);
        if (touch.query_tick == tick || touch.article_press == tick || new_frame || !kernel_started) {
            profile.blocks = card.device.blocks_read;
            profile.ddr_reads = ddr.reads;
        }
        if (touch.query_tick == tick)
            from_key = profile;
        if (touch.article_press == tick)
            from_tap = profile;
        if (tick < 16)
            continue;
        if (!(soc.led_n & 2)) {
            std::fprintf(stderr, "CPU fault after PC %08x\n", last_pc);
            break;
        }
        if (soc.retire_valid) {
            last_pc = soc.retire_pc;
            if (!kernel_started && last_pc >= SDRAM_BASE && last_pc < SDRAM_BASE + SDRAM_SIZE) {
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
                if (!check_ui) {
                    result = 0;
                    break;
                }
            }
        }
        if (kernel_started && new_frame) {
            if (touch.article_press && panel.frame == article) {
                std::printf("Stock article screen matches after tapping the result for %s "
                            "(%u cycles from tap, %u total, %u DDR3 reads)\n",
                            query, tick - touch.article_press, tick, ddr.reads);
                profile.report("article", from_tap);
                result = 0;
                break;
            }
            if (touch.query_tick && !touch.article_tick && panel.frame == typed) {
                std::printf("Stock search screen matches after typing %s on the GT911 panel "
                            "(%u cycles from final key, %u total, %u DDR3 reads)\n",
                            query, tick - touch.query_tick, tick, ddr.reads);
                profile.report("search", from_key);
                if (!check_article) {
                    result = 0;
                    break;
                }
                touch.article_tick = tick + TouchPanel::event_spacing;
            }
            if (!touch.start_tick && panel.frame == keyboard) {
                std::printf("Stock search keyboard matches the reference framebuffer "
                            "(%u cycles, %u DDR3 reads)\n", tick, ddr.reads);
                profile.report("boot", {});
                if (!check_touch) {
                    result = 0;
                    break;
                }
                touch.start_tick = tick + 1'350'000;
            }
        }
        if (tick == limit - 1)
            std::fprintf(stderr, "Boot timed out at PC %08x after %lu SD commands (sleeping %d)\n",
                         last_pc, card.device.commands, !(soc.led_n & 1));
    }
    if (panel.captured && !panel.save(argv[2]))
        result = 1;
    soc.final();
    sd_close(&card.device);
    mem_free(&memory);
    return result;
}
