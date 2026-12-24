// SPDX-License-Identifier: GPL-2.0-only
/* Check the displayed pixels after reusing Mesa's shared back buffer.
 * Run with startx as the only client so the window stays unobscured. */
#define _POSIX_C_SOURCE 200809L
#define GLX_GLXEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xutil.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

enum { W = 137, H = 103, X0 = 7, Y0 = 15, DX = 98, DY = 63 };

static void clear(GLfloat r, GLfloat g, GLfloat b)
{
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

/* Two planes with opposite depth slopes cross between the center
 * pixels. A third pass repeats the second plane at exactly equal Z. */
static int triangles(void)
{
    enum { WIDTH = 128, HEIGHT = 64 };
    static GLubyte color[HEIGHT][WIDTH][4];
    static GLushort depth[HEIGHT][WIDTH];
    glViewport(0, 0, WIDTH, HEIGHT);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glShadeModel(GL_FLAT);
    glBegin(GL_TRIANGLES);
    for (int i = 0; i < 3; i++) {
        int z = i ? 1 : -1;
        glColor3ub(i == 0 ? 255 : 0, i == 1 ? 255 : 0, i == 2 ? 255 : 0);
        glVertex3i(-1, -1, z);
        glVertex3i(1, -1, -z);
        glVertex3i(1, 1, -z);
        glVertex3i(-1, -1, z);
        glVertex3i(1, 1, -z);
        glVertex3i(-1, 1, z);
    }
    glEnd();
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, color);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, depth);
    glDisable(GL_DEPTH_TEST);
    glViewport(0, 0, W, H);
    if (glGetError() != GL_NO_ERROR)
        return 1;
    for (int y = 0; y < HEIGHT; y++)
        for (int x = 0; x < WIDTH; x++) {
            int right = x >= WIDTH / 2;
            int dist = right ? WIDTH - x - 1 : x;
            int want = (2 * dist + 1) * 65535 / (2 * WIDTH);
            GLubyte *p = color[y][x];
            if (p[right] != 255 || p[!right] || p[2] ||
                depth[y][x] < want - 1 || depth[y][x] > want + 1) {
                fprintf(stderr, "GLX triangle at %d,%d got %u,%u,%u depth %u expected %d\n",
                        x, y, p[0], p[1], p[2], depth[y][x], want);
                return 1;
            }
        }
    return 0;
}

/* Exercise all byte values, row padding, an unaligned destination and
 * a real transfer operation that must still go through the pixel pipeline. */
static int readback(void)
{
    enum { ROW = W + 6, SIZE = (H + 3) * (ROW * 4 + 8) };
    static GLubyte colors[H][W][4], got[SIZE], want[SIZE];

    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            colors[y][x][0] = x + y * W;
            colors[y][x][1] = 3 * x - 5 * y;
            colors[y][x][2] = y + x * H;
            colors[y][x][3] = 255;
        }
    glRasterPos2i(-1, -1);
    glDrawPixels(W, H, GL_RGBA, GL_UNSIGNED_BYTE, colors);
    glReadBuffer(GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 8);
    glPixelStorei(GL_PACK_ROW_LENGTH, ROW);
    glPixelStorei(GL_PACK_SKIP_ROWS, 1);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 3);
    glFinish();
    if (glGetError() != GL_NO_ERROR)
        return 1;
    for (int test = 0; test < 3; test++) {
        int bytes = test == 0 ? 3 : 4;
        int stride = (ROW * bytes + 7) & ~7;
        GLenum format = bytes == 3 ? GL_RGB : GL_RGBA;
        struct timespec start, end;
        if (test == 2)
            glPixelTransferf(GL_GREEN_SCALE, 0);
        memset(got, 0xa5, sizeof got);
        memset(want, 0xa5, sizeof want);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                GLubyte *p = want + 1 + (y + 1) * stride + (x + 3) * bytes;
                memcpy(p, colors[y][x], bytes);
                if (test == 2)
                    p[1] = 0;
            }
        if (clock_gettime(CLOCK_MONOTONIC, &start))
            return 1;
        glReadPixels(0, 0, W, H, format, GL_UNSIGNED_BYTE, got + 1);
        if (clock_gettime(CLOCK_MONOTONIC, &end) || glGetError() != GL_NO_ERROR)
            return 1;
        for (int i = 0; i < SIZE; i++)
            if (got[i] != want[i]) {
                fprintf(stderr, "glReadPixels test %d byte %d got %u expected %u\n",
                        test, i, got[i], want[i]);
                return 1;
            }
        int64_t ns = (end.tv_sec - start.tv_sec) * 1000000000LL + end.tv_nsec - start.tv_nsec;
        printf("GLX read %dx%d %s%s %lld us\n", W, H, bytes == 3 ? "RGB" : "RGBA",
               test == 2 ? " scaled" : "", (long long)(ns / 1000));
    }
    return 0;
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 1;
    int screen = DefaultScreen(d);
    int attrs[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8,
                    GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, GLX_DEPTH_SIZE, 16, None };
    XVisualInfo *vi = glXChooseVisual(d, screen, attrs);
    if (!vi)
        return 1;
    Window root = RootWindow(d, screen);
    Colormap cm = XCreateColormap(d, root, vi->visual, AllocNone);
    XSetWindowAttributes swa = { .colormap = cm, .border_pixel = 0,
                                 .override_redirect = True };
    Window win = XCreateWindow(d, root, 80, 90, W, H, 0, vi->depth,
                               InputOutput, vi->visual,
                               CWColormap | CWBorderPixel | CWOverrideRedirect, &swa);
    XMapRaised(d, win);
    XSync(d, False);
    GLXContext ctx = glXCreateContext(d, vi, NULL, True);
    if (!ctx || !glXMakeCurrent(d, win, ctx))
        return 1;
    glDrawBuffer(GL_BACK);
    glDisable(GL_DITHER);
    clear(1, 0, 0);
    glXSwapBuffers(d, win);
    clear(0, 1, 0);
    glXCopySubBufferMESA(d, win, X0, Y0, DX, DY);
    /* The previous two requests must be done reading this storage. */
    clear(0, 0, 1);
    glFinish();
    if (glGetError() != GL_NO_ERROR)
        return 1;
    XImage *im = XGetImage(d, win, 0, 0, W, H, AllPlanes, ZPixmap);
    if (!im)
        return 1;
    unsigned long rgb = vi->red_mask | vi->green_mask | vi->blue_mask;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            int bottom = H - 1 - y;
            int inside = x >= X0 && x < X0 + DX && bottom >= Y0 && bottom < Y0 + DY;
            unsigned long want = inside ? vi->green_mask : vi->red_mask;
            unsigned long got = XGetPixel(im, x, y) & rgb;
            if (got != want) {
                fprintf(stderr, "glx-shm at %d,%d got %lx expected %lx\n", x, y, got, want);
                return 1;
            }
        }
    }
    XDestroyImage(im);
    if (triangles())
        return 1;
    puts("GLX DEPTH PASS");
    if (readback())
        return 1;
    puts("GLX READ PASS");
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, win);
    XFreeColormap(d, cm);
    XFree(vi);
    XCloseDisplay(d);
    puts("GLX COPY PASS");
    return 0;
}
