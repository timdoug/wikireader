// SPDX-License-Identifier: GPL-2.0-only
/* Check the KV260 keymap and local Xlib input method without moving focus
 * or sending input to the user's windows. Run with DISPLAY and LANG set. */
#define _POSIX_C_SOURCE 200809L
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static long long usec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static int check(Display *d, Window w, XIC ic, const char *keys, const char *want)
{
    XEvent ev = { .xkey = { .type = KeyPress, .display = d, .window = w,
                           .root = DefaultRootWindow(d), .same_screen = True } };
    char result[32] = {0};
    int len = 0;
    for (const char *p = keys; *p; p++) {
        /* @ denotes Shift+Menu. The rest are plain US keys. */
        ev.xkey.state = *p == '@' ? ShiftMask : 0;
        ev.xkey.keycode = XKeysymToKeycode(d, *p == '@' ? XK_Menu : *p);
        if (!ev.xkey.keycode || !XSendEvent(d, w, False, KeyPressMask, &ev))
            return 1;
    }
    XSync(d, False);
    while (XPending(d)) {
        XNextEvent(d, &ev);
        if (XFilterEvent(&ev, None) || ev.type != KeyPress)
            continue;
        Status status;
        int n = Xutf8LookupString(ic, &ev.xkey, result + len,
                                  sizeof result - len - 1, NULL, &status);
        if (n < 0 || status == XBufferOverflow)
            return 1;
        len += n;
    }
    result[len] = 0;
    if (strcmp(result, want)) {
        fprintf(stderr, "Keys %s gave '%s', expected '%s'\n", keys, result, want);
        return 1;
    }
    return 0;
}

int main(void)
{
    if (!setlocale(LC_CTYPE, "") || !XSupportsLocale() || !XSetLocaleModifiers(""))
        return 1;
    Display *d = XOpenDisplay(NULL);
    if (!d)
        return 1;
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
    XSelectInput(d, w, KeyPressMask);
    long long start = usec();
    XIM im = XOpenIM(d, NULL, NULL, NULL);
    if (!im) {
        fprintf(stderr, "XOpenIM failed\n");
        return 1;
    }
    printf("XOpenIM %s in %lld us\n", XLocaleOfIM(im), usec() - start);
    XIC ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                       XNClientWindow, w, XNFocusWindow, w, NULL);
    if (!ic)
        return 1;
    XSetICFocus(ic);
    int failed = check(d, w, ic, "abc", "abc");
    failed |= check(d, w, ic, "@'e", "é");
    failed |= check(d, w, ic, "@oc", "©");
    failed |= check(d, w, ic, "@---x", "—x");
    XDestroyIC(ic);
    XCloseIM(im);
    XDestroyWindow(d, w);
    XCloseDisplay(d);
    if (!failed)
        puts("Compose input passed");
    return failed;
}
