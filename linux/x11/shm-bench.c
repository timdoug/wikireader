// SPDX-License-Identifier: GPL-2.0-only
/* Compare Xlib image uploads with Mesa's local MIT-SHM path. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/shm.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>

/* An odd width exercises the scanline padding at depth 16. */
enum { W = 401, H = 300 };
static int segment = -1;

static void remove_segment(void)
{
    if (segment >= 0)
        shmctl(segment, IPC_RMID, NULL);
}

static uint64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return t.tv_sec * 1000000000ULL + t.tv_nsec;
}

static void check(Display *d, Pixmap pm, XImage *src, int partial)
{
    XImage *im = XGetImage(d, pm, 0, 0, W, H, AllPlanes, ZPixmap);
    if (!im) {
        fputs("image readback failed\n", stderr);
        exit(1);
    }
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            unsigned long want;
            if (!partial)
                want = XGetPixel(src, x, y);
            else if (x >= 5 && x < W - 2 && y >= 3 && y < H - 4)
                want = XGetPixel(src, x - 4, y - 1);
            else
                want = 0;
            if (XGetPixel(im, x, y) != want) {
                fprintf(stderr, "depth %d part %d at %d,%d got %lx expected %lx\n",
                        im->depth, partial, x, y, XGetPixel(im, x, y), want);
                exit(1);
            }
        }
    }
    XDestroyImage(im);
}

static void run(Display *d, Visual *visual, int depth)
{
    XShmSegmentInfo info = { .readOnly = True };
    XImage *im = XShmCreateImage(d, visual, depth, ZPixmap, NULL, &info, W, H);
    if (!im) {
        fputs("XShmCreateImage failed\n", stderr);
        exit(1);
    }
    size_t bytes = (size_t) im->bytes_per_line * H;
    segment = info.shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
    if (segment < 0 || (info.shmaddr = shmat(segment, NULL, 0)) == (void *) -1) {
        perror("allocate shared image");
        exit(1);
    }
    im->data = info.shmaddr;
    if (!XShmAttach(d, &info)) {
        fputs("XShmAttach failed\n", stderr);
        exit(1);
    }
    XSync(d, False);
    if (shmctl(segment, IPC_RMID, NULL)) {
        perror("IPC_RMID");
        exit(1);
    }
    segment = -1;

    Pixmap pm = XCreatePixmap(d, DefaultRootWindow(d), W, H, depth);
    GC gc = XCreateGC(d, pm, 0, NULL);
    unsigned long mask = 0xffffffffUL >> (32 - depth);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            XPutPixel(im, x, y, (x * 0x95137u + y * 0x7c0025u) & mask);

    XSync(d, False);
    for (int shared = 0; shared <= 1; shared++) {
        uint64_t best = UINT64_MAX;
        for (int i = 0; i < 4; i++) {
            uint64_t start = now();
            if (shared) {
                if (!XShmPutImage(d, pm, gc, im, 0, 0, 0, 0, W, H, False))
                    exit(1);
            } else {
                XPutImage(d, pm, gc, im, 0, 0, 0, 0, W, H);
            }
            XSync(d, False);
            uint64_t elapsed = now() - start;
            if (i && elapsed < best)
                best = elapsed;
        }
        printf("shm-bench depth %d %s %zu bytes %llu ns\n", depth,
               shared ? "XShmPutImage" : "XPutImage", bytes, (unsigned long long) best);
        check(d, pm, im, 0);
        XSetForeground(d, gc, 0);
        XFillRectangle(d, pm, gc, 0, 0, W, H);
        XSync(d, False);
    }

    if (!XShmPutImage(d, pm, gc, im, 1, 2, 5, 3, W - 7, H - 7, False))
        exit(1);
    check(d, pm, im, 1);
    XShmDetach(d, &info);
    XSync(d, False);
    XDestroyImage(im);
    if (shmdt(info.shmaddr)) {
        perror("shmdt");
        exit(1);
    }
    XFreeGC(d, gc);
    XFreePixmap(d, pm);
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d || !XShmQueryExtension(d)) {
        fputs("shm-bench needs a local X display with MIT-SHM\n", stderr);
        return 1;
    }
    if (atexit(remove_segment))
        return 1;
    int screen = DefaultScreen(d);
    run(d, DefaultVisual(d, screen), DefaultDepth(d, screen));
    XVisualInfo vi;
    if (DefaultDepth(d, screen) != 32 &&
        XMatchVisualInfo(d, screen, 32, TrueColor, &vi))
        run(d, vi.visual, vi.depth);
    XCloseDisplay(d);
    puts("MIT-SHM PASS");
    return 0;
}
