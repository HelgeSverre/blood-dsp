#ifndef BLOOD_UI_EXPORT_LINUX_H
#define BLOOD_UI_EXPORT_LINUX_H

/*
 * Blood DSP — Linux editor export for the X11 editor (standalone, CLAP, VST3, LV2 UI).
 *
 * No toolkit is loaded into the host process (see blood_ui_file_linux.h for why). Both halves
 * use a helper process started with fork/exec and looked after from the editor's own tick:
 *
 *   Save dialog: zenity, then qarma, then kdialog. The chosen path is read from the helper's
 *   stdout through a non-blocking pipe; the file is written when the helper has answered.
 *   BLOOD_EXPORT_DIALOG_CMD replaces the helper with `sh -c "$BLOOD_EXPORT_DIALOG_CMD"`; the
 *   suggested name is in $BLOOD_EXPORT_NAME.
 *
 *   Clipboard: wl-copy (when WAYLAND_DISPLAY is set), then xclip, then xsel. The text is written
 *   to the helper's stdin through a non-blocking pipe, a piece per tick if the pipe is full. On
 *   X11 the helper stays alive in the background to own the selection; it is not waited for.
 *   BLOOD_EXPORT_CLIPBOARD_CMD replaces the helper with `sh -c "$BLOOD_EXPORT_CLIPBOARD_CMD"`.
 *
 * One export is in flight at a time; one that arrives meanwhile waits a frame in the plugin.
 * Compiled only for plugins that set "editor_export" (see blood_ui_export.h).
 */

#include "blood_ui_export.h"

#ifdef BLOOD_PLUGIN_EXPORT

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct BloodLinuxExport {
    BloodUiExport ex;           /* the export in flight; kind BLOOD_EXPORT_NONE when idle */
    pid_t         pid;          /* save helper not reaped yet, 0 when none */
    int           fd;           /* dialog: read end of its stdout; clipboard: write end of its stdin; -1 when closed */
    size_t        sent;         /* clipboard bytes written so far */
    char          out[4096];    /* what the dialog printed so far */
    size_t        out_len;
    bool          out_overflow; /* dialog stdout exceeded sizeof(out) - 1 */
    bool          eof;          /* dialog stdout reached EOF */
    bool          child_exited; /* save helper has been reaped */
    bool          child_ok;     /* save helper exited normally with status 0 */
} BloodLinuxExport;

static inline void blood_linux_export_init(BloodLinuxExport *x) {
    memset(x, 0, sizeof(*x));
    x->fd = -1;
}

static inline bool blood_linux_export_busy(const BloodLinuxExport *x) {
    return x->ex.kind != BLOOD_EXPORT_NONE;
}

/* Reaps the helper if it has exited. A host that reaps every child itself makes waitpid fail: fine. */
static inline void blood_linux_export_reap(BloodLinuxExport *x) {
    if (x->pid <= 0) return;
    int st = 0;
    pid_t r;
    do {
        r = waitpid(x->pid, &st, WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r > 0 || (r < 0 && errno == ECHILD)) x->pid = 0;
}

/* Finds `name` on PATH. Returns 1 and the full path in `out`. */
static inline int blood_linux_export_find_program(const char *name, char *out, size_t cap) {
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

/* Async-signal-safe child setup after fork: moves descriptors >= 3 before dup2 so low FDs cannot
 * collide with 0/1/2, and explicitly closes every helper descriptor (even >= 4096). */
static inline void blood_linux_export_exec_child(
    const char *prog, const char *const *argv, bool child_reads, int keep_fd, int drop_fd
) {
    setpgid(0, 0);
    close(drop_fd);
    int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (keep_fd < 3) {
        int moved = fcntl(keep_fd, F_DUPFD_CLOEXEC, 3);
        if (moved < 0) _exit(127);
        close(keep_fd);
        keep_fd = moved;
    }
    if (devnull >= 0 && devnull < 3) {
        int moved = fcntl(devnull, F_DUPFD_CLOEXEC, 3);
        close(devnull);
        devnull = moved;
    }
    if (child_reads) {
        if (dup2(keep_fd, STDIN_FILENO) < 0) _exit(127);
        if (devnull >= 0) (void)dup2(devnull, STDOUT_FILENO);
    } else {
        if (dup2(keep_fd, STDOUT_FILENO) < 0) _exit(127);
    }
    if (devnull >= 0) {
        (void)dup2(devnull, STDERR_FILENO);
        close(devnull);
    }
    close(keep_fd);
    execv(prog, (char *const *)argv);
    _exit(127);
}

/*
 * Starts `prog` with `argv`. `child_reads` false: the parent gets the read end of the child's
 * stdout via a CLOEXEC pipe and tracks its pid so it can check exit status and cancel on close.
 * `child_reads` true: uses a UNIX stream socketpair (so send(..., MSG_NOSIGNAL) never triggers
 * SIGPIPE or mutates process-wide signal handlers) and double-forks so long-lived clipboard owners
 * (xclip, xsel, wl-copy) are reaped by init/subreaper without leaking zombies.
 */
static inline bool blood_linux_export_spawn(
    BloodLinuxExport *x, const char *prog, const char *const *argv, bool child_reads
) {
    int fds[2];
    if (child_reads) {
#ifdef SOCK_CLOEXEC
        if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) != 0) return false;
#else
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) return false;
        (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#endif
        pid_t mid = fork();
        if (mid < 0) {
            close(fds[0]);
            close(fds[1]);
            return false;
        }
        if (mid == 0) {
            pid_t gc = fork();
            if (gc < 0) _exit(126);
            if (gc > 0) _exit(0);
            blood_linux_export_exec_child(prog, argv, true, fds[0], fds[1]);
        }
        close(fds[0]);
        int st = 0;
        pid_t r;
        do {
            r = waitpid(mid, &st, 0);
        } while (r < 0 && errno == EINTR);
        bool mid_ok = (r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) || (r < 0 && errno == ECHILD);
        if (!mid_ok) {
            close(fds[1]);
            return false;
        }
        int fl = fcntl(fds[1], F_GETFL, 0);
        if (fl >= 0) (void)fcntl(fds[1], F_SETFL, fl | O_NONBLOCK);
        x->pid = 0;
        x->fd = fds[1];
        x->sent = 0u;
        x->out_len = 0u;
        x->out_overflow = false;
        x->eof = false;
        x->child_exited = false;
        x->child_ok = false;
        return true;
    }

#ifdef _GNU_SOURCE
    if (pipe2(fds, O_CLOEXEC) != 0) return false;
#else
    if (pipe(fds) != 0) return false;
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#endif
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        blood_linux_export_exec_child(prog, argv, false, fds[1], fds[0]);
    }
    (void)setpgid(pid, pid);
    close(fds[1]);
    int fl = fcntl(fds[0], F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    x->pid = pid;
    x->fd = fds[0];
    x->sent = 0u;
    x->out_len = 0u;
    x->out_overflow = false;
    x->eof = false;
    x->child_exited = false;
    x->child_ok = false;
    return true;
}

static inline void blood_linux_export_end(BloodLinuxExport *x, int rc, const char *path) {
    if (x->ex.kind == BLOOD_EXPORT_SAVE_FILE) {
        if (rc == BLOOD_EXPORT_SAVED) (void)blood_ui_export_finish_save(&x->ex, path);
        else blood_ui_export_log(&x->ex, rc, NULL);
    } else {
        blood_ui_export_log(&x->ex, rc, NULL);
    }
    if (x->fd >= 0) { close(x->fd); x->fd = -1; }
    blood_ui_export_free(&x->ex);
    x->out_len = 0u;
    x->out_overflow = false;
    x->eof = false;
    x->child_exited = false;
    x->child_ok = false;
    blood_linux_export_reap(x);
}

/*
 * Takes ownership of one export from blood_ui_export_poll (return value 1) and starts its helper.
 * Call only when blood_linux_export_busy is false. `parent_xid` makes the dialog transient for
 * the editor where the helper supports it (kdialog).
 */
static inline void blood_linux_export_begin(BloodLinuxExport *x, BloodUiExport *e, const char *title, unsigned long parent_xid) {
    char prog[1024];
    char xid[32];
    char title_arg[256];
    char name_arg[BLOOD_EXPORT_NAME_MAX + 32u];
    char filter_zenity[64];
    char filter_kdialog[64];
    const char *argv[14];
    int argc = 0;
    bool found = true;

    blood_linux_export_reap(x);
    x->ex = *e;
    e->data = NULL;
    blood_ui_export_free(e);

    if (x->ex.kind == BLOOD_EXPORT_SAVE_FILE) {
        const char *ext = blood_ui_export_extension(x->ex.name);
        const char *cmd = getenv("BLOOD_EXPORT_DIALOG_CMD");
        snprintf(xid, sizeof(xid), "%lu", parent_xid);
        snprintf(title_arg, sizeof(title_arg), "--title=%s", (title && title[0]) ? title : "Save file");
        if (cmd && cmd[0]) {
            /* Export BLOOD_EXPORT_NAME inside the child shell only (never mutate parent environ). */
            snprintf(prog, sizeof(prog), "/bin/sh");
            argv[argc++] = "sh";
            argv[argc++] = "-c";
            argv[argc++] = "BLOOD_EXPORT_NAME=\"$1\"; export BLOOD_EXPORT_NAME; exec /bin/sh -c \"$2\"";
            argv[argc++] = "sh";
            argv[argc++] = x->ex.name;
            argv[argc++] = cmd;
        } else if (blood_linux_export_find_program("zenity", prog, sizeof(prog))
                   || blood_linux_export_find_program("qarma", prog, sizeof(prog))) {
            snprintf(name_arg, sizeof(name_arg), "--filename=%s", x->ex.name);
            argv[argc++] = prog;
            argv[argc++] = "--file-selection";
            argv[argc++] = "--save";
            argv[argc++] = "--confirm-overwrite";
            argv[argc++] = title_arg;
            argv[argc++] = name_arg;
            if (ext[0] && strlen(ext) < 16u) {
                snprintf(filter_zenity, sizeof(filter_zenity), "--file-filter=*.%s", ext);
                argv[argc++] = filter_zenity;
            }
        } else if (blood_linux_export_find_program("kdialog", prog, sizeof(prog))) {
            snprintf(name_arg, sizeof(name_arg), "./%s", x->ex.name);
            argv[argc++] = prog;
            argv[argc++] = title_arg;
            if (parent_xid != 0ul) {
                argv[argc++] = "--attach";
                argv[argc++] = xid;
            }
            argv[argc++] = "--getsavefilename";
            argv[argc++] = name_arg;
            if (ext[0] && strlen(ext) < 16u) {
                snprintf(filter_kdialog, sizeof(filter_kdialog), "*.%s", ext);
                argv[argc++] = filter_kdialog;
            }
        } else {
            found = false;
        }
    } else {
        const char *cmd = getenv("BLOOD_EXPORT_CLIPBOARD_CMD");
        const char *wayland = getenv("WAYLAND_DISPLAY");
        if (cmd && cmd[0]) {
            snprintf(prog, sizeof(prog), "/bin/sh");
            argv[argc++] = "sh";
            argv[argc++] = "-c";
            argv[argc++] = cmd;
        } else if (wayland && wayland[0] && blood_linux_export_find_program("wl-copy", prog, sizeof(prog))) {
            argv[argc++] = prog;
        } else if (blood_linux_export_find_program("xclip", prog, sizeof(prog))) {
            argv[argc++] = prog;
            argv[argc++] = "-selection";
            argv[argc++] = "clipboard";
        } else if (blood_linux_export_find_program("xsel", prog, sizeof(prog))) {
            argv[argc++] = prog;
            argv[argc++] = "--clipboard";
            argv[argc++] = "--input";
        } else {
            found = false;
        }
    }
    argv[argc] = NULL;

    bool is_save = x->ex.kind == BLOOD_EXPORT_SAVE_FILE;
    if (!found || !blood_linux_export_spawn(x, prog, argv, !is_save)) {
        if (!found && blood_ui_export_log_enabled()) {
            fprintf(stderr, "[blood-export] %s\n", is_save
                ? "dialog: no helper found (install zenity or kdialog)"
                : "clipboard: no helper found (install wl-clipboard, xclip or xsel)");
            fflush(stderr);
        }
        blood_linux_export_end(x, BLOOD_EXPORT_FAILED, NULL);
    }
}

/* Call once per editor tick: moves the export in flight along. */
static inline void blood_linux_export_tick(BloodLinuxExport *x) {
    if (!blood_linux_export_busy(x)) {
        blood_linux_export_reap(x);
        return;
    }

    if (x->ex.kind != BLOOD_EXPORT_SAVE_FILE) {
        if (x->fd < 0) return;
        /* Clipboard: feed the helper's stdin until everything is written, then close it. */
        while (x->sent < (size_t)x->ex.len) {
            ssize_t n = send(x->fd, x->ex.data + x->sent, (size_t)x->ex.len - x->sent, MSG_NOSIGNAL);
            if (n > 0) { x->sent += (size_t)n; continue; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;   /* buffer full: next tick */
            blood_linux_export_end(x, BLOOD_EXPORT_FAILED, NULL);             /* helper went away */
            return;
        }
        blood_linux_export_end(x, BLOOD_EXPORT_COPIED, NULL);
        return;
    }

    if (!x->eof && x->fd >= 0) {
        for (;;) {
            char tmp[512];
            ssize_t n = read(x->fd, tmp, sizeof(tmp));
            if (n > 0) {
                size_t room = sizeof(x->out) - 1u - x->out_len;
                if ((size_t)n > room) {
                    x->out_overflow = true;
                }
                size_t take = ((size_t)n < room) ? (size_t)n : room;
                if (take > 0u) {
                    memcpy(x->out + x->out_len, tmp, take);
                    x->out_len += take;
                }
                continue;
            }
            if (n == 0) {
                x->eof = true;
            } else if (errno == EINTR) {
                continue;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                x->eof = true;
            }
            break;
        }
        if (x->eof) {
            close(x->fd);
            x->fd = -1;
        }
    }

    if (!x->child_exited && x->pid > 0) {
        int st = 0;
        pid_t r;
        do {
            r = waitpid(x->pid, &st, WNOHANG);
        } while (r < 0 && errno == EINTR);
        if (r > 0) {
            x->pid = 0;
            x->child_exited = true;
            x->child_ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
        } else if (r < 0 && errno == ECHILD) {
            x->pid = 0;
            x->child_exited = true;
            x->child_ok = false;
        }
    }

    if (!x->eof || !x->child_exited) return;

    if (x->out_overflow) {
        blood_linux_export_end(x, BLOOD_EXPORT_FAILED, NULL);
        return;
    }
    if (!x->child_ok) {
        blood_linux_export_end(x, BLOOD_EXPORT_CANCELLED, NULL);
        return;
    }

    /* First line only; a helper prints the chosen path followed by a newline. */
    size_t line = 0u;
    while (line < x->out_len && x->out[line] != '\n' && x->out[line] != '\r') ++line;
    x->out[line] = '\0';
    blood_linux_export_end(x, line > 0u ? BLOOD_EXPORT_SAVED : BLOOD_EXPORT_CANCELLED, x->out);
}

static inline bool blood_linux_export_wait_bounded(BloodLinuxExport *x, int max_steps) {
    for (int i = 0; i < max_steps && x->pid > 0; ++i) {
        int st = 0;
        pid_t r;
        do {
            r = waitpid(x->pid, &st, WNOHANG);
        } while (r < 0 && errno == EINTR);
        if (r > 0 || (r < 0 && errno == ECHILD)) {
            x->pid = 0;
            return true;
        }
        if (r < 0) return false;
        struct timespec ts = { 0, 5L * 1000L * 1000L }; /* 5 ms */
        (void)nanosleep(&ts, NULL);
    }
    return x->pid <= 0;
}

/* Editor destroyed: closes a dialog that is still open and drops the export in flight. */
static inline void blood_linux_export_cancel(BloodLinuxExport *x) {
    if (x->fd >= 0) { close(x->fd); x->fd = -1; }
    if (blood_linux_export_busy(x) && x->ex.kind == BLOOD_EXPORT_SAVE_FILE && x->pid > 0) {
        if (kill(-x->pid, SIGTERM) != 0) (void)kill(x->pid, SIGTERM);
        if (!blood_linux_export_wait_bounded(x, 40)) {
            if (kill(-x->pid, SIGKILL) != 0) (void)kill(x->pid, SIGKILL);
            (void)blood_linux_export_wait_bounded(x, 20);
        }
    }
    if (blood_linux_export_busy(x)) {
        blood_ui_export_log(&x->ex, x->ex.kind == BLOOD_EXPORT_SAVE_FILE ? BLOOD_EXPORT_CANCELLED : BLOOD_EXPORT_FAILED, NULL);
        blood_ui_export_free(&x->ex);
    }
    x->out_len = 0u;
    x->out_overflow = false;
    x->eof = false;
    x->child_exited = false;
    x->child_ok = false;
    blood_linux_export_reap(x);
}

#endif /* BLOOD_PLUGIN_EXPORT */
#endif /* BLOOD_UI_EXPORT_LINUX_H */
