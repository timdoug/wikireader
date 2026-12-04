/*
 * S1C33E07 intelligent DMA and high-speed DMA controller.
 *
 * HSDMA3 drains SPI RX; IDMA0x24 supplies clocks after receive completion.
 * The HSDMA2 alternative supplies TXD at shift start, pipelining the next
 * word through the SPI transmit buffer (manual II.1.5 and V.2.5).
 *
 * Each documented memory/I/O access consumes at least one CPU-AHB clock.
 * The memory timing callback adds SDRAMC queue, row, refresh, and shared-bus
 * waits before that minimum bus phase.
 */

#include <string.h>

#include "cmu.h"
#include "dma.h"
#include "model.h"
#include "itc.h"
#include "sdcard.h"

#define IDMA_BASE_LO  0x00u
#define IDMA_START    0x04u
#define IDMA_ENABLE   0x05u

#define HS_FIRST      0x20u
#define HS_STRIDE     0x10u
#define HS_CNT(ch)    (HS_FIRST + HS_STRIDE * (ch))
#define HS_CTL(ch)    (HS_CNT(ch) + 0x02u)
#define HS_SLO(ch)    (HS_CNT(ch) + 0x04u)
#define HS_SHI(ch)    (HS_CNT(ch) + 0x06u)
#define HS_DLO(ch)    (HS_CNT(ch) + 0x08u)
#define HS_DHI(ch)    (HS_CNT(ch) + 0x0au)
#define HS_EN(ch)     (HS_CNT(ch) + 0x0cu)
#define HS_TF(ch)     (HS_CNT(ch) + 0x0eu)

#define HS_ADV_CTL(ch) (0x62u + HS_STRIDE * (ch))
#define HS_ADV_SRC(ch) (0x64u + HS_STRIDE * (ch))
#define HS_ADV_DST(ch) (0x68u + HS_STRIDE * (ch))
#define HS_MODE        0x9cu

/* Interrupt-controller offsets relative to ITC_BASE. */
#define ITC_FHDMA       0x81u
#define ITC_FSPI        0x89u
#define ITC_HSTRIG23    0x99u
#define ITC_IDMAREQ_SPI 0x9bu
#define ITC_IDMAEN_SPI  0x9cu

static uint16_t get16(const struct dma *d, unsigned off)
{
	return (uint16_t)d->reg[off] | (uint16_t)d->reg[off + 1] << 8;
}

static uint32_t get32(const struct dma *d, unsigned off)
{
	return (uint32_t)get16(d, off) | (uint32_t)get16(d, off + 2) << 16;
}

static void put16(struct dma *d, unsigned off, uint16_t v)
{
	d->reg[off] = (uint8_t)v;
	d->reg[off + 1] = (uint8_t)(v >> 8);
}

static void put32(struct dma *d, unsigned off, uint32_t v)
{
	put16(d, off, (uint16_t)v);
	put16(d, off + 2, (uint16_t)(v >> 16));
}

static uint32_t hs_count(const struct dma *d, unsigned ch)
{
	return ((uint32_t)(get16(d, HS_CTL(ch)) & 0xff) << 16) |
	       get16(d, HS_CNT(ch));
}

static void hs_set_count(struct dma *d, unsigned ch, uint32_t count)
{
	uint16_t ctl = get16(d, HS_CTL(ch));
	put16(d, HS_CNT(ch), (uint16_t)count);
	put16(d, HS_CTL(ch), (ctl & 0xff00u) | ((count >> 16) & 0xffu));
}

static unsigned transfer_size(unsigned size_code)
{
	return size_code == 0 ? 1u : size_code == 1 ? 2u : 4u;
}

static uint32_t advance(uint32_t addr, unsigned mode, unsigned size)
{
	if (mode == 1 || mode == 4)
		return addr - size;
	if (mode == 2 || mode == 3)
		return addr + size;
	return addr;
}

static uint32_t dma_read(struct dma *d, uint32_t addr, unsigned size)
{
	if (d->clock) {
		if (*d->clock < d->bus_available)
			*d->clock = d->bus_available;
		*d->clock += mem_wait(d->mem, MEM_DMA_READ, addr, size, *d->clock);
		++*d->clock;
	}
	d->bus_cycles++;
	return mem_read(d->mem, addr, size);
}

static void dma_write(struct dma *d, uint32_t addr, unsigned size,
		      uint32_t value)
{
	if (d->clock) {
		*d->clock += mem_wait(d->mem, MEM_DMA_WRITE, addr, size, *d->clock);
		++*d->clock;
	}
	d->bus_cycles++;
	mem_write(d->mem, addr, size, value);
}

static bool valid_dual_address(const struct dma *d, uint32_t addr, unsigned size);
static void service_spi(struct dma *d);

static bool async_idma_queued(const struct dma *d)
{
    for (unsigned i = 0; i < d->qn; i++)
        if (d->q[i].idma) return true;
    return false;
}
static bool idma_unit(struct dma *d, unsigned channel, bool *terminal,
		      bool deferred, uint32_t *out_value, uint32_t *out_dst,
		      unsigned *out_size, uint64_t *out_read_done);

/* A DMA bus phase ending at @t holds the internal bus dma_bus_hold. */
static void bus_hold(struct dma *d, uint64_t t)
{
	if (d->mem->dma_bus_free < t + model.dma_bus_hold)
		d->mem->dma_bus_free = t + model.dma_bus_hold;
}

static bool hs_transfer(struct dma *d, unsigned ch, bool spi)
{
	uint16_t ctl, shi, dhi, adv;
	uint32_t count, src, dst, initial_src, initial_dst, units;
	unsigned size, smode, dmode, mode;
	bool advanced, reset_src, reset_dst;

	if (!(get16(d, HS_EN(ch)) & 1) || !cmu_dma_enabled(d->cmu))
		return false;

	ctl = get16(d, HS_CTL(ch));
	if (!(ctl & 0x8000u))
		return false; /* single-address external bus mode is not on this board */

	shi = get16(d, HS_SHI(ch));
	dhi = get16(d, HS_DHI(ch));
	adv = get16(d, HS_ADV_CTL(ch));
	advanced = (get16(d, HS_MODE) & 1) != 0;
	mode = dhi >> 14;
	if (mode == 3)
		return false;
	/* Unlimited bus ownership is modeled synchronously: the CPU cannot
	 * make an AHB access until this trigger completes (II.1.3.2). Limited
	 * bursts need CPU/DMA arbitration, not an invented fixed delay. */
	if (mode && (get16(d, 0x9eu) & 15u))
		return false;
	size = transfer_size(advanced && (adv & 1) ? 2 :
			     (shi & 0x4000u) ? 1 : 0);
	smode = (shi >> 12) & 3;
	dmode = (dhi >> 12) & 3;
	reset_src = smode == 2 || (advanced && (adv & 0x10u));
	reset_dst = dmode == 2 || (advanced && (adv & 0x20u));
	if (advanced && (adv & 0x10u))
		smode = 1; /* decrement with initialisation; same per-unit step */
	if (advanced && (adv & 0x20u))
		dmode = 1;

	if (advanced) {
		src = get32(d, HS_ADV_SRC(ch));
		dst = get32(d, HS_ADV_DST(ch));
	} else {
		src = get16(d, HS_SLO(ch)) | (uint32_t)(shi & 0x0fffu) << 16;
		dst = get16(d, HS_DLO(ch)) | (uint32_t)(dhi & 0x0fffu) << 16;
	}

	if (spi && model.dma_async && d->clock && mode == 0) {
		uint64_t t = *d->clock;

		d->reg[HS_TF(ch)] = 0;
		if (!valid_dual_address(d, src, size) ||
		    !valid_dual_address(d, dst, size) || ((src | dst) & (size - 1)))
			return false;
		t += mem_wait(d->mem, MEM_DMA_READ, src, size, t) + 1;
		bus_hold(d, t);
		d->phase_busy_until = t;
		struct async_xfer *x = &d->q[d->qn++];
        x->src = src;
        x->read_pending = true;
        x->due = t; /* sample RAM/MMIO only at the source response */
        x->write_due = x->asked = t + 1 + model.dma_extra;
        d->engine_free = t + 1;
		x->dst = dst;
		x->size = size;
		x->ch = ch;
		x->write_started = false;
		x->idma = false;
		d->bus_cycles += 2;
		d->hsdma_transfers++;
		d->hsdma_channel_transfers[ch]++;
		src = advance(src, smode, size);
		dst = advance(dst, dmode, size);
		count = (hs_count(d, ch) - 1) & 0xffffffu;
		if (advanced) {
			put32(d, HS_ADV_SRC(ch), src);
			put32(d, HS_ADV_DST(ch), dst);
		} else {
			put16(d, HS_SLO(ch), (uint16_t)src);
			put16(d, HS_SHI(ch), (shi & 0xf000u) | ((src >> 16) & 0xfffu));
			put16(d, HS_DLO(ch), (uint16_t)dst);
			put16(d, HS_DHI(ch), (dhi & 0xf000u) | ((dst >> 16) & 0xfffu));
		}
		hs_set_count(d, ch, count);
		/* The engine takes no more; the flag rises when the write lands. */
		x->done = count == 0;
		if (x->done)
			put16(d, HS_EN(ch), 0);
		return true;
	}

	initial_src = src;
	initial_dst = dst;
	count = hs_count(d, ch);
	units = mode == 1 ? (count ? count : 0x1000000u) :
		mode == 2 ? ((count & 255u) ? (count & 255u) : 256u) : 1u;
	d->reg[HS_TF(ch)] = 0;
	while (units--) {
		if (!valid_dual_address(d, src, size) || !valid_dual_address(d, dst, size) ||
		    ((src | dst) & (size - 1)))
			return false;
		/* One read followed by one write, NOT a block-sized staging FIFO.
		 * Each access goes through the SDRAMC's row/queue/refresh model. */
		uint32_t value = dma_read(d, src, size);
		dma_write(d, dst, size, value);
		if (d->clock) {
			*d->clock += spi ? model.dma_extra : model.dma_mem_extra;
			d->bus_available = *d->clock;
		}
		d->hsdma_transfers++;
		d->hsdma_channel_transfers[ch]++;
		src = advance(src, smode, size);
		dst = advance(dst, dmode, size);
		if (mode != 2)
			count = (count - 1) & 0xffffffu;
	}
	if (mode == 2)
		count = (((count >> 8) - 1) & 0xffffu) << 8 | (count & 255u);
	if (mode && reset_src) src = initial_src;
	if (mode && reset_dst) dst = initial_dst;
	if (advanced) {
		put32(d, HS_ADV_SRC(ch), src);
		put32(d, HS_ADV_DST(ch), dst);
	} else {
		put16(d, HS_SLO(ch), (uint16_t)src);
		put16(d, HS_SHI(ch), (shi & 0xf000u) | ((src >> 16) & 0xfffu));
		put16(d, HS_DLO(ch), (uint16_t)dst);
		put16(d, HS_DHI(ch), (dhi & 0xf000u) | ((dst >> 16) & 0xfffu));
	}

	hs_set_count(d, ch, count);
	if ((mode == 2 ? count >> 8 : count) == 0) {
		put16(d, HS_EN(ch), 0);
		d->itc->reg[ITC_FHDMA] |= (uint8_t)(1u << ch);
	}
	return true;
}

static bool valid_descriptor(const struct dma *d, uint32_t addr)
{
	bool ram = (addr >= DSTRAM_BASE &&
		    addr - DSTRAM_BASE <= DSTRAM_SIZE - 16u) ||
		   (addr >= SDRAM_BASE &&
		    addr - SDRAM_BASE <= d->mem->sdram_size - 16u);
	return ram && !(addr & 0x0fu);
}

static bool valid_dual_address(const struct dma *d, uint32_t addr, unsigned size)
{
	/* Area 0 and Area 2 are forbidden for IDMA/HSDMA dual transfers, so
	   IVRAM is a legal address only while it answers in area 3. */
	return (!d->mem->ivram_area0 && addr >= IVRAM_BASE &&
		addr - IVRAM_BASE <= IVRAM_SIZE - size) ||
	       (addr >= DSTRAM_BASE && addr - DSTRAM_BASE <= DSTRAM_SIZE - size) ||
	       (addr >= SDRAM_BASE && addr - SDRAM_BASE <= d->mem->sdram_size - size) ||
	       (addr >= REG_BASE && addr - REG_BASE <= REG_SIZE - size);
}

/*
 * With model.dma_async an SPI-triggered IDMA transfer runs beside the CPU
 * too, as spibench shows on the device: it starts when the engine is free
 * (after the HSDMA channel the same request triggered, which outranks it),
 * loads and writes back its control information and reads its source on
 * the engine's own time, holding the bus throughout, and its write to the
 * destination lands idma_extra after it started.
 */
static bool idma_transfer(struct dma *d, unsigned channel, bool *terminal)
{
    uint32_t value, dst;
    unsigned size;
    uint64_t read_done;
    *terminal = false;
    if (!model.dma_async || !d->clock)
        return idma_unit(d, channel, terminal, false, &value, &dst, &size, &read_done);
    if (!(d->reg[IDMA_ENABLE] & 1) || !cmu_dma_enabled(d->cmu) || d->qn >= ASYNC_DEPTH)
        return false;
    uint32_t desc = get32(d, IDMA_BASE_LO) + channel * 16u;
    if (!valid_descriptor(d, desc)) {
        d->invalid_descriptors++;
        return false;
    }
    struct async_xfer *x = &d->q[d->qn++];
    memset(x, 0, sizeof *x);
    x->idma = true;
    x->idma_desc = desc;
    x->idma_start = *d->clock > d->engine_free ? *d->clock : d->engine_free;
    x->due = x->asked = x->idma_start;
    dma_poll(d);
    return true;
}

/* One IDMA unit; with @deferred its destination write is left to the
   caller, which gets the value, where it goes and its size. */
static bool idma_unit(struct dma *d, unsigned channel, bool *terminal,
		      bool deferred, uint32_t *out_value, uint32_t *out_dst,
		      unsigned *out_size, uint64_t *out_read_done)
{
	uint32_t base, desc, ctl, count, src, dst, value;
	unsigned size, smode, dmode, transfer_mode;

	*terminal = false;
	if (!(d->reg[IDMA_ENABLE] & 1) || !cmu_dma_enabled(d->cmu))
		return false;

	base = get32(d, IDMA_BASE_LO);
	desc = base + channel * 16u;
	if (!valid_descriptor(d, desc)) {
		d->invalid_descriptors++;
		return false;
	}

	/* Single-transfer IDMA loads all four control words on every trigger. */
	ctl = dma_read(d, desc, 4);
	count = dma_read(d, desc + 4, 4);
	src = dma_read(d, desc + 8, 4);
	dst = dma_read(d, desc + 12, 4);
	size = transfer_size((ctl >> 16) & 3);
	smode = (ctl >> 12) & 7;
	dmode = (ctl >> 8) & 7;
	transfer_mode = (ctl >> 4) & 3;
	if (transfer_mode == 3 || ((ctl >> 16) & 3) == 3)
		return false;
	if (!valid_dual_address(d, src, size) || !valid_dual_address(d, dst, size))
		return false;

	/* The dormant WikiReader path uses one transfer for each SPI request. */
	if (transfer_mode != 0)
		return false;
	value = dma_read(d, src, size);
	*out_read_done = d->clock ? *d->clock : 0;
	*out_value = value;
	*out_dst = dst;
	*out_size = size;
	if (!deferred) {
		dma_write(d, dst, size, value);
		if (d->clock)
			*d->clock += model.dma_extra;
	}
	d->idma_transfers++;
	src = advance(src, smode, size);
	dst = advance(dst, dmode, size);
	count--;

	/* The unchanged control word is also part of the four-word writeback. */
	dma_write(d, desc, 4, ctl);
	dma_write(d, desc + 4, 4, count);
	dma_write(d, desc + 8, 4, src);
	dma_write(d, desc + 12, 4, dst);
	if (d->clock && !deferred)
		d->bus_available = *d->clock;
	*terminal = count == 0;
	return true;
}


/* II.2.4.1: B1..B4 descriptor reads, C source read, D payload write,
 * F1..F4 descriptor writes. Reserve a phase first, sample/commit only at
 * its response. This routine executes at *d->clock, never on a private
 * future clock. A single unlimited-ownership IDMA unit retains the engine. */
static void async_idma_phase(struct dma *d, unsigned index, uint64_t at)
{
    struct async_xfer *x = &d->q[index];
    unsigned phase = x->idma_phase;
    uint32_t addr = phase < 4 ? x->idma_desc + 4 * phase :
                    phase == 4 ? x->idma_words[2] : phase == 5 ? x->dst :
                    x->idma_desc + 4 * (phase - 6);
    unsigned size = phase < 4 || phase >= 6 ? 4 : x->size;
    bool writing = phase >= 5;
    if (!x->write_started) {
        if (at < d->phase_busy_until) {
            x->due = d->phase_busy_until;
            return;
        }
        if (!phase) x->idma_start = at;
        uint64_t wait = mem_wait(d->mem, writing ? MEM_DMA_WRITE : MEM_DMA_READ,
                                 addr, size, at);
        x->due = at + wait + 1;
        x->write_started = true;
        d->engine_free = x->due;
        d->phase_busy_until = x->due;
        bus_hold(d, x->due);
        d->bus_cycles++;
        return;
    }
    bool valid = true;
    if (phase < 4) {
        x->idma_words[phase] = mem_read(d->mem, addr, 4);
        if (phase == 3) {
            uint32_t ctl = x->idma_words[0];
            x->size = transfer_size((ctl >> 16) & 3);
            valid = ((ctl >> 16) & 3) != 3 && ((ctl >> 4) & 3) == 0 &&
                    valid_dual_address(d, x->idma_words[2], x->size) &&
                    valid_dual_address(d, x->idma_words[3], x->size);
            x->dst = x->idma_words[3];
        }
    } else if (phase == 4) {
        x->value = mem_read(d->mem, addr, size);
        uint32_t ctl = x->idma_words[0];
        x->idma_words[1]--;
        x->idma_words[2] = advance(x->idma_words[2], (ctl >> 12) & 7, size);
        x->idma_words[3] = advance(x->idma_words[3], (ctl >> 8) & 7, size);
    } else {
        uint32_t value = phase == 5 ? x->value : x->idma_words[phase - 6];
        mem_write(d->mem, addr, size, value);
        if (phase == 5) d->idma_transfers++;
    }
    if (valid && phase < 9) {
        x->idma_phase++;
        x->write_started = false;
        x->due = x->asked = at;
        if (phase == 4 && model.idma_extra &&
            x->due < x->idma_start + model.idma_extra - 1)
            x->due = x->asked = x->idma_start + model.idma_extra - 1;
        /* The engine is waiting for its next request time. No new AHB
         * phase has been reserved yet, so do not publish bus occupancy
         * for this idle interval. */
        d->engine_free = x->due;
        return;
    }
    bool hardware = x->idma_hardware;
    uint32_t count = x->idma_words[1], ctl = x->idma_words[0];
    bool new_receive = x->idma_generation != d->spi_rx_generation;
    if (d->qn == ASYNC_DEPTH) d->room_at = at;
    memmove(d->q + index, d->q + index + 1, (d->qn - index - 1) * sizeof *d->q);
    d->qn--;
    d->engine_free = at;
    for (unsigned i = 0; i < d->qn; i++) {
        if (d->q[i].idma) {
            if (d->q[i].due < at) d->q[i].due = d->q[i].asked = at;
            break;
        }
    }
    if (valid && hardware) {
        if (!count && (ctl & 1))
            d->itc->reg[ITC_IDMAREQ_SPI] &= (uint8_t)~0x10u;
        else {
            if (!new_receive) d->itc->reg[ITC_FSPI] &= (uint8_t)~0x10u;
            if (!count) d->itc->reg[ITC_IDMAEN_SPI] &= (uint8_t)~0x10u;
        }
    }
    if (valid) service_spi(d);
}

/*
 * model.dma_async.  On the device the CPU keeps the bus while an SPI-
 * triggered transfer waits: the per-phase counters of the card driver
 * (read_timing) show the CPU's work running at its no-DMA speed and the
 * transfers falling behind it, so that the wire idles between words until
 * the transmit channel catches up.  So such a transfer does not stop the
 * CPU.  It starts when the engine is free and reads its source then, which
 * for the receive channel empties the port at once; its two bus phases
 * occupy the engine; and it writes its destination, and raises the
 * channel's completion flag, dma_extra later, which for the transmit
 * channel is when the port can start the next word.  The DMA outranks the
 * CPU on the bus (II.4.3.1), but cannot take it from an access already
 * under way: a CPU data access to SDRAM holds the bus for dma_cpu_penalty,
 * and a write that wants the bus meanwhile goes when that access ends.
 * Accesses that begin after the write asked wait for it instead, so the
 * CPU can hold a write back by one access and no more.  Each of the
 * transfer's bus phases in turn holds the bus against the CPU for
 * dma_bus_hold (mem.c, sdramc.c).  One transfer a trigger, channel 2
 * before channel 3, as the hardware's priority has it.
 * Memory-to-memory transfers stay as they were: the CPU waits for those
 * anyway.
 */
static bool async_spi_request(const struct dma *d, unsigned ch)
{
	unsigned select = (d->itc->reg[ITC_HSTRIG23] >> (4 * (ch & 1))) & 15;

	return select == 9 && (d->reg[HS_TF(ch)] & 1) &&
	       (get16(d, HS_EN(ch)) & 1) && cmu_dma_enabled(d->cmu);
}

/* Requested by *d->clock: a transfer never starts before its trigger. */
static bool async_spi_channel(const struct dma *d, unsigned ch)
{
	return async_spi_request(d, ch) && d->trig_at[ch] <= *d->clock;
}

/* When the next transfer can start: the engine free, room in the queue,
   and a request in. */
static uint64_t async_start(const struct dma *d)
{
	uint64_t start = UINT64_MAX;

	if (d->qn >= ASYNC_DEPTH || async_idma_queued(d))
		return start;
	for (unsigned ch = 2; ch <= 3; ch++)
		if (async_spi_request(d, ch) && d->trig_at[ch] < start)
			start = d->trig_at[ch];
	if (start == UINT64_MAX)
		return start;
	if (start < d->engine_free)
		start = d->engine_free;
	if (start < d->room_at)
		start = d->room_at;
	return start;
}

/* Start what is requested while the engine is free, at *d->clock. */
static void async_service(struct dma *d)
{
	if (async_idma_queued(d)) return;
	while (*d->clock >= d->engine_free && d->qn < ASYNC_DEPTH) {
		unsigned ch = async_spi_channel(d, 2) ? 2 :
			      async_spi_channel(d, 3) ? 3 : 0;

		if (!ch || !hs_transfer(d, ch, true))
			return;
	}
}

bool dma_deadline(const struct dma *d, uint64_t *at)
{
	if (!model.dma_async || !d->clock) return false;
	uint64_t next = async_start(d);
	for (unsigned i = 0; i < d->qn; i++)
		if (d->q[i].due < next) next = d->q[i].due;
	if (next == UINT64_MAX) return false;
	*at = next;
	return true;
}

void dma_poll(struct dma *d)
{
	if (!model.dma_async || !d->clock)
		return;
	/* A write landing on the port starts a word, whose trigger lands here
	   again: that one only starts what it can, and this loop sees to the
	   rest. */
	if (d->polling) {
		async_service(d);
		return;
	}
	/* The CPU polls between instructions, even with no DMA work queued.
	 * A due SPI edge can raise a new request with both trigger flags clear. */
	if (!d->qn && !((d->reg[HS_TF(2)] | d->reg[HS_TF(3)]) & 1u) &&
	    (!d->sd || !d->sd->busy || d->sd->deadline > *d->clock))
		return;
	d->polling = true;
	for (;;) {
		uint64_t now = *d->clock, at, start = async_start(d);
        unsigned index = ASYNC_DEPTH;
        bool idma_seen = false;
        for (unsigned i = 0; i < d->qn; i++) {
            if (d->q[i].idma) {
                if (idma_seen) continue;
                idma_seen = true;
            }
            if (index == ASYNC_DEPTH || d->q[i].due < d->q[index].due) index = i;
        }
        bool can_land = index < ASYNC_DEPTH && d->q[index].due <= now;
		bool can_start = start <= now;
		bool commit;

        commit = can_land && (!can_start || d->q[index].due <= start);
        at = commit ? d->q[index].due : start;
        uint64_t spi_at;
        if (d->sd && sd_next_event(d->sd, &spi_at) && spi_at <= now &&
            ((!can_land && !can_start) || spi_at <= at)) {
            *d->clock = spi_at;
            sd_poll(d->sd);
            if (*d->clock < now) *d->clock = now;
            continue; /* SPI may have changed the pending DMA requests. */
        }
        if (!can_land && !can_start) break;

		/* Effects at the time they were due, as sd_poll does. */
		*d->clock = at;
		if (commit && d->q[index].idma) {
            async_idma_phase(d, index, at);
            if (*d->clock < now) *d->clock = now;
            continue;
        }
		if (commit) {
			struct async_xfer *pending = &d->q[index];
            if (pending->read_pending) {
                pending->value = mem_read(d->mem, pending->src, pending->size);
                pending->read_pending = false;
                pending->due = pending->write_due;
                if (*d->clock < now) *d->clock = now;
                continue;
            }
			if (!pending->write_started) {
                if (at < d->phase_busy_until) {
                    pending->due = d->phase_busy_until;
                    *d->clock = now;
                    continue;
                }
				uint64_t wait = mem_wait(d->mem, MEM_DMA_WRITE,
					pending->dst, pending->size, at);
				pending->write_started = true;
				pending->due += wait;
                d->phase_busy_until = pending->due;
				bus_hold(d, pending->due);
				/* Reserve the destination bus once, but expose no
				 * RAM/MMIO effect or completion flag until it finishes.
				 * A late poll may complete it on the next loop pass. */
				if (wait) {
					/* A waiting destination AHB phase still owns
					 * the engine; later triggers must remain pending. */
					if (d->engine_free < pending->due)
						d->engine_free = pending->due;
					*d->clock = now;
					continue;
				}
			}
			struct async_xfer x = d->q[index];

			if (d->qn == ASYNC_DEPTH)
				d->room_at = at;
            memmove(d->q + index, d->q + index + 1, (d->qn - index - 1) * sizeof *d->q);
            d->qn--;
			mem_write(d->mem, x.dst, x.size, x.value);
			if (x.done)
				d->itc->reg[ITC_FHDMA] |= (uint8_t)(1u << x.ch);
            service_spi(d);
		} else {
			async_service(d);
		}
		if (*d->clock < now)
			*d->clock = now;
	}
	d->polling = false;
}

static void dma_cpu_access(void *ctx, uint64_t now)
{
    struct dma *d = ctx;
    uint64_t end = now + model.dma_cpu_penalty;
    for (unsigned i = 0; i < d->qn; i++) {
        struct async_xfer *x = &d->q[i];
        if (x->idma) continue;
        uint64_t *due = x->read_pending ? &x->write_due : &x->due;
        if (now < x->asked && *due < end) {
            d->async_delay += end - *due;
            *due = end;
        }
    }
}

static void service_spi_idma(struct dma *d)
{
    bool terminal;
    for (unsigned i = 0; i < d->qn; i++) {
        if (d->q[i].idma && d->q[i].idma_hardware) return;
    }

	if (!(d->itc->reg[ITC_FSPI] & 0x10u) ||
	    !(d->itc->reg[ITC_IDMAREQ_SPI] & 0x10u) ||
	    !(d->itc->reg[ITC_IDMAEN_SPI] & 0x10u) ||
	    !idma_transfer(d, 0x24u, &terminal))
		return;

    if (model.dma_async && d->clock) {
        d->q[d->qn - 1].idma_hardware = true;
        d->q[d->qn - 1].idma_generation = d->spi_rx_generation;
        return;
    }

	/* Hardware IDMA acknowledges the receive cause after a transfer. */
	d->itc->reg[ITC_FSPI] &= (uint8_t)~0x10u;
	if (terminal) {
		uint32_t desc = get32(d, IDMA_BASE_LO) + 0x240u;
		uint32_t ctl = mem_read(d->mem, desc, 4);
		if (!(ctl & 1u))
			d->itc->reg[ITC_IDMAEN_SPI] &= (uint8_t)~0x10u;
		else
			d->itc->reg[ITC_IDMAREQ_SPI] &= (uint8_t)~0x10u;
	}
}

static void service_spi(struct dma *d)
{
	if (d->servicing)
		return;
	d->servicing = true;

	do {
		unsigned requests = d->spi_event_pending;
		d->spi_event_pending = 0;
		d->itc->reg[ITC_FSPI] |= (uint8_t)requests;
		for (unsigned ch = 2; ch <= 3; ch++) {
			unsigned select = (d->itc->reg[ITC_HSTRIG23] >>
					   (4 * (ch & 1))) & 15;
			if (select == 9 &&
			    (requests & (ch == 2 ? SPI_DMA_TX : SPI_DMA_RX))) {
				if (!(d->reg[HS_TF(ch)] & 1) && d->clock)
					d->trig_at[ch] = *d->clock;
				d->reg[HS_TF(ch)] = 1;
			}
		}
		/* Hardware priority is HSDMA Ch.0 > ... > Ch.3 > hardware IDMA. */
		for (unsigned ch = 0; ch < 4; ch++) {
			unsigned selector = ch < 2 ? d->itc->reg[0x98u] :
						      d->itc->reg[ITC_HSTRIG23];
			selector = (selector >> (4 * (ch & 1u))) & 0x0fu;
			bool spi = (ch == 2 || ch == 3) && selector == 9;
			if (!spi && selector != 0)
				continue;
			if (spi && model.dma_async)
				continue;	/* async_kick() below */
			if (d->reg[HS_TF(ch)] & 1)
				hs_transfer(d, ch, spi);
		}
		/* Land what is due first: the port can complete several
		   characters in one step, and each wants the engine. */
		if (model.dma_async && d->clock)
			dma_poll(d);

		/* SPI receive DMA maps to hardware IDMA channel 0x24. */
		service_spi_idma(d);
	} while (d->spi_event_pending);
	d->servicing = false;
}

static void spi_event(void *ctx, unsigned requests)
{
	struct dma *d = ctx;
    if (requests & SPI_DMA_RX) d->spi_rx_generation++;

	/*
	 * Physical S1C33E07 testing shows that HALT gates the SPI-to-HSDMA
	 * request path.  The SPI cause still latches, but the edge does not
	 * become an HSDMA trigger and is not replayed when another interrupt
	 * wakes the core.  A driver must therefore keep the idle task out of
	 * HALT while a hardware-triggered transfer is active.
	 */
	if (d->cpu_sleeping && *d->cpu_sleeping) {
		d->itc->reg[ITC_FSPI] |= (uint8_t)requests;
		return;
	}
	d->spi_event_pending |= requests;
	service_spi(d);
}

static void software_event(void *ctx, unsigned channels)
{
	struct dma *d = ctx;
	for (unsigned ch = 0; ch < 4; ch++) {
		unsigned selector = d->itc->reg[ch < 2 ? 0x98u : ITC_HSTRIG23];
		selector = (selector >> (4 * (ch & 1u))) & 15u;
		if ((channels & (1u << ch)) && selector == 0)
			d->reg[HS_TF(ch)] = 1;
	}
	service_spi(d);
}

static bool dma_mmio(void *ctx, uint32_t off, unsigned size, uint32_t *val,
		     bool is_write)
{
	struct dma *d = ctx;
	unsigned i = off - DMA_BASE;

	if (i + size > DMA_LEN)
		return false;
	if (!is_write) {
		*val = 0;
		for (unsigned k = 0; k < size; k++)
			*val |= (uint32_t)d->reg[i + k] << (8 * k);
		return true;
	}

	/* Trigger flags are write-one-to-clear rather than ordinary storage. */
	for (unsigned ch = 0; ch < 4; ch++) {
		if (i == HS_TF(ch)) {
			if (*val & 1)
				d->reg[i] = 0;
			return true;
		}
	}

	/* The base register is immutable while global IDMA is enabled. */
	if (i < 4 && (d->reg[IDMA_ENABLE] & 1))
		return true;
	for (unsigned k = 0; k < size; k++)
		d->reg[i + k] = (uint8_t)(*val >> (8 * k));
	for (unsigned ch = 0; ch < 4; ch++) {
		if (i == HS_EN(ch) && (*val & 1u))
			service_spi(d); /* II.1.5: disabled channels retain trigger flags */
	}

	/* A software start transfers the selected channel when globally enabled. */
	if (i == IDMA_START && (*val & 0x80u)) {
		unsigned channel = *val & 0x7fu;
		bool terminal;
		idma_transfer(d, channel, &terminal);
		d->reg[IDMA_START] = channel;
	}
	/* A hardware request received while disabled remains pending. */
	if (i == IDMA_ENABLE && (*val & 1u)) {
		if (!d->servicing) {
			d->servicing = true;
			service_spi_idma(d);
			d->servicing = false;
			service_spi(d);
		}
	}
	return true;
}

void dma_reset(struct dma *d)
{
	struct mem *m = d->mem;
    struct sdcard *sd = d->sd;
	struct itc *itc = d->itc;
	const struct cmu *cmu = d->cmu;
	uint64_t *clock = d->clock;
	const bool *cpu_sleeping = d->cpu_sleeping;
	memset(d, 0, sizeof *d);
	d->mem = m;
    d->sd = sd;
	d->itc = itc;
	d->cmu = cmu;
	d->clock = clock;
	d->cpu_sleeping = cpu_sleeping;
	put32(d, IDMA_BASE_LO, 0x200003a0u);
}

void dma_set_clock(struct dma *d, uint64_t *clock)
{
	d->clock = clock;
}

void dma_set_cpu_sleeping(struct dma *d, const bool *sleeping)
{
	d->cpu_sleeping = sleeping;
}

static void before_spi_event(void *ctx)
{
    struct dma *d = ctx;
    if (!d->polling) dma_poll(d);
}

void dma_attach(struct mem *m, struct dma *d, struct itc *itc,
		const struct cmu *cmu, struct sdcard *sd)
{
	memset(d, 0, sizeof *d);
	d->mem = m;
    d->sd = sd;
	d->itc = itc;
	d->cmu = cmu;
	dma_reset(d);
	itc->hsdma_trigger = software_event;
	itc->hsdma_ctx = d;
	mem_add_mmio(m, "dma", DMA_BASE, DMA_LEN, dma_mmio, d);
	sd_set_dma_event(sd, spi_event, d);
    sd_set_before_event(sd, before_spi_event, d);
	m->cpu_data_hook = dma_cpu_access;
	m->cpu_data_ctx = d;
}
