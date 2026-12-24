// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the KV260 Fluxbox title bar through XTEST or virtio. Counts frame window
 * ConfigureNotify events, which may outnumber actual scanout updates. */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>

static volatile sig_atomic_t interrupted;

static void interrupt(int sig)
{
    (void)sig;
    interrupted = 1;
}

static int64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static void until(int64_t us)
{
    struct timespec t = { us / 1000000, us % 1000000 * 1000 };
    int r;
    while ((r = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL)) == EINTR)
        if (interrupted)
            return;
    if (r)
        interrupted = 1;
}

static Window test_window(Display *d, Window root)
{
    XSizeHints hints = { .flags = USPosition | USSize, .x = 50, .y = 100,
                         .width = 768, .height = 480 };
    Window w = XCreateSimpleWindow(d, root, hints.x, hints.y, hints.width,
                                   hints.height, 0, 0, 0x249f);
    XStoreName(d, w, "C33 drag test");
    XSetWMNormalHints(d, w, &hints);
    XMapRaised(d, w);
    XSync(d, False);
    until(now() + 400000);
    return w;
}

/* Restrict --dillo to a focused browser. Find the outer Fluxbox frame,
 * including when the focus belongs to a child of the application. */
static Window frame_of(Display *d, Window root, Window *client, int dillo)
{
    int revert;
    Window w;
    if (dillo)
        XGetInputFocus(d, &w, &revert);
    else
        w = *client = test_window(d, root);
    while (w != None && w != PointerRoot && w != root) {
        Window parent, r, *children;
        unsigned count;
        if (!XQueryTree(d, w, &r, &parent, &children, &count))
            break;
        if (children)
            XFree(children);
        if (parent == root)
            return *client && *client != w ? w : None;
        if (dillo) {
            XClassHint hint = {0};
            if (XGetClassHint(d, w, &hint)) {
                if (hint.res_class && !strcmp(hint.res_class, "Dillo"))
                    *client = w;
                if (hint.res_class) XFree(hint.res_class);
                if (hint.res_name) XFree(hint.res_name);
            }
        }
        w = parent;
    }
    return None;
}

struct trace {
    int x, updates;
    int64_t started, released, late, last, gap;
    int mouse, motions, dx;
    int64_t pressed;
    struct {
        int64_t at;
        int x;
    } position[128];
};

/* Observe the same reports as libinput without grabbing the device. Use
 * kernel event times even when the guest didn't schedule us promptly. */
static int mouse_open(void)
{
    for (int i = 0; i < 32; ++i) {
        char path[64], name[128] = {0};
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        int clock = CLOCK_MONOTONIC;
        if (fd < FD_SETSIZE && ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 &&
            !strcmp(name, "C33 virtio mouse") && !ioctl(fd, EVIOCSCLOCKID, &clock))
            return fd;
        close(fd);
    }
    return -1;
}

static void mouse_events(struct trace *t)
{
    struct input_event events[32];
    ssize_t n;
    while ((n = read(t->mouse, events, sizeof(events))) > 0) {
        for (size_t i = 0; i < (size_t)n / sizeof(events[0]); ++i) {
            struct input_event *e = &events[i];
            int64_t us = e->input_event_sec * 1000000LL + e->input_event_usec;
            if (e->type == EV_KEY && e->code == BTN_LEFT) {
                if (e->value) t->pressed = us;
                else t->released = us;
            } else if (e->type == EV_REL && e->code == REL_X) {
                /* One small initial motion starts the title-bar grab. */
                if (!t->motions) t->started = us + 100000;
                t->motions++;
                t->dx += e->value;
            } else if (e->type == EV_SYN && e->code == SYN_DROPPED) {
                fputs("Dropped mouse events\n", stderr);
                interrupted = 1;
            }
        }
    }
    if (!n || (errno != EAGAIN && errno != EINTR))
        interrupted = 1;
}

static void drain(Display *d, Window frame, struct trace *t)
{
    XEvent e;
    while (XCheckWindowEvent(d, frame, StructureNotifyMask, &e)) {
        if (e.type != ConfigureNotify || e.xconfigure.x == t->x)
            continue;
        int64_t at = now();
        t->x = e.xconfigure.x;
        /* The initial grab can reposition the frame during the
         * 100 ms pause before the timed sequence. Track its location
         * without including that pause in the first update gap. */
        if (!t->started || at < t->started)
            continue;
        int64_t prev = t->updates ? t->last : t->started;
        if (at - prev > t->gap)
            t->gap = at - prev;
        if (t->updates < 128) {
            t->position[t->updates].at = at;
            t->position[t->updates].x = e.xconfigure.x;
        }
        t->last = at;
        t->updates++;
    }
}

/* Receive position changes between injections. Xlib may already have
 * buffered an event, so drain its queue before waiting on the socket.
 * Keep the original absolute input deadlines even when events arrive. */
static void collect(Display *d, Window frame, struct trace *t, int64_t deadline)
{
    int fd = ConnectionNumber(d);
    while (!interrupted) {
        if (t->mouse >= 0)
            mouse_events(t);
        drain(d, frame, t);
        int64_t us = deadline - now();
        if (us <= 0)
            break;
        struct timespec timeout = { us / 1000000, us % 1000000 * 1000 };
        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(fd, &readfds);
        if (t->mouse >= 0)
            FD_SET(t->mouse, &readfds);
        int high = fd > t->mouse ? fd : t->mouse;
        if (pselect(high + 1, &readfds, NULL, NULL, &timeout, NULL) < 0 && errno != EINTR) {
            perror("pselect");
            interrupted = 1;
        }
    }
}

static void xtest_drag(Display *d, Window frame, struct trace *t, int hz, int trace,
                       int px, int py, int step, int goal)
{
    int screen = DefaultScreen(d);
    XTestFakeButtonEvent(d, 1, True, 0);
    XFlush(d);
    until(now() + 70000);
    XTestFakeMotionEvent(d, screen, px + 3, py, 0);
    XSync(d, False);
    until(now() + 100000);
    XSync(d, True);
    t->started = now();
    for (int i = 1; i <= 100 && !interrupted; i++) {
        int64_t target = t->started + 1000000LL * i / hz;
        if (trace) {
            collect(d, frame, t, target);
            int64_t delay = now() - target;
            if (delay > t->late)
                t->late = delay;
        } else {
            until(target);
        }
        if (interrupted)
            break;
        int k = i % 40;
        XTestFakeMotionEvent(d, screen, px + 3 + (k <= 20 ? k : 40 - k) * step, py, 0);
        XFlush(d);
        if (!trace)
            drain(d, frame, t);
    }
    t->released = now();
    XTestFakeButtonEvent(d, 1, False, 0);
    if (trace)
        XFlush(d);
    else
        XSync(d, False);
    do {
        drain(d, frame, t);
        if (abs(t->x - goal) <= 5 && now() - t->last >= 50000)
            break;
        if (trace)
            collect(d, frame, t, now() + 50000);
        else
            until(now() + 5000);
    } while (!interrupted && now() - t->released < 2500000);
}

static int virtio_drag(Display *d, Window frame, struct trace *t, int hz, int px, int step,
                        int *goal)
{
    t->mouse = mouse_open();
    if (t->mouse < 0) {
        fputs("Need access to the C33 virtio mouse\n", stderr);
        return 2;
    }
    XSync(d, True);
    printf("VIRTIO DRAG %d %d\n", hz, step);
    fflush(stdout);
    int origin = t->x;
    int64_t limit = now() + 7000000;
    while (!interrupted && now() < limit) {
        collect(d, frame, t, now() + 50000);
        if (!t->released || !t->updates || now() - t->released < 250000 ||
            now() - t->last < 150000)
            continue;
        Window root, child;
        int x, y, u, v;
        unsigned mask;
        if (!XQueryPointer(d, DefaultRootWindow(d), &root, &child, &x, &y, &u, &v, &mask))
            break;
        drain(d, frame, t);
        /* Check the accelerated pointer distance. Libinput can turn the
         * same number of relative units into different pixel counts. */
        *goal = origin + x - px;
        if (!(mask & Button1Mask) && (x - px) * step > 0 && abs(t->x - *goal) <= 5) {
            printf("Virtio mouse %d motions, raw dx=%d, pointer dx=%d\n",
                   t->motions, t->dx, x - px);
            if (t->pressed && t->started > t->pressed && t->released > t->started &&
                t->motions == 101 && t->dx == 3 + 20 * step) {
                close(t->mouse);
                return 0;
            }
            break;
        }
        if (now() - t->released > 2500000)
            break;
    }
    close(t->mouse);
    fprintf(stderr, "Invalid mouse replay, %d motions, dx=%d, %d moves, x=%d (goal %d)\n",
            t->motions, t->dx, t->updates, t->x, *goal);
    return 2;
}

static int run(Display *d, int hz, int dillo, int trace, int virtio)
{
    if (trace && ConnectionNumber(d) >= FD_SETSIZE)
        return 2;
    int screen = DefaultScreen(d);
    Window root = RootWindow(d, screen), r, child, client = None;
    int oldx, oldy, x, y, u, v;
    unsigned mask, buttons = Button1Mask | Button2Mask | Button3Mask |
                             Button4Mask | Button5Mask;
    if (!XQueryPointer(d, root, &r, &child, &oldx, &oldy, &u, &v, &mask) ||
        (mask & buttons))
        return 2;
    Window frame = frame_of(d, root, &client, dillo);
    XWindowAttributes a;
    if (!frame || !XGetWindowAttributes(d, frame, &a) ||
        a.map_state != IsViewable || a.width < 400 ||
        !XTranslateCoordinates(d, client, frame, 0, 0, &u, &v, &child) || v < 16) {
        fputs("Need a managed window with the KV260 title bar. "
              "For --dillo, focus the browser first.\n", stderr);
        return 2;
    }
    int px = a.x + a.width / 2, py = a.y + 10;
    int step = px > DisplayWidth(d, screen) / 2 ? -7 : 7;
    int goal = a.x + 20 * step;
    XSelectInput(d, frame, StructureNotifyMask);
    XTestGrabControl(d, True); /* Fluxbox grabs the server for outline drags. */
    XTestFakeMotionEvent(d, screen, px, py, 0);
    XSync(d, False);
    until(now() + 150000);
    if (!XQueryPointer(d, root, &r, &child, &x, &y, &u, &v, &mask) ||
        x != px || y != py || child != frame || (mask & buttons) || interrupted) {
        fputs("Title bar isn't under the pointer or a button is down\n", stderr);
        return 2;
    }
    struct trace t = { .x = a.x, .mouse = -1 };
    int status = 0;
    if (virtio)
        status = virtio_drag(d, frame, &t, hz, px, step, &goal);
    else
        xtest_drag(d, frame, &t, hz, trace, px, py, step, goal);
    if (!XGetWindowAttributes(d, frame, &a)) status = 2;
    XTestFakeMotionEvent(d, screen, oldx, oldy, 0);
    XTestGrabControl(d, False);
    if (status) return status;
    if (trace) {
        int64_t last = t.started;
        for (int i = 0; i < t.updates && i < 128; ++i) {
            int64_t at = t.position[i].at;
            printf("position %d x=%d at=%lld us gap=%lld us\n", i + 1,
                   t.position[i].x, (long long)(at - t.started), (long long)(at - last));
            last = at;
        }
        if (!virtio) printf("Maximum input lateness %lld us\n", (long long)t.late);
    }
    printf("%dx%d %d Hz, input %lld us, %d position updates, longest gap %lld us, "
           "last update %+lld us from release, x=%d (goal %d)\n",
           a.width, a.height, hz, (long long)(t.released - t.started), t.updates,
           (long long)t.gap, (long long)(t.last - t.released), a.x, goal);
    /* Allow the three-pixel grab and the frame border. */
    return interrupted || !t.updates || abs(a.x - goal) > 5;
}

int main(int argc, char **argv)
{
    int dillo = 0, trace = 0, virtio = 0;
    for (int i = 2; i < argc; ++i) {
        dillo |= !strcmp(argv[i], "--dillo");
        trace |= !strcmp(argv[i], "--trace");
        virtio |= !strcmp(argv[i], "--virtio");
    }
    if (argc != 2 + dillo + trace + virtio || (strcmp(argv[1], "60") && strcmp(argv[1], "125"))) {
        fprintf(stderr, "usage: %s 60|125 [--dillo] [--trace] [--virtio]\n", argv[0]);
        return 2;
    }
    Display *d = XOpenDisplay(NULL);
    int base, error, major, minor;
    if (!d || !XTestQueryExtension(d, &base, &error, &major, &minor)) {
        fputs("Need an X display with XTEST\n", stderr);
        return 2;
    }
    signal(SIGINT, interrupt);
    signal(SIGTERM, interrupt);
    int status = run(d, atoi(argv[1]), dillo, trace || virtio, virtio);
    XCloseDisplay(d);
    return status;
}
