#ifndef SDRAMC_H
#define SDRAMC_H

#include <stdint.h>
#include <stdbool.h>

#include "mem.h"

/* SDRAM controller, REG_BASE+0x1600..0x1610. */
#define SDRAMC_BASE 0x1600u
#define SDRAMC_LEN  0x0014u

/* Up to eight open rows: the 32 MB boards measure a 4 MB bank stride over
   32 MB, which is more banks than the controller's ADDRC field implies.
   See the geometry table in sdramc.c. */
#define SDRAMC_MAX_DQ 2
#define SDRAMC_MAX_BANKS 8

/* The deepest write buffer the model will consider. */
#define SDRAMC_WRITE_POST_MAX 8

struct sdramc {
	uint32_t reg[SDRAMC_LEN / 4];
	bool     initialised;
	unsigned long writes;
	/* Queue lines thrown away because a fill needed another row of the
	   same bank: the cost of code lying across a page boundary. */
	unsigned long iq_row_evictions;
	unsigned long iq_prefetches;

	/* SDRAM-interface time is kept in half-MCLK ticks (DBF uses one). */
	uint64_t bus_free;
	/* End of the last data write, independent of later refresh traffic.
	 * Read turnaround is measured from that write, not bus_free. */
	uint64_t last_write_end;
	uint64_t next_refresh;
	uint64_t last_sdram_access;
	/* Where the last instruction fetch went, so the lookahead can tell a
	   stream that is flowing from one that has just been redirected. */
	uint32_t last_fetch;
	bool self_refresh;
	struct {
		bool valid;
		uint32_t row;
		uint64_t activated;
	} bank[SDRAMC_MAX_BANKS];
	/* When bank[] is indexed by access port rather than by bank
	   (model.row_ports), tRAS and tRC still belong to the array: this is
	   when each physical bank was last activated, so the floors do not
	   serialise accesses the eight banks overlap. */
	struct {
		bool valid;
		uint64_t activated;
		uint64_t written;	/* when its last write left the bus */
	} phys[SDRAMC_MAX_BANKS];
	struct {
		bool valid;
		uint32_t tag;
		uint64_t ready[8];
		unsigned issued; /* halfwords in actual word-read reservations */
		uint64_t order;
	} iq[2];
	unsigned iq_next;
	/* A speculative line request does not evict a slot until its first
	 * word read starts. Bus occupancy of an issued word survives a flush. */
	bool iq_prefetch_pending;
	uint32_t iq_prefetch_tag;
	uint64_t iq_prefetch_offer, iq_order;
	uint64_t iq_word_reads, iq_prefetch_cancelled;
	/* Two entries, because two streams read alternately is the shape half
	   of memcpy and every one of ubench's two-stream loops has.  How many
	   of them the model uses is model.dq_entries. */
	struct {
		bool valid;
		uint32_t tag;
		uint64_t ready[2];
	} dq[SDRAMC_MAX_DQ];
	unsigned dq_next;
	/* When the array as a whole is available again: a refresh precharges
	   every bank and self-refresh exit wakes the device, and no activation
	   may overlap either, however free the data bus is. */
	uint64_t array_free;

	struct mem *mem;   /* receives the configured size for address aliasing */
	/* Optional CPU timeline wiring. Deferred demand reads may progress
	 * to a word boundary and settle asynchronous devices before issuing
	 * another word. DMA-side/background calls never recurse through it. */
	uint64_t *event_clock;
	void (*events)(void *ctx);
	void *events_ctx;
	bool events_active;
	uint64_t event_polls;

	/* Diagnostics: controller transactions, not host memory copies. */
	/* When each posted write leaves the controller's buffer. */
	uint64_t posted[SDRAMC_WRITE_POST_MAX];
	uint64_t activations;   /* row activates: each one is a page miss */
	uint64_t act_kind[5][5]; /* [previous access kind][this kind] per bank */
	uint64_t act_bank[SDRAMC_MAX_BANKS];
	uint64_t kind_bank[5][SDRAMC_MAX_BANKS]; /* accesses by kind per bank */
	unsigned bank_last_kind[SDRAMC_MAX_BANKS];
	uint64_t accesses[5];
	uint64_t wait_cycles;
	uint64_t iq_hits, iq_misses;
	uint64_t dq_hits, dq_misses;
	uint64_t writes_timed;
	uint64_t refreshes, self_refresh_exits;
	/* WREMU_ROWHIST=1: activations per 1 KiB row of the whole SDRAM, so a
	   hot loop's row changes can be traced to the objects behind them. */
	uint64_t *row_hist;
	/* ... and, per bank, which row each activation replaced: an open
	   hash of (previous row, new row) pairs with counts. */
	struct sdramc_pair { uint32_t key; uint64_t n; } *pair_hist;
	uint32_t pair_last[SDRAMC_MAX_BANKS];
};
#define SDRAMC_PAIR_HIST_SIZE (1u << 16)
/* WREMU_ROWTRACE=0xADDR: print the PC and kind behind the first activations
   of that address's row while the profile window is open. */
extern bool sdramc_trace_on;

#define SDRAMC_ROW_HIST_ROWS (32u * 1024u)   /* 32 MB in 1 KiB rows */

void sdramc_attach(struct mem *m, struct sdramc *s);
void sdramc_reset(struct sdramc *s);
void sdramc_set_events(struct sdramc *s, uint64_t *clock,
                      void (*events)(void *ctx), void *ctx);
/* Fetch timing without generic CPU data/MMIO arbitration for SDRAM. */
uint64_t sdramc_fetch_wait(void *ctx, uint32_t addr, uint64_t now);
/* Called with every SDRAM access when set, for measurement tools. */
extern void (*sdramc_access_hook)(enum mem_access access, uint32_t addr, uint64_t mclk);

#endif /* SDRAMC_H */
