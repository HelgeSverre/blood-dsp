/*
 * xdnd_send — a minimal XDND (version 5) drag source for tests.
 *
 * Plays the source side of a file drop against a window, so the drop path of a Blood DSP editor can
 * be checked under Xvfb without a file manager or a mouse.
 *
 *   xdnd_send [--name TITLE | --id XID] [--descend] [--at X,Y] [--timeout-ms N] FILE_OR_URI...
 *
 *   --name TITLE   target top-level by window title (WM_NAME / _NET_WM_NAME)
 *   --id XID       target top-level by window id (decimal or 0x hex)
 *   --descend      pick the deepest XdndAware window under the point, as Qt sources do; the default
 *                  looks at the top-level only and follows XdndProxy, as GTK sources do
 *   --at X,Y       drop point relative to the target top-level (default: its centre)
 *   FILE_OR_URI    a path (made absolute and percent-encoded) or, when it starts with "file:" or "#",
 *                  a text/uri-list line sent as written
 *
 * Exit code: 0 the target took the drop, 2 it refused the position, 3 it reported failure in
 * XdndFinished, 4 timeout, 1 usage or setup error.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror xdnd_send.c -o xdnd_send $(pkg-config --cflags --libs x11)
 */

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700 /* realpath, clock_gettime, nanosleep */
#endif

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static Display *dpy;
static Atom a_aware, a_proxy, a_enter, a_position, a_status, a_leave, a_drop, a_finished;
static Atom a_selection, a_action_copy, a_uri_list, a_net_name, a_utf8;

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
}

static int quiet_error(Display *d, XErrorEvent *e) {
    (void)d;
    (void)e;
    return 0;
}

static bool get_window_prop(Window w, Atom prop, Atom want, unsigned long *out) {
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0ul, left = 0ul;
    unsigned char *data = NULL;
    bool ok = false;
    if (XGetWindowProperty(dpy, w, prop, 0l, 1l, False, want, &type, &fmt, &n, &left, &data) == Success
        && type == want && fmt == 32 && n >= 1ul && data) {
        *out = *(unsigned long *)data;
        ok = true;
    }
    if (data) XFree(data);
    return ok;
}

static bool title_matches(Window w, const char *title) {
    bool hit = false;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0ul, left = 0ul;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, a_net_name, 0l, 1024l, False, a_utf8, &type, &fmt, &n, &left, &data) == Success
        && data && n == strlen(title) && memcmp(data, title, n) == 0) {
        hit = true;
    }
    if (data) XFree(data);
    if (hit) return true;
    char *name = NULL;
    if (XFetchName(dpy, w, &name) && name) {
        hit = strcmp(name, title) == 0;
        XFree(name);
    }
    return hit;
}

static Window find_by_title(Window w, const char *title, int depth) {
    if (title_matches(w, title)) return w;
    if (depth >= 4) return 0;
    Window root = 0, parent = 0, *kids = NULL;
    unsigned int n = 0u;
    Window found = 0;
    if (XQueryTree(dpy, w, &root, &parent, &kids, &n)) {
        for (unsigned int i = 0u; i < n && !found; ++i) found = find_by_title(kids[i], title, depth + 1);
        if (kids) XFree(kids);
    }
    return found;
}

/* Deepest viewable descendant of `w` that contains root point (rx, ry) and has XdndAware. */
static Window deepest_aware(Window w, int rx, int ry) {
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, w, &wa) || wa.map_state != IsViewable) return 0;
    int wx = 0, wy = 0;
    Window child = 0;
    if (!XTranslateCoordinates(dpy, DefaultRootWindow(dpy), w, rx, ry, &wx, &wy, &child)) return 0;
    if (wx < 0 || wy < 0 || wx >= wa.width || wy >= wa.height) return 0;
    Window root = 0, parent = 0, *kids = NULL;
    unsigned int n = 0u;
    Window found = 0;
    if (XQueryTree(dpy, w, &root, &parent, &kids, &n)) {
        for (unsigned int i = n; i > 0u && !found; --i) found = deepest_aware(kids[i - 1u], rx, ry);
        if (kids) XFree(kids);
    }
    if (found) return found;
    unsigned long ver = 0ul;
    return get_window_prop(w, a_aware, XA_ATOM, &ver) ? w : 0;
}

static void append_uri(char *buf, size_t cap, size_t *len, const char *arg) {
    static const char hex[] = "0123456789ABCDEF";
    char line[PATH_MAX * 3 + 16];
    size_t o = 0u;
    if (strncmp(arg, "file:", 5) == 0 || arg[0] == '#') {
        snprintf(line, sizeof(line), "%s", arg);
        o = strlen(line);
    } else {
        char abs_path[PATH_MAX];
        if (!realpath(arg, abs_path)) snprintf(abs_path, sizeof(abs_path), "%s", arg);
        memcpy(line, "file://", 7u);
        o = 7u;
        for (const unsigned char *p = (const unsigned char *)abs_path; *p && o + 4u < sizeof(line); ++p) {
            bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9')
                         || *p == '/' || *p == '-' || *p == '_' || *p == '.' || *p == '~';
            if (plain) {
                line[o++] = (char)*p;
            } else {
                line[o++] = '%';
                line[o++] = hex[*p >> 4];
                line[o++] = hex[*p & 15u];
            }
        }
        line[o] = '\0';
    }
    if (*len + o + 3u < cap) {
        memcpy(buf + *len, line, o);
        *len += o;
        buf[(*len)++] = '\r';
        buf[(*len)++] = '\n';
        buf[*len] = '\0';
    }
}

static void send_msg(Window to, Window target, Window src, Atom type, long l1, long l2, long l3, long l4) {
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.display = dpy;
    ev.xclient.window = target; /* the id the target knows itself by; `to` may be its proxy */
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)src;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = l3;
    ev.xclient.data.l[4] = l4;
    XSendEvent(dpy, to, False, NoEventMask, &ev);
    XFlush(dpy);
}

int main(int argc, char **argv) {
    const char *title = NULL;
    unsigned long xid = 0ul;
    bool descend = false;
    bool have_at = false;
    int at_x = 0, at_y = 0;
    uint64_t timeout_ms = 5000ull;
    static char uris[65536];
    size_t uris_len = 0u;

    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "xdnd_send: cannot open display\n");
        return 1;
    }
    XSetErrorHandler(quiet_error);

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) title = argv[++i];
        else if (strcmp(argv[i], "--id") == 0 && i + 1 < argc) xid = strtoul(argv[++i], NULL, 0);
        else if (strcmp(argv[i], "--descend") == 0) descend = true;
        else if (strcmp(argv[i], "--at") == 0 && i + 1 < argc) have_at = sscanf(argv[++i], "%d,%d", &at_x, &at_y) == 2;
        else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) timeout_ms = strtoull(argv[++i], NULL, 10);
        else append_uri(uris, sizeof(uris), &uris_len, argv[i]);
    }
    if (uris_len == 0u || (!title && xid == 0ul)) {
        fprintf(stderr, "usage: xdnd_send [--name TITLE | --id XID] [--descend] [--at X,Y] [--timeout-ms N] FILE_OR_URI...\n");
        return 1;
    }

    a_aware       = XInternAtom(dpy, "XdndAware", False);
    a_proxy       = XInternAtom(dpy, "XdndProxy", False);
    a_enter       = XInternAtom(dpy, "XdndEnter", False);
    a_position    = XInternAtom(dpy, "XdndPosition", False);
    a_status      = XInternAtom(dpy, "XdndStatus", False);
    a_leave       = XInternAtom(dpy, "XdndLeave", False);
    a_drop        = XInternAtom(dpy, "XdndDrop", False);
    a_finished    = XInternAtom(dpy, "XdndFinished", False);
    a_selection   = XInternAtom(dpy, "XdndSelection", False);
    a_action_copy = XInternAtom(dpy, "XdndActionCopy", False);
    a_uri_list    = XInternAtom(dpy, "text/uri-list", False);
    a_net_name    = XInternAtom(dpy, "_NET_WM_NAME", False);
    a_utf8        = XInternAtom(dpy, "UTF8_STRING", False);

    Window root = DefaultRootWindow(dpy);
    Window top = xid ? (Window)xid : find_by_title(root, title, 0);
    if (!top) {
        fprintf(stderr, "xdnd_send: no window titled \"%s\"\n", title);
        return 1;
    }
    XWindowAttributes wa;
    if (!XGetWindowAttributes(dpy, top, &wa)) {
        fprintf(stderr, "xdnd_send: window 0x%lx is gone\n", (unsigned long)top);
        return 1;
    }
    if (!have_at) {
        at_x = wa.width / 2;
        at_y = wa.height / 2;
    }
    int rx = 0, ry = 0;
    Window ignored = 0;
    XTranslateCoordinates(dpy, top, root, at_x, at_y, &rx, &ry, &ignored);

    /* `target` is the id put in the messages, `dest` the window they are sent to. */
    Window target = 0, dest = 0;
    unsigned long ver = 0ul;
    if (descend) {
        target = deepest_aware(top, rx, ry);
        dest = target;
    } else if (get_window_prop(top, a_aware, XA_ATOM, &ver)) {
        target = top;
        dest = top;
        unsigned long proxy = 0ul, back = 0ul;
        if (get_window_prop(top, a_proxy, XA_WINDOW, &proxy) && proxy != 0ul
            && get_window_prop((Window)proxy, a_proxy, XA_WINDOW, &back) && back == proxy) {
            dest = (Window)proxy;
        }
    }
    if (!target) {
        fprintf(stderr, "xdnd_send: no XdndAware window (%s lookup) on 0x%lx\n",
                descend ? "descending" : "top-level", (unsigned long)top);
        return 1;
    }
    if (!get_window_prop(target, a_aware, XA_ATOM, &ver)) ver = 0ul;
    fprintf(stderr, "xdnd_send: top=0x%lx target=0x%lx dest=0x%lx version=%lu point=%d,%d\n",
            (unsigned long)top, (unsigned long)target, (unsigned long)dest, ver, rx, ry);

    Window src = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
    XSetSelectionOwner(dpy, a_selection, src, CurrentTime);
    if (XGetSelectionOwner(dpy, a_selection) != src) {
        fprintf(stderr, "xdnd_send: could not own XdndSelection\n");
        return 1;
    }

    long version = (ver < 5ul) ? (long)ver : 5l;
    send_msg(dest, target, src, a_enter, version << 24, (long)a_uri_list, 0l, 0l);
    send_msg(dest, target, src, a_position, 0l, ((long)rx << 16) | (long)(ry & 0xFFFF), CurrentTime, (long)a_action_copy);

    uint64_t deadline = now_ms() + timeout_ms;
    bool got_status = false, accepted = false, dropped = false, served = false;
    for (;;) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && ev.xclient.message_type == a_status && !dropped) {
                got_status = true;
                accepted = (ev.xclient.data.l[1] & 1l) != 0l;
                if (!accepted) {
                    send_msg(dest, target, src, a_leave, 0l, 0l, 0l, 0l);
                    printf("refused\n");
                    return 2;
                }
                send_msg(dest, target, src, a_drop, 0l, CurrentTime, 0l, 0l);
                dropped = true;
            } else if (ev.type == SelectionRequest) {
                XSelectionRequestEvent *rq = &ev.xselectionrequest;
                XEvent reply;
                memset(&reply, 0, sizeof(reply));
                reply.xselection.type = SelectionNotify;
                reply.xselection.display = dpy;
                reply.xselection.requestor = rq->requestor;
                reply.xselection.selection = rq->selection;
                reply.xselection.target = rq->target;
                reply.xselection.time = rq->time;
                reply.xselection.property = None;
                if (rq->selection == a_selection && rq->target == a_uri_list && rq->property != None) {
                    XChangeProperty(dpy, rq->requestor, rq->property, a_uri_list, 8, PropModeReplace,
                                    (const unsigned char *)uris, (int)uris_len);
                    reply.xselection.property = rq->property;
                    served = true;
                }
                XSendEvent(dpy, rq->requestor, False, NoEventMask, &reply);
                XFlush(dpy);
            } else if (ev.type == ClientMessage && ev.xclient.message_type == a_finished) {
                bool ok = (ev.xclient.data.l[1] & 1l) != 0l;
                printf("%s%s\n", ok ? "accepted" : "failed", served ? "" : " (data never requested)");
                return ok ? 0 : 3;
            }
        }
        if (now_ms() > deadline) {
            printf("timeout (%s)\n", !got_status ? "no XdndStatus" : "no XdndFinished");
            return 4;
        }
        struct timespec ts = { 0, 5 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
}
