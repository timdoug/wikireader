// The Verilated C33 core and translation unit (rtl/mmu_sim.sv) as the CPU of
// the wremu-kv260 machine. kv260.c is compiled with c33_step and c33_reset
// renamed to the functions here, so the machine, the device tree handoff,
// the virtio devices and the console are those of wremu-kv260, and every
// instruction runs on the RTL.
//
// Every memory request completes in the cycle it is made, so one host clock
// is one core clock.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "Vc33KV.h"
#include "Vc33KV___024root.h"

extern "C" {
#include "c33.h"
}

namespace {
std::unique_ptr<VerilatedContext> context;
std::unique_ptr<Vc33KV> top;
bool after_reset, vector_pending;
// RTL_TRACE=CYCLE lists each retired instruction from that cycle on.
uint64_t trace_from = UINT64_MAX;
uint32_t reset_entry;

// The longest instruction: an exception entry with a fetch walk, a data
// walk, the frame and handler probes, and the frame itself.
constexpr unsigned STEP_CLOCKS = 256;

void edge()
{
    top->clk = 0;
    top->eval();
    top->clk = 1;
    top->eval();
    top->clk = 0;
    top->eval();
}

struct Answers {
    bool i_ready = false, d_ready = false;
    uint16_t i_rdata = 0;
    uint32_t d_rdata = 0;
};

Answers service_bus(c33 &host)
{
    Answers answers;
    if (top->m_i_req) {
        answers.i_ready = true;
        answers.i_rdata = host.bus.read(host.bus.ctx, top->m_i_addr, 2);
    }
    if (!top->m_d_req)
        return answers;
    const uint32_t addr = top->m_d_addr;
    const unsigned size = 1u << top->m_d_size;
    answers.d_ready = true;
    if (vector_pending && !top->m_d_write) {
        // The reset vector, read from address 0 by the first load after reset.
        vector_pending = false;
        answers.d_rdata = reset_entry;
    } else if (top->m_d_write) {
        host.bus.write(host.bus.ctx, addr, size, top->m_d_wdata);
    } else {
        answers.d_rdata = host.bus.read(host.bus.ctx, addr, size);
    }
    return answers;
}

void apply(const Answers &answers)
{
    top->m_i_ready = answers.i_ready;
    top->m_i_rdata = answers.i_rdata;
    top->m_i_upper = 0; // The emulator bus co-simulation fetches one halfword.
    top->m_d_busy = 0;
    top->m_d_ready = answers.d_ready;
    top->m_d_rdata = answers.d_rdata;
    top->eval();
}

void copy_state(c33 &host)
{
    const auto &root = *top->rootp;
    host.pc = root.c33_mmu_sim__DOT__core__DOT__pc;
    host.sr[SR_SP] = root.c33_mmu_sim__DOT__core__DOT__sp;
    host.sr[SR_PSR] = root.c33_mmu_sim__DOT__core__DOT__psr;
    host.sr[SR_ALR] = root.c33_mmu_sim__DOT__core__DOT__alr;
    host.sr[SR_AHR] = root.c33_mmu_sim__DOT__core__DOT__ahr;
    host.sleeping = top->sleeping;
    for (unsigned i = 0; i < 16; ++i)
        host.r[i] = root.c33_mmu_sim__DOT__core__DOT__gpr[i];
}
} // namespace

extern "C" void c33_rtl_reset(c33 *host, uint32_t entry)
{
    c33_reset(host, entry);
    if (!top) {
        if (const char *from = std::getenv("RTL_TRACE"))
            trace_from = std::strtoull(from, nullptr, 0);
        context = std::make_unique<VerilatedContext>();
        top = std::make_unique<Vc33KV>(context.get());
        // The first evaluation applies the port defaults of c33_core to the
        // top inputs, so the inputs are set after it.
        top->eval();
    }
    top->extended = host->extended;
    top->reset = 1;
    top->nmi = 0;
    top->irq_valid = 0;
    top->wake = 0;
    apply({});
    edge();
    top->reset = 0;
    top->eval();
    vector_pending = true;
    reset_entry = entry;
    after_reset = true;
}

extern "C" void c33_rtl_step(c33 *host)
{
    if (host->halted)
        return;
    if (after_reset) {
        // The register handoff from the loader: the device tree in %r6 and
        // %r7. The register file is two banks with a bit per register
        // selecting the newer one, and gpr is the copy read back above.
        auto &root = *top->rootp;
        for (unsigned i = 0; i < 16; ++i) {
            root.c33_mmu_sim__DOT__core__DOT__regfile__DOT__bank_x[i] = host->r[i];
            root.c33_mmu_sim__DOT__core__DOT__gpr[i] = host->r[i];
        }
        root.c33_mmu_sim__DOT__core__DOT__regfile__DOT__newest_m = 0;
        top->eval();
        after_reset = false;
    }

    if (host->irq_poll)
        host->irq_pending = host->irq_poll(host->irq_ctx, &host->irq_vector, &host->irq_priority);
    top->irq_valid = host->irq_pending;
    top->irq_vector = host->irq_vector;
    top->irq_level = host->irq_priority;
    top->nmi = host->nmi_pending;
    host->nmi_pending = false;
    top->eval();

    const bool was_sleeping = top->sleeping;
    for (unsigned tick = 0; tick < STEP_CLOCKS; ++tick) {
        const Answers answers = service_bus(*host);
        ++host->clk;
        ++host->cycles;
        edge();
        apply(answers);
        top->nmi = 0;
        if (top->irq_ack) {
            ++host->irqs_taken;
            host->irq_pending = false;
            top->irq_valid = 0;
        }
        if (top->double_fault) {
            copy_state(*host);
            host->halted = true;
            host->fault = "double fault";
            host->fault_pc = top->df_pc;
            std::fprintf(stderr, "c33 rtl: double fault entering vector %u: stage %u, "
                         "address 0x%08x, pc 0x%08x, psr 0x%08x\n",
                         top->df_vector, top->df_stage, top->df_address, top->df_pc, top->df_psr);
            return;
        }
        if (top->fault) {
            copy_state(*host);
            c33_fault(host, "C33 RTL halted on unsupported instruction");
            return;
        }
        if (top->retire_valid) {
            if (host->cycles >= trace_from) {
                const auto &root = *top->rootp;
                std::fprintf(stderr, "rtl %llu %08x %04x psr %08x sp %08x",
                             (unsigned long long)host->cycles, top->retire_pc, top->retire_insn,
                             root.c33_mmu_sim__DOT__core__DOT__psr,
                             root.c33_mmu_sim__DOT__core__DOT__sp);
                for (unsigned i = 0; i < 16; ++i)
                    std::fprintf(stderr, " %08x", root.c33_mmu_sim__DOT__core__DOT__gpr[i]);
                std::fputc('\n', stderr);
            }
            host->last_insn = top->retire_insn;
            host->cur_pc = top->retire_pc;
            copy_state(*host);
            return;
        }
        if (was_sleeping && top->sleeping) {
            copy_state(*host);
            return;
        }
    }
    copy_state(*host);
    c33_fault(host, "C33 RTL didn't complete an instruction");
}
