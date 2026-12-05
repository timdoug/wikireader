/*
 * Candidate caches for the FPGA WikiReader, driven by the guest's SDRAM
 * accesses. WREMU_CACHESIM=MS turns it on and prints the running totals of
 * every candidate each MS milliseconds of guest time and at exit. The
 * emulator's own timing is unchanged.
 *
 * The first candidate is the Primer's cache: 16 KiB, direct mapped,
 * 16-byte lines, and write-through without allocation through a one-line
 * write-combining buffer. The others are write-back and write-allocate
 * with LRU replacement. A DMA write goes through the cache, as a store.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "cachesim.h"

struct candidate {
	const char *name;
	unsigned size, line, ways;
	bool write_back;
	unsigned sets, line_shift;
	uint32_t *tag;		/* line address, all ways of a set together */
	uint32_t *stamp;	/* last use, for LRU */
	uint8_t *state;		/* bit 0 valid, bit 1 dirty */
	uint32_t clock;
	uint64_t fetches, fetch_misses, loads, load_misses, stores, store_misses;
	uint64_t line_reads, line_writes;
	uint32_t combine_line;	/* write-through's combining buffer */
	bool combine_valid;
};

#define C(n, s, l, w, wb) { .name = n, .size = s, .line = l, .ways = w, .write_back = wb }
static struct candidate candidates[] = {
	C("16K direct WT (Primer)", 16 << 10, 16, 1, false),
	C("16K direct WB", 16 << 10, 16, 1, true),
	C("64K 2-way WB 16B", 64 << 10, 16, 2, true),
	C("64K 2-way WB 32B", 64 << 10, 32, 2, true),
	C("256K 4-way WB 16B", 256 << 10, 16, 4, true),
	C("256K 4-way WB 32B", 256 << 10, 32, 4, true),
	C("256K 4-way WB 64B", 256 << 10, 64, 4, true),
	C("1M 4-way WB 32B", 1 << 20, 32, 4, true),
	C("1M 4-way WB 64B", 1 << 20, 64, 4, true),
	C("1M 8-way WB 64B", 1 << 20, 64, 8, true),
	C("2M 8-way WB 64B", 2 << 20, 64, 8, true),
};
#define CANDIDATES (sizeof candidates / sizeof candidates[0])

static bool enabled;
static uint64_t interval, next_report;

bool cachesim_init(void)
{
	const char *env = getenv("WREMU_CACHESIM");

	if (!env)
		return false;
	interval = strtoull(env, NULL, 0) * 60000ull;
	next_report = interval;
	for (unsigned i = 0; i < CANDIDATES; i++) {
		struct candidate *c = &candidates[i];
		unsigned lines = c->size / c->line;

		c->sets = lines / c->ways;
		c->line_shift = __builtin_ctz(c->line);
		c->tag = calloc(lines, sizeof *c->tag);
		c->stamp = calloc(lines, sizeof *c->stamp);
		c->state = calloc(lines, 1);
		if (!c->tag || !c->stamp || !c->state) {
			perror("cachesim");
			exit(1);
		}
	}
	enabled = true;
	return true;
}

/* The way holding LINE, or the way to replace when *hit is false. */
static unsigned lookup(struct candidate *c, uint32_t line, bool *hit)
{
	unsigned base = (line % c->sets) * c->ways, victim = base;

	for (unsigned w = base; w < base + c->ways; w++) {
		if ((c->state[w] & 1) && c->tag[w] == line) {
			*hit = true;
			return w;
		}
		if (!(c->state[w] & 1))
			victim = w;
		else if ((c->state[victim] & 1) && c->stamp[w] < c->stamp[victim])
			victim = w;
	}
	*hit = false;
	return victim;
}

static void access_one(struct candidate *c, enum mem_access kind, uint32_t addr)
{
	uint32_t line = addr >> c->line_shift;
	bool store = kind == MEM_CPU_WRITE || kind == MEM_DMA_WRITE;
	bool hit;
	unsigned w = lookup(c, line, &hit);

	if (kind == MEM_CPU_FETCH)
		c->fetches++, c->fetch_misses += !hit;
	else if (store)
		c->stores++, c->store_misses += !hit;
	else
		c->loads++, c->load_misses += !hit;

	if (!c->write_back) {
		if (store) {
			/* Stores to one line merge until a store to another. */
			if (!c->combine_valid || c->combine_line != line)
				c->line_writes++;
			c->combine_valid = true;
			c->combine_line = line;
			if (hit)
				c->stamp[w] = ++c->clock;
			return;
		}
		if (!hit) {
			c->line_reads++;
			c->tag[w] = line;
			c->state[w] = 1;
		}
		c->stamp[w] = ++c->clock;
		return;
	}
	if (!hit) {
		if ((c->state[w] & 3) == 3)
			c->line_writes++;
		c->line_reads++;
		c->tag[w] = line;
		c->state[w] = 1;
	}
	if (store)
		c->state[w] |= 2;
	c->stamp[w] = ++c->clock;
}

static void report(uint64_t clk)
{
	fprintf(stderr, "cachesim %.3f s\n", (double)clk / 60e6);
	for (unsigned i = 0; i < CANDIDATES; i++) {
		struct candidate *c = &candidates[i];

		fprintf(stderr, "cachesim   %-24s fetch %llu/%llu load %llu/%llu "
			"store %llu/%llu ddr_reads %llu ddr_writes %llu\n", c->name,
			(unsigned long long)c->fetch_misses, (unsigned long long)c->fetches,
			(unsigned long long)c->load_misses, (unsigned long long)c->loads,
			(unsigned long long)c->store_misses, (unsigned long long)c->stores,
			(unsigned long long)c->line_reads, (unsigned long long)c->line_writes);
	}
}

void cachesim_access(enum mem_access kind, uint32_t addr, uint64_t clk)
{
	if (!enabled)
		return;
	if (kind == MEM_DMA_READ)
		return;
	for (unsigned i = 0; i < CANDIDATES; i++)
		access_one(&candidates[i], kind, addr);
	if (interval && clk >= next_report) {
		report(clk);
		while (next_report <= clk)
			next_report += interval;
	}
}

void cachesim_finish(uint64_t clk)
{
	if (enabled)
		report(clk);
}
