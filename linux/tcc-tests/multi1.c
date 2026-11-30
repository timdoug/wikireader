/* Two files: a function and a datum defined in the other, and a callback. */
#include <stdio.h>
#include <stdlib.h>
extern int shared;
int apply(int (*f)(int), int x);
static int negate(int x) { return -x; }
int main(void)
{
    int ok = apply(negate, 5) == -5 && shared == 42;
    printf("multi: %s\n", ok ? "PASS" : "FAIL");
    return !ok;
}
