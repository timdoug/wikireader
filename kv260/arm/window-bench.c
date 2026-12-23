/* Run with kv260-machine stopped and the Linux design loaded. Compare
 * the old word loop with the daemon's copy helpers on a frame's worth
 * of RAM. --dma temporarily writes a distinct pattern for DMA reads,
 * then restores the snapshot taken while the core was reset. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "../host/c33linux.h"
#include "c33-window.h"
#include "driver/wikireader-kv260.h"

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

static int read_dma(int fd, uint32_t off, void *dst, uint32_t size)
{
	struct wikireader_read_window arg = {
		.user = (uintptr_t)dst, .offset = off, .size = size,
	};
	return ioctl(fd, WIKIREADER_IOC_READ_WINDOW, &arg);
}

static int dma_bench(int fd, uint32_t bytes, volatile uint32_t *ram, uint32_t *result)
{
	static uint32_t pattern[BYTES / 4];
	const struct { uint32_t offset, size; } invalid[] = {
		{ 0, 0 }, { 1, 16 }, { 0, 17 }, { 0, WIKIREADER_WINDOW_MAX + 16 },
		{ bytes - 16, 32 }, { bytes, 16 }, { 0xfffffff0, 32 },
	};
	for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
		if (read_dma(fd, invalid[i].offset, result, invalid[i].size) != -1 ||
		    errno != EINVAL) {
			fprintf(stderr, "DMA range check %u failed, errno %d\n", i, errno);
			return 1;
		}
	if (read_dma(fd, 0, (void *)UINTPTR_MAX, 16) != -1 || errno != EFAULT) {
		fprintf(stderr, "DMA pointer check failed\n");
		return 1;
	}
	for (size_t i = 0; i < BYTES / 4; i++)
		pattern[i] = (uint32_t)i * 0x9e3779b9u + 17;
	window_write((volatile uint8_t *)ram, (uint8_t *)pattern, BYTES);
	fence();
	if (read_dma(fd, 4080, result, 32) || memcmp(pattern + 1020, result, 32)) {
		fprintf(stderr, "DMA page-crossing check failed\n");
		return 1;
	}
	for (unsigned pass = 0; pass < 3; pass++) {
		for (unsigned size = 4096; size <= WIKIREADER_WINDOW_MAX; size *= 4) {
			memset(result, 0, BYTES);
			uint64_t start = now();
			for (unsigned i = 0; i < BYTES; i += size)
				if (read_dma(fd, i, result + i / 4, size)) {
					perror("WIKIREADER_IOC_READ_WINDOW");
					return 1;
				}
			uint64_t end = now();
			if (memcmp(result, pattern, BYTES)) {
				fprintf(stderr, "DMA data mismatch at %u B per call\n", size);
				return 1;
			}
			printf("DMA %u KiB read %.3f ms\n", size / 1024, (end - start) / 1e6);
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	static _Alignas(16) uint32_t snapshot[BYTES / 4], result[BYTES / 4];
	if (argc > 2 || (argc == 2 && strcmp(argv[1], "--dma"))) {
		fprintf(stderr, "Usage: window-bench [--dma]\n");
		return 1;
	}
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
	if (argc == 2) {
		int status = dma_bench(fd, regs[C33_REG_RAM_MIB / 4] << 20, ram, result);
		window_write((volatile uint8_t *)ram, (uint8_t *)snapshot, BYTES);
		fence();
		window_read((volatile uint8_t *)ram, (uint8_t *)result, BYTES);
		if (memcmp(snapshot, result, BYTES) || regs[C33_REG_AXI_ERRORS / 4]) {
			fprintf(stderr, "Window restore mismatch or AXI error\n");
			return 1;
		}
		return status;
	}
	return 0;
}
