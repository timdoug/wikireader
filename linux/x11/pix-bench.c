// SPDX-License-Identifier: GPL-2.0-only
/* Check Xft's A8 mask assembly and solid OVER A8 mask onto RGB/BGR565,
 * including clipping, padding, partial opacity, repeated and changing pixels. */
#define _POSIX_C_SOURCE 200809L
#include <pixman.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { W = 264, H = 20, N = W * H };
static uint16_t pixels[N] __attribute__((aligned(4))), want[N];
static uint8_t mask[N] __attribute__((aligned(4)));
static uint32_t state = 42;

static unsigned random_word(void)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static unsigned mul(unsigned x, unsigned y)
{
    return (x * y + 127) / 255;
}

static uint16_t reference(uint16_t dst, unsigned m, unsigned r, unsigned g,
                          unsigned b, unsigned a)
{
    unsigned dr = dst >> 11, dg = (dst >> 5) & 63, db = dst & 31;
    unsigned inv = 255 - mul(a, m);
    dr = mul(r, m) + mul(dr * 8 + (dr >> 2), inv);
    dg = mul(g, m) + mul(dg * 4 + (dg >> 4), inv);
    db = mul(b, m) + mul(db * 8 + (db >> 2), inv);
    return (dr >> 3 << 11) | (dg >> 2 << 5) | (db >> 3);
}

static pixman_image_t *solid(unsigned r, unsigned g, unsigned b, unsigned a)
{
    pixman_color_t c = {r * 257, g * 257, b * 257, a * 257};
    return pixman_image_create_solid_fill(&c);
}

static int check(pixman_image_t *dst, pixman_image_t *m, int bgr)
{
    for (unsigned run = 0; run != 120; ++run) {
        unsigned a = run % 4 == 0 ? 255 : run % 4 == 1 ? 0 : random_word() % 256;
        unsigned r = random_word() % (a + 1), g = random_word() % (a + 1);
        unsigned b = random_word() % (a + 1);
        pixman_image_t *src = solid(r, g, b, a);
        unsigned flat = random_word();
        for (int i = 0; i < N; ++i) {
            int mixed = run / 4 % 3;
            int vary = mixed == 1 || (mixed == 2 && i / W > 3);
            pixels[i] = want[i] = vary ? random_word() : flat;
            mask[i] = i % W;
        }
        int x = run % 7, y = run % 3, w = run % 2 ? (int)(1 + random_word() % 256) : 256;
        int h = 1 + random_word() % (H - y);
        int mx = run % 2 ? run % 8 : 0;
        pixman_box32_t clip = {x + (int)(run % 5), 1, W - 2, H - 1};
        pixman_region32_t region;
        pixman_region32_init_rects(&region, &clip, 1);
        pixman_image_set_clip_region32(dst, &region);
        pixman_region32_fini(&region);
        for (int pass = 0; pass < 3; ++pass) {
            pixman_image_composite32(PIXMAN_OP_OVER, src, m, dst, 0, 0, mx, 0, x, y, w, h);
            for (int i = 0; i < N; ++i) {
                int dx = i % W, dy = i / W;
                if (dx >= clip.x1 && dx < clip.x2 && dy >= clip.y1 && dy < clip.y2 &&
                    dx >= x && dx < x + w && dy >= y && dy < y + h) {
                    unsigned coverage = mask[(dy - y) * W + dx - x + mx];
                    want[i] = reference(want[i], coverage, bgr ? b : r, g, bgr ? r : b, a);
                }
                if (pixels[i] != want[i]) {
                    fprintf(stderr, "bgr=%d run=%u pass=%d (%d,%d) got %04x expected %04x\n",
                            bgr, run, pass, dx, dy, pixels[i], want[i]);
                    return 1;
                }
            }
        }
        pixman_image_unref(src);
    }
    pixman_image_set_clip_region32(dst, NULL);
    return 0;
}

static int64_t ns(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t)) abort();
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void bench(pixman_image_t *dst, pixman_image_t *m, int varying)
{
    enum { RUNS = 180 };
    pixman_image_t *src = solid(0x23, 0x56, 0x78, 255);
    uint16_t canvas[N] __attribute__((aligned(4)));
    for (int i = 0; i < N; ++i) {
        unsigned n = random_word();
        mask[i] = n % 10 < 6 ? 0 : n % 10 == 6 ? 255 : n >> 24;
        canvas[i] = varying ? n : 0xfff7;
    }
    int64_t start = ns();
    for (int i = 0; i < RUNS; ++i) {
        __builtin_memcpy(pixels, canvas, sizeof(pixels));
        pixman_image_composite32(PIXMAN_OP_OVER, src, m, dst, 0, 0, 0, 0, 0, 0, W, H);
    }
    int64_t duration = ns() - start;
    uint32_t hash = 2166136261u;
    for (int i = 0; i < N; ++i)
        hash = (hash ^ pixels[i]) * 16777619;
    printf("%s %lld ns/pixel hash=%08x\n", varying ? "varying" : "flat",
           (long long)(duration / (W * H * RUNS)), hash);
    pixman_image_unref(src);
}

/* Small glyphs start at arbitrary byte offsets. Check both alignment
 * edges, short rows and an upside-down destination, including its guards. */
static int masks(void)
{
    enum { STRIDE = 48, ROWS = 6, SIZE = STRIDE * ROWS, RUNS = 4000 };
    uint8_t src[SIZE] __attribute__((aligned(4))), dst[SIZE] __attribute__((aligned(4)));
    uint8_t ref[SIZE];
    pixman_image_t *s = pixman_image_create_bits(PIXMAN_a8, STRIDE, ROWS,
                                                  (uint32_t *)src, STRIDE);
    for (int flip = 0; flip < 2; ++flip) {
        int first = flip ? (ROWS - 1) * STRIDE : 0;
        int step = flip ? -STRIDE : STRIDE;
        pixman_image_t *d = pixman_image_create_bits(PIXMAN_a8, STRIDE, ROWS,
                                                      (uint32_t *)(dst + first), step);
        for (int sx = 0; sx < 4; ++sx) {
            for (int dx = 0; dx < 4; ++dx) {
                for (int w = 1; w <= STRIDE - 4; ++w) {
                    for (int i = 0; i < SIZE; ++i) {
                        src[i] = i % 5 ? random_word() : 0;
                        dst[i] = ref[i] = random_word();
                    }
                    pixman_image_composite32(PIXMAN_OP_ADD, s, NULL, d, sx, 0, 0, 0,
                                             dx, 1, w, ROWS - 2);
                    for (int y = 0; y < ROWS - 2; ++y) {
                        for (int x = 0; x < w; ++x) {
                            int off = first + (y + 1) * step + dx + x;
                            int sum = ref[off] + src[y * STRIDE + sx + x];
                            ref[off] = sum < 255 ? sum : 255;
                        }
                    }
                    for (int i = 0; i < SIZE; ++i) {
                        if (dst[i] != ref[i]) {
                            fprintf(stderr, "mask stride=%d sx=%d dx=%d w=%d at %d got %d expected %d\n",
                                    step, sx, dx, w, i, dst[i], ref[i]);
                            return 1;
                        }
                    }
                }
            }
        }
        if (!flip) {
            for (int w = 8; w <= 32; w *= 4) {
                int64_t start = ns();
                for (int i = 0; i < RUNS; ++i) {
                    __builtin_memset(dst, 0, sizeof(dst));
                    pixman_image_composite32(PIXMAN_OP_ADD, s, NULL, d, 0, 0, 0, 0,
                                             i % 4, 0, w, ROWS);
                }
                int64_t elapsed = ns() - start;
                printf("add A8 %dx%d %lld ns/mask\n", w, ROWS, (long long)(elapsed / RUNS));
            }
        }
        pixman_image_unref(d);
    }
    pixman_image_unref(s);
    printf("Checked %u mask bytes\n", 2 * 4 * 4 * (STRIDE - 4) * SIZE);
    return 0;
}

/* Check both sides of the short-fill threshold, all initial byte
 * alignments permitted by each format and a stride with shifting
 * line alignment. Also check the untouched padding and outer rows. */
static int fills(void)
{
    enum { STRIDE = 117, ROWS = 6, WIDTH = 1024, HEIGHT = 768, RUNS = 48 };
    uint32_t buf[ROWS * STRIDE], color = 0x932bc746;
    for (int bpp = 16; bpp <= 32; bpp += 16) {
        for (int x = 0; x < 8; ++x) {
            for (int width = 1; width <= 109; ++width) {
                for (int j = 0; j < ROWS * STRIDE; ++j)
                    buf[j] = 0xfeedface;
                if (!pixman_fill(buf, STRIDE, bpp, x, 1, width, ROWS - 2, color))
                    return 1;
                for (int j = 0; j < ROWS * STRIDE; ++j) {
                    int row = j / STRIDE, col = (j % STRIDE) * (32 / bpp);
                    uint32_t expected = 0xfeedface;
                    if (row > 0 && row < ROWS - 1) {
                        if (x <= col && col < x + width)
                            expected = bpp == 32 ? color : (expected & 0xffff0000) | (color & 0xffff);
                        if (bpp == 16 && x <= col + 1 && col + 1 < x + width)
                            expected = (expected & 0xffff) | (color << 16);
                    }
                    if (buf[j] != expected) {
                        fprintf(stderr, "fill bpp=%d x=%d width=%d at %d got %08x expected %08x\n",
                                bpp, x, width, j, buf[j], expected);
                        return 1;
                    }
                }
            }
        }
        uint32_t *frame = calloc(WIDTH * HEIGHT, bpp / 8);
        if (!frame) return 1;
        int stride = WIDTH * bpp / 32;
        pixman_fill(frame, stride, bpp, 0, 0, WIDTH, HEIGHT, color);
        int64_t start = ns();
        for (int i = 0; i < RUNS; ++i)
            pixman_fill(frame, stride, bpp, 0, 0, WIDTH, HEIGHT, color + i);
        int64_t elapsed = ns() - start;
        printf("fill %d bpp %lld us\n", bpp, (long long)(elapsed / RUNS / 1000));
        free(frame);
    }
    return 0;
}

int main(void)
{
    pixman_image_t *m = pixman_image_create_bits(PIXMAN_a8, W, H, (uint32_t *)mask, W);
    for (int bgr = 1; bgr >= 0; --bgr) {
        pixman_image_t *dst = pixman_image_create_bits(bgr ? PIXMAN_b5g6r5 : PIXMAN_r5g6b5,
                                                      W, H, (uint32_t *)pixels, 2 * W);
        if (check(dst, m, bgr)) return 1;
        if (!bgr) {
            printf("Checked %u pixels\n", 120 * N * 3 * 2);
            bench(dst, m, 0);
            bench(dst, m, 1);
        }
        pixman_image_unref(dst);
    }
    pixman_image_unref(m);
    return masks() || fills();
}
