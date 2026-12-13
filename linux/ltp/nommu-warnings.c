/* No-MMU mmap paths whose failure shows only as a kernel warning: a private
 * mapping larger than the page allocator's largest block (fixes/0045) and
 * a ptraced process's read-only private mapping of a ramfs file, which
 * /tmp is without CONFIG_SHMEM (fixes/0042). Both mappings have the right
 * result either way; the kernel log after this point must not hold a
 * WARNING. */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATH "/tmp/c33-nommu-warnings"

static int failures;
#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("FAIL line %d: %s (errno %d)\n", __LINE__, #condition, errno); \
        ++failures; \
    } \
} while (0)

/* Count the kernel log records written since kmsg was opened at its end
 * that hold a WARNING, printing each. */
static int kmsg_warnings(int kmsg)
{
    char record[2048];
    int warnings = 0;
    ssize_t n;

    for (;;) {
        n = read(kmsg, record, sizeof(record) - 1);
        if (n < 0 && errno == EPIPE)
            continue;           /* records overwritten; the next one follows */
        if (n <= 0)
            break;
        record[n] = '\0';
        char *text = strchr(record, ';');
        if (text && strstr(text, "WARNING:")) {
            printf("kernel:%s", text + 1);
            ++warnings;
        }
    }
    return warnings;
}

/* The largest order of the page allocator, MAX_PAGE_ORDER: /proc/buddyinfo
 * has one free-block count for each order from 0 to it, after "Node 0, zone
 * <name>". ARCH_FORCE_MAX_ORDER sets it, so it differs between kernels. */
static int max_page_order(void)
{
    char line[512], *token;
    int fields = 0;
    FILE *f = fopen("/proc/buddyinfo", "r");

    if (!f)
        return -1;
    if (!fgets(line, sizeof(line), f))
        line[0] = '\0';
    fclose(f);
    for (token = strtok(line, " \t\n"); token; token = strtok(NULL, " \t\n"))
        ++fields;
    return fields > 4 ? fields - 5 : -1;
}

/* The traced child: map the ramfs file read-only and private. */
static int child(void)
{
    char expected[4096];
    void *map;
    int fd;

    if (ptrace(PTRACE_TRACEME, 0, 0, 0) != 0)
        return 2;
    fd = open(PATH, O_RDONLY);
    if (fd < 0)
        return 3;
    map = mmap(NULL, sizeof(expected), PROT_READ, MAP_PRIVATE, fd, 0);
    if (map == MAP_FAILED)
        return 4;
    memset(expected, 'w', sizeof(expected));
    return memcmp(map, expected, sizeof(expected)) ? 5 : 0;
}

int main(int argc, char **argv)
{
    extern char **environ;
    char data[4096];
    char *child_argv[] = {argv[0], "child", NULL};
    int order = max_page_order();
    size_t big = (size_t)sysconf(_SC_PAGESIZE) << (order + 1);
    int kmsg, fd, status;
    pid_t pid;
    void *map;

    if (argc > 1 && !strcmp(argv[1], "child"))
        return child();

    kmsg = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    CHECK(kmsg >= 0 && lseek(kmsg, 0, SEEK_END) >= 0);

    /* fixes/0045: twice the largest block fails with ENOMEM. */
    CHECK(order >= 0);
    map = mmap(NULL, big, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(map == MAP_FAILED && errno == ENOMEM);
    if (map != MAP_FAILED)
        munmap(map, big);

    /* fixes/0042: the traced child's mapping is a private copy of the file. */
    memset(data, 'w', sizeof(data));
    fd = open(PATH, O_RDWR | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && write(fd, data, sizeof(data)) == (ssize_t)sizeof(data));
    close(fd);
    CHECK(posix_spawn(&pid, "/proc/self/exe", NULL, NULL, child_argv, environ) == 0);
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    unlink(PATH);

    if (kmsg >= 0)
        CHECK(kmsg_warnings(kmsg) == 0);
    if (failures) {
        printf("FAIL: %d check(s)\n", failures);
        return 1;
    }
    printf("PASS: no kernel warning from an over-large private mapping or a traced private ramfs mapping\n");
    return 0;
}
