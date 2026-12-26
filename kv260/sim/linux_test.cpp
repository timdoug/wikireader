// The C33 Linux machine's fabric (kv260/rtl/kv260_c33_linux.sv) in
// Verilator, with the board's ARM side played here over the simulated
// AXI ports and the PS DDR modelled behind the HP port.
//
// The command line and console are those of wremu-kv260, so the same
// tools drive both:
//
//   linux-test -k VMLINUX -d DTB [-b DISK] [-r] [-x] [-c] [-m MIB] [-i FIFO] [-n CLOCKS]
//              [-f CLOCKS [-F]] [-w] [-H]
//   linux-test --test-window   check AXI bursts, then run the mailbox test
//     -k  kernel ELF, each segment loaded at the segment's physical address
//     -d  flattened device tree; the tree's memory node is set to the guest RAM
//         size, and it is placed 2 MiB below the framebuffer
//     -H  1920x1080 RGB565 and the board's 4 MiB framebuffer reservation
//     -m  guest RAM in MiB, 16-3072 (2048)
//     -M  use scattered 256 KiB blocks (automatic above 2048 MiB)
//     -b  disk image for the virtio block device
//     -r  open the disk read-only
//     -x  extended personality (kv260/MMU.md)
//     -c  accepted for wremu-kv260's command line: the fabric's timers
//         always count fabric clocks
//     -i  keyboard, mouse and screenshot FIFO shared with wremu-kv260
//     -n  stop after this many CPU clocks
//     -f  copy 16 rows of the framebuffer through the window every CLOCKS
//         clocks, the way c33-linuxd -w does: with the hold bit set, and
//         only while the forwarded access slot is empty
//     -F  with -f, copy without the hold bit, which deadlocks once a
//         forwarded load waits behind the copy
//     -w  write the framebuffer through to the PS DDR (kv260_l2.sv), as
//         c33-linuxd does for the display controller
//   The framebuffer in the DDR model is compared with the framebuffer read
//   through the window, which passes through the caches, when the guest
//   prints FB-CHECK on the console, which ends the run, or at the end of
//   the run. With -w the two match; without it, stores still in the
//   second-level cache differ.
//   The console is stdin and stdout. LINUX_TEST_PROGRESS=N prints the
//   clock count and the last retired PC every N clocks on stderr.
//   LINUX_TEST_PROFILE=FILE records cumulative CPU0, prediction, TLB and L2 counters
//   and the instruction word count for each additional CPU
//   after each console line as tab-separated values.
//   LINUX_TEST_PC=FILE counts retired instructions by virtual PC between
//   the same consecutive console lines. Set LINUX_TEST_PC_CONTEXT to
//   distinguish user mappings by PTBR. Supervisor words use zero.
//   LINUX_TEST_PC_CPU=N counts the words of secondary CPU N instead,
//   without address spaces.
//
// The loader is the ARM's: the kernel and the tree go into guest RAM
// through the window port while the core is held in reset, then the entry
// point and tree address are written and run is set. The virtio devices of
// kv260/virtio serve the forwarded accesses, and the copies to and from
// guest RAM go through the window port too. The core runs on while the
// ARM's transactions are in flight.
#include "Vkv260_c33_linux.h"
#include "Vkv260_c33_linux___024root.h"
#include "verilated.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#include "c33linux.h"
#include "goldfish-rtc.h"
extern "C" {
#include "virtio.h"
#include "test-control.h"
}

namespace {
constexpr uint64_t ram_physical = 0x0000'0008'0000'0000ull;
constexpr uint64_t bank_size = 2ull << 30;
constexpr unsigned block_shift = 18, blocks = 16384;
constexpr unsigned block_size = 1u << block_shift;
constexpr unsigned map_control = 0x5c, map_data = 0x60;
constexpr uint32_t map_id = 0x4d415000;
constexpr uint32_t guest_base = C33_GUEST_BASE;
constexpr c33_video xga = C33_VIDEO_XGA, hd = C33_VIDEO_HD;
const c33_video *video = &xga;

uint32_t scanout_size()
{
    return video->width * video->height * 2;
}

// Include clocks spent servicing the AXI ports. Sampling only in the main
// loop would miss guest execution during a virtio transfer.
struct Profile {
    using Count = unsigned long long;
    FILE *file = nullptr, *pc_file = nullptr;
    std::map<uint64_t, Count> pcs;
    bool pc_context = false;
    unsigned pc_cpu = 0;
    uint32_t user_ptbr = 0;
    Count clocks = 0, retired = 0, paired = 0, walks = 0, walking = 0, d_refills = 0, i_refills = 0;
    Count early = 0, used = 0, stale = 0, targets = 0, dual = 0, slots = 0;
    Count conditional = 0, mispredicted = 0;
    Count load_compare = 0, load_branch = 0, load_recover = 0;
    Count return_overlap = 0, return_recover = 0;
#if LINUX_CORES > 1
    Count instructions[LINUX_CORES] = {};
#endif
    std::array<Count, 12> steps{};
    std::string line;

    bool active() const { return file || pc_file; }

    static FILE *open_log(const char *variable)
    {
        const char *path = std::getenv(variable);
        if (!path)
            return nullptr;
        FILE *f = std::fopen(path, "w");
        if (!f) {
            std::perror(path);
            std::exit(1);
        }
        return f;
    }

    void start()
    {
        pc_file = open_log("LINUX_TEST_PC");
        pc_context = pc_file && std::getenv("LINUX_TEST_PC_CONTEXT");
        if (const char *cpu = std::getenv("LINUX_TEST_PC_CPU"))
            pc_cpu = unsigned(std::strtoul(cpu, nullptr, 0)) % LINUX_CORES;
        if (pc_file)
            std::fputs(pc_context ? "through_clock\tpc\twords\tptbr\n" :
                                    "through_clock\tpc\twords\n", pc_file);
        file = open_log("LINUX_TEST_PROFILE");
        if (!file)
            return;
        std::fputs("clocks\tretired\tpaired", file);
#if LINUX_CORES > 1
        for (unsigned cpu = 1; cpu < LINUX_CORES; ++cpu)
            std::fprintf(file, "\tcpu%u_words", cpu);
#endif
        std::fputs("\trun\tstack\tjump\tarithmetic\tsequence\tmemory\tport"
                   "\tredirect\tload_use\tredirect_empty\tfetch_empty\tsleep\twalks\twalking"
                   "\td_refills\ti_refills\tl2_reads\tl2_writes\tl2_misses\tl2_writebacks"
                   "\tearly_sent\tearly_used\tearly_stale\tdecode_targets\tdual_alu\tdual_slots"
                   "\tconditional\tmispredicted\tload_compare\tload_branch\tload_recover"
                   "\treturn_overlap\treturn_recover", file);
#if LINUX_CORES > 1
        std::fputs("\tsmp_stores\tsmp_store_wait\tsmp_wait_fill\tsmp_wait_turn\tsmp_i_fills"
                   "\tsmp_d_fills\tsmp_i_hold\tsmp_d_hold\tsmp_i_wait\tsmp_d_wait\tsmp_d_collide"
                   "\tsmp_wait_full\tsmp_wait_pending\tsmp_wait_load\tsmp_wait_other_cpu"
                   "\tsmp_port_write\tsmp_port_refused\tsmp_wait_window\tsmp_wait_io\tsmp_window_clocks\tsmp_pair_i\tsmp_pair_d\tsmp_load_reads\tsmp_load_queued\tsmp_behind_slow\tsmp_slow_clocks\tl2_wait_writes\tl2_wait_ahead\tsmp_awake", file);
#endif
        std::fputs("\tconsole\n", file);
        // LINUX_TEST_LINES=FILE records the cache line lookups of each CPU and the
        // accepted stores between the console lines BEGIN and COMPLETE.
        // A record is cpu << 30 | kind << 28 | line with kind 0 fetch,
        // 1 load, 2 store. Repeated lookups of one line are recorded once.
        lines_file = open_log("LINUX_TEST_LINES");
        port_log = open_log("LINUX_TEST_PORT");
    }

    void before(const Vkv260_c33_linux___024root &r)
    {
        // Sample the retiring instruction's mode before a trap, return
        // or PTBR write changes it. Group supervisor PCs under zero.
        if (pc_context)
            user_ptbr = (r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__psr_q & (1u << 12))
                          ? r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__ptbr : 0;
        ++clocks;
#if LINUX_CORES > 1
        awake += LINUX_CORES - __builtin_popcount(r.kv260_c33_linux__DOT__cpu_sleeping);
        if (lines_on)
            trace_lines(r);
        if (port_log && port_left) {
            unsigned v = r.kv260_c33_linux__DOT__port_trace__DOT__port_debug;
            if (port_left > 20000)
                --port_left;
            else {
                --port_left;
                std::fprintf(port_log, "%llu %08x\n", clocks, v);
            }
        }
#endif
        ++steps[r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_step];
        unsigned target = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_target;
        early += target & 1;
        used += (target >> 1) & 1;
        stale += (target >> 2) & 1;
        targets += (target >> 3) & 1;
        unsigned alu = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_alu;
        dual += alu & 1;
        slots += alu >> 1;
        unsigned branch = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_branch;
        conditional += branch & 1;
        mispredicted += branch >> 1;
        unsigned compare = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_compare;
        load_compare += compare & 1;
        load_branch += (compare >> 1) & 1;
        load_recover += (compare >> 2) & 1;
        unsigned ret = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__core__DOT__profile_return;
        return_overlap += ret & 1;
        return_recover += ret >> 1;
        unsigned tlb = r.kv260_c33_linux__DOT__cpus__BRA__0__KET____DOT__mmu__DOT__profile_tlb;
        walks += tlb & 1;
        walking += (tlb >> 1) & 1;
        d_refills += (tlb >> 2) & 1;
        i_refills += (tlb >> 3) & 1;
    }

    FILE *lines_file = nullptr, *port_log = nullptr;
    unsigned port_left = 0;
    Count awake = 0;
    bool lines_on = false;
#if LINUX_CORES > 1
    uint32_t last_line[LINUX_CORES][2] = {};
    void trace_lines(const Vkv260_c33_linux___024root &r)
    {
        const auto &c = r;
        unsigned i = c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_i;
        unsigned d = c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_d;
        for (unsigned cpu = 0; cpu < LINUX_CORES; ++cpu) {
            for (unsigned kind = 0; kind < 2; ++kind) {
                if (!(((kind ? d : i) >> cpu) & 1))
                    continue;
                const auto &v = kind ? c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_d_line
                                     : c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_i_line;
                unsigned bit = 28 * cpu;
#if LINUX_CORES > 2
                uint64_t pair = v[bit / 32] | uint64_t(bit / 32 + 1 < (28 * LINUX_CORES + 31) / 32
                                                       ? v[bit / 32 + 1] : 0) << 32;
                uint32_t line = (pair >> (bit % 32)) & 0xfffffff;
#else
                uint32_t line = (v >> bit) & 0xfffffff;
#endif
                if (line == last_line[cpu][kind])
                    continue;
                last_line[cpu][kind] = line;
                uint32_t record = cpu << 30 | kind << 28 | line;
                std::fwrite(&record, 4, 1, lines_file);
            }
        }
        if (c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_store) {
            uint32_t s = c.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__trace_store_line;
            uint32_t record = (s >> 28) << 30 | 2u << 28 | (s & 0xfffffff);
            std::fwrite(&record, 4, 1, lines_file);
        }
    }
#endif

    void mark(const Vkv260_c33_linux___024root &r, const char *label)
    {
        if (lines_file && !std::strcmp(label, "BEGIN"))
            lines_on = true;
        if (lines_file && !std::strcmp(label, "COMPLETE"))
            lines_on = false;
        // LINUX_TEST_PORT=FILE logs 4,000 active clocks of the shared
        // port, starting 1.5 million clocks after the console line PARALLEL.
        if (port_log && !std::strcmp(label, "PARALLEL"))
            port_left = 1520000;
        if (pc_file) {
            for (const auto &it : pcs) {
                unsigned pc = static_cast<uint32_t>(it.first);
                if (pc_context)
                    std::fprintf(pc_file, "%llu\t%08x\t%llu\t%08x\n", clocks, pc, it.second,
                                 static_cast<unsigned>(it.first >> 32));
                else
                    std::fprintf(pc_file, "%llu\t%08x\t%llu\n", clocks, pc, it.second);
            }
            pcs.clear();
            std::fflush(pc_file);
        }
        if (!file)
            return;
        std::fprintf(file, "%llu\t%llu\t%llu", clocks, retired, paired);
#if LINUX_CORES > 1
        for (unsigned cpu = 1; cpu < LINUX_CORES; ++cpu)
            std::fprintf(file, "\t%llu", instructions[cpu]);
#endif
        for (auto n : steps)
            std::fprintf(file, "\t%llu", n);
        std::fprintf(file, "\t%llu\t%llu\t%llu\t%llu\t%u\t%u\t%u\t%u"
                           "\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu\t%llu"
                           "\t%llu\t%llu\t%llu\t%llu\t%llu",
                     walks, walking, d_refills, i_refills,
                     r.kv260_c33_linux__DOT__l2_reads, r.kv260_c33_linux__DOT__l2_writes,
                     r.kv260_c33_linux__DOT__l2_misses, r.kv260_c33_linux__DOT__l2_writebacks,
                     early, used, stale, targets, dual, slots, conditional, mispredicted,
                     load_compare, load_branch, load_recover, return_overlap, return_recover);
#if LINUX_CORES > 1
        for (unsigned k = 0; k < 26; ++k)
            std::fprintf(file, "\t%llu", static_cast<Count>(
                r.kv260_c33_linux__DOT__multi__DOT__cluster__DOT__stats[k]));
        std::fprintf(file, "\t%u\t%u", r.kv260_c33_linux__DOT__l2__DOT__wait_writes,
                     r.kv260_c33_linux__DOT__l2__DOT__wait_ahead);
        std::fprintf(file, "\t%llu", awake);
#endif
        std::fprintf(file, "\t%s\n", label);
        std::fflush(file);
    }

    void console(const Vkv260_c33_linux___024root &r, unsigned c)
    {
        if (c == '\n') {
            mark(r, line.c_str());
            line.clear();
        } else if (c >= 32 && c < 127 && line.size() < 256) {
            line += char(c);
        }
    }
};

struct Sim {
    Vkv260_c33_linux top;
    Profile profile;
#if LINUX_CORES > 1
    uint32_t cpu_pc[LINUX_CORES] = {};

    void report_cpus() const
    {
        for (unsigned cpu = 0; cpu < LINUX_CORES; ++cpu)
            std::fprintf(stderr, "linux-test: cpu%u pc 0x%08x, %llu instructions\n",
                         cpu, cpu_pc[cpu], profile.instructions[cpu]);
        std::fprintf(stderr, "linux-test: port 0x%08x, state 0x%08x, L2 misses %u, for stores %u, replayed %u\n",
                     top.rootp->kv260_c33_linux__DOT__port_trace__DOT__port_debug,
                     top.rootp->kv260_c33_linux__DOT__port_trace__DOT__port_state,
                     top.rootp->kv260_c33_linux__DOT__l2_misses,
                     top.rootp->kv260_c33_linux__DOT__l2__DOT__store_misses,
                     top.rootp->kv260_c33_linux__DOT__l2__DOT__replays);
    }
#endif
    uint64_t clocks = 0;
    unsigned ddr_latency = 0, stream_delay = 0;
    bool stall_beats = false, stall_addresses = false, ar_stalled = false;
    uint64_t held_araddr = 0;
    unsigned held_arlen = 0;
    uint64_t read_commands = 0, last_read = 0, stream_commands = 0, last_stream = 0;
    unsigned last_beats = 0;
    uint8_t *ram = nullptr;
    unsigned guest_blocks = 0;
    std::array<int, blocks> slot_to_guest;
    struct Read { uint64_t due; uint64_t addr; unsigned beats; };
    std::deque<Read> reads;
    std::deque<uint64_t> write_addr;
    unsigned write_beat = 0;
    struct WriteData { uint32_t data[4]; uint32_t strb; bool last; };
    std::deque<WriteData> write_data;
    std::deque<uint64_t> responses;

    explicit Sim(VerilatedContext *context) : top(context)
    {
        void *p = mmap(nullptr, C33_RAM_MAX_MIB << 20, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED) {
            std::perror("mmap");
            std::exit(1);
        }
        ram = static_cast<uint8_t *>(p);
    }

    // Spread consecutive guest blocks across the two PS DDR banks.
    // Keep the framebuffer reservation contiguous for the display.
    uint64_t physical(uint32_t offset) const
    {
        if (!guest_blocks)
            return ram_physical + offset;
        unsigned fb_blocks = video->reserved / block_size;
        unsigned block = offset >> block_shift;
        unsigned slot = block >= guest_blocks - fb_blocks ? blocks - guest_blocks + block :
                        (4051 * block + 123) % (blocks - fb_blocks);
        uint64_t addr = (uint64_t(slot) << block_shift) + (offset & (block_size - 1));
        return addr < bank_size ? addr : ram_physical + (addr - bank_size);
    }

    uint8_t *ddr(uint64_t addr)
    {
        if (!(addr & 15)) {
            if (!guest_blocks && addr >= ram_physical && addr < ram_physical + bank_size)
                return ram + (addr - ram_physical);
            if (guest_blocks && (addr < bank_size ||
                                (addr >= ram_physical && addr < ram_physical + bank_size))) {
                uint64_t pos = addr < bank_size ? addr : addr - ram_physical + bank_size;
                int block = slot_to_guest[pos >> block_shift];
                if (block >= 0)
                    return ram + (unsigned(block) << block_shift) + (pos & (block_size - 1));
            }
        }
        std::fprintf(stderr, "linux-test: AXI access outside guest RAM: %llx\n",
                     (unsigned long long)addr);
        std::exit(1);
    }

    bool load_map(unsigned mib)
    {
        guest_blocks = (mib << 20) / block_size;
        slot_to_guest.fill(-1);
        reg_write(map_control, 0);
        reg_write(map_control, 1);  // Must reject a partial map.
        if (reg_read(map_control) != map_id || reg_read(map_data))
            return false;
        for (unsigned i = 0; i < blocks; ++i) {
            uint64_t addr = physical((i < guest_blocks ? i : 0) << block_shift);
            if (i < guest_blocks) {
                uint64_t pos = addr < bank_size ? addr : addr - ram_physical + bank_size;
                int &block = slot_to_guest.at(pos >> block_shift);
                if (block != -1)
                    return false;
                block = i;
            }
            reg_write(map_data, addr >> block_shift);
        }
        reg_write(map_control, 1);
        reg_write(map_data, 0);  // A full map must stay locked.
        return reg_read(map_control) == (map_id | 1) && reg_read(map_data) == blocks;
    }

    // The HP port's slave side. Transfers are taken from the signals
    // before a rising edge, and the slave's outputs for the next cycle are
    // set after it.
    void ddr_before_edge()
    {
        auto &t = top;
        if (t.m_axi_awvalid && t.m_axi_awready)
            write_addr.push_back(t.m_axi_awaddr);
        if (t.m_axi_wvalid && t.m_axi_wready) {
            WriteData d;
            for (unsigned i = 0; i < 4; ++i)
                d.data[i] = t.m_axi_wdata[i];
            d.strb = t.m_axi_wstrb;
            d.last = t.m_axi_wlast;
            write_data.push_back(d);
        }
        if (ar_stalled && (!t.m_axi_arvalid || t.m_axi_araddr != held_araddr ||
                           t.m_axi_arlen != held_arlen)) {
            std::fprintf(stderr, "linux-test: AXI read changed under backpressure\n");
            std::exit(1);
        }
        ar_stalled = t.m_axi_arvalid && !t.m_axi_arready;
        if (ar_stalled) {
            held_araddr = t.m_axi_araddr;
            held_arlen = t.m_axi_arlen;
        }
        if (t.m_axi_arvalid && t.m_axi_arready) {
            if ((t.m_axi_araddr & 4095) + 16 * (t.m_axi_arlen + 1) > 4096) {
                std::fprintf(stderr, "linux-test: AXI read across a 4 KiB boundary\n");
                std::exit(1);
            }
            if (t.m_axi_arlen == 15) {
                ++stream_commands;
                last_stream = t.m_axi_araddr;
            } else {
                ++read_commands;
                last_read = t.m_axi_araddr;
                last_beats = t.m_axi_arlen + 1;
            }
            auto due = clocks + ddr_latency + (t.m_axi_arlen == 15 ? stream_delay : 0);
            reads.push_back({due, uint64_t(t.m_axi_araddr), unsigned(t.m_axi_arlen) + 1});
        }
        if (t.m_axi_bvalid && t.m_axi_bready)
            responses.pop_front();
        if (t.m_axi_rvalid && t.m_axi_rready) {
            Read &r = reads.front();
            r.addr += 16;
            r.due = clocks + 1 + (stall_beats ? (clocks % 5) : 0);
            if (--r.beats == 0)
                reads.pop_front();
        }
        if (reads.size() > 2) {
            std::fprintf(stderr, "linux-test: more than two outstanding AXI reads\n");
            std::exit(1);
        }
    }

    void ddr_after_edge()
    {
        auto &t = top;
        while (!write_addr.empty() && !write_data.empty()) {
            uint8_t *p = ddr(write_addr.front() + 16 * write_beat);
            const auto &d = write_data.front();
            for (unsigned i = 0; i < 16; ++i)
                if (d.strb & (1u << i))
                    p[i] = uint8_t(d.data[i / 4] >> (8 * (i % 4)));
            ++write_beat;
            if (d.last) {
                responses.push_back(clocks + 4);
                write_addr.pop_front();
                write_beat = 0;
            }
            write_data.pop_front();
        }
        // Ready signals stall now and then.
        t.m_axi_awready = clocks % 7 != 3;
        t.m_axi_wready = clocks % 5 != 1;
        t.m_axi_arready = stall_addresses ? clocks % 137 == 0 : clocks % 3 != 0;
        t.m_axi_bvalid = !responses.empty() && responses.front() <= clocks;
        t.m_axi_bresp = 0;
        t.m_axi_rvalid = !reads.empty() && reads.front().due <= clocks;
        t.m_axi_rresp = 0;
        t.m_axi_rlast = !reads.empty() && reads.front().beats == 1;
        if (t.m_axi_rvalid) {
            const uint8_t *p = ddr(reads.front().addr);
            for (unsigned i = 0; i < 4; ++i) {
                uint32_t v;
                std::memcpy(&v, p + 4 * i, 4);
                t.m_axi_rdata[i] = v;
            }
        }
    }

    void clock()
    {
        ddr_before_edge();
        if (profile.active())
            profile.before(*top.rootp);
        top.clk = 1;
        top.eval();
#if LINUX_CORES > 1
        for (unsigned cpu = 0; cpu < LINUX_CORES; ++cpu)
            if ((top.rootp->kv260_c33_linux__DOT__cpu_retire_valid >> cpu) & 1) {
                bool pair = (top.rootp->kv260_c33_linux__DOT__cpu_retire_pair >> cpu) & 1;
                cpu_pc[cpu] = top.rootp->kv260_c33_linux__DOT__cpu_retire_pc[cpu];
                profile.instructions[cpu] += 1 + pair;
                if (profile.pc_file && cpu && cpu == profile.pc_cpu) {
                    ++profile.pcs[cpu_pc[cpu]];
                    if (pair)
                        ++profile.pcs[cpu_pc[cpu] - 2u];
                }
            }
#endif
        if (profile.active() && top.retire_valid) {
            bool pair = top.rootp->kv260_c33_linux__DOT__cpu_retire_pair & 1;
            ++profile.retired;
            profile.paired += pair;
            if (profile.pc_file && !profile.pc_cpu) {
                uint64_t context = uint64_t(profile.user_ptbr) << 32;
                ++profile.pcs[context | top.retire_pc];
                if (pair)
                    ++profile.pcs[context | (top.retire_pc - 2u)];
            }
        }
        ++clocks;
        ddr_after_edge();
        // The AXI slave only drives inputs here. Settle them with the
        // falling edge before sampling any handshake for the next cycle.
        top.clk = 0;
        top.eval();
    }

    // Single-beat AXI register transactions.
    uint32_t reg_read(uint32_t offset)
    {
        top.s_axi_arlen = 0;
        top.s_axi_arsize = 2;
        top.s_axi_arburst = 1;
        top.s_axi_araddr = offset;
        top.s_axi_arvalid = 1;
        top.s_axi_rready = 1;
        for (unsigned i = 0; i < 64; ++i) {
            // Sample both handshakes on the same edge. Leaving ARVALID
            // high across the return can issue another read during idle
            // clocks and strand its response until the next transaction.
            bool accepted = top.s_axi_arready;
            bool answered = top.s_axi_rvalid;
            if (answered && (top.s_axi_rresp || !top.s_axi_rlast)) {
                std::fprintf(stderr, "linux-test: bad register read response at %04x\n", offset);
                std::exit(1);
            }
            uint32_t v = top.s_axi_rdata[(offset >> 2) & 3];
            clock();
            if (accepted)
                top.s_axi_arvalid = 0;
            if (answered) {
                top.s_axi_rready = 0;
                return v;
            }
        }
        std::fprintf(stderr, "linux-test: AXI register read %04x timed out\n", offset);
        std::exit(1);
    }

    void reg_write(uint32_t offset, uint32_t value)
    {
        top.s_axi_awlen = 0;
        top.s_axi_awsize = 2;
        top.s_axi_awburst = 1;
        top.s_axi_wlast = 1;
        top.s_axi_awaddr = offset;
        top.s_axi_awvalid = 1;
        top.s_axi_wdata[(offset >> 2) & 3] = value;
        top.s_axi_wstrb = 15 << (offset & 12);
        top.s_axi_wvalid = 1;
        top.s_axi_bready = 1;
        for (unsigned i = 0; i < 64; ++i) {
            bool aw = top.s_axi_awready, w = top.s_axi_wready;
            clock();
            if (aw)
                top.s_axi_awvalid = 0;
            if (w)
                top.s_axi_wvalid = 0;
            if (top.s_axi_bvalid) {
                if (top.s_axi_bresp) {
                    std::fprintf(stderr, "linux-test: bad register write response at %04x\n", offset);
                    std::exit(1);
                }
                clock();
                top.s_axi_bready = 0;
                return;
            }
        }
        std::fprintf(stderr, "linux-test: AXI register write %04x timed out\n", offset);
        std::exit(1);
    }

    // The loader uses INCR bursts of whole lines. The interconnect can
    // also send narrow beats, with data in the addressed byte lanes.
    static constexpr unsigned WINDOW_TIMEOUT = 1u << 20;

    void window_wait(const char *what, unsigned &spent)
    {
        clock();
        if (++spent > WINDOW_TIMEOUT) {
            std::fprintf(stderr, "linux-test: window %s timed out\n", what);
            std::exit(1);
        }
    }

    struct Beat {
        uint32_t word[4] = {};
        uint16_t strobe = 0;

        void put(unsigned lane, uint8_t b)
        {
            word[lane / 4] |= uint32_t(b) << (8 * (lane % 4));
            strobe |= 1u << lane;
        }

        uint8_t get(unsigned lane) const
        {
            return uint8_t(word[lane / 4] >> (8 * (lane % 4)));
        }
    };

    void window_write_burst(uint32_t offset, const Beat *data, unsigned n,
                            unsigned size = 4, unsigned burst = 1, bool early_last = false)
    {
        unsigned spent = 0;
        top.g_axi_awaddr = offset;
        top.g_axi_awlen = n - 1;
        top.g_axi_awsize = size;
        top.g_axi_awburst = burst;
        top.g_axi_awvalid = 1;
        for (bool accepted = false; !accepted;) {
            accepted = top.g_axi_awready;
            window_wait("address", spent);
        }
        top.g_axi_awvalid = 0;
        for (unsigned beat = 0; beat < n; ++beat) {
            if (stall_beats && beat % 5 == 2) {
                top.g_axi_wstrb = 0;
                for (unsigned i = 0; i < 4; i++)
                    window_wait("write bubble", spent);
            }
            for (unsigned j = 0; j < 4; ++j)
                top.g_axi_wdata[j] = data[beat].word[j];
            top.g_axi_wstrb = data[beat].strobe;
            top.g_axi_wlast = beat == n - 1 || (early_last && beat == 0);
            top.g_axi_wvalid = 1;
            for (bool accepted = false; !accepted;) {
                accepted = top.g_axi_wready;
                window_wait("write data", spent);
            }
            top.g_axi_wvalid = 0;
        }
        top.g_axi_bready = !stall_beats;
        while (!top.g_axi_bvalid)
            window_wait("write response", spent);
        for (unsigned i = 0; ; ++i) {
            if (!top.g_axi_bvalid || top.g_axi_bresp != (early_last ? 2 : 0)) {
                std::fprintf(stderr, "linux-test: wrong window write response at %#x\n", offset);
                std::exit(1);
            }
            if (!stall_beats || i == 3)
                break;
            window_wait("stalled write response", spent);
        }
        top.g_axi_bready = 1;
        clock();
        top.g_axi_bready = 0;
    }

    void window_read_burst(uint32_t offset, Beat *data, unsigned n,
                           unsigned size = 4, unsigned burst = 1)
    {
        unsigned spent = 0;
        top.g_axi_araddr = offset;
        top.g_axi_arlen = n - 1;
        top.g_axi_arsize = size;
        top.g_axi_arburst = burst;
        top.g_axi_arvalid = 1;
        for (bool accepted = false; !accepted;) {
            accepted = top.g_axi_arready;
            window_wait("read address", spent);
        }
        top.g_axi_arvalid = 0;
        top.g_axi_rready = !stall_beats;
        for (unsigned beat = 0; beat < n; ++beat) {
            while (!top.g_axi_rvalid)
                window_wait("read data", spent);
            for (unsigned j = 0; j < 4; ++j)
                data[beat].word[j] = top.g_axi_rdata[j];
            if (top.g_axi_rresp || top.g_axi_rlast != (beat == n - 1)) {
                std::fprintf(stderr, "linux-test: window read response wrong on beat %u of %u\n", beat, n);
                std::exit(1);
            }
            if (stall_beats) {
                window_wait("stalled data", spent);
                if (!top.g_axi_rvalid || top.g_axi_rresp || top.g_axi_rlast != (beat == n - 1))
                    std::exit(1);
                for (unsigned j = 0; j < 4; ++j)
                    if (top.g_axi_rdata[j] != data[beat].word[j])
                        std::exit(1);
                top.g_axi_rready = 1;
            }
            clock();
            if (stall_beats)
                top.g_axi_rready = 0;
        }
        top.g_axi_rready = 0;
    }

    // Split a byte range into aligned 16-byte beats. Each 4 KiB
    // page holds at most 256 beats, the INCR length limit.
    template <typename Burst>
    void bursts(uint32_t offset, uint32_t len, Burst burst)
    {
        uint32_t first = offset & ~15u, end = (offset + len + 15) & ~15u;
        while (first < end) {
            uint32_t stop = std::min(end, (first | 0xfffu) + 1);
            burst(first, (stop - first) / 16);
            first = stop;
        }
    }

    void window_write(uint32_t offset, const void *src, uint32_t len)
    {
        const uint8_t *bytes = static_cast<const uint8_t *>(src);
        bursts(offset, len, [&](uint32_t at, unsigned n) {
            Beat data[256];
            for (unsigned i = 0; i < 16 * n; ++i) {
                uint32_t a = at + i;
                if (a >= offset && a < offset + len)
                    data[i / 16].put(i % 16, bytes[a - offset]);
            }
            window_write_burst(at, data, n);
        });
    }

    void window_read(uint32_t offset, void *dst, uint32_t len)
    {
        uint8_t *bytes = static_cast<uint8_t *>(dst);
        bursts(offset, len, [&](uint32_t at, unsigned n) {
            Beat data[256];
            window_read_burst(at, data, n);
            for (unsigned i = 0; i < 16 * n; ++i) {
                uint32_t a = at + i;
                if (a >= offset && a < offset + len)
                    bytes[a - offset] = data[i / 16].get(i % 16);
            }
        });
    }

    // The first beat can be unaligned. INCR rounds down before
    // adding the stride for later beats. WRAP starts aligned.
    static unsigned beat_address(unsigned addr, unsigned size, unsigned burst,
                                 unsigned n, unsigned beat)
    {
        if (beat == 0 || burst == 0) return addr;
        unsigned mask = burst == 2 ? (n << size) - 1 : ~0u;
        unsigned next = ((addr >> size) + beat) << size;
        return (addr & ~mask) | (next & mask);
    }

    // Test both arrival orders on AW/W, idle write-data cycles and
    // stalled responses. The reader checks every beat during the stall.
    bool test_registers()
    {
        auto write = [&](unsigned addr, unsigned size, unsigned burst, unsigned n,
                         const uint32_t *words, const unsigned *lanes, bool data_first,
                         bool missing_last = false) {
            top.s_axi_awaddr = addr;
            top.s_axi_awsize = size;
            top.s_axi_awburst = burst;
            top.s_axi_awlen = n - 1;
            unsigned sent = 0, index = 0;
            bool addressed = false;
            for (unsigned cycle = 0; cycle < 1024; ++cycle) {
                if (!addressed && cycle >= (data_first ? 3u : 0u))
                    top.s_axi_awvalid = 1;
                if (sent < n && !top.s_axi_wvalid &&
                    cycle >= (data_first ? 0u : 4u) && cycle % 5 != 2) {
                    top.s_axi_wvalid = 1;
                    top.s_axi_wlast = sent == n - 1 && !missing_last;
                    unsigned at = beat_address(addr, size, burst, n, sent);
                    unsigned last = ((at | ((1u << size) - 1)) / 4) % 4;
                    top.s_axi_wstrb = 0;
                    for (unsigned pos = (at / 4) % 4; pos <= last; ++pos) {
                        top.s_axi_wstrb |= (lanes ? lanes[index] : 15) << (pos * 4);
                        top.s_axi_wdata[pos] = words ? words[index] : index;
                        ++index;
                    }
                }
                bool a = top.s_axi_awvalid && top.s_axi_awready;
                bool w = top.s_axi_wvalid && top.s_axi_wready;
                clock();
                if (a) {
                    addressed = true;
                    top.s_axi_awvalid = 0;
                    top.s_axi_awaddr = 0;
                }
                if (w) {
                    ++sent;
                    top.s_axi_wvalid = 0;
                    for (unsigned j = 0; j < 4; ++j)
                        top.s_axi_wdata[j] = 0;
                }
                if (top.s_axi_bvalid) {
                    if (!addressed || sent != n) return false;
                    for (unsigned i = 0; i < 3; ++i) {
                        if (!top.s_axi_bvalid || top.s_axi_bresp != (missing_last ? 2 : 0))
                            return false;
                        clock();
                    }
                    top.s_axi_bready = 1;
                    clock();
                    top.s_axi_bready = 0;
                    return !top.s_axi_bvalid;
                }
            }
            return false;
        };
        auto read = [&](unsigned addr, unsigned size, unsigned burst, unsigned n,
                        const uint32_t *words) {
            top.s_axi_araddr = addr;
            top.s_axi_arsize = size;
            top.s_axi_arburst = burst;
            top.s_axi_arlen = n - 1;
            top.s_axi_arvalid = 1;
            unsigned received = 0, index = 0;
            for (unsigned cycle = 0; cycle < 2048; ++cycle) {
                bool a = top.s_axi_arvalid && top.s_axi_arready;
                if (top.s_axi_rvalid) {
                    if (top.s_axi_arvalid) return false;
                    unsigned at = beat_address(addr, size, burst, n, received);
                    unsigned first = (at / 4) % 4;
                    unsigned last = ((at | ((1u << size) - 1)) / 4) % 4;
                    for (unsigned i = 0; i < 4; ++i) {
                        if (!top.s_axi_rvalid || top.s_axi_rresp ||
                            top.s_axi_rlast != (received == n - 1)) return false;
                        for (unsigned pos = first; pos <= last; ++pos)
                            if (top.s_axi_rdata[pos] != (words ? words[index + pos - first] : 0))
                                return false;
                        clock();
                    }
                    index += last + 1 - first;
                    top.s_axi_rready = 1;
                    clock();
                    top.s_axi_rready = 0;
                    if (++received == n) return !top.s_axi_rvalid;
                } else {
                    clock();
                }
                if (a) {
                    top.s_axi_arvalid = 0;
                    top.s_axi_araddr = 0;
                }
            }
            return false;
        };
        uint32_t lines = reg_read(C33_REG_LINES);
        uint32_t saved[] = {reg_read(C33_REG_ENTRY), reg_read(C33_REG_TREE),
                            reg_read(C33_REG_RAM_LOW), reg_read(C33_REG_RAM_HIGH)};
        const uint32_t inc[] = {0x11553377, 0x23456789, 0xac120ff0, 0x33333333};
        const uint32_t wrap[] = {0x55551234, 0x1e, 0x12345678, 0x654321ba};
        const uint32_t fix[] = {0x00fe1234, 0x13572468, 0x33333333, 0};
        const unsigned lanes[] = {6, 9, 0, 0};
        const uint32_t fixed[] = {0x13fe1268, 0x13fe1268};
        const unsigned narrow[] = {4, 8, 1, 2};
        const uint32_t halves[] = {0x23551268, 0x654333f0};
        const uint32_t group[] = {0x67d9aa12, 0x456780ab, 0xabbaca55, 0x1d};
        const uint32_t mask_group[] = {0x67d93312, 0x236780ab, 0xabbacaf0, 0x1d};
        const unsigned mask[] = {2, 8, 1, 0};
        const uint32_t sub[] = {0xdefedc00, 0x80003127, 0x0d};
        if (!write(C33_REG_TREE, 4, 1, 1, group, nullptr, true) ||
            !read(C33_REG_TREE, 2, 1, 4, group) ||
            !read(C33_REG_TREE, 3, 1, 2, group) ||
            !write(C33_REG_TREE, 3, 1, 2, group, nullptr, false) ||
            !read(C33_REG_TREE, 4, 1, 1, group) ||
            !write(C33_REG_TREE, 4, 1, 1, inc, mask, true) ||
            !read(C33_REG_TREE, 2, 1, 4, mask_group) ||
            !write(C33_REG_RAM_LOW, 3, 1, 2, sub, nullptr, false) ||
            !read(C33_REG_RAM_LOW, 2, 1, 3, sub) ||
            !read(C33_REG_RAM_LOW, 3, 1, 2, sub) ||
            !write(C33_REG_ENTRY, 2, 1, 4, inc, nullptr, false) ||
            !read(C33_REG_ENTRY, 2, 1, 4, inc) ||
            !write(C33_REG_RAM_HIGH, 2, 2, 4, wrap, nullptr, true) ||
            !read(C33_REG_RAM_HIGH, 2, 2, 4, wrap) ||
            !write(C33_REG_TREE, 2, 0, 4, fix, lanes, false) ||
            !read(C33_REG_TREE, 2, 0, 2, fixed) ||
            !write(C33_REG_TREE + 2, 0, 1, 4, inc, narrow, true) ||
            !read(C33_REG_TREE, 2, 1, 2, halves) ||
            !write(0x100, 2, 1, 1, nullptr, nullptr, false, true) ||
            !write(0x100, 2, 1, 256, nullptr, nullptr, true) ||
            !read(0x100, 2, 1, 256, nullptr)) {
            std::fprintf(stderr, "linux-test: AXI register burst or handshake failed\n");
            return false;
        }
        reg_write(C33_REG_LINES, lines);
        if (!write(C33_REG_ENTRY, 2, 1, 4, saved, nullptr, false) ||
            !read(C33_REG_ENTRY, 2, 1, 4, saved)) return false;
        std::printf("AXI register burst tests passed\n");
        return true;
    }

    // All these tags map to the same pair of neighboring L2 sets.
    // Exercise write misses, partial stores, dirty eviction and refill
    // through the window and the L1. A burst fetching both sets must
    // preserve dirty data in the neighbor, even across gaps in RVALID.
    // The last tag is write-through and must also be visible in DDR.
    bool test_evictions()
    {
        // Exercise the registered address handshake and a delayed RREADY.
        top.s_axi_araddr = C33_REG_ID;
        top.s_axi_arvalid = 1;
        clock();
        if (!top.s_axi_arready || top.s_axi_rvalid) {
            std::fprintf(stderr, "linux-test: AXI register read address handshake failed\n");
            return false;
        }
        clock();
        top.s_axi_arvalid = 0;
        top.s_axi_araddr = C33_REG_STATUS;
        for (unsigned i = 0; i < 4; ++i) {
            if (!top.s_axi_rvalid || top.s_axi_rdata[0] != C33_ID) {
                std::fprintf(stderr, "linux-test: AXI register response wasn't held\n");
                return false;
            }
            clock();
        }
        top.s_axi_rready = 1;
        clock();
        top.s_axi_rready = 0;
        // Leave a gap after reading one register and then read a
        // different one. Check for a spurious outstanding response.
        reg_read(C33_REG_STATUS);
        clock();
        if (top.s_axi_arvalid || top.s_axi_rvalid || reg_read(C33_REG_ID) != C33_ID) {
            std::fprintf(stderr, "linux-test: unexpected AXI register read after idle\n");
            return false;
        }
        constexpr unsigned tags = 12, bytes = 128;
        auto addr = [](unsigned tag) { return 0x8000u + (tag << 19); };
        uint8_t model[tags][bytes];
        for (unsigned tag = 0; tag < tags; ++tag) {
            for (unsigned i = 0; i < bytes; ++i)
                model[tag][i] = uint8_t(37 * tag + i);
            std::memcpy(ram + addr(tag), model[tag], bytes);
        }
        reg_write(C33_REG_WT_FIRST, addr(tags - 1));
        reg_write(C33_REG_WT_END, addr(tags - 1) + bytes);
        uint32_t seed = 123;
        auto next = [&]() {
            seed = seed * 1664525u + 1013904223u;
            return seed >> 8;
        };
        unsigned checks = 0;
        auto check = [&](unsigned tag) {
            uint8_t actual[bytes];
            // Alternate direction in groups of two so both the
            // just-written tag and a different tag get both orders.
            if (checks++ & 2) {
                for (unsigned n = bytes; n; n -= 16)
                    window_read(addr(tag) + n - 16, actual + n - 16, 16);
            } else {
                window_read(addr(tag), actual, bytes);
            }
            if (!std::memcmp(actual, model[tag], bytes))
                return true;
            std::fprintf(stderr, "cache conflict test failed at 0x%x\n", addr(tag));
            return false;
        };
        for (unsigned i = 0; i < 4096; ++i) {
            unsigned tag = next() % tags;
            unsigned start = (next() % (bytes / 16)) * 16, len = 16;
            if (i % 3 == 0) {
                start = next() % bytes;
                len = 1 + next() % (bytes - start);
            }
            for (unsigned j = start; j < start + len; ++j)
                model[tag][j] = uint8_t(next());
            window_write(addr(tag) + start, model[tag] + start, len);
            if (!check(i % 2 ? tag : next() % tags))
                return false;
        }
        for (unsigned tag = 0; tag < tags; ++tag)
            if (!check(tag))
                return false;
        if (std::memcmp(ram + addr(tags - 1), model[tags - 1], bytes)) {
            std::fprintf(stderr, "write-through data differs in DDR\n");
            return false;
        }
        return true;
    }

    // Miss on an odd set after reading the next higher set. The even
    // half of the returned burst must preserve resident lines and dirty
    // victims. Vary both the requested beat and DDR backpressure.
    bool test_descending(unsigned start)
    {
        constexpr unsigned tags = 12, bytes = 256;
        auto base = [start](unsigned t) { return start + (t << 19); };
        uint8_t model[tags][bytes];
        for (unsigned tag = 0; tag < tags; ++tag) {
            for (unsigned i = 0; i < bytes; ++i)
                model[tag][i] = uint8_t(29 * tag + i);
            std::memcpy(ram + base(tag), model[tag], bytes);
        }
        auto check = [&](unsigned tag, unsigned offset, unsigned size) {
            uint8_t actual[bytes];
            window_read(base(tag) + offset, actual, size);
            if (!std::memcmp(actual, model[tag] + offset, size))
                return true;
            std::fprintf(stderr, "descending read failed at %#x\n", base(tag) + offset);
            return false;
        };
        auto dirty = [&](unsigned tag, unsigned offset) {
            model[tag][offset] ^= 0xff;
            window_write(base(tag) + offset, model[tag] + offset, 1);
        };
        for (unsigned tag = 0; tag < tags; ++tag) {
            if (tag < 5)
                dirty(tag, tag + 1);
            if (!check(tag, 128, 4))
                return false;
            const auto before = read_commands;
            if (!check(tag, 64 + 16 * (tag % 4), 4))
                return false;
            if (read_commands != before + 1 || last_read != physical(base(tag)) || last_beats != 8) {
                std::fprintf(stderr, "missing reverse pair at %#x\n", base(tag));
                return false;
            }
            dirty(tag, 80 + tag);
            if (tag == 0 && !check(tag, 0, 16))
                return false;
        }
        for (unsigned tag = 0; tag < tags; ++tag)
            if (!check(tag, 0, bytes))
                return false;
        return true;
    }

    // Compare both traversal directions with a byte model. A complete
    // page after the initial demand block should take 15 stream reads.
    bool test_stream(unsigned start, bool reverse)
    {
        uint8_t page[4096], actual[4096];
        for (unsigned i = 0; i < sizeof page; ++i)
            page[i] = uint8_t(i * 37 + (i >> 7) + (i >> 9));
        std::memcpy(ram + start, page, sizeof page);
        auto before = stream_commands, regular = read_commands;
        auto lookups = top.rootp->kv260_c33_linux__DOT__l2_reads;
        for (unsigned n = 0; n < sizeof page; n += 16) {
            unsigned i = reverse ? sizeof page - 16 - n : n;
            window_read(start + i, actual + i, 16);
        }
        unsigned end = start + (reverse ? 0 : 3840);
        // Neighboring words should take most of the 256 lookups
        // off the L2 command port, even with address and beat stalls.
        // The bridge of the cluster sends every read to that port.
        lookups = top.rootp->kv260_c33_linux__DOT__l2_reads - lookups;
        if (LINUX_CORES == 1 && lookups > 64) {
            std::fprintf(stderr, "stream at %#x direction %d used %u L2 reads\n",
                         start, reverse ? -1 : 1, lookups);
            return false;
        }
        if (std::memcmp(page, actual, sizeof page) || last_stream != physical(end) ||
            stream_commands - before != 15 || read_commands - regular > 3) {
            std::fprintf(stderr, "stream at %#x direction %d: %llu speculative, %llu regular, "
                         "last %#llx, data %s\n", start, reverse ? -1 : 1,
                         (unsigned long long)(stream_commands - before),
                         (unsigned long long)(read_commands - regular),
                         (unsigned long long)last_stream,
                         std::memcmp(page, actual, sizeof page) ? "mismatch" : "ok");
            return false;
        }
        return true;
    }

    // Start in the upper 64 bytes of successive pairs. Each odd set
    // misses by itself and must use exactly four words of the right
    // stream buffer. The first access in each 256-byte block also
    // requests the next aligned block.
    bool test_stream_odd(unsigned start)
    {
        while (top.m_axi_arvalid || !reads.empty())
            clock();
        uint8_t page[4096], actual[256];
        for (unsigned i = 0; i < sizeof page; ++i)
            page[i] = uint8_t(19 * i + (i >> 6) + (i >> 8));
        std::memcpy(ram + start, page, sizeof page);
        auto before = stream_commands;
        window_read(start, actual, 256);
        auto regular = read_commands;
        for (unsigned i = 320; i < sizeof page; i += 128) {
            window_read(start + i, actual, 64);
            if (std::memcmp(actual, page + i, 64) || read_commands != regular) {
                std::fprintf(stderr, "odd set at %#x: %llu extra reads, data %s\n", start + i,
                             (unsigned long long)(read_commands - regular),
                             std::memcmp(actual, page + i, 64) ? "mismatch" : "ok");
                return false;
            }
        }
        if (stream_commands != before + 15 || last_stream != physical(start + 3840)) {
            std::fprintf(stderr, "incorrect read ahead from odd sets at %#x\n", start);
            return false;
        }
        return true;
    }

    // A complete store can pass a speculative burst on its way back
    // from DDR. A dirty line can be older than the read, in which case
    // the stale reply must also be rejected after a later writeback.
    bool test_stream_writes(unsigned start, bool odd = false)
    {
        for (unsigned trial = 0; trial < 4; ++trial, start += 4096) {
            // The previous trial may have issued a read past its end.
            while (top.m_axi_arvalid || !reads.empty())
                clock();
            uint8_t pattern[512], actual[512];
            for (unsigned i = 0; i < sizeof pattern; ++i)
                pattern[i] = uint8_t(17 * i + trial + (i >> 6));
            std::memcpy(ram + start, pattern, sizeof pattern);
            unsigned off = (trial & 1 ? 400 : 272) + (odd ? 64 : 0);
            if (trial == 3) {
                pattern[off] ^= 0x5a;
                window_write(start + off, pattern + off, 1);
            }
            if (trial == 1) {
                reg_write(C33_REG_WT_FIRST, start + 256);
                reg_write(C33_REG_WT_END, start + 512);
            }
            auto before = stream_commands;
            stream_delay = trial == 2 ? 256 : 0;
            window_read(start, actual, 256);
            // The speculative address can still be waiting for ARREADY.
            for (unsigned i = 0; i < 137 && top.m_axi_arvalid; ++i)
                clock();
            stream_delay = 0;
            if (stream_commands != before + 1 || last_stream != physical(start + 256)) {
                std::fprintf(stderr, "expected one read ahead at %#x, got %llu, last %#llx\n",
                             start, (unsigned long long)(stream_commands - before),
                             (unsigned long long)last_stream);
                return false;
            }
            if (trial < 3) {
                unsigned len = trial == 1 ? 3 : 16;
                for (unsigned i = 0; i < len; ++i)
                    pattern[off + i] ^= 0xa5;
                window_write(start + off, pattern + off, len);
                if (trial == 2 && reads.empty()) {
                    std::fprintf(stderr, "late stream read already finished\n");
                    return false;
                }
            } else {
                for (unsigned i = 1; i <= 8; ++i)
                    window_write(start + off + (i << 19), pattern, 1);
                if (ram[start + off] != pattern[off]) {
                    std::fprintf(stderr, "dirty stream line wasn't evicted\n");
                    return false;
                }
            }
            // Request the odd set by itself before its even neighbor
            // has a chance to reinstall it with a normal pair fill.
            if (odd) {
                unsigned at = off & ~63u;
                window_read(start + at, actual + at, 64);
                if (std::memcmp(actual + at, pattern + at, 64)) {
                    std::fprintf(stderr, "stale singleton after store at %#x\n", start + off);
                    return false;
                }
            }
            window_read(start + 256, actual + 256, 256);
            if (std::memcmp(pattern, actual, sizeof pattern)) {
                std::fprintf(stderr, "stale stream after store at %#x\n", start + off);
                return false;
            }
        }
        return true;
    }

    // The first pass brings the whole page into L1. Keep
    // changing all lanes so a duplicated response can't pass.
    bool test_window_pipeline()
    {
        constexpr unsigned n = 256;
        constexpr uint32_t address = 0x16b0000;
        Beat src[n], dst[n];
        for (unsigned i = 0; i < n; i++)
            for (unsigned j = 0; j < 16; j++)
                src[i].put(j, (i * 13) ^ j);
        window_write_burst(address, src, n);
        window_read_burst(address, dst, n);
        for (unsigned i = 0; i < n; i++)
            for (auto &w : src[i].word)
                w = ~w;
        uint64_t start = clocks;
        window_write_burst(address, src, n);
        unsigned writes = clocks - start;
        start = clocks;
        window_read_burst(address, dst, n);
        unsigned reads = clocks - start;
        std::printf("Window, %u full beats in %u write clocks and %u read clocks\n", n, writes, reads);
        for (unsigned i = 0; i < n; i++) {
            if (std::memcmp(src[i].word, dst[i].word, sizeof src[i].word)) {
                std::fprintf(stderr, "window stream mismatch at beat %u\n", i);
                return false;
            }
        }
        // Include the address, initial latency and final response.
        // A bubble per beat would roughly double either total. The
        // registered bridge of the cluster passes a beat every second
        // clock, so there a second bubble per beat is the failure.
        unsigned limit = LINUX_CORES > 1 ? 2 * n + 8 : n + 6;
        if (writes > limit || reads > limit) {
            std::fprintf(stderr, LINUX_CORES > 1 ? "window failed to sustain a beat in two clocks\n" :
                                                   "window failed to sustain a beat per clock\n");
            return false;
        }

        // Mix full, masked and narrow beats. Exercise the ends of both
        // queues, including a masked final beat with a store in flight.
        static constexpr unsigned lengths[] = {1, 2, 3, 7, 17, 255, 256};
        constexpr std::array<uint16_t, 7> masks = {0, 0xffff, 0x8001, 0, 0, 0x55aa, 0xff00};
        uint8_t expected[n * 16], actual[n * 16];
        for (unsigned i = 0; i < sizeof expected; ++i)
            expected[i] = src[i / 16].get(i % 16);
        for (unsigned len : lengths) {
            for (unsigned phase = 0; phase <= masks.size(); ++phase) {
                Beat changes[n];
                for (unsigned i = 0; i < len; ++i) {
                    unsigned mask = phase == masks.size() ? 0 : masks[(i + phase) % masks.size()];
                    for (unsigned j = 0; j < 16; ++j) {
                        uint8_t &b = expected[i * 16 + j];
                        uint8_t value = b ^ uint8_t(2 * i + 1);
                        changes[i].put(j, value);
                        if (mask & (1u << j))
                            b = value;
                    }
                    changes[i].strobe = mask;
                }
                window_write_burst(address, changes, len);
                window_read(address, actual, sizeof actual);
                if (std::memcmp(expected, actual, sizeof expected)) {
                    std::fprintf(stderr, "window mask mismatch for %u beats, phase %u\n",
                                 len, phase);
                    return false;
                }
            }
        }
        return true;
    }

    bool test_partial_lines()
    {
        uint8_t expected[4144], actual[sizeof expected];
        for (unsigned i = 0; i < sizeof expected; ++i)
            expected[i] = uint8_t((i >> 4) + i);
        window_write(0x5ff1, expected, sizeof expected);
        // All lanes, alternating strobes, a zero beat and a single
        // byte in each outer lane while the cache is hot or cold.
        const unsigned masks[] = {0xffff, 0xaaaa, 0x5555, 0, 1, 0x8000, 0x7093};
        Beat changes[256];
        for (unsigned i = 0; i < 256; ++i)
            for (unsigned j = 0; j < 16; ++j)
                if (masks[i % 7] & (1u << j)) {
                    unsigned off = 15 + i * 16 + j;
                    expected[off] ^= 0xfd;
                    changes[i].put(j, expected[off]);
                }
        // Reject an early WLAST, consume through AWLEN, and recover.
        window_write_burst(0x6000, changes, 4, 4, 1, true);
        window_write_burst(0x6000, changes, 256);
        window_read(0x5ff1, actual, sizeof actual);
        if (std::memcmp(expected, actual, sizeof expected)) {
            std::fprintf(stderr, "window byte strobes failed\n");
            return false;
        }
        // The unaligned first beat uses the last two lanes. Later
        // 8-byte beats start at a natural boundary on the next line.
        Beat narrow[4], response[4];
        for (unsigned i = 0; i < 26; ++i) {
            expected[29 + i] ^= 0x82;
            narrow[(i + 6) / 8].put((14 + i) % 16, expected[29 + i]);
        }
        window_write_burst(0x600e, narrow, 4, 3);
        window_read_burst(0x600e, response, 4, 3);
        for (unsigned i = 0; i < 26; ++i)
            if (response[(i + 6) / 8].get((14 + i) % 16) != expected[29 + i])
                return false;
        window_read(0x5ff1, actual, sizeof actual);
        return std::memcmp(expected, actual, sizeof expected) == 0;
    }

    // Match c33-linuxd -o. Only the visible pixels need write-through.
    // The end of the full framebuffer reservation would wrap to zero in the
    // 31-bit offset register for a 2 GiB guest.
    bool set_scanout(uint32_t first)
    {
        uint32_t end = first + scanout_size();
        reg_write(C33_REG_WT_FIRST, first);
        reg_write(C33_REG_WT_END, end);
        if (reg_read(C33_REG_WT_FIRST) != first || reg_read(C33_REG_WT_END) != end) {
            std::fprintf(stderr, "linux-test: invalid scanout range %#x..%#x\n", first, end);
            return false;
        }
        return true;
    }

    bool test_scanout()
    {
        uint32_t first = (reg_read(C33_REG_RAM_MIB) << 20) - video->reserved;
        if (!set_scanout(first))
            return false;
        // A partial write to a cached line can only reach DDR this
        // quickly when the write-through range includes the pixel.
        for (uint32_t offset : {first, first + scanout_size() - 2}) {
            uint8_t pixel[2];
            window_read(offset, pixel, sizeof pixel);
            pixel[0] ^= 0x5a;
            pixel[1] ^= 0xa5;
            window_write(offset, pixel, sizeof pixel);
            for (unsigned i = 0; i < 512 && std::memcmp(ram + offset, pixel, 2); ++i)
                clock();
            if (std::memcmp(ram + offset, pixel, 2)) {
                std::fprintf(stderr, "scanout pixel at %#x differs in DDR\n", offset);
                return false;
            }
        }
        return true;
    }

    bool test_blocks()
    {
        // Dirty one word of every block in the same set. Later reads
        // force even the final victims out before checking backing DDR.
        for (unsigned pass = 0; pass < 2; ++pass) {
            for (unsigned i = 0; i < guest_blocks; ++i) {
                uint32_t at = i * block_size + 0xc040, pattern = 0x12340000u + i;
                if (!pass) {
                    window_write(at, &pattern, sizeof pattern);
                } else {
                    uint32_t actual;
                    window_read(at, &actual, sizeof actual);
                    if (actual != pattern || std::memcmp(ram + at, &pattern, sizeof pattern)) {
                        std::fprintf(stderr, "linux-test: bad block %u at %#x\n", i, at);
                        return false;
                    }
                }
            }
        }
        std::printf("Checked %u scattered RAM blocks across both PS DDR banks\n", guest_blocks);
        return true;
    }

    // Run the boot ROM and a short PE program that posts two stores,
    // echoes a word, byte and halfword read, then writes a marker.
    // Keep each ARM request live long enough for the next to arrive.
    // A hold must also let the ARM use the window between requests.
    bool test_forwarding()
    {
        static const uint8_t code[] = {
            0x08, 0xc0, 0x40, 0xc0, 0x84, 0x6d, // xld.w %r4,0x00401018
            0x46, 0x3d, 0x47, 0x3d,             // store r6 and r7 with postincrement
            0x42, 0x31, 0x42, 0x3d,             // ld.w  %r2,[%r4]+ and store
            0x43, 0x25, 0x43, 0x35,             // ld.ub %r3,[%r4]+ and store
            0x42, 0x2d, 0x42, 0x39,             // ld.uh %r2,[%r4]+ and store
            0x42, 0x39, 0x46, 0x3c, 0x00, 0x1e  // repeat halfword, store r6, loop
        };
        struct Access { uint32_t request, value; };
        // Request bits 31, 30 and 29:28 encode busy, write and log2(bytes).
        static const Access accesses[] = {
            {0xe0001018, 0xd00dfeed}, {0xe000101c, 0x12345678},
            {0xa0001020, 0x98765432}, {0xe0001024, 0x98765432},
            {0x80001028, 0xabcdef95}, {0xc0001029, 0x95},
            {0x9000102a, 0xefababcd}, {0xd000102c, 0xabcd},
            {0xd000102e, 0xabcd}, {0xe0001030, 0xd00dfeed},
        };
        constexpr uint32_t run = C33_CONTROL_RUN | C33_CONTROL_FORWARD_IRQ;
        constexpr uint32_t hold = run | C33_CONTROL_HOLD;
        reg_write(C33_REG_CONTROL, 0);
        window_write(0x1000, code, sizeof code);
        reg_write(C33_REG_ENTRY, guest_base + 0x1000);
        reg_write(C33_REG_TREE, 0x12345678);
        reg_write(C33_REG_CONTROL, hold);
        for (unsigned i = 0; i < 1024; ++i)
            clock();
        for (const Access &a : accesses) {
            uint32_t pattern = ~a.request, copy = 0;
            window_write(0x2000, &pattern, sizeof pattern);
            window_read(0x2000, &copy, sizeof copy);
            if (copy != pattern || (reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD)) {
                std::fprintf(stderr, "window or hold failed before %#x\n", a.request);
                return false;
            }
            reg_write(C33_REG_CONTROL, run);
            for (unsigned i = 0; i < 1024 && !(reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD); ++i)
                clock();
            for (unsigned i = 0; i < 64; ++i)
                clock();
            uint32_t request = reg_read(C33_REG_FORWARD);
            uint32_t data = reg_read(C33_REG_FORWARD_DATA);
            if (request != a.request || ((request >> 30) == 3 && data != a.value)) {
                std::fprintf(stderr, "forwarded %#x data %#x, expected %#x data %#x\n",
                             request, data, a.request, a.value);
                return false;
            }
            reg_write(C33_REG_CONTROL, hold);
            reg_write(C33_REG_FORWARD_DONE, a.value);
        }
        reg_write(C33_REG_CONTROL, run);
        for (unsigned i = 0; i < 128; ++i)
            clock();
        if (reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD) {
            std::fprintf(stderr, "duplicate forwarded access\n");
            return false;
        }
        reg_write(C33_REG_CONTROL, 0);
        std::puts("Forwarded accesses and window holds passed");
        return true;
    }

    // Check each direction against full-width transfers so matching
    // errors in the two address sequences can't cancel each other out.
    int test_window()
    {
        for (unsigned size = 0; size <= 4; ++size) {
            for (unsigned burst = 0; burst <= 2; ++burst) {
                const unsigned bytes = 1u << size, n = 8;
                const unsigned start = 256 - bytes;
                uint8_t expected[400];
                Beat data[n], readback[n];
                for (unsigned i = 0; i < sizeof expected; ++i)
                    expected[i] = i;
                window_write(0, expected, sizeof expected);
                window_read_burst(start, readback, n, size, burst);
                for (unsigned beat = 0; beat < n; ++beat) {
                    unsigned at = start;
                    if (burst == 1)
                        at += beat * bytes;
                    if (burst == 2 && beat)
                        at = 256 - n * bytes + (beat - 1) * bytes;
                    unsigned lane = at % 16;
                    for (unsigned i = 0; i < bytes; ++i) {
                        if (readback[beat].get(lane + i) != uint8_t(at + i)) {
                            std::fprintf(stderr, "window read failed: size %u burst %u beat %u\n",
                                         size, burst, beat);
                            return 1;
                        }
                        expected[at + i] = 128 + beat * bytes + i;
                        data[beat].put(lane + i, expected[at + i]);
                    }
                }
                window_write_burst(start, data, n, size, burst);
                uint8_t actual[sizeof expected];
                window_read(0, actual, sizeof actual);
                if (std::memcmp(actual, expected, sizeof actual)) {
                    std::fprintf(stderr, "window write failed: size %u burst %u\n", size, burst);
                    return 1;
                }
            }
        }
        if (!test_window_pipeline() || !test_descending(0x1000f80u) ||
            !test_stream(0x1210000, false) ||
            !test_stream(0x1211000, true) || !test_stream_writes(0x1212000) ||
            !test_stream_odd(0x1216000) || !test_stream_writes(0x1217000, true))
            return 1;
        stall_beats = true;
        // In the upper half of an L2 way, the most significant set
        // bit selects a second DMA block, including on writeback.
        if (!test_stream(0x1640000, false) || !test_stream(0x1641000, true) ||
            !test_stream_writes(0x1642000) ||
            !test_stream_odd(0x1646000) || !test_stream_writes(0x1647000, true))
            return 1;
        // Let the demand burst finish long before the speculative
        // address is accepted. Include a replay during that stall.
        unsigned latency = ddr_latency;
        ddr_latency = 0;
        stall_beats = false;
        stall_addresses = true;
        if (!test_stream(0x1710000, false) || !test_stream(0x1711000, true) ||
            !test_stream_writes(0x1712000) ||
            !test_stream_odd(0x1716000) || !test_stream_writes(0x1717000, true))
            return 1;
        stall_addresses = false;
        stall_beats = true;
        ddr_latency = latency;
        if (!test_evictions() || !test_partial_lines() || !test_registers() ||
            !test_descending(0x1843f00u) || (guest_blocks && !test_blocks()) ||
            !test_scanout() || !test_forwarding())
            return 1;
        if (reg_read(C33_REG_AXI_ERRORS)) {
            std::fprintf(stderr, "window test received AXI errors\n");
            return 1;
        }
        std::puts("AXI window burst tests passed");
        return 0;
    }
};

Sim *sim;

// The guest RAM the fabric was given, at most the DDR model's size.
uint64_t guest_ram;

bool in_window(uint64_t addr, uint32_t len)
{
    return addr >= guest_base && addr - guest_base <= guest_ram && len <= guest_ram - (addr - guest_base);
}

bool guest_read(void *, uint64_t addr, void *dst, uint32_t len)
{
    if (!in_window(addr, len))
        return false;
    sim->window_read(uint32_t(addr - guest_base), dst, len);
    return true;
}

bool guest_write(void *, uint64_t addr, const void *src, uint32_t len)
{
    if (!in_window(addr, len))
        return false;
    sim->window_write(uint32_t(addr - guest_base), src, len);
    return true;
}

// The virtio lines into the fabric's interrupt controller: port inputs 0-2
// and key input 1, vectors 16, 17, 18 and 21. A device's line is set in
// lines_wanted and written to the fabric after the access that changed it.
uint32_t lines_wanted, lines_written;

struct Slot {
    virtio_dev *dev;
    uint32_t bit;
};
Slot slots[C33_VIRTIO_SLOTS];

void slot_irq(void *ctx, bool level)
{
    Slot *s = static_cast<Slot *>(ctx);
    lines_wanted = level ? lines_wanted | s->bit : lines_wanted & ~s->bit;
}

void attach(unsigned index, virtio_dev *d, uint32_t bit)
{
    slots[index] = {d, bit};
    d->read = guest_read;
    d->write = guest_write;
    d->set_irq = slot_irq;
    d->ctx = &slots[index];
}

// The ARM's loader: hold the core, copy the kernel and tree through the
// window, give the boot ROM the entry point and tree, release the core.
void boot(const c33_image &image, uint32_t control)
{
    sim->reg_write(C33_REG_CONTROL, 0);
    uint64_t start = sim->clocks;
    for (unsigned i = 0; i < image.nsegments; ++i) {
        const c33_segment &s = image.segments[i];
        sim->window_write(s.paddr - guest_base, s.bytes, s.memsz);
    }
    sim->window_write(image.tree_address - guest_base, image.tree, uint32_t(image.tree_len));
    sim->reg_write(C33_REG_ENTRY, image.entry);
    sim->reg_write(C33_REG_TREE, image.tree_address);
    lines_written = 0;
    sim->reg_write(C33_REG_LINES, 0);
    sim->reg_write(C33_REG_CONTROL, control);
    std::fprintf(stderr, "linux-test: entry 0x%08x, device tree at 0x%08x (%zu bytes), loaded in %llu clocks\n",
                 image.entry, image.tree_address, image.tree_len,
                 (unsigned long long)(sim->clocks - start));
}

// One forwarded access: a virtio register or the power register.
int forward()
{
    uint32_t request = sim->reg_read(C33_REG_FORWARD);
    bool store = request & (1u << 30);
    unsigned size = 1u << ((request >> 28) & 3);
    uint32_t offset = request & 0xfffff;
    uint32_t value = store ? sim->reg_read(C33_REG_FORWARD_DATA) : 0;
    int power = 0;
    if (offset < C33_VIRTIO_SLOTS * C33_VIRTIO_STRIDE) {
        Slot &s = slots[offset >> 12];
        uint32_t off = offset & 0xfff;
        if (off < VIRTIO_MMIO_SIZE) {
            if (store)
                virtio_mmio_write(s.dev, off, size, value);
            else
                value = virtio_mmio_read(s.dev, off, size);
        } else {
            value = 0;
        }
    } else if (offset - C33_RTC_OFFSET < GOLDFISH_RTC_SIZE) {
        value = store ? 0 : goldfish_rtc_read(offset - C33_RTC_OFFSET);
    } else if (offset == C33_POWER_OFFSET) {
        if (store && (value == C33_POWER_OFF || value == C33_POWER_RESTART))
            power = int(value);
        value = 0;
    } else {
        value = 0;
    }
    sim->reg_write(C33_REG_FORWARD_DONE, value);
    return power;
}

// Read the same coherent copy of RAM as the ARM display path.
const uint8_t *framebuffer(uint32_t offset)
{
    static std::vector<uint8_t> fb(scanout_size());
    sim->window_read(offset, fb.data(), fb.size());
    return fb.data();
}

void usage(const char *argv0)
{
    std::fprintf(stderr, "usage: %s -k VMLINUX -d DTB [-b DISK] [-r] [-x] [-c] [-m MIB] [-M] [-i FIFO] [-n CLOCKS] "
                 "[-f CLOCKS [-F]] [-w] [-H]\n       %s --test-window | --test-map [-H]\n", argv0, argv0);
    std::exit(2);
}
} // namespace

int main(int argc, char **argv)
{
    const char *kernel = nullptr, *dtb_path = nullptr, *disk = nullptr;
    const char *control_path = nullptr;
    bool readonly = false, extended = false, fb_hold = true, write_through = false;
    unsigned long long limit = 0, fb_every = 0;
    bool mapped = (argc == 2 || (argc == 3 && !std::strcmp(argv[2], "-H"))) &&
                  !std::strcmp(argv[1], "--test-map");
    if (mapped && argc == 3)
        video = &hd;
    unsigned ram_mib = mapped ? C33_RAM_MAX_MIB : C33_RAM_DEFAULT_MIB;
    bool test_window = mapped || (argc == 2 && !std::strcmp(argv[1], "--test-window"));
    int opt;
    while (!test_window && (opt = getopt(argc, argv, "k:d:b:rxci:m:Mn:f:FwH")) != -1) {
        switch (opt) {
        case 'k': kernel = optarg; break;
        case 'd': dtb_path = optarg; break;
        case 'H': video = &hd; break;
        case 'b': disk = optarg; break;
        case 'r': readonly = true; break;
        case 'x': extended = true; break;
        case 'c': break;
        case 'i': control_path = optarg; break;
        case 'm':
            ram_mib = c33_parse_ram_mib(optarg);
            if (!ram_mib)
                usage(argv[0]);
            break;
        case 'M': mapped = true; break;
        case 'n': limit = std::strtoull(optarg, nullptr, 0); break;
        case 'f': fb_every = std::strtoull(optarg, nullptr, 0); break;
        case 'F': fb_hold = false; break;
        case 'w': write_through = true; break;
        default: usage(argv[0]);
        }
    }
    if (!test_window && (!kernel || !dtb_path))
        usage(argv[0]);

    auto context = std::make_unique<VerilatedContext>();
    sim = new Sim(context.get());
    Sim &s = *sim;
    s.top.resetn = 0;
    for (unsigned i = 0; i < 8; ++i)
        s.clock();
    s.top.resetn = 1;
    for (unsigned i = 0; i < 8; ++i)
        s.clock();
    if (s.reg_read(C33_REG_ID) != C33_ID) {
        std::fprintf(stderr, "linux-test: the register block's ID is wrong\n");
        return 1;
    }
    // Model a 240 ns read at the machine's configured clock.
    const uint32_t cpu_hz = s.reg_read(C33_REG_CLOCK_HZ);
    s.ddr_latency = (240ull * cpu_hz + 500000000) / 1000000000;
    s.reg_write(C33_REG_RAM_LOW, uint32_t(ram_physical));
    s.reg_write(C33_REG_RAM_HIGH, uint32_t(ram_physical >> 32));
    s.reg_write(C33_REG_RAM_MIB, ram_mib);
    if ((mapped || ram_mib > bank_size >> 20) && !s.load_map(ram_mib)) {
        std::fprintf(stderr, "linux-test: failed to configure the RAM block map\n");
        return 1;
    }
    if (test_window)
        return s.test_window();

    static c33_image image;
    char err[256];
    if (!c33_image_load(&image, kernel, dtb_path, uint64_t(ram_mib) << 20, cpu_hz,
                        video == &hd ? video : nullptr, err, sizeof err)) {
        std::fprintf(stderr, "linux-test: %s\n", err);
        return 1;
    }

    static virtio_blk blk;
    static virtio_net net;
    static virtio_input keyboard, mouse;
    static virtio_dev rng;
    static const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xc3, 0x30, 0x01};
    int fd = disk ? open(disk, readonly ? O_RDONLY : O_RDWR) : open("/dev/null", O_RDONLY);
    if (fd < 0 || !virtio_blk_init(&blk, fd, readonly || !disk)) {
        std::perror(disk ? disk : "/dev/null");
        return 1;
    }
    virtio_net_init(&net, mac);
    net.send = [](void *, const void *, size_t) {};
    virtio_input_init(&keyboard, VIRTIO_INPUT_KEYBOARD);
    virtio_input_init(&mouse, VIRTIO_INPUT_MOUSE);
    attach(0, &blk.dev, 1);
    attach(1, &net.dev, 2);
    attach(2, &keyboard.dev, 4);
    attach(3, &mouse.dev, 16);
    virtio_rng_init(&rng);
    attach(4, &rng, 8);

    const kv_control ctl = {&keyboard, &mouse, framebuffer, image.framebuffer - guest_base, video};
    control_stream stream = {};
    pollfd fifo = {-1, POLLIN, 0};
    if (control_path) {
        fifo.fd = open(control_path, O_RDWR | O_NONBLOCK);
        if (fifo.fd < 0) {
            std::perror(control_path);
            return 1;
        }
    }
    if (write_through && !s.set_scanout(image.framebuffer - guest_base))
        return 1;
    guest_ram = uint64_t(ram_mib) << 20;
    const uint32_t control = C33_CONTROL_RUN | (extended ? C33_CONTROL_EXTENDED : 0) | C33_CONTROL_FORWARD_IRQ |
                             C33_CONTROL_CONSOLE_IRQ | C33_CONTROL_STOP_IRQ;
    boot(image, control);
    s.profile.start();
    s.profile.mark(*s.top.rootp, "boot");

    fcntl(STDIN_FILENO, F_SETFL, fcntl(STDIN_FILENO, F_GETFL) | O_NONBLOCK);
    std::deque<uint8_t> input;
    bool input_open = true;
    const char *stop = nullptr;
    int status = 1;
    uint64_t next_input = 0, progress = 0, next_progress = UINT64_MAX;
    uint32_t last_pc = 0;
    uint64_t next_fb = fb_every ? s.clocks + fb_every : UINT64_MAX;
    unsigned fb_row = 0, fb_slices = 0, fb_skipped = 0;
    if (const char *every = std::getenv("LINUX_TEST_PROGRESS")) {
        progress = std::strtoull(every, nullptr, 0);
        next_progress = progress ? s.clocks + progress : UINT64_MAX;
    }
    while (!stop) {
        s.clock();
        if (s.top.retire_valid)
            last_pc = s.top.retire_pc;
        if (s.clocks >= next_progress) {
            std::fprintf(stderr, "linux-test: %llu clocks, pc 0x%08x\n", (unsigned long long)s.clocks, last_pc);
#if LINUX_CORES > 1
            s.report_cpus();
#endif
            next_progress += progress;
        }
        if (limit && s.clocks >= limit) {
            stop = "clock limit";
            break;
        }
        // Match the ARM daemon. Fill the byte queue until the fabric
        // applies backpressure and poll again after the guest runs.
        if (s.clocks >= next_input) {
            if (input.empty() && input_open) {
                uint8_t buf[256];
                ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
                if (n > 0)
                    input.insert(input.end(), buf, buf + n);
                else if (n == 0 || (errno != EAGAIN && errno != EINTR))
                    input_open = false;
            }
            while (!input.empty() && !(s.reg_read(C33_REG_STATUS) & C33_STATUS_CONSOLE_FULL)) {
                s.reg_write(C33_REG_CONSOLE_IN, input.front());
                input.pop_front();
            }
            // Input queues and screenshots both access the RAM window.
            // Leave commands in the FIFO while a forwarded load owns it.
            uint64_t now_us = fifo.fd < 0 ? 0 :
                (s.clocks / cpu_hz) * 1000000 + (s.clocks % cpu_hz) * 1000000 / cpu_hz;
            if (fifo.fd >= 0 && (stream.due_us ? now_us >= stream.due_us :
                                poll(&fifo, 1, 0) > 0 && (fifo.revents & POLLIN))) {
                s.reg_write(C33_REG_CONTROL, control | C33_CONTROL_HOLD);
                if (!(s.reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD))
                    control_poll(&ctl, &stream, fifo.fd, now_us);
                s.reg_write(C33_REG_CONTROL, control);
            }
            next_input = s.clocks + 4096;
        }
        if (s.clocks >= next_fb) {
            static std::vector<uint8_t> slice(16 * video->width * 2);
            bool copy = true;
            next_fb = s.clocks + fb_every;
            if (fb_hold) {
                s.reg_write(C33_REG_CONTROL, control | C33_CONTROL_HOLD);
                copy = !(s.reg_read(C33_REG_STATUS) & C33_STATUS_FORWARD);
            }
            if (copy) {
                // The last 1080p slice has eight rows.
                unsigned rows = std::min(16u, video->height - fb_row);
                uint32_t stride = video->width * 2;
                s.window_read(image.framebuffer - guest_base + fb_row * stride, slice.data(), rows * stride);
                fb_row = (fb_row + rows) % video->height;
                fb_slices++;
            } else {
                fb_skipped++;
            }
            if (fb_hold)
                s.reg_write(C33_REG_CONTROL, control);
        }
        if (!s.top.irq && lines_wanted == lines_written)
            continue;
        uint32_t st = s.reg_read(C33_REG_STATUS);
        if (st & C33_STATUS_CONSOLE) {
            for (;;) {
                uint32_t v = s.reg_read(C33_REG_CONSOLE_OUT);
                if (!(v & 0x100))
                    break;
                std::fputc(int(v & 0xff), stdout);
                if (s.profile.active())
                    s.profile.console(*s.top.rootp, v & 0xff);
                // FB-CHECK on the console: compare the framebuffer now.
                static const char marker[] = "FB-CHECK";
                static unsigned matched;
                matched = char(v) == marker[matched] ? matched + 1 : char(v) == marker[0];
                if (matched == sizeof marker - 1)
                    stop = "FB-CHECK";
            }
            std::fflush(stdout);
        }
        if (st & C33_STATUS_OVERFLOW)
            std::fprintf(stderr, "linux-test: console output overflowed\n");
        if (st & (C33_STATUS_FAULT | C33_STATUS_DOUBLE_FAULT)) {
            if (st & C33_STATUS_DOUBLE_FAULT)
                std::fprintf(stderr, "linux-test: double fault: pc 0x%08x psr 0x%08x address 0x%08x "
                             "cause 0x%03x\n", s.reg_read(C33_REG_DF_PC), s.reg_read(C33_REG_DF_PSR),
                             s.reg_read(C33_REG_DF_ADDRESS), s.reg_read(C33_REG_DF_CAUSE));
            else
                std::fprintf(stderr, "linux-test: the core stopped on an unsupported instruction\n");
            stop = "core halted";
            break;
        }
        if (st & C33_STATUS_FORWARD) {
            int power = forward();
            if (power == int(C33_POWER_OFF)) {
                stop = "power off";
                status = 0;
            } else if (power == int(C33_POWER_RESTART)) {
                std::fprintf(stderr, "linux-test: restart\n");
                boot(image, control);
            }
        }
        if (lines_wanted != lines_written) {
            lines_written = lines_wanted;
            s.reg_write(C33_REG_LINES, lines_written);
        }
    }
    if (fifo.fd >= 0)
        close(fifo.fd);
    std::fflush(stdout);
    if (s.profile.active()) {
        s.profile.mark(*s.top.rootp, stop);
        if (s.profile.file)
            std::fclose(s.profile.file);
        if (s.profile.pc_file)
            std::fclose(s.profile.pc_file);
        s.profile.file = s.profile.pc_file = nullptr;
    }
#if LINUX_CORES > 1
    s.report_cpus();
#endif
    std::fprintf(stderr, "\nlinux-test: stopped (%s) after %llu clocks, %u AXI errors\n", stop,
                 (unsigned long long)s.clocks, s.reg_read(C33_REG_AXI_ERRORS));
    if (fb_every)
        std::fprintf(stderr, "linux-test: %u framebuffer slices copied, %u skipped for a forwarded access\n",
                     fb_slices, fb_skipped);
    {
        size_t fb_size = scanout_size();
        const uint32_t fb = image.framebuffer - guest_base;
        unsigned differ = 0, nonzero = 0;
        const uint8_t *cached = framebuffer(fb);
        for (size_t i = 0; i < fb_size; i += 16) {
            const uint8_t *d = s.ddr(s.physical(fb + i));
            differ += std::memcmp(d, cached + i, 16) != 0;
            for (unsigned j = 0; j < 16; ++j)
                nonzero += cached[i + j] != 0;
        }
        std::fprintf(stderr, "linux-test: framebuffer: %u nonzero bytes, %u of %zu 16-byte words differ "
                     "between the DDR and the caches\n", nonzero, differ, fb_size / 16);
        if (write_through && differ)
            return 1;
    }
    return status;
}
