// Check FLTK Xft advances against the full layout path, then time word widths.
#define FL_INTERNALS 1  // expose the selected XftFont for the reference
#include <FL/Fl.H>
#include <FL/fl_draw.H>
#include <FL/fl_utf8.h>
#include <FL/x.H>
#include <X11/Xft/Xft.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned checks;

static void check(const char *text, int len)
{
    static wchar_t buf[8193];
    static FcChar32 glyphs[8192];
    int n = fl_utf8towc(text, len, buf, 8193);
    if (n < 0 || n > 8192)
        abort();
    for (int i = 0; i < n; ++i)
        glyphs[i] = buf[i];
    XGlyphInfo extents = {};
    XftTextExtents32(fl_display, (XftFont *)fl_xftfont, glyphs, n, &extents);
    double w = fl_width(text, len);
    if (w != extents.xOff) {
        fprintf(stderr, "font=%d size=%d check=%u len=%d got=%g expected=%d\n",
                fl_font(), fl_size(), checks, len, w, extents.xOff);
        exit(1);
    }
    ++checks;
}

static long long nanoseconds()
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        abort();
    return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int main()
{
    fl_open_display();
    char text[8192];
    for (unsigned round = 0; round < 2; ++round) {
        for (int idx = 0; idx < 12; ++idx) {
            for (int size = 9; size <= 25; size += 8) {
                fl_font(round ? 11 - idx : idx, size);
                if (!fl_xftfont)
                    return 1;
                check("", 0);
                for (int c = 32; c <= 126; ++c) {
                    memset(text, c, 31);
                    check(text, 1);
                    check(text, 31);
                }
                for (int i = 0; i < 8192; ++i)
                    text[i] = 32 + (i * 37 + size) % 95;
                for (int n = 1; n <= 128; ++n)
                    check(text + n, n);
                check(text, sizeof(text));  // xOff wraps to a signed short
                check("A\0B", 3);
                check(" \tX\n", 4);
                check("Cafe\xcc\x81", 6);
                check("word \xe7\x95\x8c!", 9);
            }
        }
    }
    fl_font(FL_HELVETICA, 14);
    const int count = 100000;
    unsigned sum = 0;
    long long start = nanoseconds();
    for (int i = 0; i < count; ++i)
        sum += (unsigned)fl_width(text + (i & 1023), 1 + (i & 15));
    long long elapsed = nanoseconds() - start;
    printf("%u widths match Xft, %lld ns/word, checksum=%u\n",
           checks, elapsed / count, sum);
}
