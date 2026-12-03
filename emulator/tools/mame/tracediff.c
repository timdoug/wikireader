/* Compare executed-PC streams from wremu (-t) and MAME (debugger trace).
 * wremu ext prefixes fold into their instruction; immediate repeats of short
 * blocks collapse so polling loops of any length compare equal; after a
 * divergence the streams resynchronise on the next common run of K PCs.
 * Prints each divergence site: where it happened and how far each side went. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct { uint32_t *v; size_t n, cap; } vec;
static void push(vec *a, uint32_t x) { if (a->n == a->cap) { a->cap = a->cap ? a->cap * 2 : 1 << 20; a->v = realloc(a->v, a->cap * 4); } a->v[a->n++] = x; }

static void collapse_push(vec *a, uint32_t pc, int maxlen)
{
	push(a, pc);
	for (int L = 1; L <= maxlen; L++) {
		if (a->n < (size_t)(2 * L)) break;
		if (!memcmp(a->v + a->n - L, a->v + a->n - 2 * L, L * 4)) { a->n -= L; break; }
	}
}

static vec load(const char *path, int wremu, size_t limit, int maxlen)
{
	vec a = {0};
	FILE *f = fopen(path, "r");
	char line[256];
	long pending = -1;
	size_t count = 0;
	while (fgets(line, sizeof line, f) && count < limit) {
		if (wremu) {
			unsigned pc, op;
			if (sscanf(line, "%8x  %4x", &pc, &op) != 2) continue;
			if (pending < 0) pending = pc;
			if ((op >> 13) == 6) continue;
			collapse_push(&a, (uint32_t)pending, maxlen); pending = -1; count++;
		} else {
			unsigned pc;
			if (line[8] != ':' || sscanf(line, "%8X", &pc) != 1) continue;
			collapse_push(&a, pc, maxlen); count++;
		}
	}
	fclose(f);
	return a;
}

int main(int argc, char **argv)
{
	size_t limit = argc > 3 ? strtoull(argv[3], 0, 0) : (size_t)-1;
	int K = 24, W = 4000, maxlen = 24;
	vec w = load(argv[1], 1, limit, maxlen), m = load(argv[2], 0, (size_t)-1, maxlen);
	fprintf(stderr, "collapsed: wremu %zu, mame %zu\n", w.n, m.n);
	size_t i = 0, j = 0; int sites = 0;
	while (i < w.n && j < m.n) {
		if (w.v[i] == m.v[j]) { i++; j++; continue; }
		/* resynchronise: smallest a+b with K equal entries */
		int found = 0; size_t bi = 0, bj = 0;
		for (int s = 1; s <= 2 * W && !found; s++)
			for (int a = 0; a <= s && !found; a++) {
				int b = s - a;
				if (a > W || b > W || i + a + K > w.n || j + b + K > m.n) continue;
				if (!memcmp(w.v + i + a, m.v + j + b, K * 4)) { found = 1; bi = a; bj = b; }
			}
		printf("divergence %d at wremu[%zu]=%08x mame[%zu]=%08x after %08x: ", ++sites, i, w.v[i], j, m.v[j], i ? w.v[i - 1] : 0);
		if (!found) { printf("no resync\n"); break; }
		printf("wremu +%zu, mame +%zu\n", bi, bj);
		i += bi; j += bj;
		if (sites > 100000) break;
	}
	printf("compared to wremu %zu/%zu, mame %zu/%zu\n", i, w.n, j, m.n);
	return 0;
}
