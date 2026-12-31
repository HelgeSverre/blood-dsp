#ifndef BLOOD_UI_FILE_H
#define BLOOD_UI_FILE_H

/*
 * Blood DSP — file input shared by every native editor host (standalone, CLAP/VST3/AU, LV2 UI).
 *
 * A plugin that defines `Shared.gui_file` lists the extensions it takes in its manifest
 * ("file_types": ["wav"]). `blood-dsp embed-assets` turns that into
 *
 *     #define BLOOD_PLUGIN_FILE_INPUT 1
 *     #define BLOOD_PLUGIN_FILE_TYPES "wav,wave"
 *
 * inside the generated `blood_plugin_assets.h`, which this header picks up when it is on the
 * include path. Hosts then compile in drag and drop, the open dialog and the `--file` action.
 * Without the define (or with a build that passes neither the header nor `-DBLOOD_PLUGIN_FILE_INPUT=1`)
 * nothing here is compiled and the two optional exports are never referenced.
 *
 * Every path into the plugin funnels through `blood_ui_file_deliver_path`:
 *   drop (NSDraggingDestination / XDND / IDropTarget, WM_DROPFILES) -> path -> deliver
 *   open dialog (NSOpenPanel / zenity, kdialog / IFileOpenDialog)     -> path -> deliver
 *   `--file <path>` on a standalone                                    -> path -> deliver
 *
 * Test hooks, read from the environment (all platforms):
 *   BLOOD_FILE_LOG=1               print one line per delivery to stderr
 *   BLOOD_FILE_DIALOG_RESULT=path  an open-dialog request returns this path without showing a dialog
 *   BLOOD_FILE_DIALOG_CMD=command  (Linux) run this instead of zenity/kdialog; it prints the path
 */

#if !defined(BLOOD_PLUGIN_FILE_INPUT) && defined(__has_include)
#if __has_include("blood_plugin_assets.h")
#include "blood_plugin_assets.h"
#endif
#endif

#ifdef BLOOD_PLUGIN_FILE_INPUT

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blood_dsp_ui_v1.h"

#ifdef _WIN32
#include <windows.h>
#endif

#ifndef BLOOD_PLUGIN_FILE_TYPES
#define BLOOD_PLUGIN_FILE_TYPES "*"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Result of one delivery attempt. */
enum {
    BLOOD_FILE_ACCEPTED   = 1,
    BLOOD_FILE_REJECTED   = 0,   /* the plugin said no */
    BLOOD_FILE_BAD_TYPE   = -1,  /* extension not in the plugin's list */
    BLOOD_FILE_UNREADABLE = -2,  /* missing, empty, a directory, or an I/O error */
    BLOOD_FILE_TOO_LARGE  = -3   /* over BLOOD_FILE_MAX_BYTES */
};

static inline int blood_ui_file_log_enabled(void) {
    const char *v = getenv("BLOOD_FILE_LOG");
    return v && v[0] && v[0] != '0';
}

static inline char blood_ui_file_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

/* The part of `path` after the last separator. */
static inline const char *blood_ui_file_basename(const char *path) {
    const char *base = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base;
}

/* True when `name` ends in one of the comma-separated extensions in `types` ("*" takes anything). */
static inline int blood_ui_file_type_ok_in(const char *name, const char *types) {
    if (!name || !types) return 0;
    const char *base = blood_ui_file_basename(name);
    const char *dot = strrchr(base, '.');
    const char *ext = (dot && dot[1]) ? dot + 1 : "";
    const char *t = types;
    while (*t) {
        const char *end = t;
        while (*end && *end != ',') ++end;
        size_t len = (size_t)(end - t);
        if (len == 1u && t[0] == '*') return 1;
        if (len > 0u && strlen(ext) == len) {
            size_t i = 0u;
            while (i < len && blood_ui_file_lower(ext[i]) == blood_ui_file_lower(t[i])) ++i;
            if (i == len) return 1;
        }
        t = (*end == ',') ? end + 1 : end;
    }
    return 0;
}

static inline int blood_ui_file_type_ok(const char *name) {
    return blood_ui_file_type_ok_in(name, BLOOD_PLUGIN_FILE_TYPES);
}

static inline const char *blood_ui_file_result_name(int rc) {
    switch (rc) {
        case BLOOD_FILE_ACCEPTED:   return "accepted";
        case BLOOD_FILE_REJECTED:   return "rejected";
        case BLOOD_FILE_BAD_TYPE:   return "bad-type";
        case BLOOD_FILE_UNREADABLE: return "unreadable";
        case BLOOD_FILE_TOO_LARGE:  return "too-large";
        default:                    return "error";
    }
}

/* Hands bytes that are already in memory to the plugin. `via` names the route for the log. */
static inline int blood_ui_file_deliver_bytes(
    uint64_t shared_handle, const char *name, const uint8_t *data, uint32_t len, const char *via
) {
    const char *base = blood_ui_file_basename(name ? name : "");
    int rc;
    if (!data || len == 0u) {
        rc = BLOOD_FILE_UNREADABLE;
    } else if (len > BLOOD_FILE_MAX_BYTES) {
        rc = BLOOD_FILE_TOO_LARGE;
    } else if (!blood_ui_file_type_ok(base)) {
        rc = BLOOD_FILE_BAD_TYPE;
    } else {
        int32_t got = blood_dsp_v1_gui_file(shared_handle, (const uint8_t *)base, (uint32_t)strlen(base), data, len);
        rc = (got > 0) ? BLOOD_FILE_ACCEPTED : BLOOD_FILE_REJECTED;
    }
    if (blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] via=%s name=\"%s\" bytes=%u result=%s\n",
                via ? via : "?", base, (unsigned)len, blood_ui_file_result_name(rc));
        fflush(stderr);
    }
    return rc;
}

static inline FILE *blood_ui_file_open_utf8(const char *path) {
#ifdef _WIN32
    FILE *f = NULL;
    /* Every caller passes UTF-8. Invalid input is refused, never opened under a substituted name. */
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (n <= 0) return NULL;
    wchar_t *wpath = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!wpath) return NULL;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wpath, n) <= 0 || _wfopen_s(&f, wpath, L"rb") != 0) f = NULL;
    free(wpath);
    return f;
#else
    return fopen(path, "rb");
#endif
}

/* Reads the file at `path` (UTF-8) and hands it to the plugin. Returns a BLOOD_FILE_* code. */
static inline int blood_ui_file_deliver_path(uint64_t shared_handle, const char *path, const char *via) {
    int rc = BLOOD_FILE_UNREADABLE;
    uint8_t *buf = NULL;
    int64_t size = 0;
    FILE *f = NULL;
    if (!path || !path[0]) goto report;
    if (!blood_ui_file_type_ok(path)) { rc = BLOOD_FILE_BAD_TYPE; goto report; }
    f = blood_ui_file_open_utf8(path);
    if (!f) goto report;
#if defined(_WIN32)
    if (_fseeki64(f, 0, SEEK_END) != 0) goto report;
    size = (int64_t)_ftelli64(f);
#else
    if (fseeko(f, 0, SEEK_END) != 0) goto report;
    size = (int64_t)ftello(f);
#endif
    if (size <= 0) goto report;
    if ((uint64_t)size > (uint64_t)BLOOD_FILE_MAX_BYTES) { rc = BLOOD_FILE_TOO_LARGE; goto report; }
#if defined(_WIN32)
    if (_fseeki64(f, 0, SEEK_SET) != 0) goto report;
#else
    if (fseeko(f, 0, SEEK_SET) != 0) goto report;
#endif
    buf = (uint8_t *)malloc((size_t)size);
    if (!buf) goto report;
    if (fread(buf, 1u, (size_t)size, f) != (size_t)size) goto report;
    fclose(f);
    f = NULL;
    rc = blood_ui_file_deliver_bytes(shared_handle, path, buf, (uint32_t)size, via);
    free(buf);
    return rc;

report:
    if (f) fclose(f);
    free(buf);
    if (blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] via=%s name=\"%s\" bytes=0 result=%s\n",
                via ? via : "?", blood_ui_file_basename(path ? path : ""), blood_ui_file_result_name(rc));
        fflush(stderr);
    }
    return rc;
}

static inline int blood_ui_file_hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/*
 * Turns one `file://` URI (as in a text/uri-list drop) into a local path: strips the scheme and an
 * empty or `localhost` authority, decodes %XX. Returns 1 on success; 0 for other schemes, remote
 * hosts, an embedded NUL (%00) or a path that does not fit `cap`. `len` excludes any line ending.
 */
static inline int blood_ui_file_uri_to_path(const char *uri, size_t len, char *out, size_t cap) {
    static const char scheme[] = "file://";
    if (!uri || !out || cap == 0u) return 0;
    const char *p = uri;
    const char *end = uri + len;
    if (len < sizeof(scheme) - 1u) return 0;
    for (size_t i = 0u; i < sizeof(scheme) - 1u; ++i) {
        if (blood_ui_file_lower(p[i]) != scheme[i]) return 0;
    }
    p += sizeof(scheme) - 1u;
    if (p < end && *p != '/') {
        static const char local[] = "localhost";
        size_t hl = sizeof(local) - 1u;
        if ((size_t)(end - p) < hl || p[hl] != '/') return 0;
        for (size_t i = 0u; i < hl; ++i) {
            if (blood_ui_file_lower(p[i]) != local[i]) return 0;
        }
        p += hl;
    }
    size_t o = 0u;
    while (p < end) {
        char c = *p++;
        if (c == '%') {
            if (end - p < 2) return 0;
            int hi = blood_ui_file_hex(p[0]);
            int lo = blood_ui_file_hex(p[1]);
            if (hi < 0 || lo < 0) return 0;
            c = (char)((hi << 4) | lo);
            p += 2;
            if (c == '\0') return 0;
        }
        if (o + 1u >= cap) return 0;
        out[o++] = c;
    }
    out[o] = '\0';
    return o > 0u;
}

/*
 * Delivers the first acceptable file of a text/uri-list payload (CRLF or LF separated; lines
 * starting with '#' are comments). Returns the BLOOD_FILE_* code of that file, or
 * BLOOD_FILE_BAD_TYPE when no line names a local file of an accepted type.
 */
static inline int blood_ui_file_deliver_uri_list(uint64_t shared_handle, const char *data, size_t len, const char *via) {
    size_t i = 0u;
    while (i < len) {
        size_t start = i;
        while (i < len && data[i] != '\n' && data[i] != '\r') ++i;
        size_t line_len = i - start;
        while (i < len && (data[i] == '\n' || data[i] == '\r')) ++i;
        if (line_len == 0u || data[start] == '#') continue;
        char path[4096];
        if (!blood_ui_file_uri_to_path(data + start, line_len, path, sizeof(path))) continue;
        if (!blood_ui_file_type_ok(path)) continue;
        return blood_ui_file_deliver_path(shared_handle, path, via);
    }
    if (blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] via=%s name=\"\" bytes=0 result=bad-type\n", via ? via : "?");
        fflush(stderr);
    }
    return BLOOD_FILE_BAD_TYPE;
}

/*
 * The path a test wants an open-dialog request to return (UTF-8), or NULL to show the real dialog.
 * On Windows the variable is read as UTF-16: `getenv` would hand back the ANSI code page's bytes,
 * which are not UTF-8 and lose every character that code page lacks.
 */
static inline const char *blood_ui_file_dialog_override(void) {
#ifdef _WIN32
    static char utf8[4096];
    wchar_t wide[2048];
    DWORD n = GetEnvironmentVariableW(L"BLOOD_FILE_DIALOG_RESULT", wide, (DWORD)(sizeof(wide) / sizeof(wide[0])));
    if (n == 0u || n >= (DWORD)(sizeof(wide) / sizeof(wide[0]))) return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8, (int)sizeof(utf8), NULL, NULL) <= 1) return NULL;
    return utf8;
#else
    const char *v = getenv("BLOOD_FILE_DIALOG_RESULT");
    return (v && v[0]) ? v : NULL;
#endif
}

/*
 * Polls the plugin for an open-dialog request. Returns:
 *   0  nothing requested
 *   1  requested: the caller must show its dialog and deliver the result
 *   2  requested and already answered from BLOOD_FILE_DIALOG_RESULT (tests, headless runs)
 */
static inline int blood_ui_file_poll_request(uint64_t shared_handle) {
    if (blood_dsp_v1_gui_take_file_request(shared_handle) <= 0) return 0;
    const char *forced = blood_ui_file_dialog_override();
    if (forced) {
        blood_ui_file_deliver_path(shared_handle, forced, "dialog");
        return 2;
    }
    return 1;
}

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_PLUGIN_FILE_INPUT */
#endif /* BLOOD_UI_FILE_H */
