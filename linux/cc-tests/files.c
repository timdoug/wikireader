/* stdio on a file, errno, and a large frame. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
    char big[12000], line[64];
    FILE *f = fopen("/tmp/tcc-files.txt", "w");
    int ok = f != NULL;
    memset(big, 'x', sizeof big);
    if (f) { fprintf(f, "%d %s\n", 1234, "words"); fclose(f); }
    f = fopen("/tmp/tcc-files.txt", "r");
    ok = ok && f && fgets(line, sizeof line, f) && strcmp(line, "1234 words\n") == 0;
    if (f) fclose(f);
    ok = ok && fopen("/nonexistent/x", "r") == NULL && errno == ENOENT;
    ok = ok && big[0] == 'x' && big[sizeof big - 1] == 'x';
    printf("files: %s\n", ok ? "PASS" : "FAIL");
    return !ok;
}
