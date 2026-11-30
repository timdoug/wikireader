/*
 * Maps pages [0,5) of a contiguous ramfs file read-only and private, then
 * page 1 inside them, and exits, so that exit_mmap() tears down a VMA
 * stored over the middle of another. With the argument "all" it goes on
 * to every other kind of overlap between mappings of one process before
 * exiting: pages [0,5) again, a shared mapping of the file over the
 * private ones, and pages [0,2) of another file, shared, twice.
 */
#include "sys.h"

#ifdef __m68k__
#define PAGE_BYTES 8192UL
#else
#define PAGE_BYTES 4096UL
#endif
#define O_CREAT_ 0100

static char page[PAGE_BYTES];

static long make_file(const char *path, int pages)
{
	long fd = sys(__NR_openat, AT_FDCWD, path, O_RDWR | O_CREAT_, 0644, 0, 0);
	int i;

	sys(__NR_ftruncate, fd, pages * PAGE_BYTES, 0, 0, 0, 0);
	for (i = 0; i < pages; i++) {
		page[0] = '0' + i;
		sys(__NR_write, fd, page, PAGE_BYTES, 0, 0, 0);
	}
	return fd;
}

static long map(const char *what, long fd, int pages, int first, int flags)
{
	long p = sys_mmap(0, pages * PAGE_BYTES, PROT_READ, flags, fd,
			  first * PAGE_BYTES);

	put("/interior: mmap(");
	put(what);
	put("): ");
	put_result(p);
	if (!is_err(p))
		put(((char *)p)[0] == '0' + first ? ", right data" : ", WRONG data");
	put("\n");
	return p;
}

void start_main(long *sp)
{
	long fd = make_file("/interior-file", 5);
	long fd2 = make_file("/interior-shared", 2);
	long p1, p2;

	p1 = map("pages 0-4, private", fd, 5, 0, MAP_PRIVATE);
	p2 = map("page 1, private", fd, 1, 1, MAP_PRIVATE);
	put(p2 == p1 + (long)PAGE_BYTES ? "/interior: page 1 overlaps the first mapping\n" :
					 "/interior: page 1 is a separate mapping\n");
	if (sp[0] < 2) {
		put("/interior: exiting\n");
		sys_exit(0);
	}
	map("pages 0-4 again, private", fd, 5, 0, MAP_PRIVATE);
	map("pages 0-4, shared, over the private ones", fd, 5, 0, MAP_SHARED);
	map("pages 0-1 of a second file, shared", fd2, 2, 0, MAP_SHARED);
	map("the same, shared, again", fd2, 2, 0, MAP_SHARED);
	put("/interior: exiting\n");
	sys_exit(0);
}
