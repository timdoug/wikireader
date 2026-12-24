// SPDX-License-Identifier: GPL-2.0-only
/* Check the displayed pixels after reusing Mesa's shared back buffer.
 * Run with startx as the only client so the window stays unobscured. */
#define GLX_GLXEXT_PROTOTYPES
#include <GL/gl.h>
#include <GL/glx.h>
#include <X11/Xutil.h>
#include <stdio.h>

enum { W = 137, H = 103, X0 = 7, Y0 = 15, DX = 98, DY = 63 };

static void clear(GLfloat r, GLfloat g, GLfloat b)
{
    glClearColor(r, g, b, 1);
    glClear(GL_COLOR_BUFFER_BIT);
}

int main(void)
{
    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 1;
    int screen = DefaultScreen(d);
    int attrs[] = { GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8,
                    GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None };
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
    glXMakeCurrent(d, None, NULL);
    glXDestroyContext(d, ctx);
    XDestroyWindow(d, win);
    XFreeColormap(d, cm);
    XFree(vi);
    XCloseDisplay(d);
    puts("GLX COPY PASS");
    return 0;
}
