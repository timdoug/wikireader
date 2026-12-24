/* Build with -fno-builtin to test the libc entry points. musl's collation
 * functions return strcmp's unsigned-byte difference in every locale. */
#define _GNU_SOURCE
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static locale_t loc;

static void check(const unsigned char *a, const unsigned char *b, size_t n,
		  int strings)
{
	int mem = 0, str = 0;
	for (size_t i = 0; i < n; i++) {
		if (a[i] != b[i]) {
			mem = a[i] - b[i];
			break;
		}
	}
	if (memcmp(a, b, n) != mem || memcmp(b, a, n) != -mem)
		goto fail;
	if (strings) {
		const char *l = (const char *)a, *r = (const char *)b;
		for (size_t i = 0; ; i++) {
			if (!a[i] || a[i] != b[i]) {
				str = a[i] - b[i];
				break;
			}
		}
		if (strcmp(l, r) != str || strcmp(r, l) != -str ||
		    strcoll(l, r) != str || strcoll_l(r, l, loc) != -str)
			goto fail;
	}
	return;
fail:
	fprintf(stderr, "comparison failed a=%p b=%p n=%zu mem=%d str=%d\n",
		(void *)a, (void *)b, n, mem, str);
	exit(1);
}

static void exercise(unsigned char *a, unsigned char *b, size_t n)
{
	for (size_t i = 0; i < n; i++) a[i] = b[i] = 1 + (i * 37) % 255;
	a[n] = b[n] = 0;
	check(a, b, n, 1);
	for (size_t i = 0; i < n; i++) {
		b[i] = a[i] ^ 255;
		check(a, b, i, 1);  /* stop just before the different byte */
		check(a, b, n, 1);
		b[i] = 0;
		check(a, b, i + 1, 1);
		b[i] = a[i];
	}
	if (n > 1) {
		a[0] = b[0] = 0;
		b[1] = 255;
		check(a, b, n, 1);
	}
}

int main(void)
{
	unsigned char left[80], right[80];
	size_t page = sysconf(_SC_PAGESIZE);
	unsigned char *p = mmap(NULL, 4 * page, PROT_NONE,
				MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED || mprotect(p, page, PROT_READ | PROT_WRITE) ||
	    mprotect(p + 2 * page, page, PROT_READ | PROT_WRITE))
		return 1;
	loc = newlocale(LC_ALL_MASK, "C", (locale_t)0);
	if (!loc) return 1;
	for (size_t n = 0; n <= 72; n++)
		for (size_t i = 0; i < 4; i++)
			for (size_t j = 0; j < 4; j++)
				exercise(left + i, right + j, n);
	freelocale(loc);
	loc = newlocale(LC_ALL_MASK, "C.UTF-8", (locale_t)0);
	if (!loc || !setlocale(LC_ALL, "C.UTF-8")) return 1;
	for (size_t n = 0; n <= 72; n++) {
		unsigned char *a = p + page - n, *b = a + 2 * page;
		exercise(a - 1, b - 1, n);
		check(a, b, n, 0);
	}
	/* Sweep through the last shifted word and byte tails with each
	 * operand against a guard page in turn. Change the final bytes
	 * one at a time and check an equal prefix too. */
	for (size_t n = 24; n <= 137; n++) {
		for (size_t off = 0; off < 4; off++) {
			unsigned char *a = p + page - n;
			unsigned char *b = a + 2 * page - off;
			for (size_t i = 0; i < n; i++)
				a[i] = b[i] = i * 39 + 17;
			check(a, b, n, 0);
			for (size_t i = n - 12; i < n; i++) {
				b[i] ^= 255;
				check(a, b, i, 0);
				check(a, b, n, 0);
				b[i] = a[i];
			}
		}
	}
	memset(p, 255, page);
	memset(p + 2 * page, 255, page);
	check(p, p + 2 * page, page, 0);
	p[page - 1] = p[3 * page - 1] = 0;
	check(p, p + 2 * page, page, 1);
	freelocale(loc);
	munmap(p, 4 * page);
	puts("COMPARE PASS");
	return 0;
}
