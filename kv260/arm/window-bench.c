/* Run with kv260-machine stopped and the Linux design loaded. Compare
 * the old word loop with the daemon's copy helpers on a frame's worth
 * of RAM. Write back only the snapshot read while the core is reset. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "../host/c33linux.h"
#include "c33-window.h"

#define BYTES (C33_FB_HEIGHT * C33_FB_STRIDE)

static uint64_t now(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_MONOTONIC, &t)) {
		perror("clock_gettime");
		exit(1);
	}
	return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static void fence(void)
{
	__sync_synchronize();
}

int main(void)
{
	static _Alignas(16) uint32_t snapshot[BYTES / 4], result[BYTES / 4];
	int fd = open("/dev/c33-linux", O_RDWR);
	if (fd < 0) {
		perror("/dev/c33-linux");
		return 1;
	}
	const volatile uint32_t *regs = mmap(NULL, C33_REG_SIZE, PROT_READ, MAP_SHARED, fd, 0);
	if (regs == MAP_FAILED) {
		perror("registers");
		return 1;
	}
	if (regs[C33_REG_ID / 4] != C33_ID || regs[C33_REG_CONTROL / 4] & C33_CONTROL_RUN) {
		fprintf(stderr, "Load the C33 Linux fabric and stop the guest first.\n");
		return 1;
	}
	volatile uint32_t *ram = mmap(NULL, BYTES, PROT_READ | PROT_WRITE,
				      MAP_SHARED, fd, C33_REG_SIZE);
	if (ram == MAP_FAILED) {
		perror("RAM window");
		return 1;
	}
	printf("%u Hz, %u bytes\n", regs[C33_REG_CLOCK_HZ / 4], BYTES);
	for (size_t i = 0; i < BYTES / 4; i++)
		snapshot[i] = ram[i];
	fence();
	for (unsigned pass = 0; pass < 9; pass++) {
		const unsigned bits = 32u << (pass % 3);
		memset(result, 0, BYTES);
		uint64_t start = now();
		if (bits == 64) {
			for (size_t i = 0; i < BYTES / 4; i += 2) {
				uint64_t v;
				memcpy(&v, snapshot + i, 8);
				*(volatile uint64_t *)(ram + i) = v;
			}
		} else if (bits == 128)
			window_write((volatile uint8_t *)ram, (const uint8_t *)snapshot, BYTES);
		else
			for (size_t i = 0; i < BYTES / 4; i++)
				ram[i] = snapshot[i];
		fence();
		uint64_t middle = now();
		if (bits == 64) {
			for (size_t i = 0; i < BYTES / 4; i += 2) {
				uint64_t v = *(volatile uint64_t *)(ram + i);
				memcpy(result + i, &v, 8);
			}
		} else if (bits == 128)
			window_read((volatile uint8_t *)ram, (uint8_t *)result, BYTES);
		else
			for (size_t i = 0; i < BYTES / 4; i++)
				result[i] = ram[i];
		fence();
		uint64_t end = now();
		if (memcmp(snapshot, result, BYTES) || regs[C33_REG_AXI_ERRORS / 4]) {
			fprintf(stderr, "Window data mismatch or AXI error\n");
			return 1;
		}
		printf("%u-bit write %.3f ms, read %.3f ms\n", bits,
		       (middle - start) / 1e6, (end - middle) / 1e6);
	}
	return 0;
}
