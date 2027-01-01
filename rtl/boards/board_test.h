// Models shared by the board test benches (Verilator): SDR SDRAM, an SD card
// on SPI pins, the console UART and the MBR loader's announcement of
// Grifo's entry. Model is the Verilated system with the pins each model
// drives and samples.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

extern "C" {
#include "sdcard.h"
}

[[noreturn]] inline void sdram_fail(const char *what, uint64_t edge)
{
    std::fprintf(stderr, "SDRAM model: %s at clock %llu\n", what, (unsigned long long)edge);
    std::exit(1);
}

// 256 Mbit x16 SDR SDRAM (4 banks, 8192 rows, 512 columns) at CAS latency
// 2, sampled on each rising CPU clock edge. Each read beat is on the pins
// from just before the rising edge that CAS latency 2 alone puts it at
// until just before the next. A rising-edge capture takes it at that edge,
// and a falling-edge capture (MiSTer's system.sv) between the two. On the
// MiSTer, the SDRAM clock's phase moves that window later, keeping the
// falling edge inside it. The model checks the command timing for the
// board's clock (tRCD and tRP of two clocks, tWR of two, tRAS and tRC as
// given, tRC from a REFRESH to the next ACTIVE or REFRESH), the refresh
// interval, and bus turnaround.
template <class Model>
struct Sdram {
    const unsigned clock_hz, t_ras, t_rc;
    std::vector<uint16_t> cells = std::vector<uint16_t>(size_t(1) << 24, 0x5a5a);
    struct Beat { uint64_t edge; uint32_t cell; };
    std::deque<Beat> beats;
    int open_row[4] = {-1, -1, -1, -1};
    uint64_t activated[4]{}, precharged[4]{}, written[4]{};
    uint64_t edge = 0, last_refresh = 0, longest_refresh_gap = 0;
    unsigned dqm[3]{3, 3, 3};
    unsigned refreshes = 0, reads = 0, writes = 0;
    bool configured = false;
    // The board's logic is in reset, which may start the SDRAM again.
    bool resetting = false;

    Sdram(unsigned clock_hz, unsigned t_ras, unsigned t_rc)
        : clock_hz(clock_hz), t_ras(t_ras), t_rc(t_rc) {}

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
            if (edge - activated[bank] < t_ras) sdram_fail("tRAS violated", edge);
            if (edge - written[bank] < 2) sdram_fail("tWR violated", edge);
        }
        open_row[bank] = -1;
        precharged[bank] = edge;
    }

    // Called before each SDRAM clock edge with the pins as the FPGA drives
    // them. With deselect, sd_cs_n is taken as high: a board whose SDRAM
    // clock runs at twice its own gates the chip select to one edge.
    void step(Model &sys, bool deselect = false)
    {
        ++edge;
        dqm[2] = dqm[1];
        dqm[1] = dqm[0];
        dqm[0] = sys.sd_dqm;
        bool driving = !beats.empty() && beats.front().edge == edge;
        if (driving && sys.sd_dq_oe) sdram_fail("both ends drive the data bus", edge);

        unsigned command = ((deselect || sys.sd_cs_n_ram) << 3) | (sys.sd_ras_n << 2) |
                           (sys.sd_cas_n << 1) | sys.sd_we_n;
        unsigned bank = sys.sd_ba, a = sys.sd_a;
        // SDRAM inputs are ignored while CKE is low.
        if (!sys.sd_cke) {
            if (configured && !resetting) sdram_fail("CKE low after initialization", edge);
            // The start sequence follows, whose PRECHARGE closes the rows.
            configured = false;
            refreshes = 0;
            beats.clear();
            command = 0b0111;
        }
        switch (command) {
        case 0b0011: // ACTIVE
            if (!configured) sdram_fail("ACTIVE before the mode register is set", edge);
            if (open_row[bank] >= 0) sdram_fail("ACTIVE on an open bank", edge);
            if (edge - precharged[bank] < 2) sdram_fail("tRP violated", edge);
            if (edge - activated[bank] < t_rc) sdram_fail("tRC violated", edge);
            if (edge - last_refresh < t_rc) sdram_fail("tRC after REFRESH violated", edge);
            open_row[bank] = int(a & 0x1fff);
            activated[bank] = edge;
            break;
        case 0b0101: { // READ
            if (open_row[bank] < 0) sdram_fail("READ on a closed bank", edge);
            if (edge - activated[bank] < 2) sdram_fail("tRCD violated", edge);
            drop_beats_from(edge + 2);
            unsigned column = a & 0x1ff;
            for (unsigned k = 0; k < 8; ++k)
                beats.push_back({edge + 2 + k, cell(bank, (column & ~7u) | ((column + k) & 7))});
            ++reads;
            break;
        }
        case 0b0100: { // WRITE, single location
            if (open_row[bank] < 0) sdram_fail("WRITE on a closed bank", edge);
            if (edge - activated[bank] < 2) sdram_fail("tRCD violated", edge);
            if (!sys.sd_dq_oe) sdram_fail("WRITE without data", edge);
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
                if (open_row[b] >= 0) sdram_fail("REFRESH with an open bank", edge);
            if (edge - last_refresh < t_rc) sdram_fail("tRC between refreshes violated", edge);
            if (configured) {
                if (edge - last_refresh > longest_refresh_gap)
                    longest_refresh_gap = edge - last_refresh;
                // 8192 refreshes every 64 ms, on average.
                if (edge - last_refresh > clock_hz / 1000 * 64 / 8192 * 2)
                    sdram_fail("refresh interval too long", edge);
            }
            last_refresh = edge;
            ++refreshes;
            break;
        case 0b0000: // LOAD MODE REGISTER
            if (refreshes < 2) sdram_fail("mode set before two refreshes", edge);
            if (a != 0x223) sdram_fail("unexpected mode register value", edge);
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
        if (!beats.empty() && beats.front().edge <= edge) sdram_fail("lost read beat", edge);
    }
};

// The emulator's SD card model (sdcard.h) on the fabric's SPI pins, stepped
// after each rising edge.
template <class Model>
struct SpiCard {
    sdcard device{};
    unsigned bits = 0;
    uint8_t input = 0, output = 0xff;
    bool previous_clock = false, previous_select_n = true;

    // The byte the card sends during the coming exchange. The card model
    // returns it together with the exchange, so it is taken from a copy of
    // the model first. The model's answer depends on the host's byte only
    // while it collects a command or a data block, and it answers all-ones
    // then.
    uint8_t coming()
    {
        if (device.receiving || device.collecting)
            return 0xff;
        sdcard copy = device;
        return sd_spi_exchange(&copy, 0xff);
    }

    void step(Model &sys)
    {
        if (sys.sd_cs_n) {
            if (!previous_select_n)
                sd_spi_deselect(&device);
            bits = 0;
            input = 0;
            output = 0xff;
            sys.sd_miso = 1;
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

// The console UART's receiver, stepped once a clock with the TX pin. Each
// byte is added to text and printed.
struct Console {
    const unsigned clocks_per_bit;
    std::string text;
    unsigned elapsed = 0, bits = 0;
    uint8_t byte = 0;
    bool receiving = false, previous_tx = true;

    explicit Console(unsigned clocks_per_bit) : clocks_per_bit(clocks_per_bit) {}

    void step(bool tx)
    {
        if (!receiving) {
            if (previous_tx && !tx) {
                receiving = true;
                elapsed = clocks_per_bit + clocks_per_bit / 2;
                bits = 0;
                byte = 0;
            }
        } else if (--elapsed == 0) {
            if (bits < 8) {
                byte |= uint8_t(tx << bits++);
                elapsed = clocks_per_bit;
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

    // The entry address the MBR loader printed after "EXEC: ", or 0.
    uint32_t announced_entry() const
    {
        auto entry = text.find("EXEC: ");
        return entry == std::string::npos ? 0 :
            uint32_t(std::strtoul(text.c_str() + entry + 6, nullptr, 10));
    }

    // Whether the loader read kernel.elf and announced pc as its entry.
    bool loaded_kernel_at(uint32_t pc) const
    {
        return text.find("load: kernel.elf") != std::string::npos && announced_entry() == pc;
    }

    // Whether text has shown until since the last call, which searched up
    // to seen; seen moves to the end of text.
    bool shows_since(const char *until, size_t &seen) const
    {
        if (text.size() == seen)
            return false;
        size_t from = seen > std::strlen(until) ? seen - std::strlen(until) : 0;
        seen = text.size();
        return text.find(until, from) != std::string::npos;
    }
};
