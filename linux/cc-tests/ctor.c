/* Constructors, destructors, atexit and exit(), and libc's data. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;
static char ***env = &environ;  /* another module's datum in initialised data */
static int order[4], n;
__attribute__((constructor)) static void early(void) { order[n++] = 1; }
static void bye(void) { printf("ctor: %s\n", n == 2 && order[0] == 1 && order[1] == 2 ? "PASS" : "FAIL"); }
int main(int argc, char **argv)
{
    order[n++] = 2;
    if (!*env || !getenv("PATH") || optind != 1)
        n = 99;
    atexit(bye);
    exit(0);
}
