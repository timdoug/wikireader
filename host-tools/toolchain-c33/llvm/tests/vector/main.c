/* Write the results of vectorTest() to stdout: the main program for the build
 * machine and for Linux. */
#include <stdio.h>

unsigned vectorTest(unsigned char *results);
static unsigned char results[1 << 20];

int main(void)
{
	unsigned size = vectorTest(results);

	return size > sizeof results || fwrite(results, 1, size, stdout) != size;
}
