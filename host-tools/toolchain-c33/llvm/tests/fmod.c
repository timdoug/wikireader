/* fmod() and fmodf() with special operands, called and as builtins.
 *
 *   clang -O2 fmod.c -o test -lm && ./test
 *
 * An infinite dividend ran a loop on the unspecified exponent of frexp()
 * while FREM was expanded in place.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

static volatile double v[] = { 0, -0.0, 0.5, 1, 2.5, -2.5, 0.1, 254.5, 1e10,
			       1e300, -1e300, 0x1p-1022, 5e-324, INFINITY,
			       -INFINITY, NAN };
#define N (sizeof v / sizeof v[0])

/* frexp() doesn't store an exponent for an infinity, so the loop count was
 * the previous value of the stack slot.
 */
static __attribute__((noinline)) void fill_stack(void)
{
	volatile int a[256];

	for (int i = 0; i < 256; i++)
		a[i] = 0x7fffff00;
}

static __attribute__((noinline)) double rem(double x, double y)
{
	return fmod(x, y);
}

static __attribute__((noinline)) float remf(float x, float y)
{
	return fmodf(x, y);
}

int main(void)
{
	double (*volatile call)(double, double) = fmod;
	float (*volatile callf)(float, float) = fmodf;
	int bad = 0;

	for (unsigned i = 0; i < N; i++)
		for (unsigned j = 0; j < N; j++) {
			double x = v[i], y = v[j];
			float fx = x, fy = y;
			double a, b = call(x, y);
			float c, d = callf(fx, fy);

			fill_stack();
			a = rem(x, y);
			fill_stack();
			c = remf(fx, fy);

			if (!(isnan(a) && isnan(b)) && memcmp(&a, &b, sizeof a)) {
				printf("fmod(%g, %g) %g %g\n", x, y, a, b);
				bad++;
			}
			if (!(isnan(c) && isnan(d)) && memcmp(&c, &d, sizeof c)) {
				printf("fmodf(%g, %g) %g %g\n", fx, fy, c, d);
				bad++;
			}
			if ((isinf(x) || y == 0) && !isnan(a)) {
				printf("fmod(%g, %g) %g\n", x, y, a);
				bad++;
			}
		}
	puts(bad ? "FAIL" : "PASS");
	return bad != 0;
}
