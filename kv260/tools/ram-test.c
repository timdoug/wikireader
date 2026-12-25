// SPDX-License-Identifier: GPL-2.0-only
/* Run as root on an otherwise idle C33 MMU guest. Confirm that Linux
 * actually backs user pages with the top of the guest DDR window. */
#include <arpa/inet.h>
#include <fcntl.h>
#include <glob.h>
#include <linux/magic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysinfo.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>

enum { MIB = 1 << 20, PAGE = 4096, BASE = 0x10000000, LOW_MIB = 1792 };
typedef volatile uint32_t page_t[PAGE / sizeof(uint32_t)];

static unsigned int parse_mib(const char *s)
{
	char *end;
	unsigned long n = strtoul(s, &end, 10);

	return s[0] >= '0' && s[0] <= '9' && !*end && n <= 3072 ? n : 0;
}

static void fail(const char *what)
{
	perror(what);
	exit(1);
}

/* The loader patches reg, keeping the node name from the original DTB.
 * Both the 2 MiB desktop and 4 MiB 1080p reservation end at the RAM limit.
 */
static unsigned int framebuffer_mib(unsigned int mib)
{
	glob_t paths;
	uint32_t reg[2];
	int fd;

	if (glob("/proc/device-tree/reserved-memory/framebuffer@*/reg", 0, NULL, &paths) ||
	    paths.gl_pathc != 1) {
		fputs("Expected one reserved framebuffer in the device tree\n", stderr);
		exit(1);
	}
	fd = open(paths.gl_pathv[0], O_RDONLY);
	globfree(&paths);
	if (fd < 0 || read(fd, reg, sizeof(reg)) != sizeof(reg))
		fail("read framebuffer node");
	close(fd);
	unsigned int bytes = ntohl(reg[1]);
	if ((bytes != 2 * MIB && bytes != 4 * MIB) || ntohl(reg[0]) != BASE + mib * MIB - bytes) {
		fputs("Unexpected framebuffer reservation\n", stderr);
		exit(1);
	}
	return bytes / MIB;
}

static unsigned int frames(page_t *p, unsigned int pages, unsigned int usable)
{
	uint64_t entries[MIB / PAGE];
	int fd = open("/proc/self/pagemap", O_RDONLY);
	unsigned int high = 0;

	if (fd < 0)
		fail("open pagemap");
	for (unsigned int i = 0; i < pages; i += MIB / PAGE) {
		off_t at = (off_t)((uintptr_t)&p[i] / PAGE) * sizeof(uint64_t);
		if (pread(fd, entries, sizeof(entries), at) != sizeof(entries))
			fail("read pagemap");
		for (unsigned int j = 0; j < MIB / PAGE; j++) {
			uint64_t entry = entries[j];
			uint64_t pfn = entry & ((UINT64_C(1) << 55) - 1);
			if (!(entry >> 63) || pfn < BASE / PAGE ||
			    pfn >= BASE / PAGE + usable * (MIB / PAGE)) {
				fprintf(stderr, "bad pagemap entry %llx at page %u\n",
					(unsigned long long)entry, i + j);
				exit(1);
			}
			high += pfn >= BASE / PAGE + LOW_MIB * (MIB / PAGE);
		}
	}
	close(fd);
	return high;
}

/* The PIE and dynamic linker split the 2 GiB user address space.
 * Keep each mapping resident in a separate process while its child
 * allocates the next. Check them in reverse order to catch aliases.
 */
static unsigned int check(unsigned int usable, unsigned int remaining, unsigned int first)
{
	unsigned int size = remaining < 384 ? remaining : 384;
	unsigned int pages = size * (MIB / PAGE);
	page_t *p = mmap(NULL, size * MIB, PROT_READ | PROT_WRITE,
			 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	unsigned int tag = 0x12340000 + first * (MIB / PAGE);
	unsigned int high;

	if (p == MAP_FAILED)
		fail("mmap");
	for (unsigned int i = 0; i < pages; i++) {
		p[i][0] = tag + i;
		p[i][PAGE / 4 - 1] = ~(tag + i);
	}
	high = frames(p, pages, usable);
	printf("%u MiB resident, %u/%u pages in highmem\n", size, high, pages);
	fflush(stdout);
	if (remaining > size) {
		int status;
		pid_t pid;

		if (madvise((void *)p, size * MIB, MADV_DONTFORK))
			fail("madvise");
		pid = fork();
		if (pid < 0)
			fail("fork");
		if (!pid) {
			check(usable, remaining - size, first + size);
			exit(0);
		}
		if (waitpid(pid, &status, 0) != pid || status)
			exit(1);
	}
	for (unsigned int i = 0; i < pages; i++) {
		if (p[i][0] != tag + i || p[i][PAGE / 4 - 1] != ~(tag + i)) {
			fprintf(stderr, "RAM mismatch at page %u of %u\n", i, pages);
			exit(1);
		}
	}
	if (munmap((void *)p, size * MIB))
		fail("munmap");
	return high;
}

/* Populate an unlinked tmpfs file through shared mappings. Its pages
 * outlive each mapping. Verify both ends through new mappings and check
 * that the file I/O path sees the same bytes in both zones.
 */
static void mixed_tmpfs(unsigned int usable, unsigned int size)
{
	char name[] = "/tmp/ram-test-XXXXXX";
	struct statfs fs;
	unsigned int high = 0;
	int fd = mkstemp(name);

	if (fd < 0 || unlink(name) || fstatfs(fd, &fs))
		fail("open tmpfs file");
	if (fs.f_type != TMPFS_MAGIC || (uint64_t)fs.f_bavail * fs.f_bsize / MIB < size + 8) {
		fputs("Need a tmpfs at /tmp with enough free space\n", stderr);
		exit(1);
	}
	if (ftruncate(fd, (off_t)size * MIB))
		fail("ftruncate");
	for (int pass = 0; pass < 2; pass++) {
		for (unsigned int pos = 0; pos < size; ) {
			unsigned int chunk = size - pos > 32 ? 32 : size - pos;
			unsigned int pages = chunk * (MIB / PAGE);
			off_t off = (off_t)pos * MIB;
			page_t *p = mmap(NULL, chunk * MIB, PROT_READ | PROT_WRITE,
					 MAP_SHARED, fd, off);
			uint32_t tag = 0x43210000 + pos * (MIB / PAGE), word;

			if (p == MAP_FAILED)
				fail("mmap tmpfs");
			for (unsigned int i = 0; i < pages; i++) {
				if (!pass) {
					p[i][0] = tag + i;
					p[i][PAGE / 4 - 1] = ~(tag + i);
				} else if (p[i][0] != tag + i || p[i][PAGE / 4 - 1] != ~(tag + i)) {
					fprintf(stderr, "tmpfs mismatch at %u MiB + page %u\n", pos, i);
					exit(1);
				}
			}
			if (!pass) {
				high += frames(p, pages, usable);
				if (pwrite(fd, &tag, sizeof(tag), off + 4) != sizeof(tag))
					fail("pwrite tmpfs");
			} else {
				if (pread(fd, &word, sizeof(word), off) != sizeof(word))
					fail("pread tmpfs");
				if (word != tag || p[0][1] != tag) {
					fputs("tmpfs I/O mismatch\n", stderr);
					exit(1);
				}
			}
			if (munmap((void *)p, chunk * MIB))
				fail("munmap tmpfs");
			pos += chunk;
		}
	}
	close(fd);
	unsigned int total = size * (MIB / PAGE);
	printf("tmpfs: %u low pages, %u high pages\n", total - high, high);
	if (!high || high == total) {
		fputs("The file didn't span both memory zones\n", stderr);
		exit(1);
	}
}

int main(int argc, char **argv)
{
	unsigned int mib = argc > 1 ? parse_mib(argv[1]) : 0;
	unsigned int size = argc > 2 ? parse_mib(argv[2]) : 0;
	struct sysinfo info;
	uint32_t reg[2];
	int fd;

	if ((argc != 3 && (argc != 4 || strcmp(argv[3], "--mixed-tmpfs"))) ||
	    mib < 64 || !size || size > mib - 48) {
		fprintf(stderr, "usage: %s GUEST_MiB TEST_MiB [--mixed-tmpfs]\n", argv[0]);
		return 2;
	}
	fd = open("/proc/device-tree/memory@10000000/reg", O_RDONLY);
	if (fd < 0 || read(fd, reg, sizeof(reg)) != sizeof(reg))
		fail("read memory node");
	close(fd);
	if (sysinfo(&info))
		fail("sysinfo");
	unsigned long total = info.totalram * info.mem_unit / 1024;
	unsigned long high = info.totalhigh * info.mem_unit / 1024;
	/* Allow another MiB for alignment and the DTB below the framebuffer. */
	unsigned int fb = framebuffer_mib(mib);
	unsigned int usable = mib - fb;
	unsigned int expected = usable > LOW_MIB ? usable - LOW_MIB : 0;
	printf("DDR %u MiB at %#x, Linux %lu KiB, highmem %lu KiB, framebuffer %u MiB\n",
	       ntohl(reg[1]) / MIB, ntohl(reg[0]), total, high, fb);
	if (ntohl(reg[0]) != BASE || ntohl(reg[1]) != mib * MIB ||
	    total < (mib - 40) * 1024 || total > mib * 1024 ||
	    high > expected * 1024 || high + 1024 < expected * 1024)
		return 1;
	if (info.freeram * info.mem_unit / MIB < size + 24) {
		fputs("Insufficient free RAM for this test\n", stderr);
		return 1;
	}
	if (argc == 4) {
		mixed_tmpfs(usable, size);
	} else if (!check(usable, size, 0) && info.freehigh) {
		fputs("First mapping didn't exercise available high memory\n", stderr);
		return 1;
	}
	printf("RAM PASS: checked both ends of every page in %u MiB\n", size);
	return 0;
}
