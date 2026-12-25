// SPDX-License-Identifier: GPL-2.0-only
/* Check Xft's A8 mask assembly and solid OVER A8 mask onto RGB/BGR565,
 * including clipping, padding, partial opacity, repeated and changing pixels. */
#define _POSIX_C_SOURCE 200809L
#include <pixman.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

/* The mask and destination can start at different alignments, and
 * either row order can be reversed independently of the other. */
static int stems(int bgr, int flip_mask, int flip_dst)
{
    enum { STRIDE = 20, ROWS = 4, SIZE = STRIDE * ROWS };
    uint8_t coverage[SIZE] __attribute__((aligned(4)));
    uint16_t dst[SIZE] __attribute__((aligned(4)));
    pixman_image_t *src = solid(0xd1, 0x71, 0x1c, 255);
    pixman_image_t *m = pixman_image_create_bits(
        PIXMAN_a8, STRIDE, ROWS, (uint32_t *)(coverage + (flip_mask ? SIZE - STRIDE : 0)),
        flip_mask ? -STRIDE : STRIDE);
    pixman_image_t *d = pixman_image_create_bits(
        bgr ? PIXMAN_b5g6r5 : PIXMAN_r5g6b5, STRIDE, ROWS,
        (uint32_t *)(dst + (flip_dst ? SIZE - STRIDE : 0)), flip_dst ? -STRIDE * 2 : STRIDE * 2);
    for (int i = 0; i < SIZE; ++i)
        coverage[i] = i * 13;
    for (int mx = 0; mx < 4; ++mx) {
        for (int dx = 0; dx < 2; ++dx) {
            for (int w = 1; w <= STRIDE - 3; ++w) {
                for (int i = 0; i < SIZE; ++i)
                    dst[i] = i * 731;
                pixman_image_composite32(PIXMAN_OP_OVER, src, m, d, 0, 0,
                                         mx, 0, dx, 0, w, ROWS);
                for (int i = 0; i < SIZE; ++i) {
                    int x = i % STRIDE;
                    int row = flip_mask == flip_dst ? i / STRIDE : ROWS - 1 - i / STRIDE;
                    uint16_t expected = i * 731;
                    if (x >= dx && x < dx + w)
                        expected = reference(expected, coverage[row * STRIDE + x - dx + mx],
                                             bgr ? 0x1c : 0xd1, 0x71, bgr ? 0xd1 : 0x1c, 255);
                    if (dst[i] != expected) {
                        fprintf(stderr, "stem bgr=%d flip=%d,%d mx=%d dx=%d w=%d at %d "
                                "got %04x expected %04x\n", bgr, flip_mask, flip_dst, mx, dx,
                                w, i, dst[i], expected);
                        return 1;
                    }
                }
            }
        }
    }
    pixman_image_unref(src);
    pixman_image_unref(m);
    pixman_image_unref(d);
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

/* Render the same glyphs with separated, touching, overlapping,
 * clipped, and translated mask boxes. Use an independent saturating
 * mask and a single OVER for the reference, including at intersections. */
static int glyphs(void)
{
    enum { GW = 8, GH = 12, COUNT = 24, RUNS = 100 };
    uint8_t glyph[GW * GH] __attribute__((aligned(4)));
    pixman_glyph_t run[COUNT];
    pixman_glyph_cache_t *cache = pixman_glyph_cache_create();
    pixman_glyph_cache_freeze(cache);
    for (int i = 0; i < GW * GH; ++i)
        glyph[i] = i % 3 == 0 ? 0 : random_word();
    pixman_image_t *a = pixman_image_create_bits(PIXMAN_a8, GW, GH, (uint32_t *)glyph, GW);
    const void *key = pixman_glyph_cache_insert(cache, a, glyph, 2, 3, a);
    if (!key) return 1;
    for (int test = 0; test < 10 + 16; ++test) {
        /* Also cross color order, stride direction, split clipping and
         * pen opacity. The last 16 runs start outside the destination
         * and include partial glyphs along both axes. */
        int flags = test < 10 ? 0 : test - 10;
        int bgr = flags & 1, flip = flags & 2, split = flags & 4;
        unsigned alpha = flags & 8 ? 175 : 255;
        pixman_image_t *d = pixman_image_create_bits(bgr ? PIXMAN_b5g6r5 : PIXMAN_r5g6b5,
                              W, H, (uint32_t *)(pixels + (flip ? (H - 1) * W : 0)),
                              flip ? -W * 2 : W * 2);
        pixman_image_t *ink = solid(13, 103, 70, alpha);
        pixman_region32_t region;
        pixman_region32_init_rect(&region, 5, 2, split ? 63 : W - 14, H - 4);
        if (split)
            pixman_region32_union_rect(&region, &region, 97, 2, W - 106, H - 4);
        if (!d || !ink || !pixman_image_set_clip_region32(d, &region)) return 1;
        pixman_region32_fini(&region);
        int pitch = test == 0 ? 10 : test == 1 ? 8 : test == 2 ? 6 : 9;
        int mx = test >= 10 ? -6 : test == 3 ? 6 : test == 4 ? -2 : 0;
        int my = test >= 10 ? -3 : test == 5 ? 4 : 0;
        int dx = mx + (test == 6 ? 7 : 0), dy = my + (test == 7 ? -1 : 0);
        int w = test == 8 ? 125 : W, h = test == 9 ? 10 : H;
        for (int i = 0; i < N; ++i) {
            pixels[i] = want[i] = random_word();
            mask[i] = 0;
        }
        for (int i = 0; i < COUNT; ++i) {
            int left = (test >= 10 ? -5 : 2) + i * pitch;
            int top = test >= 10 ? i % 9 - 3 : 1 + i % 5;
            run[i] = (pixman_glyph_t){left + 2, top + 3, key};
            for (int y = 0; y < GH; ++y) {
                for (int x = 0; x < GW; ++x) {
                    int u = left + x - mx, v = top + y - my;
                    int col = dx + u, row = dy + v;
                    if (u < 0 || u >= w || v < 0 || v >= h ||
                        col < 5 || col >= W - 9 || row < 2 || row >= H - 2)
                        continue;
                    if (split && col >= 68 && col < 97)
                        continue;
                    int off = (flip ? H - 1 - row : row) * W + col;
                    int sum = mask[off] + glyph[y * GW + x];
                    mask[off] = sum > 255 ? 255 : sum;
                }
            }
        }
        pixman_composite_glyphs(PIXMAN_OP_OVER, ink, d, PIXMAN_a8, 0, 0,
                                mx, my, dx, dy, w, h, cache, COUNT, run);
        for (int i = 0; i < N; ++i) {
            uint16_t value = reference(want[i], mask[i], bgr ? 70 : 13, 103,
                                        bgr ? 13 : 70, alpha);
            if (pixels[i] != value) {
                fprintf(stderr, "glyph run %d at %d got %04x expected %04x\n",
                        test, i, pixels[i], value);
                return 1;
            }
        }
        if (test < 3) {
            int64_t start = ns();
            for (int i = 0; i < RUNS; ++i)
                pixman_composite_glyphs(PIXMAN_OP_OVER, ink, d, PIXMAN_a8, 0, 0,
                                        mx, my, dx, dy, w, h, cache, COUNT, run);
            printf("glyphs %d at pitch %d %lld us/run\n", COUNT, pitch,
                   (long long)((ns() - start) / RUNS / 1000));
        }
        pixman_image_unref(d);
        pixman_image_unref(ink);
    }
    pixman_glyph_cache_thaw(cache);
    pixman_glyph_cache_destroy(cache);
    pixman_image_unref(a);
    puts("Checked 26 glyph runs with clipping and offset masks");
    return 0;
}

/* A pair of kerned letters can share bounding-box columns without
 * sharing any coverage. Move alternate masks by a row to make the
 * same columns touch. True overlaps must saturate before blending. */
static int kerned(void)
{
    enum { GW = 8, GH = 10, COUNT = 24, RUNS = 100 };
    uint8_t bitmap[GW * GH] __attribute__((aligned(4)));
    pixman_glyph_t run[COUNT];
    pixman_glyph_cache_t *cache = pixman_glyph_cache_create();
    pixman_image_t *ink = solid(205, 98, 7, 255);
    pixman_image_t *d = pixman_image_create_bits(PIXMAN_r5g6b5, W, H, (uint32_t *)pixels, W * 2);
    pixman_image_t *a = pixman_image_create_bits(PIXMAN_a8, GW, GH, (uint32_t *)bitmap, GW);
    if (!cache || !ink || !d || !a) return 1;
    pixman_glyph_cache_freeze(cache);
    for (int y = 0; y < GH; ++y) {
        for (int x = 0; x < GW; ++x) {
            int blank = (x < 2 && (y & 1)) || (x >= GW - 2 && !(y & 1));
            bitmap[y * GW + x] = blank ? 0 : 129 + random_word() % 96;
        }
    }
    const void *id = pixman_glyph_cache_insert(cache, a, bitmap, 1, 3, a);
    if (!id) return 1;
    for (int test = 0; test < 10; ++test) {
        int pitch = GW - (test & 1) - 1;
        for (int i = 0; i < N; ++i) {
            pixels[i] = want[i] = random_word();
            mask[i] = 0;
        }
        for (int i = 0; i < COUNT; ++i) {
            int left = 5 + i * pitch;
            int top = 3;
            switch (test / 2) {
            case 1: top += i & 1; break;
            case 2: top += (i & 1) * 2; break;
            case 3: left -= i == 4 ? 8 : 0; break; /* out of order */
            case 4: left -= i == COUNT - 1 ? 2 : 0; break;
            }
            run[i] = (pixman_glyph_t){left + 1, top + 3, id};
            for (int y = 0; y < GH; ++y) {
                for (int x = 0; x < GW; ++x) {
                    int at = (top + y) * W + left + x;
                    int sum = mask[at] + bitmap[y * GW + x];
                    mask[at] = sum > 255 ? 255 : sum;
                }
            }
        }
        pixman_composite_glyphs(PIXMAN_OP_OVER, ink, d, PIXMAN_a8, 0, 0,
                                5, 3, 5, 3, 180, GH + 2, cache, COUNT, run);
        for (int i = 0; i < N; ++i) {
            uint16_t value = reference(want[i], mask[i], 205, 98, 7, 255);
            if (pixels[i] != value) {
                fprintf(stderr, "kerned run %d at %d got %04x expected %04x\n",
                        test, i, pixels[i], value);
                return 1;
            }
        }
        if (test < 4) {
            int64_t start = ns();
            for (int i = 0; i < RUNS; ++i)
                pixman_composite_glyphs(PIXMAN_OP_OVER, ink, d, PIXMAN_a8, 0, 0,
                                        5, 3, 5, 3, 180, GH + 2, cache, COUNT, run);
            printf("kerned %d at pitch %d, %s: %lld us/run\n", COUNT, pitch,
                   test < 2 ? "separate" : "touching", (long long)((ns() - start) / RUNS / 1000));
        }
    }
    pixman_glyph_cache_thaw(cache);
    pixman_glyph_cache_destroy(cache);
    pixman_image_unref(a);
    pixman_image_unref(ink);
    pixman_image_unref(d);
    puts("Checked 10 kerned runs with shared edges and overlapping ink");
    return 0;
}

/* Exercise short spans, blocks of 256 bytes and whole contiguous
 * rows. Shift the line alignment and check untouched padding and
 * outer rows as well as the pixels inside the fill. */
static int fills(int runs)
{
    enum { STRIDE = 149, ROWS = 6, WIDTH = 1024, HEIGHT = 768 };
    uint32_t buf[ROWS * STRIDE], color = 0x932bc746;
    for (int bpp = 16; bpp <= 32; bpp += 16) {
        for (int x = 0; x < 8; ++x) {
            for (int width = 1; width <= STRIDE * (32 / bpp) - x; ++width) {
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
        for (int i = 0; i < runs; ++i)
            pixman_fill(frame, stride, bpp, 0, 0, WIDTH, HEIGHT, color + i);
        int64_t elapsed = ns() - start;
        uint32_t expected = color + runs - 1;
        if (bpp == 16)
            expected = (expected & 0xffff) * 0x10001u;
        for (int j = 0; j < stride * HEIGHT; ++j) {
            if (frame[j] != expected) {
                fprintf(stderr, "full fill bpp=%d at %d got %08x expected %08x\n",
                        bpp, j, frame[j], expected);
                free(frame);
                return 1;
            }
        }
        printf("fill %d bpp %lld us\n", bpp, (long long)(elapsed / runs / 1000));
        free(frame);
    }
    return 0;
}

/* A descriptor may cross threads, including outliving the thread that
 * allocated it. Client callbacks and pixel storage still belong to each
 * individual image even when a later draw reuses its descriptor. */
static void destroyed(pixman_image_t *image, void *data)
{
    int *count = data;
    if (!pixman_image_get_data(image)) abort();
    ++*count;
}

static void *make_images(void *data)
{
    pixman_image_t *images[9];
    for (int round = 0; round < 8; ++round) {
        for (int i = 0; i < 9; ++i) {
            images[i] = pixman_image_create_bits(PIXMAN_a8r8g8b8, 1 + i, 2, NULL, 0);
            if (!images[i] || pixman_image_get_destroy_data(images[i])) abort();
            pixman_image_set_destroy_function(images[i], destroyed, data);
            *pixman_image_get_data(images[i]) = 0xff765432 + i;
        }
        if (round == 7) pixman_image_ref(images[3]);
        for (int i = 0; i < 9; ++i)
            if (!!pixman_image_unref(images[i]) != (round != 7 || i != 3)) abort();
    }
    return images[3];
}

static int lifetimes(void)
{
    for (int i = 0; i < 8; ++i) {
        pthread_t thread;
        int count = 0;
        void *result;
        if (pthread_create(&thread, NULL, make_images, &count) ||
            pthread_join(thread, &result)) return 1;
        pixman_image_t *image = result;
        if (count != 71 || pixman_image_get_width(image) != 4 ||
            *pixman_image_get_data(image) != 0xff765435 ||
            !pixman_image_unref(image) || count != 72) return 1;
    }
    puts("Checked 576 image lifetimes across threads");
    return 0;
}

/* X Composite copies redirected 32-bit windows to a 16-bit screen.
 * Exercise the SRC fast path and the masked iterator, both word
 * alignments, both stride directions, clipped edges and row padding. */
static uint16_t pack(uint32_t pixel, unsigned a)
{
    unsigned hi = mul((pixel >> 16) & 255, a);
    unsigned mid = mul((pixel >> 8) & 255, a);
    unsigned lo = mul(pixel & 255, a);
    return (hi >> 3 << 11) | (mid >> 2 << 5) | (lo >> 3);
}

static int windows(void)
{
    enum { STRIDE = 80, ROWS = 5, SIZE = STRIDE * ROWS };
    static uint32_t src[SIZE] __attribute__((aligned(16)));
    uint8_t alpha[SIZE] __attribute__((aligned(4)));
    static uint16_t dst[SIZE] __attribute__((aligned(16)));
    static const pixman_format_code_t fmt[] = {
        PIXMAN_a8r8g8b8, PIXMAN_x8r8g8b8, PIXMAN_a8b8g8r8, PIXMAN_x8b8g8r8
    };
    for (int i = 0; i < SIZE; ++i) {
        src[i] = random_word();
        alpha[i] = random_word();
    }
    pixman_image_t *m = pixman_image_create_bits(PIXMAN_a8, STRIDE, ROWS,
                                                  (uint32_t *)alpha, STRIDE);
    if (!m) return 1;
    for (int c = 0; c < 16; ++c) {
        int s = c & 1 ? -STRIDE : STRIDE;
        int d = c & 2 ? -STRIDE : STRIDE;
        uint32_t *in = src + (s > 0 ? 0 : SIZE - STRIDE);
        uint16_t *out = dst + (d > 0 ? 0 : SIZE - STRIDE);
        pixman_image_t *from = pixman_image_create_bits(fmt[c >> 2], STRIDE - 1,
                                                        ROWS, in, 4 * s);
        pixman_image_t *to = pixman_image_create_bits(c & 8 ? PIXMAN_b5g6r5 : PIXMAN_r5g6b5,
                                                      STRIDE - 1, ROWS, (uint32_t *)out, 2 * d);
        if (!from || !to) return 1;
        for (int w = 1; w <= STRIDE + 1; w++) {
            /* Every source and destination offset within a 16-byte
             * line, with clipped edges and both stride directions. */
            int sx = w + (c & 3) < STRIDE ? c & 3 : 0;
            int x0 = w % 8;
            int masked = w % 5 == 0;
            memset(dst, 0xa5, sizeof(dst));
            pixman_image_composite32(PIXMAN_OP_SRC, from, masked ? m : NULL, to, sx, 0,
                                     0, 0, x0, 1, w, ROWS - 2);
            for (int y = 0; y < ROWS; y++) {
                for (int x = 0; x < STRIDE; x++) {
                    uint16_t want = 0xa5a5;
                    if (y && y < ROWS - 1 && x >= x0 && x < x0 + w && x < STRIDE - 1) {
                        unsigned a = masked ? alpha[(y - 1) * STRIDE + x - x0] : 255;
                        want = pack(in[(y - 1) * s + sx + x - x0], a);
                    }
                    if (out[y * d + x] != want) {
                        fprintf(stderr, "SRC case %d w=%d at %d,%d got %04x expected %04x\n",
                                c, w, x, y, out[y * d + x], want);
                        return 1;
                    }
                }
            }
        }
        pixman_image_unref(from);
        pixman_image_unref(to);
    }
    pixman_image_unref(m);
    puts("Checked clipped RGB and BGR window copies and masked SRC");
    return 0;
}

static int window_bench(void)
{
    enum { SIDE = 400, SIZE = SIDE * SIDE, RUNS = 6 };
    /* Keep the timed rectangle on the aligned path on every libc. */
    void *source, *target;
    if (posix_memalign(&source, 16, SIZE * sizeof(uint32_t))) return 1;
    if (posix_memalign(&target, 16, SIZE * sizeof(uint16_t))) {
        free(source);
        return 1;
    }
    uint32_t *src = source;
    uint16_t *dst = target;
    for (int i = 0; i < SIZE; i++)
        src[i] = random_word();
    pixman_image_t *from = pixman_image_create_bits(PIXMAN_x8r8g8b8, SIDE, SIDE, src, SIDE * 4);
    pixman_image_t *to = pixman_image_create_bits(PIXMAN_r5g6b5, SIDE, SIDE, (uint32_t *)dst, SIDE * 2);
    if (!from || !to) return 1;
    pixman_image_composite32(PIXMAN_OP_SRC, from, NULL, to, 0, 0, 0, 0, 0, 0, SIDE, SIDE);
    int64_t start = ns();
    for (int i = 0; i < RUNS; ++i)
        pixman_image_composite32(PIXMAN_OP_SRC, from, NULL, to, 0, 0, 0, 0, 0, 0, SIDE, SIDE);
    int64_t elapsed = ns() - start;
    for (int i = 0; i < SIZE; i++) {
        if (dst[i] != pack(src[i], 255)) {
            fprintf(stderr, "SRC pixel %d got %04x expected %04x\n", i, dst[i], pack(src[i], 255));
            return 1;
        }
    }
    printf("SRC 400x400 XRGB8888 to RGB565 %lld us\n", (long long)(elapsed / RUNS / 1000));
    pixman_image_unref(from);
    pixman_image_unref(to);
    free(src);
    free(dst);
    return 0;
}

/* Check both step sizes against full rational arithmetic, including
 * products too large for a single word. Then exercise each boundary
 * of the A8 subpixel grid through the public rasterizer. */
static int edges(void)
{
    const int one = pixman_fixed_1;
    const int heights[] = {one - 1, one, one + 1, 400 * one};
    for (int bpp = 4; bpp <= 8; bpp *= 2) {
        int small = one / ((1 << (bpp / 2)) - 1);
        for (unsigned h = 0; h < sizeof(heights) / sizeof(*heights); h++) {
            int dy = heights[h];
            const int widths[] = {1, dy / 3, dy - 1, dy, dy + 1, 3 * dy - 1};
            for (unsigned i = 0; i < sizeof(widths) / sizeof(*widths); i++) {
                for (int sign = -1; sign <= 1; sign += 2) {
                    pixman_edge_t e;
                    int dx = widths[i];
                    pixman_edge_init(&e, bpp, 0, 0, 0, sign * dx, dy);
                    int64_t a = (int64_t)dx * small, b = a + dx;
                    if (e.stepx_small != sign * (a / dy) || e.dx_small != a % dy ||
                        e.stepx_big != sign * (b / dy) || e.dx_big != b % dy) {
                        fprintf(stderr, "Bad A%d steps at %d/%d\n", bpp, sign * dx, dy);
                        return 1;
                    }
                }
            }
        }
    }

    uint32_t row;
    pixman_image_t *img = pixman_image_create_bits(PIXMAN_a8, 4, 1, &row, 4);
    if (!img) return 1;
    int step = one / 17, first = (step + 1) / 2;
    int top = (one / 15 + 1) / 2;
    for (int i = 1; i <= 17; i++) {
        for (int j = -1; j <= 1; j++) {
            int frac = i * step - first + j;
            pixman_edge_t l, r;
            pixman_edge_init(&l, 8, top, frac, 0, frac, one);
            pixman_edge_init(&r, 8, top, 2 * one + frac, 0, 2 * one + frac, one);
            row = 0;
            pixman_rasterize_edges(img, &l, &r, top, top + 14 * (one / 15));
            int cover = 15 * ((frac + first) / step);
            const uint8_t *p = (const uint8_t *)&row;
            if (p[0] != 255 - cover || p[1] != 255 || p[2] != cover || p[3] != 0) {
                fprintf(stderr, "Bad A8 edge coverage at %d/65536\n", frac);
                pixman_image_unref(img);
                return 1;
            }
        }
    }
    pixman_image_unref(img);
    puts("Checked A4 and A8 edge steps and A8 coverage");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--edges"))
        return edges();
    /* The full scalar reference takes much longer than drawing the
     * glyphs in RTL simulation. Each subset has its own pixel checks. */
    if (argc == 2 && !strcmp(argv[1], "--kerned"))
        return kerned();
    if (argc == 2 && !strcmp(argv[1], "--glyphs"))
        return glyphs();
    if (argc == 2 && !strcmp(argv[1], "--fills"))
        return fills(6);
    if (argc == 2 && !strcmp(argv[1], "--windows"))
        return windows() || window_bench();
    if (argc != 1) {
        fprintf(stderr, "usage: %s [--glyphs|--kerned|--fills|--windows|--edges]\n", argv[0]);
        return 2;
    }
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
    for (int bgr = 0; bgr < 2; ++bgr)
        for (int mflip = 0; mflip < 2; ++mflip)
            for (int dflip = 0; dflip < 2; ++dflip)
                if (stems(bgr, mflip, dflip)) return 1;
    puts("Checked narrow glyphs in both formats and all four stride directions");
    return masks() || glyphs() || kerned() || fills(48) || lifetimes() ||
           windows() || window_bench() || edges();
}
