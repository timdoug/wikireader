// Run mmu_test.S on the C model of the emulator and on the RTL core with the
// translation unit, in lockstep (kv260/MMU.md, section 11.1).
//
//   mmu-lockstep ELF [--final N] [--stall SEED]
//
// Each model has a separate copy of a 4 MiB RAM, loaded at the ELF
// physical addresses, with the page tables of mmu_test.h. At every RTL
// retirement the C model is stepped to the same point, and the registers,
// both stack banks, the MMU registers and every word either model wrote
// since the last comparison must agree. --final selects the last test of
// the program (1 and 2 end in a double fault, and the record is compared), and
// --stall adds random busy cycles and latency on both memory ports.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "Vc33MMU.h"
#include "Vc33MMU___024root.h"

extern "C" {
#include "c33.h"
}
#include "mmu_test.h"

namespace {
std::vector<uint8_t> ram_c(RAM_SIZE), ram_r(RAM_SIZE);
std::set<uint32_t> touched;
uint32_t stall_state;

uint32_t ram_read(const std::vector<uint8_t> &ram, uint32_t a, unsigned size)
{
    uint32_t v = 0;
    for (unsigned i = 0; i < size; i++)
        v |= uint32_t(ram[(a + i) & (RAM_SIZE - 1)]) << (8 * i);
    return v;
}

void ram_write(std::vector<uint8_t> &ram, uint32_t a, unsigned size, uint32_t v)
{
    for (unsigned i = 0; i < size; i++)
        ram[(a + i) & (RAM_SIZE - 1)] = uint8_t(v >> (8 * i));
    touched.insert(a & (RAM_SIZE - 4));
    touched.insert((a + size - 1) & (RAM_SIZE - 4));
}

uint32_t c_read(void *, uint32_t a, unsigned size) { return ram_read(ram_c, a, size); }
void c_write(void *, uint32_t a, unsigned size, uint32_t v) { ram_write(ram_c, a, size, v); }

void put32(uint32_t a, uint32_t v)
{
    ram_write(ram_c, a, 4, v);
    ram_write(ram_r, a, 4, v);
}

uint32_t pte(uint32_t pa, uint32_t flags) { return (pa >> 12) << 10 | flags; }

// Load the PT_LOAD segments at their physical addresses.
uint32_t load_elf(const char *path)
{
    FILE *f = std::fopen(path, "rb");
    if (!f) {
        std::perror(path);
        std::exit(2);
    }
    std::vector<uint8_t> file;
    int ch;
    while ((ch = std::fgetc(f)) != EOF)
        file.push_back(uint8_t(ch));
    std::fclose(f);
    auto u16 = [&](size_t o) { return uint32_t(file[o]) | uint32_t(file[o + 1]) << 8; };
    auto u32 = [&](size_t o) { return u16(o) | u16(o + 2) << 16; };
    if (file.size() < 52 || std::memcmp(file.data(), "\x7f" "ELF\x01\x01", 6) != 0) {
        std::fprintf(stderr, "%s: not an ELF32 little-endian file\n", path);
        std::exit(2);
    }
    uint32_t phoff = u32(28), phentsize = u16(42), phnum = u16(44);
    for (uint32_t i = 0; i < phnum; i++) {
        size_t ph = phoff + i * phentsize;
        if (u32(ph) != 1)
            continue;
        uint32_t offset = u32(ph + 4), paddr = u32(ph + 12), filesz = u32(ph + 16);
        for (uint32_t k = 0; k < filesz; k++) {
            ram_c[(paddr + k) & (RAM_SIZE - 1)] = file[offset + k];
            ram_r[(paddr + k) & (RAM_SIZE - 1)] = file[offset + k];
        }
    }
    return u32(24);
}

void build_tables()
{
    const uint32_t V = 1, R = 2, W = 4, X = 8, U = 0x10, G = 0x20, A = 0x40, D = 0x80;
    const uint32_t URW = V | R | W | U | A | D;
    for (uint32_t root : {uint32_t(ROOT1), uint32_t(ROOT2)}) {
        put32(root + 0 * 4, pte(0, V | R | W | X | G | A | D));
        put32(root + 1 * 4, pte(L2_K, V | G));
        put32(root + 0x100 * 4, pte(root == ROOT1 ? L2_1 : L2_2, V));
    }
    put32(L2_K + 0 * 4, pte(KPAGE_PA, V | R | W | G | A | D));
    put32(L2_K + 1 * 4, pte(KPAGE_PA + 0x1000, V | R | W | G | A | D));
    put32(ROOT1 + 0x101 * 4, pte(L2_1, V | A));            // A in a pointer: cause 3
    put32(ROOT1 + 0x200 * 4, pte(0, URW));                 // a user megapage
    put32(ROOT1 + 0x201 * 4, pte(0x1000, URW));            // misaligned: cause 7
    put32(ROOT1 + 0x202 * 4, pte(0, URW) | 0x80000000u);   // past 32 bits: cause 9
    put32(ROOT1 + 0x203 * 4, pte(L2_P, V));
    put32(L2_P, pte(0, URW) | 0x80000000u);
    // Mirror the test RAM in a region with 16-byte stores, as on KV260.
    put32(ROOT1 + 0x204 * 4, pte(0x10000000, URW));
    put32(L2_1 + PG_MIXED * 4, pte(UPA(PG_DATA), URW));
    put32(L2_1 + (PG_MIXED + 1) * 4, pte(0x10000000 + UPA(PG_STACK2), URW));
    put32(L2_1 + (PG_MIXED + 2) * 4, pte(UPA(PG_DATA4), URW));
    const uint32_t wide = 0x10000000;
    const uint32_t split[] = {
        pte(wide + UPA(PG_DATA), URW), pte(wide + UPA(PG_STACK2), URW), 0,
        pte(wide + UPA(PG_DATA3), URW), pte(wide + UPA(PG_DATA4), URW & ~W),
        pte(UPA(PG_DATA), URW), pte(wide + UPA(PG_DATA3), URW)};
    for (unsigned i = 0; i < 7; i++)
        put32(L2_1 + (PG_SPLIT + i) * 4, split[i]);
    const struct { unsigned page; uint32_t flags; } pages[] = {
        {PG_CODE, V | R | X | U | A}, {PG_DATA, URW}, {PG_STACK2, URW}, {PG_STACK, URW},
        {PG_NOA, URW & ~A}, {PG_NOD, URW & ~D}, {PG_DATA3, URW}, {PG_RO, V | R | U | A},
        {PG_CODE2, V | R | X | U | A}, {PG_SUPER, V | R | W | A | D},
        {PG_WONLY, V | W | U | A | D}, {PG_NOX, V | R | U | A}, {PG_DATA4, URW},
        {PG_XONLY, V | X | U | A}, {PG_CODE3, V | R | X | U | A}, {PG_CODE4, V | R | X | U | A},
        {PG_SUPERX, V | R | X | A},
    };
    for (const auto &p : pages) {
        put32(L2_1 + p.page * 4, pte(UPA(p.page), p.flags));
        uint32_t pa = p.page == PG_DATA ? UPA(PG_DATA4) : UPA(p.page);
        put32(L2_2 + p.page * 4, pte(pa, p.flags));
    }
}

bool stall(unsigned one_in)
{
    if (!stall_state)
        return false;
    stall_state ^= stall_state << 13;
    stall_state ^= stall_state >> 17;
    stall_state ^= stall_state << 5;
    return stall_state % one_in == 0;
}

struct State {
    uint32_t r[16], psr, sp, sp_other, ptbr, far, fsr, mmucr, tp, ttbr, alr, ahr, pc;
    unsigned ext;
    bool delay;
};

State rtl_state(const Vc33MMU &top)
{
    const auto &c = *top.rootp;
    State s{};
    for (unsigned i = 0; i < 16; i++)
        s.r[i] = c.c33_mmu_sim__DOT__core__DOT__gpr[i];
    s.psr = c.c33_mmu_sim__DOT__core__DOT__psr;
    s.sp = c.c33_mmu_sim__DOT__core__DOT__sp;
    s.sp_other = c.c33_mmu_sim__DOT__core__DOT__sp_other;
    s.ptbr = c.c33_mmu_sim__DOT__core__DOT__ptbr;
    s.far = c.c33_mmu_sim__DOT__core__DOT__far;
    s.fsr = c.c33_mmu_sim__DOT__core__DOT__fsr;
    s.mmucr = c.c33_mmu_sim__DOT__core__DOT__mmucr;
    s.tp = c.c33_mmu_sim__DOT__core__DOT__tp;
    s.ttbr = c.c33_mmu_sim__DOT__core__DOT__ttbr;
    s.alr = c.c33_mmu_sim__DOT__core__DOT__alr;
    s.ahr = c.c33_mmu_sim__DOT__core__DOT__ahr;
    s.pc = c.c33_mmu_sim__DOT__core__DOT__pc;
    s.ext = c.c33_mmu_sim__DOT__core__DOT__ext_count;
    s.delay = c.c33_mmu_sim__DOT__core__DOT__delay_pending;
    return s;
}

State c_state(const c33 &c)
{
    State s{};
    std::memcpy(s.r, c.r, sizeof s.r);
    s.psr = c.sr[SR_PSR];
    s.sp = c.sr[SR_SP];
    s.sp_other = c.sp_other;
    s.ptbr = c.sr[SR_PTBR];
    s.far = c.sr[SR_FAR];
    s.fsr = c.sr[SR_FSR];
    s.mmucr = c.sr[SR_MMUCR];
    s.tp = c.sr[SR_TP];
    s.ttbr = c.sr[SR_TTBR];
    s.alr = c.sr[SR_ALR];
    s.ahr = c.sr[SR_AHR];
    s.pc = c.pc;
    s.ext = c.n_ext;
    s.delay = c.delay_pending;
    return s;
}

bool same_point(const State &a, const State &b)
{
    return a.pc == b.pc && a.ext == b.ext && a.delay == b.delay;
}

// The register of a load is written by the memory stage after the load
// retires. It is left out at retirement and checked as it is written.
int skip_register = -1;
int pending_register = -1;
uint32_t pending_value;

int compare(const State &rtl, const State &ref, uint32_t retired_pc)
{
    int bad = 0;
    auto field = [&](const char *name, uint32_t got, uint32_t want) {
        if (got != want) {
            std::printf("  %-8s rtl 0x%08x  c 0x%08x\n", name, got, want);
            bad++;
        }
    };
    char name[8];
    for (unsigned i = 0; i < 16; i++) {
        std::snprintf(name, sizeof name, "r%u", i);
        if (int(i) != skip_register)
            field(name, rtl.r[i], ref.r[i]);
    }
    field("psr", rtl.psr, ref.psr);
    field("sp", rtl.sp, ref.sp);
    field("sp_other", rtl.sp_other, ref.sp_other);
    field("ptbr", rtl.ptbr, ref.ptbr);
    field("far", rtl.far, ref.far);
    field("fsr", rtl.fsr, ref.fsr);
    field("mmucr", rtl.mmucr, ref.mmucr);
    field("tp", rtl.tp, ref.tp);
    field("ttbr", rtl.ttbr, ref.ttbr);
    field("alr", rtl.alr, ref.alr);
    field("ahr", rtl.ahr, ref.ahr);
    field("pc", rtl.pc, ref.pc);
    for (uint32_t a : touched) {
        uint32_t got = ram_read(ram_r, a, 4), want = ram_read(ram_c, a, 4);
        if (got != want) {
            std::printf("  [%08x] rtl 0x%08x  c 0x%08x\n", a, got, want);
            bad++;
        }
    }
    touched.clear();
    if (bad)
        std::printf("MISMATCH after the instruction at 0x%08x\n", retired_pc);
    return bad;
}

void print_log()
{
    static const char *const kinds[] = {"fetch", "load", "store", "rmw"};
    uint32_t end = ram_read(ram_c, KDATA + 20, 4);
    for (uint32_t e = LOG; e + 24 <= end; e += 24) {
        uint32_t v = ram_read(ram_c, e, 4), far = ram_read(ram_c, e + 4, 4);
        uint32_t fsr = ram_read(ram_c, e + 8, 4), pc = ram_read(ram_c, e + 12, 4);
        uint32_t psr = ram_read(ram_c, e + 16, 4), usp = ram_read(ram_c, e + 20, 4);
        if (v == 4 || v == 5)
            std::printf("  vector %2u  pc %08x  far %08x  cause %u %s%s  usp %08x\n", v, pc,
                        far, fsr & 15, kinds[(fsr >> 4) & 3], fsr & 64 ? " user" : "", usp);
        else
            std::printf("  vector %2u  pc %08x  psr %08x  usp %08x\n", v, pc, psr, usp);
    }
}
} // namespace

int main(int argc, char **argv)
{
    const char *elf = nullptr;
    uint32_t final_test = 0;
    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--final" && i + 1 < argc)
            final_test = std::strtoul(argv[++i], nullptr, 0);
        else if (arg == "--stall" && i + 1 < argc)
            stall_state = std::strtoul(argv[++i], nullptr, 0);
        else
            elf = argv[i];
    }
    if (!elf) {
        std::fprintf(stderr, "usage: mmu-lockstep ELF [--final N] [--stall SEED]\n");
        return 2;
    }
    const uint32_t seed = stall_state;

    uint32_t entry = load_elf(elf);
    build_tables();
    put32(0, entry);  // the reset vector
    put32(FINAL_TEST, final_test);
    touched.clear();

    static c33 ref;
    ref.bus.read = c_read;
    ref.bus.write = c_write;
    ref.extended = true;
    ref.no_ram_banks = uint16_t(~0x01fe);
    c33_reset(&ref, entry);
    ref.sr[SR_TTBR] = 0;

    auto context = std::make_unique<VerilatedContext>();
    auto top = std::make_unique<Vc33MMU>(context.get());
    // The first evaluation applies the port defaults of c33_core to the top
    // inputs, so the inputs are set after it.
    top->eval();
    top->extended = 1;
    top->reset = 1;
    top->clk = 0;
    top->eval();
    top->clk = 1;
    top->eval();
    top->clk = 0;
    top->reset = 0;
    top->eval();

    bool d_out = false, i_ok = false;
    unsigned d_wait = 0;
    uint32_t d_data = 0;
    uint32_t line[4] = {};
    // The line of the last read of 16 bytes reaches the vector unit in
    // the clock after the reply.
    uint32_t held[4] = {};
    bool line_read = false;
    unsigned offset = 0, repeats = 0, reversed = 0, doubles = 0;
    uint8_t source[32] = {};
    uint32_t addresses[2] = {};
    bool merged = false;
    uint16_t i_data = 0, i_upper = 0;
    uint64_t cycles = 0, retired = 0, stepped = 0;
    unsigned early_used = 0, early_stale = 0;
    unsigned returns = 0, corrections = 0;
    unsigned compares = 0, branches = 0, misses = 0, slots = 0;
    unsigned mem_branches = 0, mem_cross = 0, mem_traps = 0;
    int bad = 0;
    bool finished = false;
    while (cycles < 2000000 && !bad) {
        top->m_d_ready = d_out && d_wait == 0;
        top->m_d_rdata = d_data;
        top->m_d_busy = stall(4);
        top->m_i_ready = i_ok;
        top->m_i_rdata = i_data;
        top->m_i_upper = i_upper;
        for (unsigned i = 0; i < 4; i++)
            top->m_d_line_in[i] = held[i];
        top->eval();

        const auto &core = *top->rootp;
        unsigned target = core.c33_mmu_sim__DOT__core__DOT__profile_target;
        early_used += (target >> 1) & 1;
        early_stale += (target >> 2) & 1;
        unsigned return_step = core.c33_mmu_sim__DOT__core__DOT__profile_return;
        returns += return_step & 1;
        corrections += return_step >> 1;
        unsigned compare_step = core.c33_mmu_sim__DOT__core__DOT__profile_compare;
        compares += compare_step & 1;
        branches += (compare_step >> 1) & 1;
        misses += (compare_step >> 2) & 1;
        slots += compare_step >> 3;
        unsigned memory_step = core.c33_mmu_sim__DOT__core__DOT__profile_mem_branch;
        mem_branches += memory_step & 1;
        mem_cross += (memory_step >> 1) & 1;
        mem_traps += memory_step >> 2;
        if (pending_register >= 0 && core.c33_mmu_sim__DOT__core__DOT__w2_en) {
            if (core.c33_mmu_sim__DOT__core__DOT__m_idx == unsigned(pending_register) &&
                core.c33_mmu_sim__DOT__core__DOT__m_data != pending_value) {
                std::printf("  r%d loaded rtl 0x%08x  c 0x%08x\n", pending_register,
                            core.c33_mmu_sim__DOT__core__DOT__m_data, pending_value);
                std::printf("MISMATCH in a load's result\n");
                bad++;
                break;
            }
            pending_register = -1;
        }

        const bool completing = top->m_d_ready;
        uint32_t next[4];
        std::memcpy(next, completing && line_read ? line : held, sizeof next);
        if (top->m_d_req && !top->m_d_busy && (!d_out || completing)) {
            const unsigned size = 1u << top->m_d_size;
            if (top->m_d_size == 3) {
                if ((top->m_d_addr >> 28) != 1 ||
                    (top->m_d_write && !top->m_d_vector && (top->m_d_addr & 15))) {
                    std::fprintf(stderr, "invalid line transfer at %08x\n", top->m_d_addr);
                    return 1;
                }
                if (top->m_d_write && top->m_d_vector) {
                    for (unsigned i = 0; i < 16; ++i)
                        if (top->m_d_lanes >> i & 1)
                            ram_write(ram_r, (top->m_d_addr & ~15u) + i, 1,
                                      top->m_d_line_out[i / 4] >> (8 * (i % 4)) & 255);
                } else if (top->m_d_write) {
                    for (unsigned i = 0; i < 4; ++i)
                        ram_write(ram_r, top->m_d_addr + 4*i, 4,
                                  top->m_d_copy ? line[i] : top->m_d_wdata);
                } else {
                    // Model a sliding two-line window independently
                    // of the byte rotation and lane enables in the L1.
                    const uint32_t addr = top->m_d_addr;
                    const unsigned off = addr & 15;
                    const bool merge = top->m_d_copy;
                    const bool pack = merge && !offset && !off && !merged;
                    const bool reverse = merge && !pack && off == offset;
                    if (!merge) {
                        offset = off;
                        std::memset(source + 16, 0, 16);
                    } else if (!pack && (!offset || (!top->m_d_vector && (reverse ? !merged : off + 1 != offset)))) {
                        std::fprintf(stderr, "invalid copy merge at %08x (offset %u)\n", addr, offset);
                        return 1;
                    } else if (merged) {
                        // Reuse is legal only for adjacent lines on one page.
                        const unsigned keep = reverse ? 0 : 1;
                        uint32_t old = addresses[keep];
                        if (old != (addr & ~15u) + (reverse ? 16 : -16) || (addr ^ old) >> 12) {
                            std::fprintf(stderr, "invalid copy continuation at %08x after %08x\n", addr, old);
                            return 1;
                        }
                        std::memcpy(source + 16 * !keep, source + 16 * keep, 16);
                        addresses[!keep] = old;
                        repeats++;
                        reversed += reverse;
                    }
                    merged = merge;
                    unsigned part = merge && !reverse;
                    addresses[part] = addr & ~15u;
                    for (unsigned i = 0; i < 16; ++i)
                        source[16 * part + i] = ram_read(ram_r, addresses[part] + i, 1);
                    for (auto &v : line)
                        v = 0;
                    // A vector load selects the bytes of a single line.
                    const bool raw = top->m_d_vector && !merge;
                    if (pack) {
                        for (unsigned i = 0; i < 8; ++i) {
                            const uint8_t *p = source + 4 * i;
                            unsigned pixel = ((p[2] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[0] >> 3);
                            line[i / 2] |= pixel << (16 * (i % 2));
                        }
                    } else {
                        for (unsigned i = 0; i < 16; ++i)
                            line[i / 4] |= uint32_t(source[(raw ? 0 : offset) + i]) << (8 * (i % 4));
                    }
                    d_data = line[0];
                }
            } else if (top->m_d_write) {
                ram_write(ram_r, top->m_d_addr, size, top->m_d_wdata);
                if (top->m_d_wide) {
                    ram_write(ram_r, top->m_d_addr + 4, 4, top->m_d_upper);
                    doubles++;
                }
            }
            else
                d_data = ram_read(ram_r, top->m_d_addr, size);
            line_read = top->m_d_size == 3 && !top->m_d_write;
            d_out = true;
            d_wait = stall(3) ? 1 + stall_state % 3 : 0;
        } else if (completing) {
            d_out = false;
        } else if (d_out && d_wait) {
            d_wait--;
        }
        i_ok = top->m_i_req && !stall(4);
        i_data = uint16_t(ram_read(ram_r, top->m_i_addr, 2));
        i_upper = uint16_t(ram_read(ram_r, top->m_i_addr | 2u, 2));

        top->clk = 1;
        top->eval();
        top->clk = 0;
        top->eval();
        std::memcpy(held, next, sizeof held);
        cycles++;

        if (top->fault) {
            std::printf("RTL stopped on an unsupported instruction at 0x%08x\n",
                        rtl_state(*top).pc);
            bad++;
            break;
        }
        if (top->double_fault) {
            for (unsigned n = 0; n < 4 && !ref.halted; n++, stepped++)
                c33_step(&ref);
            if (!ref.double_fault) {
                std::printf("RTL double fault, the C model did not stop\n");
                bad++;
                break;
            }
            auto field = [&](const char *name, uint32_t got, uint32_t want) {
                if (got != want) {
                    std::printf("  df %-8s rtl 0x%08x  c 0x%08x\n", name, got, want);
                    bad++;
                }
            };
            field("pc", top->df_pc, ref.df_pc);
            field("psr", top->df_psr, ref.df_psr);
            field("vector", top->df_vector, ref.df_vector);
            field("stage", top->df_stage, ref.df_stage);
            field("address", top->df_address, ref.df_address);
            // The state of a stopped core is the record and the registers;
            // the program counter of a stopped core is not architectural.
            State stopped = c_state(ref);
            stopped.pc = rtl_state(*top).pc;
            bad += compare(rtl_state(*top), stopped, 0);
            std::printf("double fault: vector %u, stage %u, address 0x%08x\n",
                        unsigned(top->df_vector), unsigned(top->df_stage), top->df_address);
            finished = true;
            break;
        }
        if (!top->retire_valid)
            continue;
        retired++;
        const State rtl = rtl_state(*top);
        State ref_now = c_state(ref);
        for (unsigned n = 0; n < 4 && !same_point(rtl, ref_now) && !ref.halted; n++) {
            c33_step(&ref);
            stepped++;
            ref_now = c_state(ref);
        }
        const auto &now = *top->rootp;
        skip_register = -1;
        if (now.c33_mmu_sim__DOT__core__DOT__m_valid && now.c33_mmu_sim__DOT__core__DOT__m_dest == 1) {
            skip_register = now.c33_mmu_sim__DOT__core__DOT__m_idx;
            pending_register = skip_register;
            pending_value = ref_now.r[skip_register];
        }
        bad += compare(rtl, ref_now, top->retire_pc);
        if (ram_read(ram_r, FINISH, 4) == 0x600dc0de) {
            finished = true;
            break;
        }
    }
    if (!bad && !finished) {
        std::printf("the program did not finish in %llu cycles\n", (unsigned long long)cycles);
        bad++;
    }
    if (!bad) {
        for (uint32_t a = 0; a < RAM_SIZE; a += 4)
            if (ram_read(ram_r, a, 4) != ram_read(ram_c, a, 4)) {
                std::printf("RAM differs at 0x%08x\n", a);
                bad++;
                break;
            }
    }
    print_log();
    if (repeats)
        std::printf("reused %u source lines (%u backward)\n", repeats, reversed);
    if (doubles)
        std::printf("stores of eight bytes: %u\n", doubles);
    if (early_used || early_stale)
        std::printf("early fetch: %u targets used, %u stale targets retried\n", early_used, early_stale);
    if (returns)
        std::printf("overlapped returns: %u, corrections %u\n", returns, corrections);
    if (compares)
        std::printf("compares during loads: %u, paired branches %u, corrections %u (%u delayed)\n",
                    compares, branches, misses, slots);
    if (mem_branches || mem_traps)
        std::printf("memory and branch pairs: %u retired (%u across fetches), %u trapped\n",
                    mem_branches, mem_cross, mem_traps);
    std::printf("%s: %llu retirements, %llu C steps, %llu cycles, final test %u, stall seed %u\n",
                bad ? "MMU lockstep FAILED" : "MMU lockstep matched",
                (unsigned long long)retired, (unsigned long long)stepped,
                (unsigned long long)cycles, final_test, seed);
    return bad ? 1 : 0;
}
