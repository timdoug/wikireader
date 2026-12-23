// SPDX-License-Identifier: GPL-2.0-only
/* Time a server-side fill using the geometry of the KV260 root weave. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

enum { WIDTH = 1024, HEIGHT = 768, SIZE = 4 };

static unsigned long long now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

/* Make the two words of each row distinct, including after rotation. */
static unsigned long pixel(int x, int y)
{
    return 1 + (x & 3) + SIZE * (y & 3);
}

static void check(Display *d, Pixmap target, int left, int top, int w, int h,
                  int rot_x, int rot_y, int margin)
{
    XImage *im = XGetImage(d, target, left, top, w, h, AllPlanes, ZPixmap);
    if (!im) {
        fputs("tile readback failed\n", stderr);
        exit(1);
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned long expected = pixel(left + x - rot_x, top + y - rot_y);
            if (x < margin || x >= w - margin || y < margin || y >= h - margin)
                expected = 0;
            if (XGetPixel(im, x, y) != expected) {
                fprintf(stderr, "tile mismatch at %d,%d, origin %d,%d\n",
                        left + x, top + y, rot_x, rot_y);
                exit(1);
            }
        }
    }
    XDestroyImage(im);
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d) {
        fputs("tile-bench needs an X display\n", stderr);
        return 1;
    }
    int depth = DefaultDepth(d, DefaultScreen(d));
    if (depth != 16) {
        fprintf(stderr, "tile-bench needs depth 16, got %d\n", depth);
        return 1;
    }
    Pixmap target = XCreatePixmap(d, DefaultRootWindow(d), WIDTH, HEIGHT, depth);
    Pixmap tile = XCreatePixmap(d, target, SIZE, SIZE, depth);
    GC gc = XCreateGC(d, target, 0, NULL);
    for (int y = 0; y < SIZE; y++) {
        for (int x = 0; x < SIZE; x++) {
            XSetForeground(d, gc, pixel(x, y));
            XDrawPoint(d, tile, gc, x, y);
        }
    }
    XSetTile(d, gc, tile);
    XSetFillStyle(d, gc, FillTiled);
    XSync(d, False);

    unsigned long long best = ~0ULL;
    for (int rep = 0; rep < 4; rep++) {
        unsigned long long start = now();
        XFillRectangle(d, target, gc, 0, 0, WIDTH, HEIGHT);
        XSync(d, False);
        unsigned long long elapsed = now() - start;
        if (rep && elapsed < best)
            best = elapsed;
    }
    check(d, target, 0, 0, WIDTH, 4, 0, 0, 0);
    check(d, target, 0, 0, 4, HEIGHT, 0, 0, 0);
    check(d, target, WIDTH - 18, HEIGHT - 5, 18, 5, 0, 0, 0);

    /* Try even and odd origins, a partial last pair and untouched edges. */
    XSetForeground(d, gc, 0);
    for (int x = -2; x < 2; x++) {
        for (int y = -2; y < 2; y++) {
            XSetFillStyle(d, gc, FillSolid);
            XFillRectangle(d, target, gc, 0, 0, 42, 20);
            XSetTSOrigin(d, gc, x, y);
            XSetFillStyle(d, gc, FillTiled);
            XFillRectangle(d, target, gc, 2, 2, 38, 16);
            check(d, target, 0, 0, 42, 20, x, y, 2);
        }
    }
    XFreeGC(d, gc);
    XFreePixmap(d, tile);
    XFreePixmap(d, target);
    XCloseDisplay(d);
    printf("TILE PASS: %dx%d depth %d, %llu ns\n", WIDTH, HEIGHT, depth, best);
    return 0;
}
