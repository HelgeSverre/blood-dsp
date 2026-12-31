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
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct BloodLinuxExport {
    BloodUiExport ex;        /* the export in flight; kind BLOOD_EXPORT_NONE when idle */
    pid_t         pid;       /* helper not reaped yet, 0 when none */
    int           fd;        /* dialog: read end of its stdout; clipboard: write end of its stdin; -1 when closed */
    size_t        sent;      /* clipboard bytes written so far */
    char          out[4096]; /* what the dialog printed so far */
    size_t        out_len;
} BloodLinuxExport;

static inline void blood_linux_export_init(BloodLinuxExport *x) {
    memset(&x->ex, 0, sizeof(x->ex));
    x->pid = 0;
    x->fd = -1;
    x->sent = 0u;
    x->out_len = 0u;
}

static inline bool blood_linux_export_busy(const BloodLinuxExport *x) {
    return x->ex.kind != BLOOD_EXPORT_NONE;
}

/* Reaps the helper if it has exited. A host that reaps every child itself makes waitpid fail: fine. */
static inline void blood_linux_export_reap(BloodLinuxExport *x) {
    if (x->pid <= 0) return;
    int st = 0;
    if (waitpid(x->pid, &st, WNOHANG) != 0) x->pid = 0;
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

/*
 * Starts `prog` with `argv`. `child_reads` false: the parent gets the read end of the child's
 * stdout. True: the parent gets the write end of the child's stdin, and the child's output goes
 * to /dev/null. `env_name` (NULL outside tests) is exported to the child as BLOOD_EXPORT_NAME.
 */
static inline bool blood_linux_export_spawn(
    BloodLinuxExport *x, const char *prog, const char *const *argv, bool child_reads, const char *env_name
) {
    int fds[2];
    if (pipe(fds) != 0) return false;
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096) max_fd = 4096;
    /* Set before fork: setenv is not async-signal-safe. Only a BLOOD_EXPORT_DIALOG_CMD run sets it. */
    if (env_name) setenv("BLOOD_EXPORT_NAME", env_name, 1);

    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        /* Child: async-signal-safe calls only (the host process has other threads). Its own
         * process group, so ending the helper also ends whatever it started. */
        setpgid(0, 0);
        int devnull = open("/dev/null", O_RDWR);
        if (child_reads) {
            dup2(fds[0], STDIN_FILENO);
            if (devnull >= 0) dup2(devnull, STDOUT_FILENO);
        } else {
            dup2(fds[1], STDOUT_FILENO);
        }
        if (devnull >= 0) dup2(devnull, STDERR_FILENO);
        for (long fd = 3; fd < max_fd; ++fd) close((int)fd);
        execv(prog, (char *const *)argv);
        _exit(127);
    }
    setpgid(pid, pid);
    int mine = child_reads ? fds[1] : fds[0];
    close(child_reads ? fds[0] : fds[1]);
    int fl = fcntl(mine, F_GETFL, 0);
    if (fl >= 0) fcntl(mine, F_SETFL, fl | O_NONBLOCK);
    fcntl(mine, F_SETFD, FD_CLOEXEC);
    x->pid = pid;
    x->fd = mine;
    x->sent = 0u;
    x->out_len = 0u;
    return true;
}

static inline void blood_linux_export_end(BloodLinuxExport *x, int rc, const char *path) {
    if (x->ex.kind == BLOOD_EXPORT_SAVE_FILE) (void)blood_ui_export_finish_save(&x->ex, (rc == BLOOD_EXPORT_SAVED) ? path : NULL);
    else blood_ui_export_log(&x->ex, rc, NULL);
    if (x->fd >= 0) { close(x->fd); x->fd = -1; }
    blood_ui_export_free(&x->ex);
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
    bool test_cmd = false;

    if (x->pid > 0) {
        /* An earlier helper has answered but not exited (or still owns the X11 selection): it is
         * left alone and forgotten. */
        blood_linux_export_reap(x);
        x->pid = 0;
    }
    x->ex = *e;
    e->data = NULL;
    blood_ui_export_free(e);

    /* A host that ignores SIGPIPE is the norm; make sure a helper that dies early cannot kill it. */
    struct sigaction sa;
    if (sigaction(SIGPIPE, NULL, &sa) == 0 && sa.sa_handler == SIG_DFL) {
        sa.sa_handler = SIG_IGN;
        sigaction(SIGPIPE, &sa, NULL);
    }

    if (x->ex.kind == BLOOD_EXPORT_SAVE_FILE) {
        const char *ext = blood_ui_export_extension(x->ex.name);
        const char *cmd = getenv("BLOOD_EXPORT_DIALOG_CMD");
        snprintf(xid, sizeof(xid), "%lu", parent_xid);
        snprintf(title_arg, sizeof(title_arg), "--title=%s", (title && title[0]) ? title : "Save file");
        if (cmd && cmd[0]) {
            snprintf(prog, sizeof(prog), "/bin/sh");
            argv[argc++] = "sh";
            argv[argc++] = "-c";
            argv[argc++] = cmd;
            test_cmd = true;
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
            argv[argc++] = prog;
            argv[argc++] = title_arg;
            if (parent_xid != 0ul) {
                argv[argc++] = "--attach";
                argv[argc++] = xid;
            }
            argv[argc++] = "--getsavefilename";
            argv[argc++] = x->ex.name;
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
    if (!found || !blood_linux_export_spawn(x, prog, argv, !is_save, test_cmd ? x->ex.name : NULL)) {
        if (!found && blood_ui_export_log_enabled()) {
            fprintf(stderr, "[blood-export] %s\n", is_save
                ? "dialog: no helper found (install zenity or kdialog)"
                : "clipboard: no helper found (install wl-clipboard, xclip or xsel)");
            fflush(stderr);
        }
        if (is_save) {
            blood_ui_export_log(&x->ex, BLOOD_EXPORT_FAILED, NULL);
            blood_ui_export_free(&x->ex);
        } else {
            blood_linux_export_end(x, BLOOD_EXPORT_FAILED, NULL);
        }
    }
}

/* Call once per editor tick: moves the export in flight along. */
static inline void blood_linux_export_tick(BloodLinuxExport *x) {
    blood_linux_export_reap(x);
    if (!blood_linux_export_busy(x) || x->fd < 0) return;

    if (x->ex.kind != BLOOD_EXPORT_SAVE_FILE) {
        /* Clipboard: feed the helper's stdin until everything is written, then close it. */
        while (x->sent < (size_t)x->ex.len) {
            ssize_t n = write(x->fd, x->ex.data + x->sent, (size_t)x->ex.len - x->sent);
            if (n > 0) { x->sent += (size_t)n; continue; }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;   /* pipe full: next tick */
            blood_linux_export_end(x, BLOOD_EXPORT_FAILED, NULL);             /* helper went away */
            return;
        }
        blood_linux_export_end(x, BLOOD_EXPORT_COPIED, NULL);
        return;
    }

    bool eof = false;
    for (;;) {
        char tmp[512];
        ssize_t n = read(x->fd, tmp, sizeof(tmp));
        if (n > 0) {
            size_t room = sizeof(x->out) - 1u - x->out_len;
            size_t take = ((size_t)n < room) ? (size_t)n : room;
            memcpy(x->out + x->out_len, tmp, take);
            x->out_len += take;
            continue;
        }
        if (n == 0) eof = true;
        else if (errno == EINTR) continue;
        else if (errno != EAGAIN && errno != EWOULDBLOCK) eof = true;
        break;
    }
    if (!eof) return;

    /* First line only; a helper prints the chosen path followed by a newline. */
    size_t line = 0u;
    while (line < x->out_len && x->out[line] != '\n' && x->out[line] != '\r') ++line;
    x->out[line] = '\0';
    x->out_len = 0u;
    blood_linux_export_end(x, line > 0u ? BLOOD_EXPORT_SAVED : BLOOD_EXPORT_CANCELLED, x->out);
}

/* Editor destroyed: closes a dialog that is still open and drops the export in flight. */
static inline void blood_linux_export_cancel(BloodLinuxExport *x) {
    if (x->fd >= 0) { close(x->fd); x->fd = -1; }
    if (blood_linux_export_busy(x) && x->ex.kind == BLOOD_EXPORT_SAVE_FILE && x->pid > 0) {
        if (kill(-x->pid, SIGTERM) != 0) kill(x->pid, SIGTERM);
        int st = 0;
        if (waitpid(x->pid, &st, 0) != 0) x->pid = 0;
    }
    if (blood_linux_export_busy(x)) {
        blood_ui_export_log(&x->ex, x->ex.kind == BLOOD_EXPORT_SAVE_FILE ? BLOOD_EXPORT_CANCELLED : BLOOD_EXPORT_FAILED, NULL);
        blood_ui_export_free(&x->ex);
    }
    blood_linux_export_reap(x);
}

#endif /* BLOOD_PLUGIN_EXPORT */
#endif /* BLOOD_UI_EXPORT_LINUX_H */
