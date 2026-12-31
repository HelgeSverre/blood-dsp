#ifndef BLOOD_UI_FILE_LINUX_H
#define BLOOD_UI_FILE_LINUX_H

/*
 * Blood DSP — Linux file input for the X11 editor (standalone, CLAP, VST3, LV2 UI).
 *
 * Drop: XDND version 5 target on the editor window. File managers written with GTK look for
 * `XdndAware` on the top-level client window only, so the editor also marks the top-level it is
 * embedded in and points its `XdndProxy` at the editor window, unless the host already handles XDND
 * on that window (then the host stays in charge and only sources that descend the window tree, such
 * as Qt ones, reach the editor). Positions outside the editor are refused, so a proxied host window
 * does not turn into one big drop zone.
 *
 * Open dialog: a helper process (zenity, then qarma, then kdialog), started with fork/exec and read
 * through a non-blocking pipe from the editor's own tick. Reasons for a helper process:
 *   - a plugin must not load GTK or Qt into the host process: the host may use another major
 *     version of the same toolkit, and two cannot share one process;
 *   - xdg-desktop-portal needs a D-Bus client (libdbus or GIO) linked into every plugin and a
 *     running portal; zenity and kdialog already go through the portal where one is required;
 *   - nothing blocks: the audio thread is never involved and the editor keeps drawing.
 *
 * Compiled only for plugins that declare "file_types" (see blood_ui_file.h).
 */

#include "blood_ui_file.h"

#ifdef BLOOD_PLUGIN_FILE_INPUT

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ------------------------------------------------------------------------------------------- */
/* Open dialog                                                                                 */
/* ------------------------------------------------------------------------------------------- */

typedef struct BloodLinuxFileDialog {
    pid_t  pid;       /* helper process not reaped yet, 0 when none */
    int    fd;        /* read end of its stdout, -1 when no dialog is open */
    char   out[4096]; /* what it printed so far */
    size_t out_len;
} BloodLinuxFileDialog;

static inline void blood_linux_file_dialog_init(BloodLinuxFileDialog *d) {
    d->pid = 0;
    d->fd = -1;
    d->out_len = 0u;
}

static inline bool blood_linux_file_dialog_running(const BloodLinuxFileDialog *d) {
    return d->fd >= 0;
}

/* Reaps the helper. A host that reaps every child itself makes waitpid fail with ECHILD: fine. */
static inline void blood_linux_file_dialog_reap(BloodLinuxFileDialog *d, bool wait) {
    if (d->pid <= 0) return;
    int st = 0;
    pid_t r = waitpid(d->pid, &st, wait ? 0 : WNOHANG);
    if (r != 0) d->pid = 0;
}

/* Ends the helper and its process group, then reaps it. */
static inline void blood_linux_file_dialog_kill(BloodLinuxFileDialog *d) {
    if (d->pid <= 0) return;
    if (kill(-d->pid, SIGTERM) != 0) kill(d->pid, SIGTERM);
    blood_linux_file_dialog_reap(d, true);
}

/* Finds `name` on PATH. Returns 1 and the full path in `out`. */
static inline int blood_linux_file_find_program(const char *name, char *out, size_t cap) {
    const char *env = getenv("PATH");
    if (!env || !env[0]) env = "/usr/local/bin:/usr/bin:/bin";
    const char *p = env;
    while (*p) {
        const char *end = p;
        while (*end && *end != ':') ++end;
        size_t dl = (size_t)(end - p);
        if (dl > 0u && dl + 1u + strlen(name) + 1u <= cap) {
            memcpy(out, p, dl);
            out[dl] = '/';
            memcpy(out + dl + 1u, name, strlen(name) + 1u);
            if (access(out, X_OK) == 0) return 1;
        }
        p = (*end == ':') ? end + 1 : end;
    }
    return 0;
}

/* "wav,wave" -> "*.wav *.wave" (lower case as listed; file managers match case-insensitively or not
 * at all, so upper-case variants are added too). Returns 0 when every file is accepted. */
static inline int blood_linux_file_glob_list(char *out, size_t cap) {
    const char *t = BLOOD_PLUGIN_FILE_TYPES;
    size_t o = 0u;
    out[0] = '\0';
    while (*t) {
        const char *end = t;
        while (*end && *end != ',') ++end;
        size_t len = (size_t)(end - t);
        if (len == 1u && t[0] == '*') { out[0] = '\0'; return 0; }
        for (int upper = 0; upper < 2 && len > 0u; ++upper) {
            if (o + len + 4u >= cap) break;
            if (o > 0u) out[o++] = ' ';
            out[o++] = '*';
            out[o++] = '.';
            for (size_t i = 0u; i < len; ++i) {
                char c = t[i];
                if (upper && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
                out[o++] = c;
            }
            out[o] = '\0';
        }
        t = (*end == ',') ? end + 1 : end;
    }
    return o > 0u;
}

/*
 * Starts the open dialog. Returns true when a helper process is running. `parent_xid` makes the
 * dialog transient for the editor where the helper supports it (kdialog).
 * BLOOD_FILE_DIALOG_CMD replaces the helper with `sh -c "$BLOOD_FILE_DIALOG_CMD"` (tests).
 */
static inline bool blood_linux_file_dialog_start(BloodLinuxFileDialog *d, const char *title, unsigned long parent_xid) {
    if (blood_linux_file_dialog_running(d)) return false;
    if (d->pid > 0) {
        /* An earlier helper printed its answer but has not exited yet. */
        blood_linux_file_dialog_kill(d);
    }

    char prog[1024];
    char globs[512];
    char filter_zenity[600];
    char filter_kdialog[600];
    char xid[32];
    char title_arg[256];
    const char *argv[12];
    int argc = 0;
    int has_globs = blood_linux_file_glob_list(globs, sizeof(globs));
    snprintf(xid, sizeof(xid), "%lu", parent_xid);
    snprintf(title_arg, sizeof(title_arg), "--title=%s", (title && title[0]) ? title : "Open file");

    const char *cmd = getenv("BLOOD_FILE_DIALOG_CMD");
    if (cmd && cmd[0]) {
        snprintf(prog, sizeof(prog), "/bin/sh");
        argv[argc++] = "sh";
        argv[argc++] = "-c";
        argv[argc++] = cmd;
    } else if (blood_linux_file_find_program("zenity", prog, sizeof(prog))
               || blood_linux_file_find_program("qarma", prog, sizeof(prog))) {
        argv[argc++] = prog;
        argv[argc++] = "--file-selection";
        argv[argc++] = title_arg;
        if (has_globs) {
            snprintf(filter_zenity, sizeof(filter_zenity), "--file-filter=Supported files | %s", globs);
            argv[argc++] = filter_zenity;
        }
    } else if (blood_linux_file_find_program("kdialog", prog, sizeof(prog))) {
        argv[argc++] = prog;
        argv[argc++] = title_arg;
        if (parent_xid != 0ul) {
            argv[argc++] = "--attach";
            argv[argc++] = xid;
        }
        argv[argc++] = "--getopenfilename";
        argv[argc++] = ".";
        if (has_globs) {
            snprintf(filter_kdialog, sizeof(filter_kdialog), "%s|Supported files", globs);
            argv[argc++] = filter_kdialog;
        }
    } else {
        if (blood_ui_file_log_enabled()) {
            fprintf(stderr, "[blood-file] dialog: no helper found (install zenity or kdialog)\n");
            fflush(stderr);
        }
        return false;
    }
    argv[argc] = NULL;

    int fds[2];
    if (pipe(fds) != 0) return false;
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096) max_fd = 4096;

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        /* Child: async-signal-safe calls only (the host process has other threads). Its own process
         * group, so closing the dialog also ends whatever the helper started. */
        setpgid(0, 0);
        dup2(fds[1], STDOUT_FILENO);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        for (long fd = 3; fd < max_fd; ++fd) close((int)fd);
        execv(prog, (char *const *)argv);
        _exit(127);
    }
    setpgid(pid, pid); /* also from the parent, so the group exists before any kill */
    close(fds[1]);
    int fl = fcntl(fds[0], F_GETFL, 0);
    if (fl >= 0) fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    d->pid = pid;
    d->fd = fds[0];
    d->out_len = 0u;
    if (blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] dialog: started %s (pid %ld)\n", prog, (long)pid);
        fflush(stderr);
    }
    return true;
}

/*
 * Call once per editor tick. Returns:
 *    0  no dialog, or it is still open
 *    1  the user picked a file: `path` holds it
 *   -1  the dialog closed without a file
 */
static inline int blood_linux_file_dialog_poll(BloodLinuxFileDialog *d, char *path, size_t cap) {
    blood_linux_file_dialog_reap(d, false);
    if (!blood_linux_file_dialog_running(d)) return 0;
    bool eof = false;
    for (;;) {
        char tmp[512];
        ssize_t n = read(d->fd, tmp, sizeof(tmp));
        if (n > 0) {
            size_t room = sizeof(d->out) - 1u - d->out_len;
            size_t take = ((size_t)n < room) ? (size_t)n : room;
            memcpy(d->out + d->out_len, tmp, take);
            d->out_len += take;
            continue;
        }
        if (n == 0) eof = true;
        else if (errno == EINTR) continue;
        else if (errno != EAGAIN && errno != EWOULDBLOCK) eof = true;
        break;
    }
    if (!eof) return 0;

    /* The helper closed its output, so the answer is complete; it is reaped on this or a later tick. */
    close(d->fd);
    d->fd = -1;
    blood_linux_file_dialog_reap(d, false);

    size_t len = d->out_len;
    d->out_len = 0u;
    /* First line only; a helper prints the chosen path followed by a newline. */
    size_t line = 0u;
    while (line < len && d->out[line] != '\n' && d->out[line] != '\r') ++line;
    if (line == 0u || line + 1u > cap) return -1;
    memcpy(path, d->out, line);
    path[line] = '\0';
    return 1;
}

/* Closes a dialog that is still open (editor destroyed). */
static inline void blood_linux_file_dialog_cancel(BloodLinuxFileDialog *d) {
    if (d->fd >= 0) { close(d->fd); d->fd = -1; }
    blood_linux_file_dialog_kill(d);
    d->out_len = 0u;
}

/* ------------------------------------------------------------------------------------------- */
/* XDND target                                                                                 */
/* ------------------------------------------------------------------------------------------- */

#define BLOOD_XDND_VERSION 5l

typedef struct BloodLinuxXdnd {
    Display *dpy;
    Window   win;           /* editor window: receives every XDND message */
    Window   top;           /* top-level the editor proxies for, 0 when none */
    Atom     aware, proxy, enter, position, status, leave, drop, finished;
    Atom     selection, type_list, action_copy, uri_list, prop, wm_state, wm_check;
    Window   source;        /* window of the drag in progress, 0 when none */
    Window   target_id;     /* the id the source used for us (the top-level when proxied) */
    long     source_version;
    bool     offers_uri_list;
    bool     inside;        /* last position was over the editor */
    bool     awaiting_data; /* XConvertSelection sent, SelectionNotify pending */
    uint32_t ticks;
} BloodLinuxXdnd;

static inline int blood_linux_xdnd_ignore_error(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    return 0;
}

/* Other clients' windows (the drag source, host ancestors) can vanish at any time; a BadWindow
 * from them must not reach the default handler, which exits the host process. */
#define BLOOD_XDND_GUARD_BEGIN(x) \
    XSync((x)->dpy, False); \
    XErrorHandler blood_xdnd_old_handler = XSetErrorHandler(blood_linux_xdnd_ignore_error)
#define BLOOD_XDND_GUARD_END(x) \
    XSync((x)->dpy, False); \
    XSetErrorHandler(blood_xdnd_old_handler)

static inline bool blood_linux_xdnd_has_property(BloodLinuxXdnd *x, Window w, Atom prop) {
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0ul, left = 0ul;
    unsigned char *data = NULL;
    int rc = XGetWindowProperty(x->dpy, w, prop, 0l, 1l, False, AnyPropertyType, &type, &fmt, &n, &left, &data);
    if (data) XFree(data);
    return rc == Success && type != None;
}

/* The top-level client window above the editor: the nearest ancestor with WM_STATE, else the
 * ancestor that is a child of the root (no window manager). Caller holds the error guard. */
static inline Window blood_linux_xdnd_find_toplevel(BloodLinuxXdnd *x) {
    Window w = x->win;
    Window below_root = 0;
    for (int depth = 0; depth < 32; ++depth) {
        Window root = 0, parent = 0, *kids = NULL;
        unsigned int nkids = 0u;
        if (!XQueryTree(x->dpy, w, &root, &parent, &kids, &nkids)) return 0;
        if (kids) XFree(kids);
        if (parent == 0 || parent == root) { below_root = w; break; }
        w = parent;
        if (blood_linux_xdnd_has_property(x, w, x->wm_state)) return w;
    }
    /* With a window manager the top-level is the window it manages (WM_STATE); the ancestor below
     * the root is then the manager's frame, which sources never look at. Not managed yet: try again
     * on a later tick. */
    if (blood_linux_xdnd_has_property(x, DefaultRootWindow(x->dpy), x->wm_check)) return 0;
    return (below_root != x->win) ? below_root : 0;
}

static inline void blood_linux_xdnd_release_toplevel(BloodLinuxXdnd *x) {
    if (!x->top) return;
    XDeleteProperty(x->dpy, x->top, x->proxy);
    XDeleteProperty(x->dpy, x->top, x->aware);
    x->top = 0;
}

/* Marks the current top-level as XDND aware with the editor as its proxy, unless the host already
 * handles XDND there. Hosts reparent the editor after creation, so this runs again from the tick. */
static inline void blood_linux_xdnd_claim_toplevel(BloodLinuxXdnd *x) {
    BLOOD_XDND_GUARD_BEGIN(x);
    Window top = blood_linux_xdnd_find_toplevel(x);
    if (top != x->top) {
        blood_linux_xdnd_release_toplevel(x);
        if (top && !blood_linux_xdnd_has_property(x, top, x->aware)) {
            unsigned long ver = (unsigned long)BLOOD_XDND_VERSION;
            unsigned long target = (unsigned long)x->win;
            XChangeProperty(x->dpy, top, x->aware, XA_ATOM, 32, PropModeReplace, (unsigned char *)&ver, 1);
            XChangeProperty(x->dpy, top, x->proxy, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&target, 1);
            x->top = top;
        }
    }
    BLOOD_XDND_GUARD_END(x);
}

static inline void blood_linux_xdnd_init(BloodLinuxXdnd *x, Display *dpy, Window win) {
    memset(x, 0, sizeof(*x));
    x->dpy = dpy;
    x->win = win;
    x->aware       = XInternAtom(dpy, "XdndAware", False);
    x->proxy       = XInternAtom(dpy, "XdndProxy", False);
    x->enter       = XInternAtom(dpy, "XdndEnter", False);
    x->position    = XInternAtom(dpy, "XdndPosition", False);
    x->status      = XInternAtom(dpy, "XdndStatus", False);
    x->leave       = XInternAtom(dpy, "XdndLeave", False);
    x->drop        = XInternAtom(dpy, "XdndDrop", False);
    x->finished    = XInternAtom(dpy, "XdndFinished", False);
    x->selection   = XInternAtom(dpy, "XdndSelection", False);
    x->type_list   = XInternAtom(dpy, "XdndTypeList", False);
    x->action_copy = XInternAtom(dpy, "XdndActionCopy", False);
    x->uri_list    = XInternAtom(dpy, "text/uri-list", False);
    x->prop        = XInternAtom(dpy, "BLOOD_DSP_XDND_DATA", False);
    x->wm_state    = XInternAtom(dpy, "WM_STATE", False);
    x->wm_check    = XInternAtom(dpy, "_NET_SUPPORTING_WM_CHECK", False);

    unsigned long ver = (unsigned long)BLOOD_XDND_VERSION;
    unsigned long self = (unsigned long)win;
    XChangeProperty(dpy, win, x->aware, XA_ATOM, 32, PropModeReplace, (unsigned char *)&ver, 1);
    /* A proxy window names itself, so a source can tell the proxy property is not stale. */
    XChangeProperty(dpy, win, x->proxy, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&self, 1);
    blood_linux_xdnd_claim_toplevel(x);
}

static inline void blood_linux_xdnd_shutdown(BloodLinuxXdnd *x) {
    if (!x->dpy) return;
    BLOOD_XDND_GUARD_BEGIN(x);
    blood_linux_xdnd_release_toplevel(x);
    BLOOD_XDND_GUARD_END(x);
    x->dpy = NULL;
}

/* Call once per editor tick: follows the editor when the host or the window manager reparents it.
 * Checked every 4 ticks for the first seconds (embedding is still settling), then about once a
 * second. */
static inline void blood_linux_xdnd_tick(BloodLinuxXdnd *x) {
    if (!x->dpy) return;
    ++x->ticks;
    uint32_t every = (x->ticks < 256u) ? 4u : 64u;
    if ((x->ticks % every) == 0u) blood_linux_xdnd_claim_toplevel(x);
}

static inline void blood_linux_xdnd_send(BloodLinuxXdnd *x, Atom type, long l1, long l2, long l3, long l4) {
    if (!x->source) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.display = x->dpy;
    ev.xclient.window = x->source;
    ev.xclient.message_type = type;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = (long)x->target_id;
    ev.xclient.data.l[1] = l1;
    ev.xclient.data.l[2] = l2;
    ev.xclient.data.l[3] = l3;
    ev.xclient.data.l[4] = l4;
    BLOOD_XDND_GUARD_BEGIN(x);
    XSendEvent(x->dpy, x->source, False, NoEventMask, &ev);
    BLOOD_XDND_GUARD_END(x);
}

static inline void blood_linux_xdnd_reset(BloodLinuxXdnd *x) {
    x->source = 0;
    x->target_id = 0;
    x->source_version = 0l;
    x->offers_uri_list = false;
    x->inside = false;
    x->awaiting_data = false;
}

/* Ends the drop the source is waiting on. `accepted` tells it whether the file was taken. */
static inline void blood_linux_xdnd_finish(BloodLinuxXdnd *x, bool accepted) {
    blood_linux_xdnd_send(x, x->finished, accepted ? 1l : 0l, accepted ? (long)x->action_copy : 0l, 0l, 0l);
    XFlush(x->dpy);
    blood_linux_xdnd_reset(x);
}

/*
 * Handles one ClientMessage. `win_w`/`win_h` are the editor's current size in pixels.
 * Returns true when the message was an XDND message.
 */
static inline bool blood_linux_xdnd_client_message(BloodLinuxXdnd *x, const XClientMessageEvent *m, uint32_t win_w, uint32_t win_h) {
    if (!x->dpy || m->format != 32) return false;
    if (m->message_type == x->enter) {
        blood_linux_xdnd_reset(x);
        x->source = (Window)m->data.l[0];
        x->target_id = m->window;
        x->source_version = (m->data.l[1] >> 24) & 0xFFl;
        if (m->data.l[1] & 1l) {
            Atom type = None;
            int fmt = 0;
            unsigned long n = 0ul, left = 0ul;
            unsigned char *data = NULL;
            BLOOD_XDND_GUARD_BEGIN(x);
            int rc = XGetWindowProperty(x->dpy, x->source, x->type_list, 0l, 256l, False, XA_ATOM,
                                        &type, &fmt, &n, &left, &data);
            BLOOD_XDND_GUARD_END(x);
            if (rc == Success && type == XA_ATOM && fmt == 32 && data) {
                const Atom *types = (const Atom *)data;
                for (unsigned long i = 0ul; i < n; ++i) {
                    if (types[i] == x->uri_list) x->offers_uri_list = true;
                }
            }
            if (data) XFree(data);
        } else {
            for (int i = 2; i < 5; ++i) {
                if ((Atom)m->data.l[i] == x->uri_list) x->offers_uri_list = true;
            }
        }
        return true;
    }
    if (m->message_type == x->position) {
        if ((Window)m->data.l[0] != x->source) return true;
        int rx = (int)((m->data.l[2] >> 16) & 0xFFFFl);
        int ry = (int)(m->data.l[2] & 0xFFFFl);
        int wx = 0, wy = 0;
        Window child = 0;
        bool inside = false;
        if (XTranslateCoordinates(x->dpy, DefaultRootWindow(x->dpy), x->win, rx, ry, &wx, &wy, &child)) {
            inside = wx >= 0 && wy >= 0 && (uint32_t)wx < win_w && (uint32_t)wy < win_h;
        }
        x->inside = inside;
        bool accept = inside && x->offers_uri_list;
        /* bit 0: will accept, bit 1: keep sending positions (the answer depends on the place). */
        blood_linux_xdnd_send(x, x->status, (accept ? 1l : 0l) | 2l, 0l, 0l, accept ? (long)x->action_copy : 0l);
        XFlush(x->dpy);
        return true;
    }
    if (m->message_type == x->leave) {
        if ((Window)m->data.l[0] == x->source) blood_linux_xdnd_reset(x);
        return true;
    }
    if (m->message_type == x->drop) {
        if ((Window)m->data.l[0] != x->source) return true;
        if (x->inside && x->offers_uri_list) {
            Time when = (x->source_version >= 1l) ? (Time)m->data.l[2] : CurrentTime;
            XConvertSelection(x->dpy, x->selection, x->uri_list, x->prop, x->win, when);
            XFlush(x->dpy);
            x->awaiting_data = true;
        } else {
            blood_linux_xdnd_finish(x, false);
        }
        return true;
    }
    return false;
}

/*
 * Handles the SelectionNotify that answers a drop. Returns true when it belonged to XDND; then
 * `*out_data` is the text/uri-list payload (free with XFree) or NULL when the source sent nothing.
 * The caller delivers it and calls `blood_linux_xdnd_finish`.
 */
static inline bool blood_linux_xdnd_selection_notify(BloodLinuxXdnd *x, const XSelectionEvent *s, unsigned char **out_data, unsigned long *out_len) {
    *out_data = NULL;
    *out_len = 0ul;
    if (!x->dpy || !x->awaiting_data || s->selection != x->selection) return false;
    x->awaiting_data = false;
    if (s->property == None) return true;
    Atom type = None;
    int fmt = 0;
    unsigned long n = 0ul, left = 0ul;
    unsigned char *data = NULL;
    /* 262144 longs = 1 MiB of URIs; longer lists (or INCR transfers) are refused. */
    int rc = XGetWindowProperty(x->dpy, x->win, x->prop, 0l, 262144l, True, AnyPropertyType,
                                &type, &fmt, &n, &left, &data);
    if (rc == Success && fmt == 8 && data && n > 0ul && left == 0ul) {
        *out_data = data;
        *out_len = n;
    } else if (data) {
        XFree(data);
    }
    return true;
}

#endif /* BLOOD_PLUGIN_FILE_INPUT */
#endif /* BLOOD_UI_FILE_LINUX_H */
