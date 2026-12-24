// SPDX-License-Identifier: GPL-2.0-only
/* Time a local Dillo page on the running C33 desktop. XDamage tells
 * us when drawing reached Xorg. Also measure the browser's own CPU
 * time, including layout below the visible part of the page. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/XTest.h>
#include <X11/keysym.h>

extern char **environ;
static Display *d;
static Window client;
static Damage damage;
static int base;
static pid_t browser;
static clockid_t cpu, xcpu;
static int64_t xstart;
static Atom pid_atom;
static Window root;
static int orig_x, orig_y, moved;
static int discussion, during_load, scroll, typing, gallery;
static volatile sig_atomic_t interrupted;

static void interrupt(int sig)
{
    (void)sig;
    interrupted = 1;
}

static void finish(void)
{
    /* Close the damage subscription while the drawable still exists. */
    if (moved)
        XWarpPointer(d, None, root, 0, 0, 0, 0, orig_x, orig_y);
    XCloseDisplay(d);
    if (browser > 0) {
        kill(browser, SIGTERM);
        while (waitpid(browser, NULL, 0) < 0 && errno == EINTR) {}
    }
}

static int64_t micros(clockid_t clock)
{
    struct timespec t;
    if (clock_gettime(clock, &t)) {
        perror("clock_gettime");
        exit(1);
    }
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static int64_t now(void)
{
    return micros(CLOCK_MONOTONIC);
}

/* FLTK sets _NET_WM_PID on each window. Only drive our own Dillo. */
static int owned(Window w)
{
    unsigned long count, left;
    Atom type;
    int bits;
    unsigned char *value = NULL;
    int match = XGetWindowProperty(d, w, pid_atom, 0, 1, False, XA_CARDINAL,
                                   &type, &bits, &count, &left, &value) == Success &&
                type == XA_CARDINAL && bits == 32 && count == 1 &&
                *(unsigned long *)value == (unsigned long)browser;
    if (value) XFree(value);
    return match;
}

static Window find_client(void)
{
    int revert;
    Window w;
    XGetInputFocus(d, &w, &revert);
    while (w != None && w != PointerRoot && w != DefaultRootWindow(d)) {
        XClassHint hint = {0};
        if (XGetClassHint(d, w, &hint)) {
            int match = hint.res_class && !strcmp(hint.res_class, "Dillo");
            if (hint.res_class) XFree(hint.res_class);
            if (hint.res_name) XFree(hint.res_name);
            if (match && (!browser || owned(w))) return w;
        }
        Window root, parent, *children;
        unsigned count;
        if (!XQueryTree(d, w, &root, &parent, &children, &count))
            break;
        if (children) XFree(children);
        w = parent;
    }
    return None;
}

/* Read the toolbar while typing and the page below it otherwise. */
static uint32_t pixels(int toolbar)
{
    XWindowAttributes a;
    if (!XGetWindowAttributes(d, client, &a) || a.width < 320 || a.height < 240)
        exit(2);
    /* Keep readback between timed events short in the long scroll run. */
    int height = toolbar ? 96 : scroll ? 44 : a.height - 150;
    XImage *im = XGetImage(d, client, 6, toolbar ? 0 : 110, a.width - 36, height,
                           AllPlanes, ZPixmap);
    if (!im || im->bits_per_pixel != 16) exit(2);
    uint32_t hash = 2166136261u;
    unsigned changes = 0, gradient = 0, samples = 0;
    for (int y = 0; y < im->height; ++y) {
        const uint16_t *p = (uint16_t *)(im->data + im->bytes_per_line * y);
        for (int x = 0; x < im->width; ++x) {
            hash = (hash ^ p[x]) * 16777619;
            changes += x && p[x] != p[x - 1];
        }
        /* In the gallery PNG red + blue is 252 before dithering.
         * Check enough points to reject pages of image placeholders. */
        if (gallery && !(y & 7)) {
            for (int x = 0; x < im->width; x += 8) {
                unsigned sum = (p[x] >> 11) + (p[x] & 31);
                gradient += sum >= 29 && sum <= 34;
                samples++;
            }
        }
    }
    XDestroyImage(im);
    if (gallery && gradient * 4 < samples) {
        fprintf(stderr, "Missing gallery images (%u/%u samples)\n", gradient, samples);
        exit(2);
    }
    if (changes < (scroll || toolbar ? 40 : 1000)) {
        fprintf(stderr, "Missing browser content (%u transitions)\n", changes);
        exit(2);
    }
    return hash;
}

/* The discussion fixture has a blue heading and a green footer. Look
 * for a strip of the expected RGB565 color clear of the text. Allow the
 * low bit of each channel to vary with rounding and dithering. */
static int marker(int footer)
{
    XWindowAttributes a;
    if (!XGetWindowAttributes(d, client, &a) || a.width < 420 || a.height < 240)
        return 0;
    XImage *im = XGetImage(d, client, a.width * 2 / 3, footer ? a.height - 130 : 55,
                           1, 130, AllPlanes, ZPixmap);
    if (!im || im->bits_per_pixel != 16) exit(2);
    int run = 0;
    unsigned color = footer ? 0x2c4c : 0x5c5c;
    for (int y = 0; y < im->height; y++) {
        run = ((XGetPixel(im, 0, y) ^ color) & 0xf7de) ? 0 : run + 1;
        if (run >= 9) break;
    }
    XDestroyImage(im);
    return run >= 9;
}

static void send_key(KeyCode code)
{
    if (!code) exit(2);
    XTestFakeKeyEvent(d, code, True, 0);
    XTestFakeKeyEvent(d, code, False, 0);
}

static uint32_t measure(const char *op, int64_t start, int64_t before)
{
    struct pollfd fd = { .fd = ConnectionNumber(d), .events = POLLIN };
    int64_t last = 0, work = before, active = start, banner = 0;
    int64_t key = 0, scrolled = 0;
    int quiet = before ? (scroll || typing ? 13000 : 170000) : 450000;
    int resizing = !strncmp(op, "resize-", 7);
    int64_t xwork = xstart;
    for (;;) {
        if (interrupted) exit(1);
        while (XPending(d)) {
            XEvent event;
            XNextEvent(d, &event);
            if (event.type == base + XDamageNotify) {
                /* NonEmpty reports the first mark in a batch. Round-trip
                 * after clearing it, so subsequent drawing either finishes
                 * before the timestamp or causes another notification. */
                XDamageSubtract(d, damage, None, None);
                XSync(d, False);
                last = now();
                if (discussion && !before && !banner && marker(0)) {
                    banner = now();
                    if (during_load) {
                        poll(NULL, 0, 100);
                        if (interrupted || find_client() != client) exit(2);
                        KeyCode code = XKeysymToKeycode(d, XK_Page_Down);
                        key = now();
                        send_key(code);
                        XFlush(d);
                    }
                } else if (key && !scrolled && !marker(0)) {
                    scrolled = now();
                }
            }
        }
        int64_t t = now(), used = micros(cpu);
        if (used - work > 5000) {
            work = used;
            active = t;
        }
        /* Resizing damages the window before Dillo presents its new
         * layout. Xorg can still be drawing the offscreen pixmap long
         * after the browser has finished queuing its requests. */
        if (resizing) {
            int64_t xused = micros(xcpu);
            if (xused - xwork > 5000) {
                xwork = xused;
                active = t;
            }
        }
        if (last && t - active > quiet && t - last > quiet)
            break;
        if (t - start > 75000000 || (before && t - start > 4000000)) {
            fprintf(stderr, "%s didn't settle\n", op);
            exit(3);
        }
        poll(&fd, 1, before ? (scroll || typing ? 2 : 10) : 40);
    }
    int64_t elapsed = micros(cpu) - before;
    int64_t server = micros(xcpu) - xstart;
    uint32_t hash = pixels(typing && before);
    if (discussion && !before) {
        if (!banner) {
            fprintf(stderr, "Missing discussion header\n");
            exit(2);
        }
        printf("first-content=%lld us\n", (long long)(banner - start));
        if (during_load) {
            if (!scrolled) {
                fprintf(stderr, "Page Down didn't move the header\n");
                exit(2);
            }
            printf("early-page-down=%lld us\n", (long long)(scrolled - key));
        }
    }
    printf("%s paint=%lld us cpu=%lld us xorg=%lld us pixels=%08x\n", op,
           (long long)(last - start), (long long)elapsed, (long long)server, hash);
    fflush(stdout);
    return hash;
}

static uint32_t action(KeySym sym, unsigned button, const char *op)
{
    if (interrupted || find_client() != client) {
        fprintf(stderr, "Test browser lost focus or test was interrupted\n");
        exit(1);
    }
    KeyCode code = button ? 0 : XKeysymToKeycode(d, sym);
    XDamageSubtract(d, damage, None, None);
    XSync(d, True);
    xstart = micros(xcpu);
    int64_t before = micros(cpu), start = now();
    if (button) {
        XTestFakeButtonEvent(d, button, True, 0);
        XTestFakeButtonEvent(d, button, False, 0);
    } else {
        send_key(code);
    }
    XFlush(d);
    return measure(op, start, before);
}

/* Edit the location field without submitting it. Check both field states
 * and ensure the page stays put during these small repaints. */
static int type_location(uint32_t page)
{
    KeyCode ctrl = XKeysymToKeycode(d, XK_Control_L);
    KeyCode l = XKeysymToKeycode(d, XK_l);
    if (!ctrl || !l || interrupted || find_client() != client) return 2;
    XTestFakeKeyEvent(d, ctrl, True, 0);
    send_key(l);
    XTestFakeKeyEvent(d, ctrl, False, 0);
    XSync(d, False);
    poll(NULL, 0, 150);
    uint32_t short_text = action(XK_n, 0, "replace");
    uint32_t long_text = 0;
    for (int i = 0; i < 32; ++i) {
        uint32_t typed = action(XK_x, 0, "type");
        if (typed == short_text || (i && typed != long_text) ||
            action(XK_BackSpace, 0, "erase") != short_text) {
            fprintf(stderr, "Editing the location field changed unexpected pixels\n");
            return 2;
        }
        long_text = typed;
    }
    if (pixels(0) != page) {
        fprintf(stderr, "Editing the location field changed page pixels\n");
        return 2;
    }
    return 0;
}

/* Alternate narrow and wide windows. Give each width distinct action
 * names so a comparison across builds can check every viewport. */
static int reflow(void)
{
    static const int widths[] = {400, 703, 581, 858};
    for (unsigned i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i) {
        int width = widths[i];
        char name[48];
        XWindowAttributes a;
        if (interrupted || find_client() != client) return 2;
        XDamageSubtract(d, damage, None, None);
        XSync(d, True);
        xstart = micros(xcpu);
        int64_t before = micros(cpu), start = now();
        XResizeWindow(d, client, width, 548);
        XFlush(d);
        snprintf(name, sizeof(name), "resize-%d", width);
        uint32_t first = measure(name, start, before);
        if (!XGetWindowAttributes(d, client, &a) || a.width != width || a.height != 548) {
            fprintf(stderr, "Dillo didn't resize to %d x 548\n", width);
            return 2;
        }
        uint32_t last = first;
        for (int n = 0; n < 3; ++n) {
            snprintf(name, sizeof(name), "down-%d-%d", width, n);
            uint32_t down = action(XK_Page_Down, 0, name);
            if (last == down) {
                fprintf(stderr, "Page Down didn't change the view at width %d\n", width);
                return 2;
            }
            last = down;
        }
        snprintf(name, sizeof(name), "home-%d", width);
        if (action(XK_Home, 0, name) != first) {
            fprintf(stderr, "Home didn't restore the page at width %d\n", width);
            return 2;
        }
    }
    return 0;
}

/* Start after the last damage and the same quiet period as a normal load.
 * Don't keep a damage subscription open during the moves. */
static int drag_window(char *program, uint32_t first)
{
    XDamageDestroy(d, damage);
    XSync(d, False);
    char *args[] = { program, "60", "--dillo", "--trace", NULL };
    for (int i = 0; i < 2; ++i) {
        if (interrupted || find_client() != client) return 2;
        pid_t child;
        int err = posix_spawn(&child, program, NULL, NULL, args, environ);
        if (err) {
            fprintf(stderr, "%s: %s\n", program, strerror(err));
            return 1;
        }
        int status;
        while (waitpid(child, &status, 0) < 0) {
            if (errno != EINTR) return 1;
            if (interrupted) kill(child, SIGTERM);
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status)) return 2;
        args[1] = "125";
    }
    if (interrupted || find_client() != client || pixels(0) != first) {
        fprintf(stderr, "Dragging didn't preserve the Dillo viewport\n");
        return 2;
    }
    puts("Dillo drag viewport matched");
    return 0;
}

int main(int argc, char **argv)
{
    int err, event, major, minor;
    char *end;
    gallery = argc == 5 && !strcmp(argv[4], "--gallery");
    int resize = gallery || (argc == 5 && !strcmp(argv[4], "--reflow"));
    scroll = argc == 5 && !strcmp(argv[4], "--scroll");
    typing = argc == 5 && !strcmp(argv[4], "--typing");
    during_load = argc == 5 && !strcmp(argv[4], "--during-load");
    int drag = argc == 6 && !strcmp(argv[4], "--drag");
    discussion = during_load || drag || (argc == 5 && !strcmp(argv[4], "--discussion"));
    if ((argc != 4 && !discussion && !resize && !scroll && !typing) ||
        strncmp(argv[2], "file:///", 8)) {
        fprintf(stderr, "usage: browser-bench /path/to/dillo file:///absolute/page.html Xorg-pid "
                        "[--discussion|--during-load|--reflow|--gallery|--scroll|--typing|--drag /path/to/drag-bench]\n");
        return 1;
    }
    errno = 0;
    long pid = strtol(argv[3], &end, 10);
    if (errno || *end || pid < 1 || pid > INT32_MAX || clock_getcpuclockid(pid, &xcpu)) {
        fprintf(stderr, "Invalid Xorg pid (%s)\n", argv[3]);
        return 1;
    }
    d = XOpenDisplay(NULL);
    if (!d || !XDamageQueryExtension(d, &base, &err) ||
        !XTestQueryExtension(d, &event, &err, &major, &minor) || find_client()) {
        fprintf(stderr, "Start the KV260 desktop and close any focused browser first\n");
        return 1;
    }
    signal(SIGINT, interrupt);
    signal(SIGTERM, interrupt);
    pid_atom = XInternAtom(d, "_NET_WM_PID", False);
    root = DefaultRootWindow(d);
    Window child;
    int x, y;
    unsigned int mask;
    moved = XQueryPointer(d, root, &root, &child, &orig_x, &orig_y, &x, &y, &mask);
    atexit(finish);
    XTestFakeMotionEvent(d, DefaultScreen(d), 15, 15, 0);
    XSync(d, False);
    xstart = micros(xcpu);
    int64_t start = now();
    char *args[] = { "dillo", argv[2], NULL };
    posix_spawn_file_actions_t files;
    if (posix_spawn_file_actions_init(&files) ||
        posix_spawn_file_actions_adddup2(&files, STDERR_FILENO, STDOUT_FILENO))
        return 1;
    pid_t child_pid;
    err = posix_spawn(&child_pid, argv[1], &files, NULL, args, environ);
    posix_spawn_file_actions_destroy(&files);
    if (err) {
        fprintf(stderr, "%s: %s\n", argv[1], strerror(err));
        return 1;
    }
    browser = child_pid;
    if (clock_getcpuclockid(browser, &cpu)) return 1;
    while (!(client = find_client())) {
        if (interrupted || now() - start > 15000000) {
            fprintf(stderr, "Dillo didn't open\n");
            return 1;
        }
        poll(NULL, 0, 40);
    }
    damage = XDamageCreate(d, client, XDamageReportNonEmpty);
    XFlush(d);
    uint32_t first = measure("load", start, 0), second = 0;
    if (drag) return drag_window(argv[5], first);
    if (typing) return type_location(first);
    XWarpPointer(d, None, client, 0, 0, 0, 0, 10, 200);
    XSync(d, False);
    poll(NULL, 0, 100);
    if (resize) return reflow();
    if (during_load) {
        second = first;
        first = action(XK_Home, 0, "home");
    }
    for (int i = 0; i < (scroll ? 70 : 3); i++) {
        uint32_t down = action(XK_Page_Down, 0, "page-down");
        if (down == first || ((i || during_load) && second != down) ||
            action(XK_Home, 0, "home") != first) {
            fprintf(stderr, "Scrolling didn't restore the same page\n");
            return 2;
        }
        second = down;
    }
    for (int i = 0; i < (scroll ? 24 : 3); i++) {
        uint32_t down = action(0, 5, "wheel-down");
        if (down == first || (i && second != down) || action(0, 4, "wheel-up") != first) {
            fprintf(stderr, "Mouse wheel didn't restore the same page\n");
            return 2;
        }
        second = down;
    }
    if (discussion && (action(XK_End, 0, "end") == first || !marker(1) ||
                       action(XK_Home, 0, "home") != first)) {
        fprintf(stderr, "Missing discussion footer or incorrect return to top\n");
        return 2;
    }
    return 0;
}
