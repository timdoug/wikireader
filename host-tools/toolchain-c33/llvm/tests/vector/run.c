/* Run a static ELF for the extended core on the CPU model of the emulator, with
 * flat memory and the vector unit enabled, until the entry function returns.
 * Writes the memory from RESULT, a length word and that many bytes, to stdout.
 *
 *   run PROGRAM */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../../../emulator/src/c33.h"

#define RAM    0x800000u
#define RESULT 0x400000u
#define STACK  0x7efffcu   /* at entry %sp is 4 below a multiple of 16 */
#define DONE   0x7ff000u

static uint8_t ram[RAM];
static struct c33 c;

static uint32_t rd(void *ctx, uint32_t a, unsigned size)
{
	uint32_t v = 0;

	if (a > RAM - size) {
		fprintf(stderr, "read at 0x%08x, pc 0x%08x\n", a, c.cur_pc);
		exit(1);
	}
	memcpy(&v, ram + a, size);
	return v;
}

static void wr(void *ctx, uint32_t a, unsigned size, uint32_t v)
{
	if (a > RAM - size) {
		fprintf(stderr, "write at 0x%08x, pc 0x%08x\n", a, c.cur_pc);
		exit(1);
	}
	memcpy(ram + a, &v, size);
}

int main(int argc, char **argv)
{
	static uint8_t file[1 << 22];
	FILE *f = fopen(argv[1], "rb");
	uint32_t entry, phoff, size;

	if (!f || fread(file, 1, sizeof file, f) < 52)
		return 1;
	memcpy(&entry, file + 24, 4);
	memcpy(&phoff, file + 28, 4);
	for (unsigned i = 0; i < file[44]; i++) {
		uint32_t p[8];          /* type, offset, vaddr, paddr, filesz */

		memcpy(p, file + phoff + i * sizeof p, sizeof p);
		if (p[0] == 1)
			memcpy(ram + p[2], file + p[1], p[4]);
	}
	c.bus.read = rd;
	c.bus.write = wr;
	c.extended = true;
	c33_reset(&c, entry);
	c.sr[SR_SP] = STACK;
	c.sp_initialized = true;
	c.sr[SR_PSR] |= PSR_VE;
	wr(NULL, STACK, 4, DONE);
	while (c.pc != DONE) {
		c33_step(&c);
		if (c.halted || c.pc < 0x10000 || c.cycles > 100000000) {
			fprintf(stderr, "stopped after pc 0x%08x\n", c.cur_pc);
			return 1;
		}
	}
	fprintf(stderr, "%llu instructions\n", (unsigned long long)c.cycles);
	size = rd(NULL, RESULT, 4);
	fwrite(ram + RESULT + 4, 1, size, stdout);
	return 0;
}
