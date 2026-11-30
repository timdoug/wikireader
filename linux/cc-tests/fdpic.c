/* FDPIC code generation checks for the C compilers on C33 Linux. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <setjmp.h>
#include <errno.h>
#include <wchar.h>

static int local_data = 5;
int global_data = 7;
static const char *const names[] = { "zero", "one", "two" };
static int twice(int x) { return 2 * x; }
int thrice(int x) { return 3 * x; }
static int (*const table[])(int) = { twice, thrice };
struct big { int a[5]; };
static struct big make_big(int k) { struct big b; int i; for (i = 0; i < 5; i++) b.a[i] = k + i; return b; }
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int sum(int n, ...) { va_list ap; int s = 0; va_start(ap, n); while (n--) s += va_arg(ap, int); va_end(ap); return s; }
static jmp_buf jb;
static void jump(void) { longjmp(jb, 42); }
static long long fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

int main(int argc, char **argv)
{
    int v[] = { 5, 3, 9, 1, 7 }, i;
    char buf[64];
    struct big b = make_big(10);
    long long x = 1234567890123LL;
    double d = 3.25;
    CHECK(local_data + global_data == 12);
    CHECK(strcmp(names[2], "two") == 0);
    CHECK(table[0](4) == 8 && table[1](4) == 12);
    CHECK(b.a[4] == 14);
    qsort(v, 5, sizeof v[0], cmp);
    CHECK(v[0] == 1 && v[4] == 9);
    CHECK(sum(4, 1, 2, 3, 4) == 10);
    CHECK(x / 1000 == 1234567890LL && x % 1000 == 123);
    CHECK((int)(d * 4) == 13);
    snprintf(buf, sizeof buf, "%d %s %.2f %lld", 42, "str", d, x);
    CHECK(strcmp(buf, "42 str 3.25 1234567890123") == 0);
    if ((i = setjmp(jb)) == 0) jump();
    CHECK(i == 42);
    CHECK(fib(20) == 6765);
    errno = 0;
    CHECK(strtol("zz", 0, 10) == 0);
    {
        const wchar_t *w = L"w\x263a";  /* musl's wchar_t is long */
        CHECK(wcslen(w) == 2 && w[1] == 0x263a && sizeof *w == 4);
    }
    CHECK(argc == 3 && strcmp(argv[2], "b") == 0);
    fprintf(stdout, "fdpic: %s\n", fails ? "FAIL" : "PASS");
    return fails;
}
