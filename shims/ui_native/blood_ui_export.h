#ifndef BLOOD_UI_EXPORT_H
#define BLOOD_UI_EXPORT_H

/*
 * Blood DSP — editor export shared by every native editor host (standalone, CLAP/VST3/AU, LV2 UI).
 *
 * A plugin whose Shared struct has `pub exports: blood_dsp_ui.export.ExportSlot` sets
 * "editor_export": true in its manifest. `blood-dsp embed-assets` turns that into
 *
 *     #define BLOOD_PLUGIN_EXPORT 1
 *
 * inside the generated `blood_plugin_assets.h`, which this header picks up when it is on the
 * include path. Hosts then poll the editor once a frame and do the platform's part:
 *   clipboard text -> NSPasteboard / CF_UNICODETEXT / wl-copy, xclip or xsel as a helper process
 *   file to save   -> NSSavePanel / IFileSaveDialog / zenity, qarma or kdialog as a helper process
 * Without the define nothing here is compiled and the two optional exports are never referenced.
 *
 * Test hooks, read from the environment (all platforms):
 *   BLOOD_EXPORT_LOG=1                  print one line per export to stderr
 *   BLOOD_EXPORT_SAVE_RESULT=path       a save request is written to this path without a dialog
 *   BLOOD_EXPORT_CLIPBOARD_FILE=path    clipboard text is written to this file; the system
 *                                       clipboard is left alone
 *   BLOOD_EXPORT_DIALOG_CMD=command     (Linux) run this instead of zenity/kdialog; it prints the path
 *   BLOOD_EXPORT_CLIPBOARD_CMD=command  (Linux) run this instead of wl-copy/xclip/xsel; it reads stdin
 */

#if !defined(BLOOD_PLUGIN_EXPORT) && defined(__has_include)
#if __has_include("blood_plugin_assets.h")
#include "blood_plugin_assets.h"
#endif
#endif

#ifdef BLOOD_PLUGIN_EXPORT

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blood_dsp_ui_v1.h"

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* How one export ended. */
enum {
    BLOOD_EXPORT_COPIED    = 1,
    BLOOD_EXPORT_SAVED     = 2,
    BLOOD_EXPORT_CANCELLED = 0,
    BLOOD_EXPORT_FAILED    = -1
};

/* One export taken from the plugin. `name` and `data` are owned: release with blood_ui_export_free. */
typedef struct BloodUiExport {
    uint32_t kind;                              /* BLOOD_EXPORT_CLIPBOARD_TEXT or BLOOD_EXPORT_SAVE_FILE */
    char     name[BLOOD_EXPORT_NAME_MAX + 1u];  /* suggested base name, NUL-terminated; "" for text */
    uint8_t *data;                              /* `len` bytes followed by one NUL */
    uint32_t len;
} BloodUiExport;

static inline void blood_ui_export_free(BloodUiExport *e) {
    if (!e) return;
    free(e->data);
    e->data = NULL;
    e->len = 0u;
    e->kind = BLOOD_EXPORT_NONE;
}

static inline int blood_ui_export_log_enabled(void) {
    const char *v = getenv("BLOOD_EXPORT_LOG");
    return v && v[0] && v[0] != '0';
}

static inline const char *blood_ui_export_result_name(int rc) {
    switch (rc) {
        case BLOOD_EXPORT_COPIED:    return "copied";
        case BLOOD_EXPORT_SAVED:     return "saved";
        case BLOOD_EXPORT_CANCELLED: return "cancelled";
        default:                     return "failed";
    }
}

/* The one line a finished export prints. `path` is where a file went (NULL for the clipboard). */
static inline void blood_ui_export_log(const BloodUiExport *e, int rc, const char *path) {
    if (!blood_ui_export_log_enabled() || !e) return;
    if (e->kind == BLOOD_EXPORT_SAVE_FILE) {
        fprintf(stderr, "[blood-export] kind=save name=\"%s\" bytes=%u result=%s path=\"%s\"\n",
                e->name, (unsigned)e->len, blood_ui_export_result_name(rc), path ? path : "");
    } else {
        fprintf(stderr, "[blood-export] kind=clipboard name=\"\" bytes=%u result=%s\n",
                (unsigned)e->len, blood_ui_export_result_name(rc));
    }
    fflush(stderr);
}

/* A suggested name comes from the plugin: reduce it to a plain base name before it meets a dialog. */
static inline void blood_ui_export_sanitise_name(char *name) {
    char *base = name;
    for (char *p = name; *p; ++p) {
        if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
    }
    size_t o = 0u;
    for (char *p = base; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c < 32u || c == 127u) continue;
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') c = '_';
        if (o == 0u && (c == '.' || c == '-')) continue;
        name[o++] = (char)c;
    }
    name[o] = '\0';
    if (o == 0u) {
        /* Nothing usable: fall back to a neutral name. */
        memcpy(name, "export", 7u);
    }
}

/* The extension of `name` without the dot when it consists only of [A-Za-z0-9_-], else "". */
static inline const char *blood_ui_export_extension(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name || !dot[1]) return "";
    for (const char *p = dot + 1; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
              || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return "";
    }
    return dot + 1;
}

static inline FILE *blood_ui_export_open_utf8(const char *path) {
#ifdef _WIN32
    FILE *f = NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *wpath = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!wpath) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wpath, n) <= 0 || _wfopen_s(&f, wpath, L"wb") != 0) f = NULL;
    free(wpath);
    return f;
#else
    return fopen(path, "wb");
#endif
}

/* Writes `len` bytes to `path` (UTF-8). Returns 1 on success. */
static inline int blood_ui_export_write_path(const char *path, const uint8_t *data, uint32_t len) {
    if (!path || !path[0]) return 0;
    FILE *f = blood_ui_export_open_utf8(path);
    if (!f) return 0;
    int ok = (len == 0u) || (data && fwrite(data, 1u, (size_t)len, f) == (size_t)len);
    if (fclose(f) != 0) ok = 0;
    return ok;
}

/* Reads one environment variable as UTF-8 into `out`. Returns 1 when it is set and not empty. */
static inline int blood_ui_export_env(const char *name, char *out, size_t cap) {
#ifdef _WIN32
    wchar_t wname[64];
    wchar_t wide[2048];
    size_t nl = strlen(name);
    if (nl + 1u > sizeof(wname) / sizeof(wname[0])) return 0;
    for (size_t i = 0u; i <= nl; ++i) wname[i] = (wchar_t)(unsigned char)name[i];
    DWORD n = GetEnvironmentVariableW(wname, wide, (DWORD)(sizeof(wide) / sizeof(wide[0])));
    if (n == 0u || n >= (DWORD)(sizeof(wide) / sizeof(wide[0]))) return 0;
    return WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, (int)cap, NULL, NULL) > 1;
#else
    const char *v = getenv(name);
    if (!v || !v[0] || strlen(v) + 1u > cap) return 0;
    memcpy(out, v, strlen(v) + 1u);
    return 1;
#endif
}

/* Finishes a save once a path is known (NULL: the user cancelled). Logs and returns the result. */
static inline int blood_ui_export_finish_save(const BloodUiExport *e, const char *path) {
    int rc;
    if (!path || !path[0]) rc = BLOOD_EXPORT_CANCELLED;
    else rc = blood_ui_export_write_path(path, e->data, e->len) ? BLOOD_EXPORT_SAVED : BLOOD_EXPORT_FAILED;
    blood_ui_export_log(e, rc, path);
    return rc;
}

/* Takes the waiting export out of the plugin. Returns 1 and fills `out`, or 0 when nothing waits. */
static inline int blood_ui_export_take(uint64_t shared_handle, BloodUiExport *out) {
    uint32_t kind = 0u, name_len = 0u, len = 0u;
    memset(out, 0, sizeof(*out));
    if (blood_dsp_v1_gui_peek_export(shared_handle, &kind, &name_len, &len) <= 0) return 0;
    if (kind == BLOOD_EXPORT_NONE) return 0;
    uint8_t *data = NULL;
    int valid_kind = (kind == BLOOD_EXPORT_CLIPBOARD_TEXT || kind == BLOOD_EXPORT_SAVE_FILE);
    int ok = valid_kind && name_len <= BLOOD_EXPORT_NAME_MAX && len <= BLOOD_EXPORT_MAX_BYTES;
    if (ok) {
        data = (uint8_t *)malloc((size_t)len + 1u);
        ok = data != NULL;
    }
    if (ok) {
        ok = blood_dsp_v1_gui_take_export(shared_handle, (uint8_t *)out->name, name_len, data, len) > 0;
    }
    if (!ok) {
        /* Invalid kind, too large, out of memory, or failed take: discard without allocating so
         * the editor is not asked again every frame. */
        (void)blood_dsp_v1_gui_take_export(shared_handle, NULL, 0u, NULL, 0u);
        free(data);
        if (blood_ui_export_log_enabled()) {
            const char *kname = (kind == BLOOD_EXPORT_SAVE_FILE) ? "save"
                              : (kind == BLOOD_EXPORT_CLIPBOARD_TEXT ? "clipboard" : "unknown");
            fprintf(stderr, "[blood-export] kind=%s name=\"\" bytes=%u result=failed\n",
                    kname, (unsigned)len);
            fflush(stderr);
        }
        return 0;
    }
    out->name[name_len] = '\0';
    data[len] = 0u;
    out->kind = kind;
    out->data = data;
    out->len = len;
    if (kind == BLOOD_EXPORT_SAVE_FILE) blood_ui_export_sanitise_name(out->name);
    else out->name[0] = '\0';
    return 1;
}

/*
 * Polls the plugin for an export. Returns:
 *   0  nothing waits
 *   1  `out` holds the export: the caller does the platform part (clipboard or save dialog),
 *      logs through blood_ui_export_log / blood_ui_export_finish_save and frees it
 *   2  taken and already answered from BLOOD_EXPORT_CLIPBOARD_FILE / BLOOD_EXPORT_SAVE_RESULT
 *      (tests, headless runs); `out` is empty
 */
static inline int blood_ui_export_poll(uint64_t shared_handle, BloodUiExport *out) {
    char forced[4096];
    if (!blood_ui_export_take(shared_handle, out)) return 0;
    if (out->kind == BLOOD_EXPORT_SAVE_FILE) {
        if (!blood_ui_export_env("BLOOD_EXPORT_SAVE_RESULT", forced, sizeof(forced))) return 1;
        (void)blood_ui_export_finish_save(out, forced);
    } else {
        if (!blood_ui_export_env("BLOOD_EXPORT_CLIPBOARD_FILE", forced, sizeof(forced))) return 1;
        blood_ui_export_log(out, blood_ui_export_write_path(forced, out->data, out->len) ? BLOOD_EXPORT_COPIED : BLOOD_EXPORT_FAILED, NULL);
    }
    blood_ui_export_free(out);
    return 2;
}

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_PLUGIN_EXPORT */
#endif /* BLOOD_UI_EXPORT_H */
