// Interface of the STC8G2K32S2 model (stc8.c). The pins of the link to the
// FPGA are polled between steps.
#ifndef STC8_H
#define STC8_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define STC8_HZ 11059200.0
int stc8_load(const char *path);          // the image; 0 on failure
void stc8_step(void);                     // one instruction
uint64_t stc8_cycles(void);
int stc8_link_clock(void), stc8_link_out(void);
extern int stc8_link_in;                  // what the FPGA drives, 1 when idle
extern uint8_t stc8_keys[128];            // line * 8 + row, 1 while pressed
extern int stc8_battery, stc8_supply;     // mV
extern int stc8_charging;
void stc8_flash(int address, uint8_t value);
void stc8_serial(uint8_t value, int stop_bit);
extern int stc8_ended;                    // reset by the watchdog or the firmware
extern int stc8_quiet;                    // 1: events aren't printed
extern double stc8_interrupt_us;          // longest interrupt
extern int stc8_stack;                    // highest stack pointer
#ifdef __cplusplus
}
#endif
#endif
