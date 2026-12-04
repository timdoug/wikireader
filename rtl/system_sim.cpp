// Run the synthesizable CPU in the emulator's WikiReader peripheral models.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <memory>

#include "Vc33RTL.h"
#include "Vc33RTL___024root.h"

extern "C" {
#include "c33.h"
#include "lcd.h"
#include "model.h"
}

namespace {
// The generated model unregisters scopes from its context at destruction.
std::unique_ptr<VerilatedContext> context;
std::unique_ptr<Vc33RTL> cpu;
bool after_reset;

void edge()
{
    cpu->clk = 0;
    cpu->eval();
    cpu->clk = 1;
    cpu->eval();
    cpu->clk = 0;
    cpu->eval();
}

void settle_devices(c33 &host)
{
    if (host.bus.before_data)
        host.bus.before_data(host.bus.before_data_ctx);
}

void service_bus(c33 &host)
{
    const auto addr = cpu->mem_addr;
    const unsigned size = 1u << cpu->mem_size;
    const auto fetch = cpu->mem_fetch;
    const auto write = cpu->mem_write;
    if (fetch) {
        host.cur_pc = addr;
        wremu_cur_pc = addr;
    }

    settle_devices(host);
    const uint64_t start = host.clk;
    uint64_t wait = 0;
    if (fetch && host.bus.fetch_wait) {
        wait = host.bus.fetch_wait(host.bus.fetch_wait_ctx, addr, start);
        wremu_fetch_restart = false;
    } else if (host.bus.wait) {
        const auto access = fetch ? MEM_CPU_FETCH : write ? MEM_CPU_WRITE : MEM_CPU_READ;
        wait = host.bus.wait(host.bus.ctx, access, addr, size, start);
    }
    host.clk = std::max(host.clk, start + wait);
    if (host.clk != start)
        settle_devices(host);

    if (write)
        host.bus.write(host.bus.ctx, addr, size, cpu->mem_wdata);
    else if (cpu->lcd_selected && !fetch)
        cpu->mem_rdata = cpu->lcd_rdata;
    else
        cpu->mem_rdata = host.bus.read(host.bus.ctx, addr, size);
    cpu->mem_ready = 1;
}

void drive_irq(c33 &host)
{
    if (host.irq_poll)
        host.irq_pending = host.irq_poll(host.irq_ctx, &host.irq_vector, &host.irq_priority);
    cpu->irq_valid = host.irq_pending;
    cpu->irq_vector = host.irq_vector;
    cpu->irq_level = host.irq_priority;
}

void copy_state(c33 &host)
{
    const auto &core = *cpu->rootp;
    host.pc = core.wikireader_sim__DOT__core__DOT__pc;
    host.sr[SR_SP] = core.wikireader_sim__DOT__core__DOT__sp;
    host.sr[SR_PSR] = core.wikireader_sim__DOT__core__DOT__psr;
    host.sr[SR_TTBR] = core.wikireader_sim__DOT__core__DOT__ttbr;
    host.sr[SR_IDIR] = core.wikireader_sim__DOT__core__DOT__idir;
    host.sr[SR_ALR] = core.wikireader_sim__DOT__core__DOT__alr;
    host.sr[SR_AHR] = core.wikireader_sim__DOT__core__DOT__ahr;
    host.sleeping = cpu->sleeping;
    host.delay_pending = core.wikireader_sim__DOT__core__DOT__delay_pending;
    host.delay_target = core.wikireader_sim__DOT__core__DOT__delay_target;
    host.n_ext = core.wikireader_sim__DOT__core__DOT__ext_count;
    host.sp_initialized = core.wikireader_sim__DOT__core__DOT__sp_initialized;
    host.debug_mode = core.wikireader_sim__DOT__core__DOT__debug_mode;
    host.nmi_active = core.wikireader_sim__DOT__core__DOT__nmi_active;
    for (unsigned i = 0; i < 16; ++i)
        host.r[i] = core.wikireader_sim__DOT__core__DOT__gpr[i];
}
} // namespace

extern "C" void c33_rtl_reset(c33 *host, uint32_t entry)
{
    c33_reset(host, entry);
    if (!cpu) {
        context = std::make_unique<VerilatedContext>();
        cpu = std::make_unique<Vc33RTL>(context.get());
    }
    cpu->reset = 1;
    cpu->nmi = 0;
    cpu->irq_valid = 0;
    cpu->wake = 0;
    cpu->mem_ready = 0;
    edge();
    cpu->reset = 0;
    cpu->mem_ready = 1;
    cpu->mem_rdata = entry;
    edge();
    cpu->mem_ready = 0;
    wremu_fetch_restart = true;
    after_reset = true;
}

extern "C" void c33_rtl_step(c33 *host)
{
    if (after_reset) {
        // The emulator's mask-ROM handoff supplied this stack before entry.
        cpu->rootp->wikireader_sim__DOT__core__DOT__sp = host->sr[SR_SP];
        cpu->rootp->wikireader_sim__DOT__core__DOT__sp_initialized = host->sp_initialized;
        after_reset = false;
    }

    drive_irq(*host);
    cpu->nmi = host->nmi_pending;
    host->nmi_pending = false;
    cpu->eval();
    const bool was_sleeping = cpu->sleeping;
    ++host->cycles;
    for (unsigned tick = 0; tick < 64; ++tick) {
        cpu->mem_ready = 0;
        if (cpu->mem_valid)
            service_bus(*host);
        ++host->clk;
        edge();
        cpu->nmi = 0;
        if (cpu->irq_ack) {
            ++host->irqs_taken;
            host->irq_pending = false;
            cpu->irq_valid = 0;
        }
        if (cpu->rootp->wikireader_sim__DOT__core__DOT__nmi_active && !host->nmi_active) {
            ++host->nmis_taken;
            host->nmi_active = true;
        }
        if (cpu->fault) {
            copy_state(*host);
            c33_fault(host, "C33 RTL halted on unsupported instruction");
            return;
        }
        if (cpu->retire_valid) {
            host->last_insn = cpu->retire_insn;
            host->cur_pc = cpu->retire_pc;
            copy_state(*host);
            wremu_fetch_restart = host->pc != cpu->retire_pc + 2 || host->delay_pending;
            if (host->last_insn == 0x0040 && host->sleeping && host->slp_auto_wake &&
                host->slp_auto_wake(host->slp_ctx)) {
                cpu->wake = 1;
                edge();
                ++host->clk;
                cpu->wake = 0;
                host->sleeping = cpu->sleeping;
            }
            return;
        }
        if (was_sleeping && tick >= 1 && cpu->sleeping) {
            ++host->sleep_cycles;
            return;
        }
    }
    copy_state(*host);
    c33_fault(host, "C33 RTL didn't complete an instruction");
}

extern "C" bool c33_rtl_lcd_write_pgm(lcd *host_lcd, mem *memory, const char *path)
{
    if (!host_lcd->fb_addr)
        return false;

    FILE *frame = std::fopen(path, "wb");
    if (!frame)
        return false;
    std::fprintf(frame, "P5\n%d %d\n255\n", LCD_WIDTH, LCD_HEIGHT);
    for (unsigned y = 0; y < LCD_HEIGHT; ++y) {
        for (unsigned x = 0; x < LCD_WIDTH; ++x) {
            cpu->pixel_x = x;
            cpu->pixel_y = y;
            cpu->mem_ready = 0;
            cpu->eval();
            bool black = cpu->pixel_valid &&
                         ((mem_read(memory, cpu->pixel_address, 1) >> cpu->pixel_bit) & 1u);
            std::fputc(black ? 0 : 255, frame);
        }
    }
    bool written = !std::ferror(frame);
    return std::fclose(frame) == 0 && written;
}
