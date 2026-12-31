#if defined(__linux__)

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "blood_clap_gui_linux.h"
#include "blood_dsp_v1.h"
#include "blood_ui_linux.h"
#include "blood_ui_file_linux.h"
#include "blood_ui_export_linux.h"
#ifdef BLOOD_PLUGIN_HW_MIDI
#include "blood_midi_hw_linux.h"
#endif

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define LINUX_GUI_MAX_CMDS 16384u
#define LINUX_GUI_MAX_SEGS 65536u
#define LINUX_GUI_MAX_TEXT 65536u

struct BloodClapGuiLinux {
    uint64_t              shared_handle;
    pthread_mutex_t      *shared_mutex;
    char                  plugin_name[128];
    uint32_t              logical_w;
    uint32_t              logical_h;
    atomic_uint           cur_w;
    atomic_uint           cur_h;
    atomic_bool           resize_pending;
    BloodClapGuiMidiFn        midi_cb;
    void                     *midi_user_data;
    BloodClapGuiParamFn       param_cb;
    void                     *param_user_data;
    BloodClapGuiContextMenuFn ctx_menu_cb;
    void                     *ctx_menu_user_data;
    uint32_t                 *param_ids;
    uint32_t                  param_count;
    double                   *last_param_vals;
    double                   *pre_param_vals;
    double                   *post_param_vals;
    uint8_t                  *active_gestures;
    bool                      has_last_touched_param;
    uint32_t                  last_touched_param_id;

    Display              *dpy;
    Window                win;
    cairo_surface_t      *xlib_surf;
    cairo_surface_t      *back_surf;
    BloodLinuxCanvasCtx  *canvas_ctx;
    void                 *a11y_opaque;

    BloodDrawCmdV1       *cmds;
    BloodPathSegV1       *segs;
    uint8_t              *text;
    uint32_t              cmds_len;
    uint32_t              segs_len;
    uint32_t              text_len;
    uint32_t              last_cursor;
    bool                  dragging;
    Time                  last_click_time;
    int                   last_click_x;
    int                   last_click_y;

    pthread_t             thread;
    atomic_bool           running;
    bool                  thread_started;
#ifdef BLOOD_PLUGIN_HW_MIDI
    BloodMidiHwLinux     *hw_midi;
    uint64_t              last_hw_tick_ms;
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
    BloodLinuxXdnd        xdnd;
    BloodLinuxFileDialog  file_dialog;
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    BloodLinuxExport      export_job;
#endif
};

static inline void gui_lock(BloodClapGuiLinux *g) {
    BLOOD_RT_THREAD_ENTER();
    if (g && g->shared_mutex) pthread_mutex_lock(g->shared_mutex);
}
static inline void gui_unlock(BloodClapGuiLinux *g) {
    if (g && g->shared_mutex) pthread_mutex_unlock(g->shared_mutex);
}

/* Native Linux AT-SPI2 & keyboard accessibility bridge */
#include "blood_clap_a11y_linux.h"

static uint32_t x11_mods(unsigned int st) {
    uint32_t m = 0u;
    if (st & ShiftMask)   m |= 1u << 0; /* MOD_SHIFT */
    if (st & ControlMask) m |= 1u << 1; /* MOD_CTRL  */
    if (st & Mod1Mask)    m |= 1u << 2; /* MOD_ALT   */
    if (st & Mod4Mask)    m |= 1u << 3; /* MOD_CMD   */
    return m;
}

static void gui_drain_midi_locked(BloodClapGuiLinux *g) {
    if (!g) return;
#ifdef BLOOD_PLUGIN_HW_MIDI
    uint32_t sel_port = 0u;
    bool has_hw_port = (g->hw_midi != NULL && blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0
                        && blood_midi_hw_linux_port_is_valid_hw(g->hw_midi, sel_port));
#endif
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(g->shared_handle, &st, &d1, &d2) > 0) {
        if (g->midi_cb) g->midi_cb(g->midi_user_data, st, d1, d2);
#ifdef BLOOD_PLUGIN_HW_MIDI
        if (has_hw_port) blood_midi_hw_linux_send_midi(g->hw_midi, sel_port, st, d1, d2);
#endif
    }
}

static void gui_snapshot_params_locked(BloodClapGuiLinux *g, double *dst) {
    if (!g || !dst || !g->param_ids || g->param_count == 0u) return;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        double v = g->last_param_vals ? g->last_param_vals[i] : 0.0;
        if (blood_dsp_v1_param_get(g->shared_handle, g->param_ids[i], &v) == BLOOD_OK && isfinite(v)) {
            dst[i] = v;
        } else {
            dst[i] = g->last_param_vals ? g->last_param_vals[i] : 0.0;
        }
    }
}

static void gui_end_all_gestures(BloodClapGuiLinux *g) {
    if (!g || !g->active_gestures || !g->param_ids || !g->last_param_vals) return;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        if (g->active_gestures[i]) {
            g->active_gestures[i] = 0u;
            if (g->param_cb) {
                g->param_cb(
                    g->param_user_data,
                    BLOOD_CLAP_GUI_PARAM_GESTURE_END,
                    g->param_ids[i],
                    g->last_param_vals[i]
                );
            }
        }
    }
}

static void gui_emit_param_diffs(BloodClapGuiLinux *g, bool hold_gesture, uint32_t max_hold_params) {
    if (!g || !g->param_cb || !g->param_ids || !g->pre_param_vals || !g->post_param_vals
        || !g->last_param_vals || !g->active_gestures || g->param_count == 0u) {
        return;
    }
    uint32_t changed_count = 0u;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        if (fabs(g->post_param_vals[i] - g->pre_param_vals[i]) > 1.0e-9) changed_count++;
    }
    if (changed_count == 0u) {
        for (uint32_t i = 0u; i < g->param_count; ++i) g->last_param_vals[i] = g->post_param_vals[i];
        return;
    }
    bool keep_open = hold_gesture && (changed_count <= max_hold_params);
    bool recorded_touched = false;
    if (changed_count > 2u) {
        g->has_last_touched_param = false;
    }
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        double nv = g->post_param_vals[i];
        double ov = g->pre_param_vals[i];
        g->last_param_vals[i] = nv;
        if (fabs(nv - ov) <= 1.0e-9) continue;
        uint32_t pid = g->param_ids[i];
        if (!recorded_touched && changed_count <= 2u) {
            g->has_last_touched_param = true;
            g->last_touched_param_id = pid;
            recorded_touched = true;
        }
        if (g->active_gestures[i]) {
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, pid, nv);
        } else if (keep_open) {
            g->active_gestures[i] = 1u;
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN, pid, nv);
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, pid, nv);
        } else {
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN, pid, nv);
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, pid, nv);
            g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_END, pid, nv);
        }
    }
}

#ifdef BLOOD_PLUGIN_HW_MIDI
static uint64_t gui_linux_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
}

static void gui_linux_sync_hw_ports(BloodClapGuiLinux *g) {
    if (!g || !g->hw_midi) return;
    blood_midi_hw_linux_refresh_ports(g->hw_midi);
    uint8_t names[4096];
    uint32_t nlen = 0u;
    uint32_t count = blood_midi_hw_linux_copy_port_names_nul(g->hw_midi, names, sizeof(names), &nlen);
    gui_lock(g);
    blood_dsp_v1_hw_sync_ports(g->shared_handle, count, names, nlen);
    gui_unlock(g);
}

static void gui_linux_tick_hw_midi(BloodClapGuiLinux *g) {
    if (!g || !g->hw_midi) return;
    if (blood_midi_hw_linux_ports_dirty(g->hw_midi)) {
        gui_linux_sync_hw_ports(g);
    }
    uint8_t rx_buf[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
    uint32_t rx_len = 0u;
    while (blood_midi_hw_linux_pop_rx_sysex(g->hw_midi, rx_buf, sizeof(rx_buf), &rx_len) > 0 && rx_len > 0u) {
        gui_lock(g);
        gui_snapshot_params_locked(g, g->pre_param_vals);
        blood_dsp_v1_hw_push_rx_sysex(g->shared_handle, rx_buf, rx_len);
        gui_snapshot_params_locked(g, g->post_param_vals);
        gui_unlock(g);
        gui_emit_param_diffs(g, false, 0u);
    }
    uint32_t sel_port = 0u;
    gui_lock(g);
    bool has_sel = (blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0);
    gui_unlock(g);
    if (has_sel) {
        uint8_t st = 0u, d1 = 0u, d2 = 0u;
        while (blood_midi_hw_linux_pop_rx_midi(g->hw_midi, sel_port, &st, &d1, &d2) > 0) {
            gui_lock(g);
            gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_hw_push_rx_midi(g->shared_handle, st, d1, d2);
            gui_snapshot_params_locked(g, g->post_param_vals);
            gui_unlock(g);
            gui_emit_param_diffs(g, false, 0u);
        }
    }
    uint64_t now = gui_linux_now_ms();
    uint32_t dt_ms = (g->last_hw_tick_ms > 0ull && now > g->last_hw_tick_ms) ? (uint32_t)(now - g->last_hw_tick_ms) : 16u;
    if (dt_ms > 100u) dt_ms = 100u;
    g->last_hw_tick_ms = now;
    gui_lock(g);
    blood_dsp_v1_hw_tick(g->shared_handle, dt_ms);
    uint8_t tx_buf[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
    uint32_t tx_len = 0u;
    while (blood_dsp_v1_hw_pop_tx_sysex(g->shared_handle, tx_buf, sizeof(tx_buf), &tx_len) > 0 && tx_len > 0u) {
        if (has_sel && blood_midi_hw_linux_port_is_valid_hw(g->hw_midi, sel_port)) {
            blood_midi_hw_linux_send_sysex(g->hw_midi, sel_port, tx_buf, tx_len);
        }
    }
    uint32_t fact = BLOOD_FILE_ACTION_NONE;
    int32_t fpop = blood_dsp_v1_hw_pop_file_action(g->shared_handle, &fact);
    gui_unlock(g);
    if (fpop > 0 && fact != BLOOD_FILE_ACTION_NONE) {
        if (fact == BLOOD_FILE_ACTION_IMPORT_SYX) {
            uint8_t ibuf[65536];
            uint32_t ilen = 0u;
            if (blood_linux_open_syx_file(ibuf, sizeof(ibuf), &ilen) > 0 && ilen > 0u) {
                gui_lock(g);
                blood_dsp_v1_hw_apply_imported_syx(g->shared_handle, ibuf, ilen);
                gui_unlock(g);
            }
        } else if (fact == BLOOD_FILE_ACTION_EXPORT_SYX || fact == BLOOD_FILE_ACTION_BACKUP_BANK) {
            uint8_t ebuf[65536];
            uint32_t elen = 0u;
            gui_lock(g);
            int32_t ok = blood_dsp_v1_hw_build_export_syx(
                g->shared_handle, fact, ebuf, sizeof(ebuf), &elen
            );
            gui_unlock(g);
            if (ok > 0 && elen > 0u) {
                const char *def_name = (fact == BLOOD_FILE_ACTION_BACKUP_BANK) ? "bank.syx" : "patch.syx";
                blood_linux_save_syx_file(def_name, ebuf, elen);
            }
        }
    }
}
#endif

#ifdef BLOOD_PLUGIN_EXPORT
/* Once per frame: takes an export from the editor and moves the one in flight along. */
static void gui_tick_export(BloodClapGuiLinux *g) {
    if (!blood_linux_export_busy(&g->export_job)) {
        BloodUiExport ex;
        gui_lock(g);
        int req = blood_ui_export_poll(g->shared_handle, &ex);
        gui_unlock(g);
        if (req == 1) blood_linux_export_begin(&g->export_job, &ex, g->plugin_name, (unsigned long)g->win);
    }
    blood_linux_export_tick(&g->export_job);
}
#endif

#ifdef BLOOD_PLUGIN_FILE_INPUT
/* Every file route (drop, dialog) ends here. Decoding happens inside the plugin's hook, on this
 * editor thread, never on the audio thread. */
static bool gui_deliver_file_path(BloodClapGuiLinux *g, const char *path, const char *via) {
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int rc = blood_ui_file_deliver_path(g->shared_handle, path, via);
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_drain_midi_locked(g);
    gui_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    return rc == BLOOD_FILE_ACCEPTED;
}

static bool gui_deliver_uri_list(BloodClapGuiLinux *g, const char *data, size_t len) {
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int rc = blood_ui_file_deliver_uri_list(g->shared_handle, data, len, "drop");
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_drain_midi_locked(g);
    gui_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    return rc == BLOOD_FILE_ACCEPTED;
}

/* Once per frame: answers an open-dialog request and collects the helper's result. */
static bool gui_tick_file_input(BloodClapGuiLinux *g) {
    bool changed = false;
    blood_linux_xdnd_tick(&g->xdnd);
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int req = blood_ui_file_poll_request(g->shared_handle);
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_unlock(g);
    if (req == 2) {
        gui_emit_param_diffs(g, false, 0u);
        changed = true;
    } else if (req == 1) {
        blood_linux_file_dialog_start(&g->file_dialog, g->plugin_name, (unsigned long)g->win);
    }
    char picked[4096];
    if (blood_linux_file_dialog_poll(&g->file_dialog, picked, sizeof(picked)) > 0) {
        gui_deliver_file_path(g, picked, "dialog");
        changed = true;
    }
    return changed;
}
#endif

static void gui_map_x11_xy(BloodClapGuiLinux *g, int raw_x, int raw_y, float *out_x, float *out_y) {
    uint32_t cw = atomic_load_explicit(&g->cur_w, memory_order_acquire);
    uint32_t ch = atomic_load_explicit(&g->cur_h, memory_order_acquire);
    *out_x = (cw > 0u) ? ((float)raw_x * (float)g->logical_w / (float)cw) : (float)raw_x;
    *out_y = (ch > 0u) ? ((float)raw_y * (float)g->logical_h / (float)ch) : (float)raw_y;
}

static void gui_apply_cursor(BloodClapGuiLinux *g, uint32_t cur) {
    if (!g || !g->dpy || !g->win || cur == g->last_cursor) return;
    g->last_cursor = cur;
    unsigned int shape = XC_left_ptr;
    if (cur == BLOOD_CURSOR_HAND) shape = XC_hand2;
    else if (cur == BLOOD_CURSOR_UP_DOWN) shape = XC_sb_v_double_arrow;
    else if (cur == BLOOD_CURSOR_LEFT_RIGHT) shape = XC_sb_h_double_arrow;
    else if (cur == BLOOD_CURSOR_CROSSHAIR) shape = XC_crosshair;
    Cursor xc = XCreateFontCursor(g->dpy, shape);
    XDefineCursor(g->dpy, g->win, xc);
    XFreeCursor(g->dpy, xc);
}

#include "blood_gui_frame_cache.h"
static pthread_mutex_t g_linux_frame_cache_mutex = PTHREAD_MUTEX_INITIALIZER;

void blood_clap_gui_linux_drop_frame_cache(uint64_t shared_handle);
void blood_clap_gui_linux_drop_frame_cache(uint64_t shared_handle) {
    pthread_mutex_lock(&g_linux_frame_cache_mutex);
    blood_gui_frame_cache_drop(shared_handle);
    pthread_mutex_unlock(&g_linux_frame_cache_mutex);
}

static void gui_present(BloodClapGuiLinux *g, bool force_build) {
    if (!g || !g->xlib_surf || !g->back_surf || !g->cmds || !g->segs || !g->text) return;
    uint32_t cl = 0, sl = 0, tl = 0, cur = 0;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        g->shared_handle,
        g->cmds, LINUX_GUI_MAX_CMDS, &cl,
        g->segs, LINUX_GUI_MAX_SEGS, &sl,
        g->text, LINUX_GUI_MAX_TEXT, &tl,
        &cur
    );
    gui_drain_midi_locked(g);
    gui_unlock(g);

    gui_apply_cursor(g, cur);
    if ((rc > 0 && cl > 0u) || (force_build && g->cmds_len > 0u)) {
        if (rc > 0 && cl > 0u) {
            g->cmds_len = cl;
            g->segs_len = sl;
            g->text_len = tl;
        }
        cairo_t *bcr = cairo_create(g->back_surf);
        blood_linux_canvas_draw(g->canvas_ctx, bcr, g->cmds, g->cmds_len, g->segs, g->segs_len, g->text, g->text_len);
        cairo_destroy(bcr);

        uint32_t cw = atomic_load_explicit(&g->cur_w, memory_order_acquire);
        uint32_t ch = atomic_load_explicit(&g->cur_h, memory_order_acquire);
        cairo_t *xcr = cairo_create(g->xlib_surf);
        if (cw > 0u && ch > 0u && (cw != g->logical_w || ch != g->logical_h)) {
            cairo_scale(xcr, (double)cw / (double)g->logical_w, (double)ch / (double)g->logical_h);
            cairo_set_source_surface(xcr, g->back_surf, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(xcr), CAIRO_FILTER_GOOD);
        } else {
            cairo_set_source_surface(xcr, g->back_surf, 0.0, 0.0);
        }
        cairo_paint(xcr);
        cairo_destroy(xcr);
        XFlush(g->dpy);
    }
}

static void *linux_gui_loop(void *arg) {
    BloodClapGuiLinux *g = (BloodClapGuiLinux *)arg;
    BLOOD_RT_THREAD_ENTER();
    gui_present(g, true);

    while (atomic_load_explicit(&g->running, memory_order_acquire)) {
        bool need_paint = false;
        if (atomic_exchange_explicit(&g->resize_pending, false, memory_order_acq_rel)) {
            uint32_t cw = atomic_load_explicit(&g->cur_w, memory_order_acquire);
            uint32_t ch = atomic_load_explicit(&g->cur_h, memory_order_acquire);
            if (cw > 0u && ch > 0u && g->dpy && g->win) {
                XResizeWindow(g->dpy, g->win, cw, ch);
                if (g->xlib_surf) {
                    cairo_xlib_surface_set_size(g->xlib_surf, (int)cw, (int)ch);
                }
                need_paint = true;
            }
        }
        while (XPending(g->dpy) > 0) {
            XEvent ev;
            XNextEvent(g->dpy, &ev);
            if (ev.type == Expose && ev.xexpose.count == 0) {
                need_paint = true;
            } else if (ev.type == KeyPress) {
                char kbuf[16] = {0};
                KeySym ks = NoSymbol;
                int klen = XLookupString(&ev.xkey, kbuf, (int)sizeof(kbuf) - 1, &ks, NULL);
                uint32_t mods = x11_mods(ev.xkey.state);
                bool consumed = false;
#ifdef BLOOD_UI_KEY_INPUT
                uint32_t kind = UINT32_MAX;
                uint32_t cp = 0u;
                if (ks == XK_BackSpace) kind = BLOOD_KEY_BACKSPACE;
                else if (ks == XK_Return || ks == XK_KP_Enter) kind = BLOOD_KEY_ENTER;
                else if (ks == XK_Escape) kind = BLOOD_KEY_ESCAPE;
                else if (ks == XK_Up) kind = BLOOD_KEY_UP;
                else if (ks == XK_Down) kind = BLOOD_KEY_DOWN;
                else if (ks == XK_Left) kind = BLOOD_KEY_LEFT;
                else if (ks == XK_Right) kind = BLOOD_KEY_RIGHT;
                else if (ks == XK_Tab || ks == XK_ISO_Left_Tab) kind = BLOOD_KEY_TAB;
                else if (ks == XK_Delete) kind = BLOOD_KEY_DELETE;
                else if (ks == XK_Home) kind = BLOOD_KEY_HOME;
                else if (ks == XK_End) kind = BLOOD_KEY_END;
                else if ((mods & ((1u << 1) | (1u << 3))) != 0u && ks >= XK_a && ks <= XK_z) {
                    kind = BLOOD_KEY_CHAR;
                    cp = (uint32_t)ks;
                } else if ((mods & ((1u << 1) | (1u << 3))) != 0u && ks >= XK_A && ks <= XK_Z) {
                    kind = BLOOD_KEY_CHAR;
                    cp = (uint32_t)ks;
                } else if (klen == 1 && (unsigned char)kbuf[0] >= 32u && (unsigned char)kbuf[0] < 127u) {
                    kind = BLOOD_KEY_CHAR;
                    cp = (uint32_t)(unsigned char)kbuf[0];
                }
                if (kind != UINT32_MAX) {
                    gui_lock(g);
                    gui_snapshot_params_locked(g, g->pre_param_vals);
                    consumed = blood_dsp_v1_gui_key(g->shared_handle, kind, cp, mods) > 0;
                    gui_snapshot_params_locked(g, g->post_param_vals);
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    gui_emit_param_diffs(g, false, 0u);
                    if (consumed) need_paint = true;
                }
#else
                (void)klen;
#endif
                if (!consumed && blood_linux_a11y_handle_key(g, ks, mods)) {
                    need_paint = true;
                }
            } else if (ev.type == ButtonPress) {
                float x = 0.0f, y = 0.0f;
                gui_map_x11_xy(g, ev.xbutton.x, ev.xbutton.y, &x, &y);
                uint32_t mods = x11_mods(ev.xbutton.state);
                if (ev.xbutton.button == Button1) {
                    if (g->dragging) {
                        gui_end_all_gestures(g);
                        g->dragging = false;
                    }
                    Time dt = ev.xbutton.time - g->last_click_time;
                    int dx = ev.xbutton.x - g->last_click_x;
                    int dy = ev.xbutton.y - g->last_click_y;
                    bool is_dbl = (dt > 0 && dt < 320 && (dx * dx + dy * dy) <= 36);
                    g->last_click_time = is_dbl ? 0 : ev.xbutton.time;
                    g->last_click_x = ev.xbutton.x;
                    g->last_click_y = ev.xbutton.y;
                    if (!is_dbl) g->dragging = true;
                    gui_lock(g);
                    gui_snapshot_params_locked(g, g->pre_param_vals);
                    blood_dsp_v1_gui_pointer(
                        g->shared_handle, is_dbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN, x, y, 0.0f, mods
                    );
                    gui_snapshot_params_locked(g, g->post_param_vals);
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    gui_emit_param_diffs(g, !is_dbl, is_dbl ? 0u : 2u);
                    need_paint = true;
                } else if (ev.xbutton.button == Button3) {
                    bool handled = false;
                    if (g->ctx_menu_cb) {
                        if (g->dragging) {
                            g->dragging = false;
                            gui_end_all_gestures(g);
                        }
                        gui_lock(g);
                        gui_snapshot_params_locked(g, g->pre_param_vals);
                        gui_unlock(g);
                        handled = g->ctx_menu_cb(
                            g->ctx_menu_user_data,
                            g->has_last_touched_param,
                            g->last_touched_param_id,
                            (int32_t)ev.xbutton.x,
                            (int32_t)ev.xbutton.y
                        );
                        if (handled) {
                            gui_lock(g);
                            gui_snapshot_params_locked(g, g->last_param_vals);
                            gui_unlock(g);
                            need_paint = true;
                        }
                    }
                    if (!handled) {
                        gui_lock(g);
                        gui_snapshot_params_locked(g, g->pre_param_vals);
                        blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_RIGHT_DOWN, x, y, 0.0f, mods);
                        gui_snapshot_params_locked(g, g->post_param_vals);
                        gui_drain_midi_locked(g);
                        gui_unlock(g);
                        gui_emit_param_diffs(g, false, 0u);
                        need_paint = true;
                    }
                } else if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                    float delta = (ev.xbutton.button == Button4) ? 1.0f : -1.0f;
                    gui_lock(g);
                    gui_snapshot_params_locked(g, g->pre_param_vals);
                    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_SCROLL, x, y, delta, mods);
                    gui_snapshot_params_locked(g, g->post_param_vals);
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    gui_emit_param_diffs(g, false, 0u);
                    need_paint = true;
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                float x = 0.0f, y = 0.0f;
                gui_map_x11_xy(g, ev.xbutton.x, ev.xbutton.y, &x, &y);
                g->dragging = false;
                gui_lock(g);
                gui_snapshot_params_locked(g, g->pre_param_vals);
                blood_dsp_v1_gui_pointer(
                    g->shared_handle, BLOOD_PTR_UP, x, y, 0.0f, x11_mods(ev.xbutton.state)
                );
                gui_snapshot_params_locked(g, g->post_param_vals);
                gui_drain_midi_locked(g);
                gui_unlock(g);
                gui_emit_param_diffs(g, true, UINT32_MAX);
                gui_end_all_gestures(g);
                need_paint = true;
            } else if (ev.type == MotionNotify) {
                float x = 0.0f, y = 0.0f;
                gui_map_x11_xy(g, ev.xmotion.x, ev.xmotion.y, &x, &y);
                uint32_t kind = g->dragging ? BLOOD_PTR_DRAG : BLOOD_PTR_MOVE;
                gui_lock(g);
                if (g->dragging) gui_snapshot_params_locked(g, g->pre_param_vals);
                blood_dsp_v1_gui_pointer(
                    g->shared_handle, kind, x, y, 0.0f, x11_mods(ev.xmotion.state)
                );
                if (g->dragging) gui_snapshot_params_locked(g, g->post_param_vals);
                gui_drain_midi_locked(g);
                gui_unlock(g);
                if (g->dragging) gui_emit_param_diffs(g, true, UINT32_MAX);
                need_paint = true;
            }
#ifdef BLOOD_PLUGIN_FILE_INPUT
            else if (ev.type == ClientMessage) {
                blood_linux_xdnd_client_message(
                    &g->xdnd, &ev.xclient,
                    atomic_load_explicit(&g->cur_w, memory_order_acquire),
                    atomic_load_explicit(&g->cur_h, memory_order_acquire)
                );
            } else if (ev.type == SelectionNotify) {
                unsigned char *uris = NULL;
                unsigned long uris_len = 0ul;
                if (blood_linux_xdnd_selection_notify(&g->xdnd, &ev.xselection, &uris, &uris_len)) {
                    bool ok = uris && gui_deliver_uri_list(g, (const char *)uris, (size_t)uris_len);
                    if (uris) XFree(uris);
                    blood_linux_xdnd_finish(&g->xdnd, ok);
                    need_paint = true;
                }
            }
#endif
        }
#ifdef BLOOD_PLUGIN_FILE_INPUT
        if (gui_tick_file_input(g)) need_paint = true;
#endif
#ifdef BLOOD_PLUGIN_EXPORT
        gui_tick_export(g);
#endif
#ifdef BLOOD_PLUGIN_HW_MIDI
        gui_linux_tick_hw_midi(g);
#endif
        gui_present(g, need_paint);
        struct timespec ts = { 0, 16000000L };
        nanosleep(&ts, NULL);
    }
    gui_end_all_gestures(g);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_linux_xdnd_shutdown(&g->xdnd);
#endif
    return NULL;
}

BloodClapGuiLinux *blood_clap_gui_linux_create(
    uint64_t            shared_handle,
    pthread_mutex_t    *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
) {
    return blood_clap_gui_linux_create_ex(
        shared_handle, shared_mutex, plugin_name, midi_cb, midi_user_data,
        NULL, 0u, NULL, NULL
    );
}

BloodClapGuiLinux *blood_clap_gui_linux_create_ex(
    uint64_t             shared_handle,
    pthread_mutex_t     *shared_mutex,
    const char          *plugin_name,
    BloodClapGuiMidiFn   midi_cb,
    void                *midi_user_data,
    const uint32_t      *param_ids,
    uint32_t             param_count,
    BloodClapGuiParamFn  param_cb,
    void                *param_user_data
) {
    BloodClapGuiLinux *g = (BloodClapGuiLinux *)calloc(1, sizeof(BloodClapGuiLinux));
    if (!g) return NULL;
    g->shared_handle   = shared_handle;
    g->shared_mutex    = shared_mutex;
    if (plugin_name && plugin_name[0] != '\0') {
        snprintf(g->plugin_name, sizeof(g->plugin_name), "%s", plugin_name);
    } else {
        snprintf(g->plugin_name, sizeof(g->plugin_name), "%s", "Blood DSP Plugin");
    }
    g->midi_cb         = midi_cb;
    g->midi_user_data  = midi_user_data;
    g->param_cb        = param_cb;
    g->param_user_data = param_user_data;
    g->logical_w       = 1040u;
    g->logical_h       = 600u;

    gui_lock(g);
    blood_dsp_v1_gui_size(shared_handle, &g->logical_w, &g->logical_h);
    gui_unlock(g);
    atomic_store_explicit(&g->cur_w, g->logical_w, memory_order_release);
    atomic_store_explicit(&g->cur_h, g->logical_h, memory_order_release);
    atomic_store_explicit(&g->resize_pending, false, memory_order_release);

    if (param_count > 0u) {
        g->param_count     = param_count;
        g->param_ids       = (uint32_t *)calloc(param_count, sizeof(uint32_t));
        g->last_param_vals = (double *)calloc(param_count, sizeof(double));
        g->pre_param_vals  = (double *)calloc(param_count, sizeof(double));
        g->post_param_vals = (double *)calloc(param_count, sizeof(double));
        g->active_gestures = (uint8_t *)calloc(param_count, sizeof(uint8_t));
        if (g->param_ids && g->last_param_vals && g->pre_param_vals
            && g->post_param_vals && g->active_gestures) {
            for (uint32_t i = 0u; i < param_count; ++i) {
                g->param_ids[i] = param_ids ? param_ids[i] : i;
            }
            gui_lock(g);
            gui_snapshot_params_locked(g, g->last_param_vals);
            gui_unlock(g);
        } else {
            g->param_count = 0u;
        }
    }

    blood_linux_a11y_init(g);
    g->canvas_ctx = blood_linux_canvas_create();
    g->cmds = (BloodDrawCmdV1 *)calloc(LINUX_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1));
    g->segs = (BloodPathSegV1 *)calloc(LINUX_GUI_MAX_SEGS, sizeof(BloodPathSegV1));
    g->text = (uint8_t *)calloc(LINUX_GUI_MAX_TEXT, 1);
    pthread_mutex_lock(&g_linux_frame_cache_mutex);
    blood_gui_frame_cache_take(g->shared_handle,
        g->cmds, LINUX_GUI_MAX_CMDS, &g->cmds_len,
        g->segs, LINUX_GUI_MAX_SEGS, &g->segs_len,
        g->text, LINUX_GUI_MAX_TEXT, &g->text_len);
    pthread_mutex_unlock(&g_linux_frame_cache_mutex);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_linux_file_dialog_init(&g->file_dialog);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    blood_linux_export_init(&g->export_job);
#endif
#ifdef BLOOD_PLUGIN_HW_MIDI
    g->hw_midi = blood_midi_hw_linux_create(g->plugin_name);
    g->last_hw_tick_ms = gui_linux_now_ms();
    if (g->hw_midi) gui_linux_sync_hw_ports(g);
#endif
    return g;
}

void blood_clap_gui_linux_set_context_menu_cb(
    BloodClapGuiLinux        *g,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
) {
    if (!g) return;
    g->ctx_menu_cb = cb;
    g->ctx_menu_user_data = user_data;
}

void blood_clap_gui_linux_destroy(BloodClapGuiLinux *g) {
    if (!g) return;
    if (g->thread_started) {
        atomic_store_explicit(&g->running, false, memory_order_release);
        pthread_join(g->thread, NULL);
        g->thread_started = false;
    }
    gui_end_all_gestures(g);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_linux_file_dialog_cancel(&g->file_dialog);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    blood_linux_export_cancel(&g->export_job);
#endif
    blood_linux_a11y_destroy(g);
    if (g->back_surf) { cairo_surface_destroy(g->back_surf); g->back_surf = NULL; }
    if (g->xlib_surf) { cairo_surface_destroy(g->xlib_surf); g->xlib_surf = NULL; }
    if (g->dpy && g->win) { XDestroyWindow(g->dpy, g->win); g->win = 0; }
    if (g->dpy) { XCloseDisplay(g->dpy); g->dpy = NULL; }
    if (g->canvas_ctx) { blood_linux_canvas_destroy(g->canvas_ctx); g->canvas_ctx = NULL; }
#ifdef BLOOD_PLUGIN_HW_MIDI
    if (g->hw_midi) { blood_midi_hw_linux_destroy(g->hw_midi); g->hw_midi = NULL; }
#endif
    free(g->param_ids);
    free(g->last_param_vals);
    free(g->pre_param_vals);
    free(g->post_param_vals);
    free(g->active_gestures);
    pthread_mutex_lock(&g_linux_frame_cache_mutex);
    blood_gui_frame_cache_put(g->shared_handle, g->cmds, g->cmds_len, g->segs, g->segs_len, g->text, g->text_len);
    pthread_mutex_unlock(&g_linux_frame_cache_mutex);
    free(g->cmds);
    free(g->segs);
    free(g->text);
    free(g);
}

bool blood_clap_gui_linux_get_size(BloodClapGuiLinux *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    uint32_t cw = atomic_load_explicit(&g->cur_w, memory_order_acquire);
    uint32_t ch = atomic_load_explicit(&g->cur_h, memory_order_acquire);
    *out_w = (cw > 0u) ? cw : g->logical_w;
    *out_h = (ch > 0u) ? ch : g->logical_h;
    return true;
}

bool blood_clap_gui_linux_get_logical_size(BloodClapGuiLinux *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = g->logical_w;
    *out_h = g->logical_h;
    return true;
}

bool blood_clap_gui_linux_set_size(BloodClapGuiLinux *g, uint32_t w, uint32_t h) {
    if (!g || w == 0u || h == 0u) return false;
    atomic_store_explicit(&g->cur_w, w, memory_order_release);
    atomic_store_explicit(&g->cur_h, h, memory_order_release);
    atomic_store_explicit(&g->resize_pending, true, memory_order_release);
    return true;
}

bool blood_clap_gui_linux_set_parent(BloodClapGuiLinux *g, unsigned long parent_x11_win) {
    if (!g || parent_x11_win == 0ul) return false;
    g->dpy = XOpenDisplay(NULL);
    if (!g->dpy) return false;

    int screen = DefaultScreen(g->dpy);
    Visual *vis = DefaultVisual(g->dpy, screen);
    int depth = DefaultDepth(g->dpy, screen);
    Colormap cmap = DefaultColormap(g->dpy, screen);

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.colormap = cmap;
    swa.border_pixel = 0;
    swa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask;

    uint32_t cw = atomic_load_explicit(&g->cur_w, memory_order_acquire);
    uint32_t ch = atomic_load_explicit(&g->cur_h, memory_order_acquire);
    if (cw == 0u) cw = g->logical_w;
    if (ch == 0u) ch = g->logical_h;

    g->win = XCreateWindow(
        g->dpy, (Window)parent_x11_win,
        0, 0, cw, ch, 0,
        depth, InputOutput, vis,
        CWColormap | CWBorderPixel | CWEventMask, &swa
    );
    if (!g->win) return false;

    /* Set _XEMBED_INFO and UTF-8 accessible window title (_NET_WM_NAME / WM_NAME). */
    Atom xembed_info = XInternAtom(g->dpy, "_XEMBED_INFO", False);
    unsigned long info[2] = { 0ul, 1ul /* XEMBED_MAPPED */ };
    XChangeProperty(g->dpy, g->win, xembed_info, xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);

    Atom net_wm_name = XInternAtom(g->dpy, "_NET_WM_NAME", False);
    Atom utf8_str = XInternAtom(g->dpy, "UTF8_STRING", False);
    XChangeProperty(
        g->dpy, g->win, net_wm_name, utf8_str, 8, PropModeReplace,
        (const unsigned char *)g->plugin_name, (int)strlen(g->plugin_name)
    );
    XStoreName(g->dpy, g->win, g->plugin_name);

    g->xlib_surf = cairo_xlib_surface_create(g->dpy, g->win, vis, (int)cw, (int)ch);
    g->back_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)g->logical_w, (int)g->logical_h);
    XMapWindow(g->dpy, g->win);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_linux_xdnd_init(&g->xdnd, g->dpy, g->win);
#endif
    XFlush(g->dpy);

    atomic_store_explicit(&g->running, true, memory_order_release);
    if (pthread_create(&g->thread, NULL, linux_gui_loop, g) == 0) {
        g->thread_started = true;
    }
    return true;
}

bool blood_clap_gui_linux_show(BloodClapGuiLinux *g) {
    if (!g || !g->dpy || !g->win) return false;
    XMapWindow(g->dpy, g->win);
    XFlush(g->dpy);
    return true;
}

unsigned long blood_clap_gui_linux_get_xwindow(BloodClapGuiLinux *g) {
    return (g && g->win) ? (unsigned long)g->win : 0ul;
}

bool blood_clap_gui_linux_hide(BloodClapGuiLinux *g) {
    if (!g || !g->dpy || !g->win) return false;
    XUnmapWindow(g->dpy, g->win);
    XFlush(g->dpy);
    return true;
}

uint32_t blood_clap_gui_linux_get_a11y_count(BloodClapGuiLinux *g) {
    return blood_linux_a11y_count(g);
}

#endif /* __linux__ */
