/* Compile with -fno-builtin. Put both the NUL and the last counted byte
 * next to an inaccessible page. Check the first match even when it
 * shares a word with the terminator or another matching byte. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static void check(unsigned char *p, size_t n, int c)
{
	const char *s = (char *)p;
	size_t len = 0, i = 0;
	while (p[len]) len++;
	while (i < n && p[i] != (unsigned char)c) i++;
	if (memchr(p, c, n) != (i < n ? p + i : NULL) ||
	    strlen(s) != len ||
	    strchr(s, c) != (i <= len && p[i] == (unsigned char)c ? s + i : NULL) ||
	    strchrnul(s, c) != s + (i < len ? i : len)) {
		fprintf(stderr, "search failed at %p, n=%zu len=%zu c=%d\n",
			(void *)p, n, len, c);
		exit(1);
	}
}

int main(void)
{
	size_t page = sysconf(_SC_PAGESIZE);
	unsigned char *map = mmap(NULL, 3 * page, PROT_NONE,
				 MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
	if (map == MAP_FAILED || mprotect(map + page, page, PROT_READ | PROT_WRITE))
		return 1;
	unsigned char *end = map + 2 * page;
	for (size_t n = 1; n <= 132; n++) {
		unsigned char *p = end - n;
		for (size_t i = 0; i < n; i++) p[i] = 1 + i * 37 % 255;
		p[n - 1] = 0;
		check(p, n, -256);
		check(p, n, 512);
		check(p, n, -1);
		for (size_t i = 0; i < n; i++) {
			check(p, n, p[i] - 256);
			unsigned char save = p[i];
			p[i] = 0;
			check(p, n, 256 + p[n / 2]);
			if (memchr(p, 0, i) || memchr(p, 0, i + 1) != p + i)
				return 1;
			p[i] = save;
		}
	}
	for (int c = 1; c <= 255; c++) {
		unsigned char *p = end - page;
		memset(p, c == 1 ? 2 : 1, page);
		p[page - 4] = p[page - 2] = c;
		p[page - 1] = 0;
		check(p, page, c + 256);
		check(p + (c & 3), page - (c & 3), 0);
	}
	if (memchr(end, 0, 0)) return 1;
	munmap(map, 3 * page);
	puts("SEARCH PASS");
	return 0;
}
