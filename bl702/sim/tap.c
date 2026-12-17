/*
 * JTAG TAP model of a Gowin GW2A-18 behind the BL702 pins of the Primer
 * 20K Dock: TDI GPIO0, TDO GPIO1, TMS GPIO2, TCK GPIO15.
 *
 * TMS and TDI are sampled on the rising edge of TCK; TDO changes on the
 * falling edge. The configuration side models only the registers and status
 * bits that openFPGALoader reads during --detect and an SRAM load. Every bit
 * shifted in during XFER_WRITE is appended to SIM_BITLOG when that variable
 * names a file.
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "sim.h"

#define BIT_TDI (1u << 0)
#define BIT_TDO (1u << 1)
#define BIT_TMS (1u << 2)
#define BIT_TCK (1u << 15)

enum { TLR, RTI, SEL_DR, CAP_DR, SH_DR, EX1_DR, PA_DR, EX2_DR, UPD_DR,
       SEL_IR, CAP_IR, SH_IR, EX1_IR, PA_IR, EX2_IR, UPD_IR };
static const uint8_t next_state[16][2] = {
    [TLR] = {RTI, TLR},       [RTI] = {RTI, SEL_DR},
    [SEL_DR] = {CAP_DR, SEL_IR}, [CAP_DR] = {SH_DR, EX1_DR},
    [SH_DR] = {SH_DR, EX1_DR},   [EX1_DR] = {PA_DR, UPD_DR},
    [PA_DR] = {PA_DR, EX2_DR},   [EX2_DR] = {SH_DR, UPD_DR},
    [UPD_DR] = {RTI, SEL_DR},    [SEL_IR] = {CAP_IR, TLR},
    [CAP_IR] = {SH_IR, EX1_IR},  [SH_IR] = {SH_IR, EX1_IR},
    [EX1_IR] = {PA_IR, UPD_IR},  [PA_IR] = {PA_IR, EX2_IR},
    [EX2_IR] = {SH_IR, UPD_IR},  [UPD_IR] = {RTI, SEL_DR},
};

#define IDCODE_GW2A_18 0x0000081bu

static uint32_t pins;               /* output levels driven by the BL702 */
static bool tdo = true;             /* line level, pulled up when idle */
static int state = TLR;
static uint8_t ir = 0x11, ir_shift;
static uint32_t dr_shift;
static bool edit_mode, erased, done, wrote_data, usercode_pending;
static uint32_t usercode;
static FILE *bitlog;

/* Counters for the throughput estimate */
static uint64_t tck_cycles, xfer_bits;

static uint32_t status(void)
{
    return (erased ? 1u << 5 : 0) | (edit_mode ? 1u << 7 : 0) |
           (done ? 1u << 13 : 0) | (1u << 12);
}

static void update_ir(void)
{
    ir = ir_shift;
    switch (ir) {
    case 0x15: edit_mode = true; break;                  /* CONFIG_ENABLE */
    case 0x3a: edit_mode = false;                        /* CONFIG_DISABLE */
               if (wrote_data) done = true;
               break;
    case 0x05: if (edit_mode) { erased = true; done = false; wrote_data = false; }
               break;                                    /* ERASE_SRAM */
    case 0x0a: usercode_pending = true; break;           /* checksum follows */
    case 0x3c: done = false; erased = false; break;      /* RELOAD */
    default: break;
    }
}

static void capture_dr(void)
{
    switch (ir) {
    case 0x11: dr_shift = IDCODE_GW2A_18; break;
    case 0x41: dr_shift = status(); break;
    case 0x13: dr_shift = usercode; break;
    default:   dr_shift = 0; break;
    }
}

static void shift_dr(bool in)
{
    if (ir == 0x17 && edit_mode) {                       /* XFER_WRITE */
        wrote_data = true;
        xfer_bits++;
        if (bitlog) fputc(in ? '1' : '0', bitlog);
        return;
    }
    if (ir == 0x11 || ir == 0x41 || ir == 0x13 || ir == 0x0a) {
        dr_shift = (dr_shift >> 1) | ((uint32_t)in << 31);
        return;
    }
    dr_shift = in;                                       /* BYPASS, 1 bit */
}

static bool dr_out(void)
{
    if (ir == 0x17) return true;
    return dr_shift & 1;
}

static void rising_edge(void)
{
    bool tms = pins & BIT_TMS, tdi = pins & BIT_TDI;
    tck_cycles++;
    if (state == SH_DR) shift_dr(tdi);
    if (state == SH_IR) ir_shift = (uint8_t)((ir_shift >> 1) | (tdi << 7));
    state = next_state[state][tms];
    switch (state) {
    case TLR:    ir = 0x11; break;
    case CAP_DR: capture_dr(); break;
    case CAP_IR: ir_shift = 0x01; break;
    case UPD_IR: update_ir(); break;
    case UPD_DR: if (ir == 0x0a && usercode_pending) {
                     usercode = dr_shift; usercode_pending = false;
                 }
                 break;
    default: break;
    }
}

static void falling_edge(void)
{
    if (state == SH_DR) tdo = dr_out();
    else if (state == SH_IR) tdo = ir_shift & 1;
    else tdo = true;
}

/* Open SIM_BITLOG on the first pin write, from either write path */
static void open_bitlog(void)
{
    static bool opened;
    if (!opened) {
        const char *p = getenv("SIM_BITLOG");
        if (p && *p) bitlog = fopen(p, "w");
        opened = true;
    }
}

void sim_pin_write(uint32_t mask, bool value)
{
    open_bitlog();
    uint32_t old = pins;
    pins = value ? (pins | mask) : (pins & ~mask);
    if ((mask & BIT_TDO))
        fprintf(stderr, "sim: firmware drove the TDO pin\n");
    if (!(old & BIT_TCK) && (pins & BIT_TCK)) rising_edge();
    if ((old & BIT_TCK) && !(pins & BIT_TCK)) falling_edge();
}

bool sim_pin_read(uint32_t mask)
{
    if (mask != BIT_TDO)
        fprintf(stderr, "sim: firmware read pin mask 0x%x\n", mask);
    return tdo;
}

void sim_report(const char *what)
{
    if (bitlog) fflush(bitlog);
    fprintf(stderr, "sim: %s: %llu TCK cycles, %llu XFER_WRITE bits, usercode 0x%08x, status 0x%08x\n",
            what, (unsigned long long)tck_cycles, (unsigned long long)xfer_bits,
            usercode, status());
}

/* Whole-register store to the output-value register (GLB_GPIO_CFGCTL32) */
void sim_gpio_out_write(uint32_t value)
{
    open_bitlog();
    uint32_t old = pins;
    pins = value;
    if ((old ^ value) & BIT_TDO)
        fprintf(stderr, "sim: firmware drove the TDO pin\n");
    if (!(old & BIT_TCK) && (pins & BIT_TCK)) rising_edge();
    if ((old & BIT_TCK) && !(pins & BIT_TCK)) falling_edge();
}

uint32_t sim_gpio_out_read(void) { return pins; }
