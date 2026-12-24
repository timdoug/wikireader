// SPDX-License-Identifier: GPL-2.0-only
/* Time a real xterm from writing to its PTY to reading a marker in the
 * final row. Use xterm -geometry 88x30 -e ./term-bench XORG_PID NEW_FILE. */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static FILE *logfile;
static Display *display;
static Window window;
static clockid_t xcpu;
static int width, height;
static unsigned long marker[2];
static int next;
static struct termios saved;

static void restore_tty(void)
{
    tcsetattr(STDIN_FILENO, TCSANOW, &saved);
}

static void fail(const char *what)
{
    fprintf(logfile, "XTERM BENCH FAIL %s\n", what);
    exit(1);
}

static long long us(clockid_t clock)
{
    struct timespec now;
    if (clock_gettime(clock, &now)) fail("clock");
    return (long long)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

static void send_bytes(const char *s, size_t len)
{
    while (len) {
        ssize_t n = write(STDOUT_FILENO, s, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail("write");
        s += n;
        len -= n;
    }
}

static void emit(const char *s)
{
    send_bytes(s, strlen(s));
}

static unsigned long pixel(void)
{
    XImage *p = XGetImage(display, window, width / 22, height - height / 30,
                          1, 1, AllPlanes, ZPixmap);
    if (!p) fail("marker read");
    unsigned long c = XGetPixel(p, 0, 0);
    XDestroyImage(p);
    return c;
}

static void sync_text(void)
{
    /* A cursor report proves that xterm parsed the last row, but
     * its X requests may still be waiting for Xorg to draw them. */
    static const char expect[] = "\033[30;9R";
    emit(next ? "\033[30;1H\033[42m        \033[0m\033[6n"
              : "\033[30;1H\033[41m        \033[0m\033[6n");
    for (size_t i = 0; i < sizeof(expect) - 1; ++i) {
        struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
        char c;
        if (poll(&pfd, 1, 30000) != 1 || read(STDIN_FILENO, &c, 1) != 1 ||
            c != expect[i]) fail("cursor report");
    }
    long long end = us(CLOCK_MONOTONIC) + 3000000;
    while (((pixel() ^ marker[next]) & 0xc618) != 0) {
        if (us(CLOCK_MONOTONIC) > end) {
            fprintf(logfile, "marker got %lx expected %lx\n", pixel(), marker[next]);
            fail("visible marker");
        }
        usleep(1000);
    }
    next ^= 1;
}

static uint32_t viewport(void)
{
    /* Exclude the marker row and the six-pixel internal border below it. */
    XImage *p = XGetImage(display, window, 0, 0, width, height - height / 30 - 6,
                          AllPlanes, ZPixmap);
    if (!p || p->bits_per_pixel != 16) fail("readback");
    uint32_t hash = 2166136261u;
    unsigned ink = 0;
    for (int y = 0; y < p->height; ++y) {
        const unsigned char *row = (unsigned char *)p->data + y * p->bytes_per_line;
        for (int x = 0; x < width * 2; ++x)
            hash = (hash ^ row[x]) * 16777619u;
        for (int x = 2; x < width * 2; x += 2)
            ink += row[x] != row[0] || row[x + 1] != row[1];
    }
    XDestroyImage(p);
    if (ink < 10000) fail("empty screen");
    return hash;
}

/* Force the text to wrap and grow xterm's initial 1024-character buffer.
 * The reference inserts SGR resets between groups of plain characters.
 * These end xterm's print run without changing the displayed text. */
static void check_runs(void)
{
    uint32_t hash = 0;
    for (int pass = 0; pass < 2; ++pass) {
        char text[2000];
        int n = 0;
        for (int i = 0; i < 1157; ++i) {
            if (pass && i % 22 == 11) {
                memcpy(text + n, "\033[0m", 4);
                n += 4;
            }
            text[n++] = ' ' + (i * 7) % 95;
        }
        text[n] = '\0';
        emit("\033[0m\033[2J\033[H");
        emit(text);
        emit("\033[16;1Hrun ending in R");
        emit(pass ? "RRRRRRRRRRRR" : "\033[12b");
        emit("\033[17;1H\033(0lqqqqk\033(B  normal"
             "\033[18;1H\033[1;35mbold\033[0m  \033[7mreverse\033[0m"
             "\033[19;1H\033#6double width"
             "\033[20;1Hascii \303\251\316\273\346\227\245" "e\314\201 tail"
             "\033[21;1Habcd\tXYZ\033[3D\033[2P\033[2@12");
        sync_text();
        uint32_t value = viewport();
        if (pass && value != hash) fail("split and continuous text differ");
        hash = value;
    }
    fprintf(logfile, "TERM controls pixels=%08x\n", hash);
}

static uint32_t measure(const char *name, int lines, int color, int step)
{
    static char block[32768];
    size_t offset[301];
    if (lines < 30 || lines > 300) fail("lines");
    size_t used = 0;
    for (int i = 0; i < lines; i++) {
        offset[i] = used;
        int n = snprintf(block + used, sizeof(block) - used,
                        "\r%04d  %sCC%s  arch/c33/kernel/example-%04d.o  -O2 -g -fno-common -Wall\r\n",
                        i, color ? "\033[1;36m" : "", color ? "\033[0m" : "", i);
        if (n < 1 || (size_t)n >= sizeof(block) - used) fail("size");
        used += n;
    }
    offset[lines] = used;
    uint32_t first = 0;
    for (int pass = 0; pass < 2; ++pass) {
        emit("\033[2J\033[H");
        sync_text();
        emit("\033[H");
        long long t = us(CLOCK_MONOTONIC), x = us(xcpu);
        if (step) {
            for (int i = 0; i < lines; ++i) {
                send_bytes(block + offset[i], offset[i + 1] - offset[i]);
                if (i >= 29) sync_text();
            }
        } else {
            send_bytes(block, used);
            sync_text();
        }
        t = us(CLOCK_MONOTONIC) - t;
        x = us(xcpu) - x;
        uint32_t hash = viewport();
        fprintf(logfile, "TERM %s lines=%d paint=%lld us xorg=%lld us pixels=%08x\n",
                name, lines, t, x, hash);
        if (pass && first != hash) fail("unstable output");
        first = hash;
    }
    return first;
}

int main(int argc, char **argv)
{
    if (argc != 3 || !(logfile = fopen(argv[2], "wx"))) return 2;
    setvbuf(logfile, NULL, _IOLBF, 0);
    const char *id = getenv("WINDOWID");
    struct termios tty;
    struct winsize size;
    XWindowAttributes attr;
    char *end;
    errno = 0;
    long pid = strtol(argv[1], &end, 10);
    if (errno || *end || pid < 1 || pid > INT32_MAX || !id || !(display = XOpenDisplay(NULL)) ||
        !(window = strtoul(id, NULL, 0)) ||
        !XGetWindowAttributes(display, window, &attr) ||
        ioctl(STDIN_FILENO, TIOCGWINSZ, &size) ||
        tcgetattr(STDIN_FILENO, &saved) ||
        clock_getcpuclockid((pid_t)pid, &xcpu)) fail("setup");
    width = attr.width;
    height = attr.height;
    fprintf(logfile, "TERM %dx%d cells=%dx%d\n", width, height, size.ws_col, size.ws_row);
    if (size.ws_col != 88 || size.ws_row != 30) fail("geometry");
    if (attr.depth != 16 || attr.visual->red_mask != 0xf800 ||
        attr.visual->green_mask != 0x07e0) fail("RGB565");
    /* ANSI red and green in the KV260 Xresources palette. Only the
     * high bits need to agree across Xft and server colormap rounding. */
    marker[0] = 0xf38f;
    marker[1] = 0xa6ad;
    if (atexit(restore_tty)) fail("atexit");
    tty = saved;
    cfmakeraw(&tty);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &tty)) fail("raw");
    emit("\033[?25l");
    sync_text();
    uint32_t plain = measure("build", 300, 0, 0);
    if (measure("ansi", 300, 1, 0) == plain) fail("unchanged ANSI output");
    measure("scroll", 48, 0, 1);
    check_runs();
    XCloseDisplay(display);
    emit("\033[?25h");
    fprintf(logfile, "XTERM BENCH PASS\n");
    return 0;
}
