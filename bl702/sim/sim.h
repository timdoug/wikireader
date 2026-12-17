#ifndef SIM_H
#define SIM_H
#include <stdint.h>
#include <stdbool.h>
void sim_pin_write(uint32_t mask, bool value);
bool sim_pin_read(uint32_t mask);
void sim_gpio_out_write(uint32_t value);
uint32_t sim_gpio_out_read(void);
void sim_reset_counters(void);
void sim_report(const char *what);
#endif
