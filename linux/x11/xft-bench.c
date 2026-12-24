// SPDX-License-Identifier: GPL-2.0-only
/* Compare cold and resident Xft glyphs, then time the client side
 * of sending an ordinary line of text to the X server. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <X11/Xft/Xft.h>
#include <X11/Xutil.h>

enum { WIDTH = 640, HEIGHT = 32, RUNS = 240 };
static Display *d;
static Pixmap pix;
static XftDraw *draw;
static XftColor ink, paper;
static XftFont *font;
static uint32_t hash = 2166136261u;

static int64_t now(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) abort();
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* Generate individual pen positions, just as a terminal does. */
static void place(XftCharSpec *spec, const FcChar32 *text, int len)
{
    int x = 4, y = 23;
    for (int i = 0; i < len; ++i) {
        FT_UInt index = XftCharIndex(d, font, text[i]);
        XGlyphInfo metrics;
        XftGlyphExtents(d, font, &index, 1, &metrics);
        spec[i] = (XftCharSpec){ .ucs4 = text[i], .x = x, .y = y };
        x += metrics.xOff;
        y += metrics.yOff;
    }
}

static void check(const FcChar32 *text, int len, int bits)
{
    FcChar8 bytes[128];
    FcChar16 shorts[128];
    FT_UInt glyphs[128];
    XftCharSpec spec[128];
    XImage *ref = NULL;
    if (len <= 0 || len > 128) abort();
    for (int i = 0; i < len; ++i) {
        bytes[i] = text[i];
        shorts[i] = text[i];
        glyphs[i] = XftCharIndex(d, font, text[i]);
    }
    /* Warm the glyphs through XftDrawGlyphs. Then compare successive
     * string draws even when a mapping needs the full glyph index. */
    for (int n = 0; n < 5; ++n) {
        XftDrawRect(draw, &paper, 0, 0, WIDTH, HEIGHT);
        if (!n)
            XftDrawGlyphs(draw, &ink, font, 4, 23, glyphs, len);
        else if (n == 4) {
            place(spec, text, len);
            XftDrawCharSpec(draw, &ink, font, spec, len);
        } else if (n == 1 && bits == 8)
            XftDrawString8(draw, &ink, font, 4, 23, bytes, len);
        else if (n == 2 && bits <= 16)
            XftDrawString16(draw, &ink, font, 4, 23, shorts, len);
        else
            XftDrawString32(draw, &ink, font, 4, 23, text, len);
        XImage *image = XGetImage(d, pix, 0, 0, WIDTH, HEIGHT, AllPlanes, ZPixmap);
        if (!image) abort();
        int written = 0;
        for (int y = 0; y < HEIGHT; ++y) {
            for (int x = 0; x < WIDTH; ++x) {
                unsigned long value = XGetPixel(image, x, y);
                if (ref && XGetPixel(ref, x, y) != value) {
                    fprintf(stderr, "Xft %d-bit pass %d mismatch at %d,%d\n", bits, n, x, y);
                    exit(1);
                }
                if (value != paper.pixel) written++;
                if (!n) hash = (hash ^ value) * 16777619u;
            }
        }
        if (!written || written == WIDTH * HEIGHT) abort();
        if (ref) XDestroyImage(image);
        else ref = image;
    }
    XDestroyImage(ref);
}

/* Compare two separately drawn spans with one request containing
 * both pen runs. Split after a space so the ink doesn't overlap. */
static void shifted(const FcChar32 *text, int len, int split, int dx, int dy)
{
    XftCharSpec spec[128];
    if (split <= 0 || split >= len || len > 128 || text[split - 1] != ' ') abort();
    place(spec, text, len);
    for (int i = split; i < len; ++i) {
        spec[i].x += dx;
        spec[i].y += dy;
    }
    XftDrawRect(draw, &paper, 0, 0, WIDTH, HEIGHT);
    XftDrawString32(draw, &ink, font, 4, 23, text, split);
    XftDrawString32(draw, &ink, font, spec[split].x, spec[split].y,
                    text + split, len - split);
    XImage *ref = XGetImage(d, pix, 0, 0, WIDTH, HEIGHT, AllPlanes, ZPixmap);
    XftDrawRect(draw, &paper, 0, 0, WIDTH, HEIGHT);
    XftDrawCharSpec(draw, &ink, font, spec, len);
    XImage *image = XGetImage(d, pix, 0, 0, WIDTH, HEIGHT, AllPlanes, ZPixmap);
    if (!ref || !image) abort();
    for (int y = 0; y < HEIGHT; ++y)
        for (int x = 0; x < WIDTH; ++x)
            if (XGetPixel(ref, x, y) != XGetPixel(image, x, y)) {
                fprintf(stderr, "Xft shift %d,%d mismatch at %d,%d\n", dx, dy, x, y);
                exit(1);
            }
    XDestroyImage(ref);
    XDestroyImage(image);
}

int main(void)
{
    d = XOpenDisplay(NULL);
    if (!d) return 1;
    int screen = DefaultScreen(d);
    Visual *v = DefaultVisual(d, screen);
    Colormap cmap = DefaultColormap(d, screen);
    pix = XCreatePixmap(d, RootWindow(d, screen), WIDTH, HEIGHT, DefaultDepth(d, screen));
    draw = XftDrawCreate(d, pix, v, cmap);
    font = XftFontOpenName(d, screen, "sans:pixelsize=14");
    if (!draw || !font || !XftDrawPicture(draw) ||
        !XftColorAllocName(d, v, cmap, "black", &ink) ||
        !XftColorAllocName(d, v, cmap, "white", &paper))
        return 1;

    static const char line[] = "Window 5 - Select some sample text with the mouse.";
    static const FcChar32 mixed[] = {'A', 0xe9, 0x3a9, 0x20ac, 0x416, 'B', 0x301};
    static const FcChar32 missing[] = {'Z', 0x10ffff, 0x1f4d6, 'z'};
    enum { N = sizeof line - 1 };
    FcChar32 ordinary[N];
    for (int i = 0; i < N; ++i) ordinary[i] = line[i];
    check(ordinary, N, 8);
    check(mixed, sizeof mixed / sizeof *mixed, 16);
    check(missing, sizeof missing / sizeof *missing, 32);
    check(ordinary, N, 8);
    printf("Xft glyph pixels %08x, omega %u, missing %u\n", hash,
           XftCharIndex(d, font, 0x3a9), XftCharIndex(d, font, 0x10ffff));

    int64_t start = now();
    for (int i = 0; i < RUNS; ++i)
        XftDrawString32(draw, &ink, font, 4, 23, ordinary, N);
    XSync(d, False);
    printf("Xft %d glyphs %lld ns/run of client CPU\n", N,
           (long long)((now() - start) / RUNS));
    XftCharSpec spec[N];
    place(spec, ordinary, N);
    start = now();
    for (int i = 0; i < RUNS; ++i)
        XftDrawCharSpec(draw, &ink, font, spec, N);
    XSync(d, False);
    printf("Xft %d positioned glyphs %lld ns/run of client CPU\n", N,
           (long long)((now() - start) / RUNS));

    enum { split = sizeof "Window 5 - Select some " - 1 };
    shifted(ordinary, N, split, 13, 0);
    shifted(ordinary, N, split, 0, -3);
    puts("Xft shifted glyphs matched");
    XftFontClose(d, font);
    XftColorFree(d, v, cmap, &paper);
    XftColorFree(d, v, cmap, &ink);
    XftDrawDestroy(draw);
    XFreePixmap(d, pix);
    XCloseDisplay(d);
    return 0;
}
