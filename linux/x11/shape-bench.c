// SPDX-License-Identifier: GPL-2.0-only
/* Measure top-level moves over rectangular and shaped siblings on a
 * disposable 16-bit X display without a window manager. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>

enum { X0 = 32, Y0 = 36, W = 504, H = 240, ROWS = 100, RUNS = 9 };
static uint16_t want[H][W];
static XRectangle strips[ROWS * 2];
static int nstrips;

static clockid_t timer = CLOCK_MONOTONIC;

static int64_t now(void)
{
    struct timespec t;
    if (clock_gettime(timer, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

/* Two disjoint, curved outlines with many short bands, like xeyes.
 * XShape rectangles are given in local window coordinates. */
static void make_shape(void)
{
    for (int y = 0; y < ROWS; ++y) {
        int a = 2 * y + 1 - ROWS;
        int r = 0;
        while ((r + 1) * (r + 1) * 100 + 9 * a * a <= 9 * ROWS * ROWS)
            ++r;
        for (int x = 36; x < 150; x += 76)
            strips[nstrips++] = (XRectangle){x - r, y, 2 * r, 1};
    }
}

static Window make_window(Display *d, int x, int y, int w, int h, int color, int backed)
{
    XSetWindowAttributes a = { .override_redirect = True, .background_pixel = color,
                               .backing_store = backed ? WhenMapped : NotUseful };
    Window win = XCreateWindow(d, DefaultRootWindow(d), X0 + x, Y0 + y, w, h, 0,
                               CopyFromParent, InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWBackPixel | CWBackingStore, &a);
    XMapRaised(d, win);
    return win;
}

static void paint(int x0, int y0, int w, int h, int color)
{
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x)
            want[y][x] = color;
}

static void readback(Display *d, const char *scene)
{
    XImage *im = XGetImage(d, DefaultRootWindow(d), X0, Y0, W, H, AllPlanes, ZPixmap);
    if (!im || im->bits_per_pixel != 16 || im->byte_order != LSBFirst) {
        fputs("Expected an RGB565 root image\n", stderr);
        exit(1);
    }
    for (int y = 0; y < H; ++y) {
        if (!memcmp(im->data + y * im->bytes_per_line, want[y], sizeof(want[y])))
            continue;
        for (int i = 0; i < W; ++i) {
            unsigned long got = XGetPixel(im, i, y);
            if (got != want[y][i]) {
                fprintf(stderr, "%s at %d,%d got %04lx expected %04x\n",
                        scene, i, y, got, want[y][i]);
                exit(1);
            }
        }
    }
    XDestroyImage(im);
}

static void verify(Display *d, int x, int shaped, int above)
{
    paint(0, 0, W, H, 0x21a9);
    paint(24, 116, 440, 105, 0xa632);
    for (int pass = 0; pass < 2; ++pass) {
        if (pass != above)
            paint(x, 48, 330, 160, 0xd568);
        else if (shaped)
            for (int i = 0; i < nstrips; ++i) {
                XRectangle r = strips[i];
                paint(293 + r.x, 22 + r.y, r.width, r.height, 0x07ff);
            }
        else
            paint(293, 22, 150, ROWS, 0x07ff);
    }
    readback(d, "move");
}

static void moves(Display *d, int shaped, int above, int backed)
{
    Window rear = make_window(d, 24, 116, 440, 105, 0xa632, backed);
    Window eyes = make_window(d, 293, 22, 150, ROWS, 0x07ff, backed);
    if (shaped)
        XShapeCombineRectangles(d, eyes, ShapeBounding, 0, 0, strips, nstrips,
                                ShapeSet, YXBanded);
    Window w = make_window(d, 30, 48, 330, 160, 0xd568, backed);
    if (above)
        XRaiseWindow(d, eyes);
    XSync(d, False);
    verify(d, 30, shaped, above);
    /* Measure both directions together after two warmup pairs. */
    int64_t times[RUNS];
    for (int i = -2; i < RUNS; ++i) {
        int64_t start = now();
        XMoveWindow(d, w, X0 + 37, Y0 + 48);
        XSync(d, False);
        XMoveWindow(d, w, X0 + 30, Y0 + 48);
        XSync(d, False);
        int64_t elapsed = (now() - start) / 2;
        if (i >= 0) {
            int j = i;
            while (j && times[j - 1] > elapsed) {
                times[j] = times[j - 1];
                --j;
            }
            times[j] = elapsed;
        }
    }
    verify(d, 30, shaped, above);
    XMoveWindow(d, w, X0 + 37, Y0 + 48);
    XSync(d, False);
    verify(d, 37, shaped, above);
    printf("CLIP shape=%d above=%d backing=%d median=%lld us\n",
           shaped, above, backed, (long long)(times[RUNS / 2]));
    fflush(stdout);
    XDestroyWindow(d, w);
    XDestroyWindow(d, eyes);
    XDestroyWindow(d, rear);
}

/* Check moves over a larger stack and clipping against many bands.
 * Perform these readbacks outside the timed loop. */
static void crowded(Display *d)
{
    Window layer[10];
    for (int i = 0; i < 10; ++i)
        layer[i] = make_window(d, 8, 50 + 15 * i, 64, 12, 0x4000 + i, 0);
    Window w = make_window(d, 30, 48, 330, 160, 0xd568, 0);
    for (int i = 0; i < 2; ++i) {
        int x = i ? 30 : 37;
        XMoveWindow(d, w, X0 + x, Y0 + 48);
        XSync(d, False);
        paint(0, 0, W, H, 0x21a9);
        for (int j = 0; j < 10; ++j)
            paint(8, 50 + 15 * j, 64, 12, 0x4000 + j);
        paint(x, 48, 330, 160, 0xd568);
        readback(d, "crowded");
    }
    XDestroyWindow(d, w);
    for (int i = 0; i < 10; ++i)
        XDestroyWindow(d, layer[i]);
}

static void fills(Display *d, Window base)
{
    XRectangle rects[] = {
        {5, 8, 150, 22}, {17, 54, 43, 71}, {29, 42, 111, 9},
        {117, 91, 35, 1}, {98, 15, 36, 37}, {0, 137, 150, 22}
    };
    int count = sizeof(rects) / sizeof(rects[0]);
    GC gc = XCreateGC(d, base, 0, NULL);
    XSetClipRectangles(d, gc, 9, 15, strips, nstrips, YXBanded);
    XSetForeground(d, gc, 0x5912);
    XFillRectangles(d, base, gc, rects, count);
    XFreeGC(d, gc);
    paint(0, 0, W, H, 0x21a9);
    for (int i = 0; i < nstrips; ++i) {
        int y = strips[i].y + 15;
        for (int j = 0; j < count; ++j) {
            XRectangle r = rects[j];
            if (y < r.y || y >= r.y + r.height)
                continue;
            for (int x = strips[i].x + 9; x < strips[i].x + 9 + strips[i].width; ++x)
                if (x >= r.x && x < r.x + r.width)
                    want[y][x] = 0x5912;
        }
    }
    readback(d, "fills");
}

int main(int argc, char **argv)
{
    char *end;
    long pid = argc == 2 ? strtol(argv[1], &end, 10) : 0;
    if (argc > 2 || (argc == 2 && (*end || pid < 1 || pid > INT32_MAX ||
                                  clock_getcpuclockid(pid, &timer)))) {
        fprintf(stderr, "usage: %s [Xorg-pid]\n", argv[0]);
        return 2;
    }
    puts(argc == 2 ? "Timing Xorg CPU per move" : "Timing wall time per move");
    Display *d = XOpenDisplay(NULL);
    int ev, err;
    if (!d || !XShapeQueryExtension(d, &ev, &err)) {
        fputs("Need X Shape\n", stderr);
        return 2;
    }
    int s = DefaultScreen(d);
    if (DefaultDepth(d, s) != 16 ||
        DisplayWidth(d, s) < X0 + W || DisplayHeight(d, s) < Y0 + H) {
        fputs("Need a 16-bit X display with Shape\n", stderr);
        return 2;
    }
    make_shape();
    Window base = make_window(d, 0, 0, W, H, 0x21a9, 0);
    for (int backed = 0; backed < 2; ++backed) {
        moves(d, 0, 0, backed);
        moves(d, 1, 0, backed);
        moves(d, 1, 1, backed);
    }
    crowded(d);
    fills(d, base);
    XDestroyWindow(d, base);
    XCloseDisplay(d);
    puts("CLIP PASS");
    return 0;
}
