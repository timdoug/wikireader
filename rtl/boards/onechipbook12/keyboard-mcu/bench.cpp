// The keyboard firmware, in the model of the controller, with the FPGA side of
// the link (../keyboard.sv) in Verilator and a guest that handles the
// interrupt of the keyboard port.
//
//   bench image.bin scenario
//
// Each line of the scenario is "<ms> <command> [arguments]", numbers in hex
// unless marked:
//   down K | up K | tap K [ms, decimal]   a key of the matrix
//   batt MV | vcc MV | chg 0/1            battery and supply voltage (decimal)
//   ser XX | brk                          a byte or a break on the USB port
//   type TEXT                             bytes at 115200 baud, \n at _
//   ee ADDRESS XX                         preset a byte of data flash
//   hello                                 a driver starts: it enables the port
//   send TYPE D0 D1                       a message of the guest
//   print TEXT                            serial messages of the guest
//   stall 0/1                             the guest stops reading
//   fpga 0/1                              0 holds the FPGA in reset
//   cut 0/1                               1 disconnects the data line
//   noise N                               a bit in N is wrong (decimal), 0 ends
//   end
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <string>

#include "Vonechipbook12_keyboard.h"
#include "stc8.h"

namespace {
constexpr double fpga_hz = 42'954'545;
constexpr double ratio = fpga_hz / STC8_HZ;
Vonechipbook12_keyboard top;
double now() { return stc8_cycles() * 1000.0 / STC8_HZ; }

struct Guest {
    std::deque<uint32_t> out;
    bool flag = false, stalled = false, enabled = false;
    uint64_t at = 0;
    int step = 0;                          // of the handler, 0 outside
    uint32_t control = 0;
    void write(int word, uint32_t v) { top.access = 1; top.write = 1; top.word = word; top.wdata = v; }
    void enable() { write(1, control = enabled ? 1 | (out.empty() ? 0 : 2) : 0); }
    // At most one access a clock, with pauses between them.
    void clock(uint64_t t)
    {
        top.access = top.write = 0;
        if (top.irq) flag = true;
        if (t < at) return;
        if (wake) { wake = false; enable(); return; }
        if (step == 0 && flag && !stalled) { flag = false; step = 1; at = t + 300; return; }
        if (step == 1) {
            at = t + 40;
            top.access = 1; top.word = 0; top.eval();
            uint32_t v = top.rdata;
            if (v >> 31) {
                unsigned type = v >> 16 & 63, a = v & 255, b = v >> 8 & 255;
                if (type == 1) std::printf("%10.2f  KEY %02X %u\n", now(), a, b);
                else if (type >= 6 && type <= 7) std::printf("%10.2f  SERIAL %02X%s\n", now(), a,
                                                            type == 7 ? (" " + hex(b)).c_str() : "");
                else std::printf("%10.2f  MSG %u %02X %02X\n", now(), type, a, b);
                return;
            }
            top.word = 1; top.eval();
            if ((top.rdata & 0x202) == 0x202) {
                if (out.empty()) { enable(); step = 0; }
                else { write(0, out.front()); out.pop_front(); }
            } else { top.access = 0; step = 0; }
        }
    }
    static std::string hex(unsigned b) { char s[4]; std::snprintf(s, 4, "%02X", b); return s; }
    bool wake = false;
    void send(uint32_t v) { out.push_back(v); wake = true; }
};

// The reports of the touch panel: six bytes at 9600 baud, 0xaa first.
struct Touch {
    static constexpr int bit = int(fpga_hz / 9600 + .5);
    int phase = -1, bits = 0, count = 0;
    unsigned value = 0, bytes[6];
    void clock()
    {
        if (phase < 0) { if (!top.touch_rx) { phase = bit + bit / 2; bits = 0; value = 0; } return; }
        if (--phase) return;
        phase = bit;
        if (bits < 8) { value |= top.touch_rx << bits++; return; }
        phase = -1;
        if (!top.touch_rx) std::printf("%10.2f  TOUCH without a stop bit\n", now());
        bytes[count++] = value;
        if (count < 6) return;
        count = 0;
        if (bytes[0] != 0xaa) std::printf("%10.2f  TOUCH starts with %02X\n", now(), bytes[0]);
        std::printf("%10.2f  TOUCH %u %u %u\n", now(), bytes[5], bytes[1] << 6 | bytes[2] >> 1, bytes[3] << 6 | bytes[4] >> 1);
    }
};

Guest guest;
Touch touch;
std::mt19937 random_bits(7);
bool cut = false, fpga_on = true;
unsigned noise = 0;
uint64_t clocks = 0, active = 0, exchanges = 0;
unsigned state = ~0u;
double contention = 0;

// The FPGA up to the time of the controller. Its clock is skipped while the
// link, the guest and the touch report are idle.
void fpga()
{
    uint64_t target = uint64_t(stc8_cycles() * ratio);
    static int last_clock = 1;
    int c = stc8_link_clock(), out = stc8_link_out();
    if (c != last_clock) { last_clock = c; active = target + 5000; }
    bool wrong = noise && random_bits() % noise == 0;
    bool wrong_clock = wrong && random_bits() % 8 == 0;
    if (target > active && !guest.flag && !guest.wake && !guest.step) { clocks = target; return; }
    while (clocks < target) {
        ++clocks;
        int driven = top.link_data_drive && !cut ? top.link_data_out : 1;
        if (top.link_data_drive && !cut && !out && driven) contention += 1e6 / fpga_hz;
        top.link_clk = c ^ wrong_clock;
        top.link_data_in = (cut ? 1 : out && driven) ^ wrong;
        top.reset = !fpga_on;
        top.clk = 0; top.eval();
        guest.clock(clocks);
        top.clk = 1; top.eval();
        touch.clock();
        if (!top.touch_rx) active = clocks + 50000;
        unsigned s = top.buttons | top.pointer_shown << 3 | top.pointer_x << 8 | top.pointer_y << 16;
        if (s != state) {
            state = s;
            std::printf("%10.2f  STATE %u %u %u %u\n", now(), top.buttons, top.pointer_shown, top.pointer_x, top.pointer_y);
        }
    }
    stc8_link_in = (top.link_data_drive && !cut ? top.link_data_out : 1) ^ wrong;
}
} // namespace

int main(int argc, char **argv)
{
    if (argc != 3 || !stc8_load(argv[1])) return 2;
    FILE *f = std::fopen(argv[2], "r");
    if (!f) return 2;
    top.link_clk = top.link_data_in = 1;
    top.reset = 1;
    for (int i = 0; i < 20; ++i) { top.clk = i & 1; top.eval(); }
    double up[128] = {};                   // when a tapped key goes up
    uint64_t due = 0;                      // the next of these or typed bytes
    std::deque<std::pair<double, int>> typed;
    static char line[4000];
    while (std::fgets(line, sizeof line, f)) {
        double t, d = 0;
        char cmd[20];
        unsigned a = 0, b = 0, c = 0;
        int at = 0;
        if (std::sscanf(line, "%lf %19s%n", &t, cmd, &at) < 2) continue;
        due = 0;
        uint64_t until = uint64_t(std::ceil(t * STC8_HZ / 1000));
        while (stc8_cycles() < until && !stc8_ended) {
            stc8_step();
            fpga();
            if (stc8_cycles() < due) continue;
            double next = 1e9;
            for (int k = 0; k < 128; ++k)
                if (up[k] && now() >= up[k]) { up[k] = 0; stc8_keys[k] = 0; }
                else if (up[k]) next = std::min(next, up[k]);
            if (!typed.empty() && now() >= typed.front().first) {
                stc8_serial(typed.front().second, 1);
                typed.pop_front();
            }
            if (!typed.empty()) next = std::min(next, typed.front().first);
            due = uint64_t(next * STC8_HZ / 1000);
        }
        if (stc8_ended) break;
        const char *rest = line + at;
        std::string text(rest + (*rest == ' '));
        while (!text.empty() && text.back() == '\n') text.pop_back();
        for (char &x : text) if (x == '_') x = '\n';
        std::string command = cmd;
        std::sscanf(rest, "%x %x %x", &a, &b, &c);
        std::sscanf(rest, "%*x %lf", &d);
        std::printf("%10.2f  ## %s", now(), line);
        if (command == "down") stc8_keys[a] = 1;
        else if (command == "up") stc8_keys[a] = 0;
        else if (command == "tap") { stc8_keys[a] = 1; up[a] = now() + (d ? d : 60); }
        else if (command == "batt") stc8_battery = std::atoi(rest);
        else if (command == "vcc") stc8_supply = std::atoi(rest);
        else if (command == "chg") stc8_charging = a;
        else if (command == "ser") stc8_serial(a, 1);
        else if (command == "brk") stc8_serial(0, 0);
        else if (command == "type") for (size_t i = 0; i < text.size(); ++i) typed.push_back({now() + i * 10 / 115.2, text[i]});
        else if (command == "ee") stc8_flash(a, b);
        else if (command == "hello") { guest.enabled = true; guest.send(1 << 16); }
        else if (command == "send") guest.send(a << 16 | c << 8 | b);
        else if (command == "print")
            for (size_t i = 0; i < text.size(); i += 2)
                guest.send(i + 1 < text.size() ? 7 << 16 | uint8_t(text[i + 1]) << 8 | uint8_t(text[i]) : 6 << 16 | uint8_t(text[i]));
        else if (command == "stall") guest.stalled = a;
        else if (command == "fpga") {
            fpga_on = a;
            active = uint64_t(stc8_cycles() * ratio) + 10000;
            if (!a) { guest = Guest(); touch = Touch(); }
        } else if (command == "cut") cut = a;
        else if (command == "noise") noise = std::atoi(rest);
        else if (command == "end") break;
        else { std::fprintf(stderr, "unknown command %s", line); return 2; }
    }
    std::printf("Interrupts up to %.1f us; stack up to %02X; both ends drive the data line for %.2f us\n",
                stc8_interrupt_us, stc8_stack, contention);
    return 0;
}
