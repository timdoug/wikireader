#ifndef CACHESIM_H
#define CACHESIM_H

#include <stdbool.h>
#include <stdint.h>

#include "mem.h"

/* Candidate FPGA caches fed by SDRAM accesses; see cachesim.c. */
bool cachesim_init(void);
void cachesim_access(enum mem_access kind, uint32_t addr, uint64_t clk);
void cachesim_finish(uint64_t clk);

#endif
