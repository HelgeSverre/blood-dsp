#ifndef BLOOD_CLAP_A11Y_LINUX_H
#define BLOOD_CLAP_A11Y_LINUX_H

/*
 * Blood DSP — Linux AT-SPI2 / X11 Keyboard Accessibility Bridge
 *
 * Included directly by `shims/clap_entry/blood_clap_gui_linux.c` so Linux CLAP
 * and Direct VST3 plugins expose full keyboard parameter navigation (`Tab`,
 * `Shift+Tab`, arrows, `Home`/`End`, `Space`/`Enter`), formatted parameter
 * announcements (`blood_dsp_v1_param_format`), X11 `_BLOOD_A11Y_STATUS`
 * inspection properties, and runtime-loaded AT-SPI2 D-Bus signals via
 * `dlopen("libdbus-1.so.3")` with ZERO hard link dependencies.
 */

#if defined(__linux__)

#include "blood_dsp_a11y_v1.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef BLOOD_PLUGIN_MANIFEST_HEADER
#include "blood_plugin_profile.h"
#define BLOOD_LINUX_A11Y_HAS_MANIFEST 1
#else
#define BLOOD_LINUX_A11Y_HAS_MANIFEST 0
#endif

typedef struct BloodLinuxA11yItem {
    uint32_t index;
    uint32_t param_id;
    int32_t  param_slot;
    double   min_val;
    double   max_val;
    double   def_val;
    bool     is_stepped;
    bool     is_checkbox;
    char     name[128];
    char     identifier[128];
} BloodLinuxA11yItem;

/* Opaque libdbus-1 ABI bindings (loaded lazily via dlopen, zero -ldbus-1 dep). */
typedef struct BloodDBusConn BloodDBusConn;
typedef struct BloodDBusMsg  BloodDBusMsg;
typedef struct BloodDBusError {
    const char *name;
    const char *message;
    unsigned int flags;
    void *pad[4];
} BloodDBusError;
typedef struct BloodDBusIter {
    void *pad[16];
} BloodDBusIter;

typedef void           (*BloodDbusErrInitFn)(BloodDBusError *);
typedef void           (*BloodDbusErrFreeFn)(BloodDBusError *);
typedef BloodDBusConn *(*BloodDbusOpenFn)(const char *, BloodDBusError *);
typedef void           (*BloodDbusConnUnrefFn)(BloodDBusConn *);
typedef BloodDBusMsg  *(*BloodDbusNewSigFn)(const char *, const char *, const char *);
typedef void           (*BloodDbusMsgUnrefFn)(BloodDBusMsg *);
typedef void           (*BloodDbusIterInitFn)(BloodDBusMsg *, BloodDBusIter *);
typedef uint32_t       (*BloodDbusIterAppendFn)(BloodDBusIter *, int, const void *);
typedef uint32_t       (*BloodDbusSendFn)(BloodDBusConn *, BloodDBusMsg *, uint32_t *);
typedef void           (*BloodDbusFlushFn)(BloodDBusConn *);

typedef struct BloodLinuxA11yState {
    BloodLinuxA11yItem   *items;
    uint32_t              item_count;
    int32_t               focused_index;
    char                  last_announcement[256];
    bool                  dbus_probed;
    void                 *dbus_so;
    BloodDBusConn        *atspi_conn;
    BloodDbusConnUnrefFn  fn_conn_unref;
    BloodDbusNewSigFn     fn_new_sig;
    BloodDbusMsgUnrefFn   fn_msg_unref;
    BloodDbusIterInitFn   fn_iter_init;
    BloodDbusIterAppendFn fn_iter_append;
    BloodDbusSendFn       fn_send;
    BloodDbusFlushFn      fn_flush;
} BloodLinuxA11yState;

static inline void *linux_a11y_dlsym(void *so, const char *sym) {
    return so ? dlsym(so, sym) : NULL;
}

static void linux_a11y_dbus_probe(BloodLinuxA11yState *st) {
    if (!st || st->dbus_probed) return;
    st->dbus_probed = true;
    const char *addr = getenv("AT_SPI_BUS_ADDRESS");
    if (!addr || addr[0] == '\0') return;

    st->dbus_so = dlopen("libdbus-1.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!st->dbus_so) return;

    union { void *p; BloodDbusErrInitFn fn; } u_err_init = { linux_a11y_dlsym(st->dbus_so, "dbus_error_init") };
    union { void *p; BloodDbusErrFreeFn fn; } u_err_free = { linux_a11y_dlsym(st->dbus_so, "dbus_error_free") };
    union { void *p; BloodDbusOpenFn fn; } u_open = { linux_a11y_dlsym(st->dbus_so, "dbus_connection_open") };
    union { void *p; BloodDbusConnUnrefFn fn; } u_unref = { linux_a11y_dlsym(st->dbus_so, "dbus_connection_unref") };
    union { void *p; BloodDbusNewSigFn fn; } u_sig = { linux_a11y_dlsym(st->dbus_so, "dbus_message_new_signal") };
    union { void *p; BloodDbusMsgUnrefFn fn; } u_munref = { linux_a11y_dlsym(st->dbus_so, "dbus_message_unref") };
    union { void *p; BloodDbusIterInitFn fn; } u_iinit = { linux_a11y_dlsym(st->dbus_so, "dbus_message_iter_init_append") };
    union { void *p; BloodDbusIterAppendFn fn; } u_iapp = { linux_a11y_dlsym(st->dbus_so, "dbus_message_iter_append_basic") };
    union { void *p; BloodDbusSendFn fn; } u_send = { linux_a11y_dlsym(st->dbus_so, "dbus_connection_send") };
    union { void *p; BloodDbusFlushFn fn; } u_flush = { linux_a11y_dlsym(st->dbus_so, "dbus_connection_flush") };

    if (!u_err_init.fn || !u_err_free.fn || !u_open.fn || !u_unref.fn || !u_sig.fn
        || !u_munref.fn || !u_iinit.fn || !u_iapp.fn || !u_send.fn || !u_flush.fn) {
        dlclose(st->dbus_so);
        st->dbus_so = NULL;
        return;
    }

    BloodDBusError err;
    memset(&err, 0, sizeof(err));
    u_err_init.fn(&err);
    BloodDBusConn *conn = u_open.fn(addr, &err);
    u_err_free.fn(&err);
    if (!conn) {
        dlclose(st->dbus_so);
        st->dbus_so = NULL;
        return;
    }

    st->atspi_conn     = conn;
    st->fn_conn_unref  = u_unref.fn;
    st->fn_new_sig     = u_sig.fn;
    st->fn_msg_unref   = u_munref.fn;
    st->fn_iter_init   = u_iinit.fn;
    st->fn_iter_append = u_iapp.fn;
    st->fn_send        = u_send.fn;
    st->fn_flush       = u_flush.fn;
}

static BloodLinuxA11yState *linux_a11y_state(BloodClapGuiLinux *g) {
    return g ? (BloodLinuxA11yState *)g->a11y_opaque : NULL;
}

static void linux_a11y_emit_signal(BloodClapGuiLinux *g, const char *signal_name, const char *detail, const char *text) {
    BloodLinuxA11yState *st = linux_a11y_state(g);
    if (!g || !st) return;
    if (text) {
        snprintf(st->last_announcement, sizeof(st->last_announcement), "%s", text);
        if (g->dpy && g->win) {
            Atom prop = XInternAtom(g->dpy, "_BLOOD_A11Y_STATUS", False);
            Atom utf8 = XInternAtom(g->dpy, "UTF8_STRING", False);
            XChangeProperty(
                g->dpy, g->win, prop, utf8, 8, PropModeReplace,
                (const unsigned char *)st->last_announcement, (int)strlen(st->last_announcement)
            );
            XFlush(g->dpy);
        }
    }

    linux_a11y_dbus_probe(st);
    if (!st->atspi_conn || !st->fn_new_sig || !st->fn_iter_init || !st->fn_iter_append
        || !st->fn_send || !st->fn_flush || !st->fn_msg_unref) {
        return;
    }
    BloodDBusMsg *msg = st->fn_new_sig(
        "/org/a11y/atspi/accessible/root",
        "org.a11y.atspi.Event.Object",
        signal_name
    );
    if (!msg) return;
    BloodDBusIter it;
    memset(&it, 0, sizeof(it));
    st->fn_iter_init(msg, &it);
    const char *d = detail ? detail : "";
    int32_t d1 = (int32_t)st->focused_index;
    int32_t d2 = 0;
    const char *msg_text = text ? text : "";
    /* DBUS_TYPE_STRING='s', DBUS_TYPE_INT32='i' */
    st->fn_iter_append(&it, 's', &d);
    st->fn_iter_append(&it, 'i', &d1);
    st->fn_iter_append(&it, 'i', &d2);
    st->fn_iter_append(&it, 's', &msg_text);
    st->fn_send(st->atspi_conn, msg, NULL);
    st->fn_flush(st->atspi_conn);
    st->fn_msg_unref(msg);
}

#if BLOOD_LINUX_A11Y_HAS_MANIFEST
static const BloodPluginProfile *linux_a11y_resolve_profile(const char *plugin_name) {
    if (BLOOD_PLUGIN_PROFILE_COUNT == 0u) return NULL;
    if (plugin_name && plugin_name[0] != '\0') {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
            if (kBloodPlugins[i].name && strcmp(kBloodPlugins[i].name, plugin_name) == 0) {
                return &kBloodPlugins[i];
            }
        }
    }
    return &kBloodPlugins[0];
}

static const BloodParamMeta *linux_a11y_find_meta(const BloodPluginProfile *pr, uint32_t pid) {
    if (!pr || !pr->params || pr->param_count == 0u) return NULL;
    if (pid < pr->param_count && pr->params[pid].id == pid) return &pr->params[pid];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == pid) return &pr->params[i];
    }
    return NULL;
}
#endif

static void blood_linux_a11y_init(BloodClapGuiLinux *g) {
    if (!g) return;
    BloodLinuxA11yState *st = (BloodLinuxA11yState *)calloc(1, sizeof(BloodLinuxA11yState));
    if (!st) return;
    g->a11y_opaque = st;
    st->focused_index = -1;

#if defined(BLOOD_UI_HAS_A11Y_TREE)
    {
        BloodA11yNodeV1 *nodes = (BloodA11yNodeV1 *)calloc(256u, sizeof(BloodA11yNodeV1));
        uint8_t *txt = (uint8_t *)calloc(16384u, 1u);
        if (nodes && txt) {
            uint32_t nlen = 0u, tlen = 0u;
            gui_lock(g);
            int32_t rc = blood_dsp_v1_gui_build_a11y(
                g->shared_handle, nodes, 256u, &nlen, txt, 16384u, &tlen
            );
            gui_unlock(g);
            if (rc > 0 && nlen > 0u) {
                st->items = (BloodLinuxA11yItem *)calloc(nlen, sizeof(BloodLinuxA11yItem));
                if (st->items) {
                    uint32_t out_n = 0u;
                    for (uint32_t i = 0u; i < nlen; ++i) {
                        if (nodes[i].param_id < 0) continue;
                        BloodLinuxA11yItem *it = &st->items[out_n];
                        it->index = out_n;
                        it->param_id = (uint32_t)nodes[i].param_id;
                        it->param_slot = -1;
                        for (uint32_t s = 0u; s < g->param_count; ++s) {
                            if (g->param_ids && g->param_ids[s] == it->param_id) {
                                it->param_slot = (int32_t)s;
                                break;
                            }
                        }
                        it->min_val = nodes[i].min_val;
                        it->max_val = (nodes[i].max_val > nodes[i].min_val) ? nodes[i].max_val : (nodes[i].min_val + 1.0);
                        it->def_val = nodes[i].cur_val;
                        it->is_stepped = (nodes[i].flags & BLOOD_A11Y_FLAG_STEPPED) != 0u;
                        it->is_checkbox = (nodes[i].role == BLOOD_A11Y_ROLE_TOGGLE);
                        if (nodes[i].label_len > 0u && nodes[i].label_off + nodes[i].label_len <= tlen) {
                            size_t cpy = nodes[i].label_len < sizeof(it->name) - 1u ? nodes[i].label_len : sizeof(it->name) - 1u;
                            memcpy(it->name, txt + nodes[i].label_off, cpy);
                            it->name[cpy] = '\0';
                        } else {
                            snprintf(it->name, sizeof(it->name), "Parameter %u", it->param_id);
                        }
                        snprintf(it->identifier, sizeof(it->identifier), "param_%u", it->param_id);
                        out_n++;
                    }
                    st->item_count = out_n;
                }
            }
        }
        free(nodes);
        free(txt);
        if (st->item_count > 0u) return;
    }
#endif

#if BLOOD_LINUX_A11Y_HAS_MANIFEST
    const BloodPluginProfile *pr = linux_a11y_resolve_profile(g->plugin_name);
#endif
    uint32_t count = g->param_count;
#if BLOOD_LINUX_A11Y_HAS_MANIFEST
    if (count == 0u && pr) count = pr->param_count;
#endif
    if (count == 0u) return;

    st->items = (BloodLinuxA11yItem *)calloc(count, sizeof(BloodLinuxA11yItem));
    if (!st->items) return;
    st->item_count = count;

    for (uint32_t i = 0u; i < count; ++i) {
        BloodLinuxA11yItem *it = &st->items[i];
        it->index = i;
        it->param_id = (g->param_ids && i < g->param_count) ? g->param_ids[i] : i;
        it->param_slot = (i < g->param_count) ? (int32_t)i : -1;
        it->min_val = 0.0;
        it->max_val = 1.0;
        it->def_val = 0.0;
        snprintf(it->name, sizeof(it->name), "Parameter %u", it->param_id);
        snprintf(it->identifier, sizeof(it->identifier), "param_%u", it->param_id);
#if BLOOD_LINUX_A11Y_HAS_MANIFEST
        const BloodParamMeta *pm = linux_a11y_find_meta(pr, it->param_id);
        if (pm) {
            it->min_val = pm->min_val;
            it->max_val = pm->max_val;
            it->def_val = pm->def_val;
            it->is_stepped = pm->is_stepped;
            it->is_checkbox = (pm->is_stepped && pm->min_val == 0.0 && pm->max_val == 1.0);
            if (pm->name && pm->name[0]) snprintf(it->name, sizeof(it->name), "%s", pm->name);
            if (pm->symbol && pm->symbol[0]) snprintf(it->identifier, sizeof(it->identifier), "%s", pm->symbol);
        }
#endif
    }
}

static void blood_linux_a11y_destroy(BloodClapGuiLinux *g) {
    BloodLinuxA11yState *st = linux_a11y_state(g);
    if (!st) return;
    if (st->atspi_conn && st->fn_conn_unref) {
        st->fn_conn_unref(st->atspi_conn);
        st->atspi_conn = NULL;
    }
    if (st->dbus_so) {
        dlclose(st->dbus_so);
        st->dbus_so = NULL;
    }
    free(st->items);
    free(st);
    g->a11y_opaque = NULL;
}

static uint32_t blood_linux_a11y_count(BloodClapGuiLinux *g) {
    BloodLinuxA11yState *st = linux_a11y_state(g);
    return st ? st->item_count : 0u;
}

static double linux_a11y_read_param(BloodClapGuiLinux *g, const BloodLinuxA11yItem *it) {
    if (!g || !it) return 0.0;
    double val = it->def_val;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_param_get(g->shared_handle, it->param_id, &val);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    gui_unlock(g);
    if (rc != BLOOD_OK || trap != 0 || !isfinite(val)) return it->def_val;
    return val;
}

static void linux_a11y_format_announcement(
    BloodClapGuiLinux *g,
    const BloodLinuxA11yItem *it,
    double val,
    char *dst,
    size_t cap
) {
    char vbuf[96] = {0};
    gui_lock(g);
    int32_t rc = blood_dsp_v1_param_format(
        g->shared_handle, it->param_id, val, (uint8_t *)vbuf, (uint32_t)sizeof(vbuf)
    );
    gui_unlock(g);
    if (rc != BLOOD_OK || vbuf[0] == '\0') {
        snprintf(vbuf, sizeof(vbuf), it->is_stepped ? "%.0f" : "%.3f", val);
    }
    snprintf(dst, cap, "%s: %s", it->name, vbuf);
}

static bool blood_linux_a11y_handle_key(BloodClapGuiLinux *g, KeySym ks, uint32_t mods) {
    BloodLinuxA11yState *st = linux_a11y_state(g);
    if (!g || !st || !st->items || st->item_count == 0u) return false;
    uint32_t n = st->item_count;

    if (ks == XK_Tab || ks == XK_ISO_Left_Tab) {
        bool shift = (ks == XK_ISO_Left_Tab) || ((mods & 1u) != 0u);
        int32_t cur = st->focused_index;
        int32_t next = (cur < 0)
            ? (shift ? (int32_t)(n - 1u) : 0)
            : (shift ? (int32_t)((cur + (int32_t)n - 1) % (int32_t)n) : (int32_t)((cur + 1) % (int32_t)n));
        st->focused_index = next;
        const BloodLinuxA11yItem *it = &st->items[(uint32_t)next];
        double val = linux_a11y_read_param(g, it);
        char msg[256];
        linux_a11y_format_announcement(g, it, val, msg, sizeof(msg));
        linux_a11y_emit_signal(g, "StateChanged", "focused", msg);
        return true;
    }

    if (st->focused_index < 0 || (uint32_t)st->focused_index >= n) return false;
    const BloodLinuxA11yItem *it = &st->items[(uint32_t)st->focused_index];
    double val = linux_a11y_read_param(g, it);
    bool fine = (mods & 1u) != 0u;
    double step = it->is_stepped ? 1.0 : ((it->max_val - it->min_val) * (fine ? 0.01 : 0.05));
    if (step <= 0.0) step = 0.05;

    double target = val;
    bool handled = true;
    if (ks == XK_Up || ks == XK_Right) target = val + step;
    else if (ks == XK_Down || ks == XK_Left) target = val - step;
    else if (ks == XK_Home) target = it->min_val;
    else if (ks == XK_End) target = it->max_val;
    else if (ks == XK_space || ks == XK_Return) {
        if (it->is_checkbox) {
            double mid = 0.5 * (it->min_val + it->max_val);
            target = (val >= mid) ? it->min_val : it->max_val;
        } else {
            target = it->def_val;
        }
    } else {
        handled = false;
    }
    if (!handled) return false;

    double next = it->is_stepped ? floor(target + 0.5) : target;
    if (it->max_val > it->min_val) {
        if (next < it->min_val) next = it->min_val;
        if (next > it->max_val) next = it->max_val;
    }

    double applied = next;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_param_set(g->shared_handle, it->param_id, next);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    if (rc == BLOOD_OK && trap == 0) {
        double rb = next;
        if (blood_dsp_v1_param_get(g->shared_handle, it->param_id, &rb) == BLOOD_OK
            && BLOOD_RT_LAST_TRAP_CODE() == 0 && isfinite(rb)) {
            applied = rb;
        }
    }
    gui_unlock(g);
    if (rc != BLOOD_OK || trap != 0) return false;

    if (it->param_slot >= 0 && g->last_param_vals && (uint32_t)it->param_slot < g->param_count) {
        g->last_param_vals[it->param_slot] = applied;
    }
    g->has_last_touched_param = true;
    g->last_touched_param_id = it->param_id;
    if (g->param_cb) {
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN, it->param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, it->param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_END, it->param_id, applied);
    }

    char msg[256];
    linux_a11y_format_announcement(g, it, applied, msg, sizeof(msg));
    linux_a11y_emit_signal(g, "PropertyChange", "accessible-value", msg);
    return true;
}

#endif /* __linux__ */
#endif /* BLOOD_CLAP_A11Y_LINUX_H */
