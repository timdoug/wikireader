/* SPDX-License-Identifier: GPL-2.0-only */
/* One source for the load-time dependencies and their client. */
#ifdef PART
#define NAME_(n) part_##n
#define NAME(n) NAME_(n)
int NAME(PART)(void) { return PART; }

#if PART == 1 || PART == 14 || PART == 90
int winner(void) { return PART; }

/* The references in 14.so name definitions in the same library,
 * but they must still bind to 1.so or to the preload. Adjacent
 * suffixes exercise both possible low bits of the GNU name hash.
 * Replacing "ab" by "bA" leaves that hash unchanged. */
#define CANDIDATES(X) \
	X(aba, 0) X(abb, 1) X(abc, 2) X(abd, 3) \
	X(bAa, 4) X(bAb, 5) X(bAc, 6) X(bAd, 7)
#define DEFINE(name, n) int candidate_##name(void) { return PART + n; }
CANDIDATES(DEFINE)
#endif

/* The two names have identical GNU hashes (33 * 'a' + 'b' =
 * 33 * 'b' + 'A'). They must resolve in different objects. */
#if PART == 1
int unit_ab(void) { return PART; }
#elif PART == 13
int unit_bA(void) { return PART; }
#elif PART == 14
extern int absent(void) __attribute__((weak));
int have_absent(void) { return absent != 0; }
int call_winner(void) { return winner(); }
int check_bindings(int expected)
{
#define ADDRESS(name, n) candidate_##name,
	static int (*volatile refs[])(void) = { CANDIDATES(ADDRESS) };
#define CHECK(name, n) \
	if (refs[n]() != expected + n || candidate_##name() != expected + n) return 0;
	CANDIDATES(CHECK)
	return 1;
}
#elif PART == 15
__thread int value15 = PART;
#elif PART == 91
extern int winner(void);
int late(void) { return winner() + PART; }
#endif

#else
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

extern int unit_ab(void), unit_bA(void), call_winner(void), have_absent(void);
extern int check_bindings(int);
extern int part_15(void), part_16(void), part_67(void);
extern int missing(void) __attribute__((weak));
extern __thread int value15;
static int (*volatile targets[])(void) = {unit_ab, unit_bA, missing};
static int first;

static void __attribute__((constructor)) init(void)
{
	first = call_winner();
}

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	int expected = atoi(argv[1]);
	if (first != expected || call_winner() != expected || !check_bindings(expected) ||
	    unit_ab() != 1 || unit_bA() != 13 || have_absent() || targets[2] ||
	    targets[0]() != 1 || targets[1]() != 13 ||
	    part_15() != 15 || value15 != 15 || part_16() != 16 ||
	    part_67() != 67) return 1;

	void *handle = dlopen("late.so", RTLD_NOW | RTLD_LOCAL);
	if (!handle) return 1;
	int (*late)(void) = dlsym(handle, "late");
	if (!late || late() != expected + 91 || dlsym(RTLD_DEFAULT, "late"))
		return 1;
	dlclose(handle);
	puts("LOADER SCOPE PASS");
	return 0;
}
#endif
