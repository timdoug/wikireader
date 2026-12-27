/*
 * WikiReader memory map, transcribed from samo-lib/grifo/lds/grifo.lds:
 *
 *   a0ram   0x00000000   8 KiB    vectors / suspend code
 *   ivram   0x00080000  12 KiB
 *   dstram  0x00084000   2 KiB
 *   sdram   0x10000000  32 MiB    kernel at base, apps above
 *
 * Peripheral registers live at REG_BASE 0x00300000 (samo-lib/include/regs.h).
 */

#ifndef MEM_H
#define MEM_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>

#define A0RAM_BASE   0x00000000u
#define A0RAM_SIZE   (8u * 1024)
#define IVRAM_BASE   0x00080000u
#define IVRAM_SIZE   (12u * 1024)
/* Where IVRAM goes when pLCDC_IRAM moves it into area 0, extending A0RAM
   from 8 KB to 20 KB of no-wait RAM (I.6.2).  It leaves area 3 when it
   does: the manual gives it one place at a time, and the boot ROM's MP3
   decoder is what asks for the move. */
#define IVRAM_A0_BASE 0x00002000u
#define DSTRAM_BASE  0x00084000u
#define DSTRAM_SIZE  (2u * 1024)
#define CHIP_ID_BASE 0x00020000u
#define CHIP_ID_SIZE 4u
#define SDRAM_BASE   0x10000000u
#define SDRAM_SIZE   (32u * 1024 * 1024)
#define SDRAM_SIZE_128M (128u << 20)
#define SDRAM_SIZE_256M (256u << 20)
#define SDRAM_SIZE_1G   (1u << 30)
#define SDRAM_SIZE_2G   (2u << 30)

#define REG_BASE     0x00300000u
#define REG_SIZE     0x00010000u

struct mem;

/* Masters and access types seen by the external-memory timing model. */
enum mem_access {
	MEM_CPU_FETCH,
	MEM_CPU_READ,
	MEM_CPU_WRITE,
	MEM_DMA_READ,
	MEM_DMA_WRITE,
};

typedef uint64_t (*mem_wait_fn)(void *ctx, enum mem_access access,
				uint32_t addr, unsigned size, uint64_t now);

/* A peripheral claims a register range; return true if the access was handled. */
typedef bool (*mmio_fn)(void *ctx, uint32_t off, unsigned size,
			uint32_t *val, bool is_write);

struct mmio_dev {
	const char *name;
	uint32_t    off, len;
	mmio_fn     fn;
	void       *ctx;
};

#define MAX_MMIO 24
#define MAX_EXT_MMIO 8

struct mem {
	uint8_t *a0ram, *ivram, *dstram, *sdram;
	uint32_t sdram_size;
	/* Devices outside the S1C33 register block, by absolute address: the
	   KV260 fabric's. */
	struct mmio_dev ext[MAX_EXT_MMIO];
	unsigned next;
	/* Half-MCLK owed by A0 RAM data accesses, carried to the next one. */
	unsigned a0_half;
	/*
	 * SDRAM size selected by the controller's ADDRC field, or 0 before the
	 * controller is enabled.  The chip only decodes that many address bits,
	 * so a 16 MB board aliases 0x11000000 onto 0x10000000; firmware that
	 * outgrows the configured size must fail here the way it does on
	 * hardware.  Bumped in epoch so cached region pointers are dropped.
	 */
	uint32_t sdram_alias;
	/* Bumped whenever the decode changes, so cached region pointers are
	   dropped: the SDRAM aliasing above and the IVRAM move below. */
	unsigned region_epoch;
	bool ivram_area0;
	struct mmio_dev dev[MAX_MMIO];
	unsigned ndev;
	mem_wait_fn wait;
	void       *wait_ctx;
	/* Observe accepted RAM stores after the bytes change. Timing requests
	 * reserve a bus phase but must not expose its effects early. */
	void      (*ram_written)(void *ctx, uint32_t addr, unsigned size);
	void       *ram_written_ctx;
	/* Told of every CPU data access to SDRAM: the DMA engine's arbiter. */
	void      (*cpu_data_hook)(void *ctx, uint64_t now);
	void       *cpu_data_ctx;
	/* MCLK until which a DMA bus phase holds the internal bus; the CPU's
	   accesses beyond A0 RAM wait it out (dma.c). */
	uint64_t    dma_bus_free;

	/* diagnostics */
	unsigned long unmapped_reads, unmapped_writes;
	bool     trace_mmio;
	FILE    *log;

	/* write watchpoint: report any store overlapping this address */
	uint32_t        watch;
	bool            watch_on;
	const uint32_t *pc_src;   /* points at cpu.pc, for reporting */

	/* WREMU_DATAPROF: the CPU's data accesses and the cycles they waited,
	   per word, while *dp_on (the profile window) is set: what data
	   would gain from faster RAM, as the PC profile's fetch column says
	   for code. */
	uint64_t   *dp_count, *dp_wait;
	const bool *dp_on;
	/* ... and the wait split four ways: kernel or user by the PC (below
	   dp_ktext_end is the kernel), stack or not by the address's distance
	   above the SP. */
	uint64_t   *dp_class;		/* Four counters per data-profile bucket. */
	const uint32_t *sp_src;
	uint32_t    dp_ktext_end;
};

/* Data-profile buckets, a word each: SDRAM, then the internal RAMs
   below 1 MB. */
#define MEM_DP_SHIFT	2
#define MEM_DP_SDRAM(m)	((m)->sdram_size >> MEM_DP_SHIFT)
#define MEM_DP_BUCKETS(m) (MEM_DP_SDRAM(m) + ((1u << 20) >> MEM_DP_SHIFT))
void mem_dump_dataprofile(const struct mem *m, FILE *out);

bool mem_init(struct mem *m);
bool mem_init_with_sdram(struct mem *m, uint32_t size);
void mem_free(struct mem *m);
/* bytes must be a power of two below the full window, or 0 for no aliasing. */
void mem_set_sdram_size(struct mem *m, uint32_t bytes);
/*
 * Clear every RAM region. Cutting the power to the board loses all of it,
 * so a machine coming back on must not find the last session's contents --
 * least of all the framebuffer.
 */
bool mem_clear_ram(struct mem *m);
void mem_add_mmio(struct mem *m, const char *name, uint32_t off, uint32_t len,
		  mmio_fn fn, void *ctx);
/* A device at an absolute address outside REG_BASE; fn is called with the
   offset from addr. */
void mem_add_ext_mmio(struct mem *m, const char *name, uint32_t addr,
		      uint32_t len, mmio_fn fn, void *ctx);
void mem_set_timing(struct mem *m, mem_wait_fn fn, void *ctx);
uint64_t mem_wait(void *ctx, enum mem_access access, uint32_t addr,
		  unsigned size, uint64_t now);

/*
 * Host pointer for a mapped address, plus the bounds of the region it falls
 * in, so callers can cache it and skip the dispatch while they stay inside.
 * Returns NULL for MMIO and unmapped addresses.
 */
uint8_t *mem_region(struct mem *m, uint32_t addr, uint32_t *base, uint32_t *len);
/* pLCDC_IRAM: IVRAM answers at 0x2000 instead of 0x80000 while this is on. */
void mem_set_ivram_area0(struct mem *m, bool area0);

uint32_t mem_read(void *ctx, uint32_t addr, unsigned size);
void     mem_write(void *ctx, uint32_t addr, unsigned size, uint32_t val);

/* Load an ELF32 little-endian c33 image; returns entry point or 0 on error. */
uint32_t elf_load(struct mem *m, const char *path, char *err, size_t errlen);
/* The same, with each segment at its physical address. */
uint32_t elf_load_physical(struct mem *m, const char *path, char *err,
			   size_t errlen);

#endif /* MEM_H */
