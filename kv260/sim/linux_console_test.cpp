// Check both ends of the register-level Linux console independently of
// Linux, including transfers while the opposite end is stalled.
#include "Vkv260_linux_console.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>

namespace {
Vkv260_linux_console console;
unsigned clocks;

void check(bool ok, const char *reason)
{
    if (!ok) {
        std::fprintf(stderr, "console test at clock %u: %s\n", clocks, reason);
        std::exit(1);
    }
}

void tick()
{
    console.clk = 1;
    console.eval();
    console.clk = 0;
    console.eval();
    ++clocks;
}

void reset()
{
    console.reset = 1;
    console.access = console.host_push = console.host_pop = 0;
    tick();
    console.reset = 0;
    console.enable = 1;
}

uint8_t read_reg(unsigned addr)
{
    console.access = console.write = 0;
    console.addr = addr;
    console.eval();
    return console.rdata;
}

void write_reg(unsigned addr, uint8_t data)
{
    console.access = console.write = 1;
    console.addr = addr;
    console.wdata = data;
    tick();
    console.access = console.write = 0;
}
}

int main()
{
    reset();
    for (int reg = 3; reg <= 7; ++reg)
        write_reg(reg, 0x50 + reg);
    for (int reg = 3; reg <= 7; ++reg)
        check(read_reg(reg) == 0x50 + reg, "configuration readback");
    console.enable = 0;
    write_reg(3, 0);
    check(!read_reg(3), "clock gate");
    console.enable = 1;
    check(read_reg(3) == 0x53, "write while gated");

    // Stall both consumers until both FIFOs are full, then randomly
    // drain and refill across many pointer wraps. Check each RX event
    // against the byte exposed to the guest on the following clock.
    std::deque<uint8_t> rx, tx;
    std::mt19937 random(0xc33);
    unsigned arrivals = 0, consumed = 0;
    for (unsigned i = 0; i < 102000; ++i) {
        bool fill = i < 1200, drain = i >= 100000;
        uint8_t status = read_reg(2);
        bool ready = status & 2, valid = status & 1;
        check(!console.overflow, "unexpected overflow");
        check(console.host_full == (rx.size() == 256u + valid), "RX flow control");
        check(!ready == (tx.size() == 1024u + console.host_valid), "TX flow control");
        if (i == 1200)
            check(console.host_full && !ready, "full queues");
        if (valid)
            check(!rx.empty() && read_reg(1) == rx.front(), "RX order");
        if (console.host_valid)
            check(!tx.empty() && console.host_rdata == tx.front(), "TX order");

        bool read = !fill && valid && (drain || (random() & 1));
        bool write = !drain && ready && !read && (fill || (random() & 1));
        console.access = read || write;
        console.write = write;
        console.addr = read ? 1 : 0;
        console.wdata = random();
        console.host_pop = !fill && (drain || (random() & 1));
        console.host_push = !drain && !console.host_full && (fill || (random() & 1));
        console.host_wdata = random();
        console.eval();
        check((console.events & 5) == (write ? 4 : 0), "TX or error event");
        if (console.events & 2) ++arrivals;
        if (read) {
            rx.pop_front();
            ++consumed;
        }
        if (console.host_pop && console.host_valid) tx.pop_front();
        if (console.host_push) rx.push_back(console.host_wdata);
        if (write) tx.push_back(console.wdata);
        tick();
        check(arrivals == consumed + (read_reg(2) & 1), "RX event count");
    }
    check(rx.empty() && tx.empty(), "drain");
    console.host_pop = 0;
    for (unsigned i = 0; i < 1026; ++i)
        write_reg(0, i);
    check(console.overflow, "sticky overflow");
    reset();
    check(read_reg(2) == 2 && !console.overflow && !console.host_valid, "reset");
    std::puts("Linux console FIFO tests passed");
}
