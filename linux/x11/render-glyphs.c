/* Exercise Xorg's Render glyph lookup, including collisions and deletions.
 * A glyph draws its value in binary. Missing IDs don't advance the pen. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrender.h>

enum { COUNT = 96, WIDTH = 8 * COUNT, RUNS = 64, SAMPLES = 7 };
static Display *d;
static Pixmap pix;
static Picture dst, src;
static XRenderPictFormat *a8;

static void add(GlyphSet set, Glyph id, unsigned value)
{
    XGlyphInfo info = {8, 1, 0, 0, 8, 0};
    char image[8];
    for (int i = 0; i < 8; i++)
        image[i] = (value >> i) & 1 ? (char)255 : 0;
    XRenderAddGlyphs(d, set, &id, &info, 1, image, sizeof image);
}

static void clear(void)
{
    XRenderColor black = {0, 0, 0, 65535};
    XRenderFillRectangle(d, PictOpSrc, dst, &black, 0, 0, WIDTH, 1);
}

static void check(const unsigned char *values, int count)
{
    XImage *im = XGetImage(d, pix, 0, 0, WIDTH, 1, AllPlanes, ZPixmap);
    if (!im) abort();
    for (int x = 0; x < WIDTH; x++) {
        int bit = x / 8 < count && ((values[x / 8] >> (x % 8)) & 1);
        if (!!XGetPixel(im, x, 0) != bit) {
            fprintf(stderr, "Render pixel mismatch at %d, expected %d\n", x, bit);
            exit(1);
        }
    }
    XDestroyImage(im);
}

static void draw8(GlyphSet set, const unsigned char *ids, int n)
{
    XRenderCompositeString8(d, PictOpOver, src, dst, a8, set, 0, 0, 0, 0,
                            (const char *)ids, n);
}

static int64_t now(clockid_t clock)
{
    struct timespec t;
    if (clock_gettime(clock, &t)) abort();
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

static int order(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv)
{
    clockid_t clock = CLOCK_MONOTONIC;
    char *end;
    long pid = argc == 2 ? strtol(argv[1], &end, 10) : 0;
    if (argc > 2 || (argc == 2 && (*end || pid < 1 || pid > INT32_MAX ||
                                  clock_getcpuclockid(pid, &clock)))) {
        fprintf(stderr, "usage: render-glyphs [Xorg-pid]\n");
        return 1;
    }
    if (!(d = XOpenDisplay(NULL))) return 1;
    int s = DefaultScreen(d);
    XRenderPictFormat *fmt = XRenderFindVisualFormat(d, DefaultVisual(d, s));
    a8 = XRenderFindStandardFormat(d, PictStandardA8);
    if (!fmt || !a8) return 1;
    pix = XCreatePixmap(d, RootWindow(d, s), WIDTH, 1, DefaultDepth(d, s));
    dst = XRenderCreatePicture(d, pix, fmt, 0, NULL);
    XRenderColor white = {65535, 65535, 65535, 65535};
    src = XRenderCreateSolidFill(d, &white);
    GlyphSet a = XRenderCreateGlyphSet(d, a8), b = XRenderCreateGlyphSet(d, a8);

    /* The initial table has 43 slots. Remove a home entry while a
     * different glyph still has to probe past it. */
    const unsigned char small[] = {1, 44, 87, 130, 173, 216, 0, 255};
    for (unsigned i = 0; i < sizeof small; i++)
        add(a, small[i], small[i] ^ 0x55);
    clear();
    draw8(a, small, sizeof small);
    check((unsigned char[]){84, 121, 2, 215, 248, 141, 85, 170}, 8);

    Glyph first = 1;
    XRenderFreeGlyphs(d, a, &first, 1);
    clear();
    draw8(a, (unsigned char[]){1, 44, 2, 87}, 4);
    check((unsigned char[]){121, 2}, 2);
    add(a, 1, 71);
    add(a, 44, 72);
    add(b, 44, 74);
    add(b, 1, 73);
    XGlyphElt8 elts[] = {{a, "\1,", 2, 0, 0}, {b, "\1,", 2, 0, 0}};
    clear();
    XRenderCompositeText8(d, PictOpOver, src, dst, a8, 0, 0, 0, 0, elts, 2);
    check((unsigned char[]){71, 72, 73, 74}, 4);
    add(a, 65535, 75);
    add(a, 0x10001, 76);
    clear();
    XRenderCompositeString16(d, PictOpOver, src, dst, a8, a, 0, 0, 0, 0,
                             (unsigned short[]){1, 65535, 44}, 3);
    XRenderCompositeString32(d, PictOpOver, src, dst, a8, a, 0, 0, 24, 0,
                             (unsigned int[]){0x10001, 65535, 1}, 3);
    check((unsigned char[]){71, 75, 72, 76, 75, 71}, 6);

    unsigned char ids[COUNT];
    for (int i = 0; i < COUNT; i++) {
        ids[i] = i + 32;
        add(a, ids[i], ids[i]);
    }
    clear();
    draw8(a, ids, COUNT);
    check(ids, COUNT);

    int64_t ns[SAMPLES];
    for (int i = 0; i < SAMPLES; i++) {
        int64_t start = now(clock);
        for (int j = 0; j < RUNS; j++) draw8(a, ids, COUNT);
        XSync(d, False);
        ns[i] = (now(clock) - start) / RUNS;
    }
    check(ids, COUNT);
    qsort(ns, SAMPLES, sizeof ns[0], order);
    printf("Render glyph lookup passed, %d glyphs %lld ns/run of %s\n",
           COUNT, (long long)ns[SAMPLES / 2], argc == 2 ? "Xorg CPU" : "wall time");
    XRenderFreeGlyphSet(d, b);
    XRenderFreeGlyphSet(d, a);
    XRenderFreePicture(d, src);
    XRenderFreePicture(d, dst);
    XFreePixmap(d, pix);
    XCloseDisplay(d);
    return 0;
}
