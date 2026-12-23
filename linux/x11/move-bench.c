// SPDX-License-Identifier: GPL-2.0-only
/* Exercise Xorg's CopyWindow on the C33 desktop without a window manager. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

enum { LEFT = 80, TOP = 80, HEIGHT = 480, RUNS = 11 };

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static unsigned long pixel(int x, int y)
{
    return 0x4000 + (x & 15) + 32 * (y & 15);
}

/* Leave the background unset so a repaint can't hide a bad copy.
 * Check both edges and the middle of the saved contents. */
static void check(Display *d, Window w, int x, int y)
{
    XImage *im = XGetImage(d, w, x, y, 24, 8, AllPlanes, ZPixmap);
    if (!im) {
        fputs("move readback failed\n", stderr);
        exit(1);
    }
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 24; ++i)
            if (XGetPixel(im, i, j) != pixel(x + i, y + j)) {
                fprintf(stderr, "move mismatch at %d,%d\n", x + i, y + j);
                exit(1);
            }
    XDestroyImage(im);
}

static int compare(const void *a, const void *b)
{
    uint64_t l = *(const uint64_t *)a, r = *(const uint64_t *)b;
    return (l > r) - (l < r);
}

static void moves(Display *d, Window w, int width, int dx, int dy)
{
    uint64_t samples[2][RUNS];
    for (int i = -1; i < RUNS; ++i) {
        for (int back = 0; back < 2; ++back) {
            uint64_t start = now();
            XMoveWindow(d, w, LEFT + (back ? 0 : dx), TOP + (back ? 0 : dy));
            XSync(d, False);
            uint64_t elapsed = now() - start;
            if (i >= 0)
                samples[back][i] = elapsed;
            if (i == -1 || i == RUNS - 1) {
                check(d, w, 0, 0);
                check(d, w, width - 24, HEIGHT - 8);
                check(d, w, width / 2, HEIGHT / 2);
            }
        }
    }
    for (int i = 0; i < 2; ++i) {
        qsort(samples[i], RUNS, sizeof(uint64_t), compare);
        printf("MOVE %dx%d dx=%d dy=%d median=%llu us best=%llu us\n",
               width, HEIGHT, i ? -dx : dx, i ? -dy : dy,
               (unsigned long long)samples[i][RUNS / 2] / 1000,
               (unsigned long long)samples[i][0] / 1000);
    }
    fflush(stdout);
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d || DefaultDepth(d, DefaultScreen(d)) != 16 ||
        DisplayWidth(d, DefaultScreen(d)) < 960 ||
        DisplayHeight(d, DefaultScreen(d)) < 640) {
        fputs("move-bench needs a 16-bit display of at least 960x640\n", stderr);
        return 1;
    }
    Window root = DefaultRootWindow(d);
    XSetWindowAttributes attr = { .override_redirect = True, .background_pixel = 0 };
    Window base = XCreateWindow(d, root, 0, 0, 960, 640, 0, CopyFromParent,
                                InputOutput, CopyFromParent,
                                CWOverrideRedirect | CWBackPixel, &attr);
    XMapRaised(d, base);
    Pixmap tile = XCreatePixmap(d, base, 16, 16, 16);
    GC gc = XCreateGC(d, base, 0, NULL);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            XSetForeground(d, gc, pixel(x, y));
            XDrawPoint(d, tile, gc, x, y);
        }
    }
    XSetTile(d, gc, tile);
    XSetFillStyle(d, gc, FillTiled);
    for (int width = 768; width >= 767; --width) {
        Window w = XCreateWindow(d, base, LEFT, TOP, width, HEIGHT, 0,
                                 CopyFromParent, InputOutput, CopyFromParent, 0, NULL);
        XMapWindow(d, w);
        XFillRectangle(d, w, gc, 0, 0, width, HEIGHT);
        XSync(d, False);
        moves(d, w, width, 8, 0);
        moves(d, w, width, 7, 0);
        moves(d, w, width, 0, 5);
        moves(d, w, width, 7, 5);
        XDestroyWindow(d, w);
    }
    XFreeGC(d, gc);
    XFreePixmap(d, tile);
    XDestroyWindow(d, base);
    XCloseDisplay(d);
    puts("MOVE PASS");
    return 0;
}
