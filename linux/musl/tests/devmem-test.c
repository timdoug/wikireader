// SPDX-License-Identifier: GPL-2.0-only
/* Map a page of this process's memory through /dev/mem. No-MMU places
 * the mapping at the physical address itself, so it must alias the page,
 * and unmapping the alias must leave the original mapping intact.
 * The top page's mapping would end at 4 GiB, which a VMA cannot represent.
 *
 * A program of the C33 Linux ELF ABI runs under the MMU kernel: the page's
 * frame comes from /proc/self/pagemap, and the /dev/mem mapping of that
 * frame is a second virtual address for the same memory. The caches are
 * physically addressed, so a store through either mapping is visible
 * through the other. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef __FDPIC__
static off_t frame_address(void *address, long size)
{
	uint64_t entry;
	int fd = open("/proc/self/pagemap", O_RDONLY);
	off_t at = (off_t)((uintptr_t)address / size) * sizeof(entry);
	int ok = fd >= 0 && pread(fd, &entry, sizeof(entry), at) == sizeof(entry);

	if (fd >= 0)
		close(fd);
	/* Bit 63: present; bits 0-54: the frame number. */
	if (!ok || !(entry >> 63))
		return -1;
	return (off_t)(entry & ((UINT64_C(1) << 55) - 1)) * size;
}
#endif

int main(void)
{
	long size = sysconf(_SC_PAGESIZE);
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	unsigned char *page = mmap(NULL, size, PROT_READ | PROT_WRITE,
				   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (fd < 0 || page == MAP_FAILED)
		return 1;
	for (long i = 0; i < size; i++)
		page[i] = (unsigned char)(i * 7);

#ifdef __FDPIC__
	off_t physical = (off_t)(uintptr_t)page;
	unsigned char *alias = mmap(NULL, size, PROT_READ | PROT_WRITE,
				    MAP_SHARED, fd, physical);
	if (alias != page)
		return 2;
#else
	off_t physical = frame_address(page, size);
	if (physical < 0)
		return 6;
	unsigned char *alias = mmap(NULL, size, PROT_READ | PROT_WRITE,
				    MAP_SHARED, fd, physical);
	if (alias == MAP_FAILED || alias == page || alias[6] != 42)
		return 2;
	page[7] = 0x5a;
	if (alias[7] != 0x5a)
		return 7;
#endif
	alias[5] = 0xa5;
	unsigned char byte;
	if (pread(fd, &byte, 1, physical + 5) != 1 || byte != 0xa5)
		return 3;
	if (munmap(alias, size) || page[5] != 0xa5 || page[6] != 42 ||
	    munmap(page, size))
		return 4;

#ifdef __FDPIC__
	errno = 0;
	off_t last = (off_t)(0xffffffffUL - size + 1);
	void *top = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, last);
	if (top != MAP_FAILED || errno != ENOMEM) {
		printf("top page: %p errno %d\n", top, errno);
		return 5;
	}
#endif
	puts("DEVMEM PASS");
	return 0;
}
