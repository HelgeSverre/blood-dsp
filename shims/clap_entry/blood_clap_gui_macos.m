/*
 * Blood DSP — macOS Dynamic-Class Embedded Retina Canvas2D GUI for CLAP / VST3 / AUv2
 *
 * Zero static `@implementation` classes: allocates unique `NSView` & `NSTimer` proxy
 * classes per module load via `objc_allocateClassPair`, preventing all DAW multi-plugin
 * Objective-C class collisions.
 */

#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include <mach/mach_time.h>
#include <math.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "blood_clap_gui_macos.h"
#include "blood_dsp_a11y_v1.h"
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"
#include "blood_ui_macos.h"
#import "blood_ui_file_macos.h"
#import "blood_ui_export_macos.h"
#include "blood_gui_frame_cache.h"

#ifdef BLOOD_UI_METAL
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/QuartzCore.h>
#include "blood_ui_metal.h"
#endif

struct BloodClapA11yItem;

#ifdef BLOOD_PLUGIN_HW_MIDI
#include "blood_midi_hw_macos.h"
#endif

#define CLAP_GUI_MAX_CMDS 16384u
#define CLAP_GUI_MAX_SEGS 65536u
#define CLAP_GUI_MAX_TEXT 65536u

struct BloodClapGuiMac {
    uint64_t               shared_handle;
    pthread_mutex_t       *shared_mutex;
    uint32_t               logical_w;
    uint32_t               logical_h;
    uint32_t               cur_w;
    uint32_t               cur_h;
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
    bool                      is_dragging;
    bool                      has_last_touched_param;
    uint32_t                  last_touched_param_id;

    NSView                *view;
    id                     timer_proxy;
    NSTimer               *timer;
    NSTrackingArea        *tracking_area;

    BloodMacCanvasCtx     *canvas_ctx;
    BloodMacRetinaSurface *surface;
#ifdef BLOOD_UI_METAL
    BloodUiMetal          *metal;
    CAMetalLayer          *metal_layer;
    bool                   metal_has_frame;
    bool                   metal_presented_once;
#endif
    BloodDrawCmdV1        *cmds;
    BloodPathSegV1        *segs;
    uint8_t               *text;
    uint32_t               cmds_len;
    uint32_t               segs_len;
    uint32_t               text_len;
    uint32_t               last_cursor;
    bool                   has_rendered_once;
    bool                   visible;
    bool                   attached;

    char                      plugin_name[128];
    NSMutableArray           *a11y_children;
    struct BloodClapA11yItem *a11y_items;
    uint32_t                  a11y_count;
    int32_t                   a11y_focus_idx;

#ifdef BLOOD_PLUGIN_HW_MIDI
    BloodMidiHwMac        *hw_midi;
    uint64_t               last_tick_mach;
    bool                   in_file_dialog;
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
    bool                   open_panel_up;
    /* Shared with the open panel's completion block, which may outlive this editor: the block
     * delivers only while the box still says the editor is alive. */
    NSMutableData         *panel_alive;
#endif
};

static pthread_mutex_t g_gui_cls_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_gui_frame_cache_mutex = PTHREAD_MUTEX_INITIALIZER;
static Class g_gui_view_cls = Nil;
static Class g_gui_timer_cls = Nil;
static atomic_uint g_gui_cls_seq = 0u;
static const void *kGuiAssocKey = &kGuiAssocKey;

static inline void gui_shared_lock(BloodClapGuiMac *g) {
    BLOOD_RT_THREAD_ENTER();
    if (g && g->shared_mutex) pthread_mutex_lock(g->shared_mutex);
}

static inline void gui_shared_unlock(BloodClapGuiMac *g) {
    if (g && g->shared_mutex) pthread_mutex_unlock(g->shared_mutex);
}

static BloodClapGuiMac *gui_from_obj(id obj) {
    if (!obj) return NULL;
    NSValue *v = (NSValue *)objc_getAssociatedObject(obj, kGuiAssocKey);
    return v ? (BloodClapGuiMac *)[v pointerValue] : NULL;
}

static uint32_t gui_mods_from_event(NSEvent *ev) {
    uint32_t m = 0u;
    NSEventModifierFlags f = ev.modifierFlags;
    if (f & NSEventModifierFlagShift)   m |= 1u << 0; /* MOD_SHIFT */
    if (f & NSEventModifierFlagControl) m |= 1u << 1; /* MOD_CTRL  */
    if (f & NSEventModifierFlagOption)  m |= 1u << 2; /* MOD_ALT   */
    if (f & NSEventModifierFlagCommand) m |= 1u << 3; /* MOD_CMD   */
    return m;
}

static void gui_snapshot_params_locked(BloodClapGuiMac *g, double *dst) {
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

/* Must be called with `g->shared_mutex` UNLOCKED (param_cb may trigger host request_flush). */
static void gui_end_all_gestures(BloodClapGuiMac *g) {
    if (!g) return;
    if (g->active_gestures && g->param_ids && g->last_param_vals) {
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
    g->is_dragging = false;
}

/* Must be called with `g->shared_mutex` UNLOCKED. */
static void gui_emit_param_diffs(BloodClapGuiMac *g, bool hold_gesture, uint32_t max_hold_params) {
    if (!g || !g->param_cb || !g->param_ids || !g->pre_param_vals || !g->post_param_vals
        || !g->last_param_vals || !g->active_gestures || g->param_count == 0u) {
        return;
    }
    uint32_t changed_count = 0u;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        if (fabs(g->post_param_vals[i] - g->pre_param_vals[i]) > 1.0e-9) {
            changed_count++;
        }
    }
    if (changed_count == 0u) {
        for (uint32_t i = 0u; i < g->param_count; ++i) {
            g->last_param_vals[i] = g->post_param_vals[i];
        }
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

static NSPoint gui_map_point(BloodClapGuiMac *g, NSView *v, NSEvent *ev) {
    NSPoint p = [v convertPoint:ev.locationInWindow fromView:nil];
    if (!g || g->logical_w == 0u || g->logical_h == 0u) return p;
    CGFloat cw = (v.bounds.size.width > 0.0) ? v.bounds.size.width : (CGFloat)g->cur_w;
    CGFloat ch = (v.bounds.size.height > 0.0) ? v.bounds.size.height : (CGFloat)g->cur_h;
    if (cw > 0.0 && ch > 0.0) {
        p.x = p.x * ((CGFloat)g->logical_w / cw);
        p.y = p.y * ((CGFloat)g->logical_h / ch);
    }
    return p;
}

static void gui_apply_cursor(BloodClapGuiMac *g, uint32_t cur) {
    if (!g || cur == g->last_cursor) return;
    g->last_cursor = cur;
    switch (cur) {
        case BLOOD_CURSOR_HAND:       [[NSCursor pointingHandCursor] set]; break;
        case BLOOD_CURSOR_UP_DOWN:    [[NSCursor resizeUpDownCursor] set]; break;
        case BLOOD_CURSOR_LEFT_RIGHT: [[NSCursor resizeLeftRightCursor] set]; break;
        case BLOOD_CURSOR_CROSSHAIR:  [[NSCursor crosshairCursor] set]; break;
        default:                      [[NSCursor arrowCursor] set]; break;
    }
}

#ifdef BLOOD_UI_METAL
static bool gui_metal_env_disabled(void) {
    const char *env = getenv("BLOOD_UI_BACKEND");
    if (!env || env[0] == '\0') return false;
    return (strcasecmp(env, "cg") == 0 || strcasecmp(env, "coregraphics") == 0);
}

static CGFloat gui_view_backing_scale(NSView *v) {
    CGFloat sc = 2.0;
    if (v && v.window && v.window.backingScaleFactor > 0.0) {
        sc = v.window.backingScaleFactor;
    } else if ([NSScreen mainScreen] && [NSScreen mainScreen].backingScaleFactor > 0.0) {
        sc = [NSScreen mainScreen].backingScaleFactor;
    }
    if (!isfinite(sc) || sc < 1.0) sc = 1.0;
    return sc;
}

static bool gui_metal_can_present(const BloodClapGuiMac *g) {
    if (!g || !g->metal || !g->metal_layer || !g->view) return false;
    if (!g->visible || !g->attached) return false;
    /* A present while the view is off screen (no window, or a host that hides a container above
     * it, as FL Studio does for its wrapper settings page) is dropped by Core Animation, and an
     * idle editor would never draw again: wait, and `viewDidUnhide` presents the frame. */
    if ([g->view window] == nil) return false;
    if ([g->view isHiddenOrHasHiddenAncestor]) return false;
    NSRect b = [g->view bounds];
    if (!isfinite(b.size.width) || !isfinite(b.size.height) || b.size.width < 1.0 || b.size.height < 1.0) {
        return false;
    }
    CGSize dsz = g->metal_layer.drawableSize;
    return isfinite(dsz.width) && isfinite(dsz.height) && dsz.width >= 1.0 && dsz.height >= 1.0;
}

static void gui_present_metal_if_ready(BloodClapGuiMac *g) {
    if (!g || !g->metal_has_frame || !gui_metal_can_present(g)) return;
    if (blood_ui_metal_present_layer(g->metal, g->metal_layer) == 0) {
        g->metal_presented_once = true;
    }
}

static void gui_sync_metal_layer(BloodClapGuiMac *g, bool represent, bool force_represent) {
    if (!g || !g->metal || !g->metal_layer || !g->view) return;
    NSRect b = [g->view bounds];
    CGFloat w = (b.size.width > 0.0) ? b.size.width : 0.0;
    CGFloat h = (b.size.height > 0.0) ? b.size.height : 0.0;
    CGFloat scale = gui_view_backing_scale(g->view);
    bool has_valid_size = isfinite(w) && isfinite(h) && w >= 1.0 && h >= 1.0;
    CGSize new_dsz = has_valid_size
        ? CGSizeMake(floor(w * scale + 0.5), floor(h * scale + 0.5))
        : g->metal_layer.drawableSize;

    bool frame_changed = !CGRectEqualToRect(g->metal_layer.frame, b);
    bool scale_changed = fabs((double)g->metal_layer.contentsScale - (double)scale) > 1.0e-4;
    bool dsz_changed = has_valid_size
        && (fabs((double)g->metal_layer.drawableSize.width - (double)new_dsz.width) > 0.5
            || fabs((double)g->metal_layer.drawableSize.height - (double)new_dsz.height) > 0.5);
    bool changed = frame_changed || scale_changed || dsz_changed;

    if (changed) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        g->metal_layer.frame = b;
        g->metal_layer.contentsScale = scale;
        if (dsz_changed) {
            g->metal_layer.drawableSize = new_dsz;
        }
        [CATransaction commit];
    }

    if (represent && has_valid_size && g->metal_has_frame && (changed || force_represent || !g->metal_presented_once)) {
        gui_present_metal_if_ready(g);
    }
}
#endif

#ifdef BLOOD_PLUGIN_HW_MIDI
static double gui_mach_ms_since(uint64_t start) {
    static mach_timebase_info_data_t tb = { 0, 0 };
    if (tb.denom == 0) mach_timebase_info(&tb);
    uint64_t dt = mach_absolute_time() - start;
    return (double)dt * (double)tb.numer / ((double)tb.denom * 1e6);
}

static void gui_sync_hw_ports(BloodClapGuiMac *g) {
    if (!g || !g->hw_midi) return;
    blood_midi_hw_mac_refresh_ports(g->hw_midi);
    uint8_t name_buf[4096];
    uint32_t names_len = 0u;
    uint32_t count = blood_midi_hw_mac_copy_port_names_nul(g->hw_midi, name_buf, sizeof(name_buf), &names_len);
    gui_shared_lock(g);
    blood_dsp_v1_hw_sync_ports(g->shared_handle, count, name_buf, names_len);
    gui_shared_unlock(g);
}
#endif

static void gui_drain_midi(BloodClapGuiMac *g) {
    if (!g) return;
    uint8_t batch[64][3];
    uint32_t count = 0u;
#ifdef BLOOD_PLUGIN_HW_MIDI
    uint32_t sel_port = 0u;
    bool has_hw_port = false;
#endif

    gui_shared_lock(g);
#ifdef BLOOD_PLUGIN_HW_MIDI
    if (g->hw_midi != NULL && blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0) {
        has_hw_port = blood_midi_hw_mac_port_is_valid_hw(g->hw_midi, sel_port);
    }
#endif
    uint8_t st = 0u, d1 = 0u, d2 = 0u;
    while (count < 64u && blood_dsp_v1_gui_pop_midi(g->shared_handle, &st, &d1, &d2) > 0) {
        batch[count][0] = st;
        batch[count][1] = d1;
        batch[count][2] = d2;
        count++;
    }
    gui_shared_unlock(g);

    for (uint32_t i = 0u; i < count; ++i) {
        if (g->midi_cb) {
            g->midi_cb(g->midi_user_data, batch[i][0], batch[i][1], batch[i][2]);
        }
#ifdef BLOOD_PLUGIN_HW_MIDI
        if (has_hw_port) {
            blood_midi_hw_mac_send_midi(g->hw_midi, sel_port, batch[i][0], batch[i][1], batch[i][2]);
        }
#endif
    }
}

#ifdef BLOOD_PLUGIN_HW_MIDI
static void gui_tick_hw_midi(BloodClapGuiMac *g) {
    if (!g) return;
    if (g->hw_midi && blood_midi_hw_mac_ports_dirty(g->hw_midi)) {
        gui_sync_hw_ports(g);
    }
    if (g->hw_midi) {
        uint8_t rx_buf[BLOOD_MIDI_HW_MAC_MAX_SYSEX];
        uint32_t rx_len = 0u;
        while (blood_midi_hw_mac_pop_rx_sysex(g->hw_midi, rx_buf, sizeof(rx_buf), &rx_len) > 0) {
            if (rx_len > 0u) {
                gui_shared_lock(g);
                gui_snapshot_params_locked(g, g->pre_param_vals);
                blood_dsp_v1_hw_push_rx_sysex(g->shared_handle, rx_buf, rx_len);
                gui_snapshot_params_locked(g, g->post_param_vals);
                gui_shared_unlock(g);
                gui_emit_param_diffs(g, false, 0u);
            }
        }
        uint32_t sel_port = 0u;
        bool has_sel = false;
        gui_shared_lock(g);
        has_sel = (blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0);
        gui_shared_unlock(g);
        if (has_sel) {
            uint8_t st = 0u, d1 = 0u, d2 = 0u;
            while (blood_midi_hw_mac_pop_rx_midi(g->hw_midi, sel_port, &st, &d1, &d2) > 0) {
                gui_shared_lock(g);
                gui_snapshot_params_locked(g, g->pre_param_vals);
                blood_dsp_v1_hw_push_rx_midi(g->shared_handle, st, d1, d2);
                gui_snapshot_params_locked(g, g->post_param_vals);
                gui_shared_unlock(g);
                gui_emit_param_diffs(g, false, 0u);
            }
        }
    }

    uint64_t now = mach_absolute_time();
    uint32_t dt_ms = 16u;
    if (g->last_tick_mach != 0u) {
        double elapsed = gui_mach_ms_since(g->last_tick_mach);
        if (elapsed < 1.0) elapsed = 1.0;
        if (elapsed > 100.0) elapsed = 100.0;
        dt_ms = (uint32_t)(elapsed + 0.5);
    }
    g->last_tick_mach = now;
    gui_shared_lock(g);
    blood_dsp_v1_hw_tick(g->shared_handle, dt_ms);
    gui_shared_unlock(g);

    gui_drain_midi(g);

    if (g->hw_midi) {
        uint32_t sel_port = 0u;
        uint8_t tx_buf[BLOOD_MIDI_HW_MAC_MAX_SYSEX];
        uint32_t tx_len = 0u;
        for (int iter = 0; iter < 16; ++iter) {
            bool has_hw_port = false;
            int32_t popped = 0;
            gui_shared_lock(g);
            has_hw_port = (blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0
                && blood_midi_hw_mac_port_is_valid_hw(g->hw_midi, sel_port));
            popped = blood_dsp_v1_hw_pop_tx_sysex(g->shared_handle, tx_buf, sizeof(tx_buf), &tx_len);
            gui_shared_unlock(g);
            if (popped <= 0) break;
            if (has_hw_port && tx_len > 0u) {
                blood_midi_hw_mac_send_sysex(g->hw_midi, sel_port, tx_buf, tx_len);
            }
        }
    }

    if (!g->in_file_dialog) {
        uint32_t action_kind = BLOOD_FILE_ACTION_NONE;
        gui_shared_lock(g);
        int32_t has_act = blood_dsp_v1_hw_pop_file_action(g->shared_handle, &action_kind);
        gui_shared_unlock(g);
        if (has_act > 0 && action_kind != BLOOD_FILE_ACTION_NONE) {
            g->in_file_dialog = true;
            if (action_kind == BLOOD_FILE_ACTION_IMPORT_SYX) {
                uint8_t syx_buf[65536];
                uint32_t syx_len = 0u;
                if (blood_macos_open_syx_file(syx_buf, sizeof(syx_buf), &syx_len) > 0 && syx_len > 0u) {
                    gui_shared_lock(g);
                    gui_snapshot_params_locked(g, g->pre_param_vals);
                    blood_dsp_v1_hw_apply_imported_syx(g->shared_handle, syx_buf, syx_len);
                    gui_snapshot_params_locked(g, g->post_param_vals);
                    gui_shared_unlock(g);
                    gui_emit_param_diffs(g, false, 0u);
                }
            } else if (action_kind == BLOOD_FILE_ACTION_EXPORT_SYX
                       || action_kind == BLOOD_FILE_ACTION_BACKUP_BANK) {
                uint8_t syx_buf[65536];
                uint32_t syx_len = 0u;
                gui_shared_lock(g);
                int32_t built = blood_dsp_v1_hw_build_export_syx(g->shared_handle, action_kind, syx_buf, sizeof(syx_buf), &syx_len);
                gui_shared_unlock(g);
                if (built > 0 && syx_len > 0u) {
                    const char *def_name = (action_kind == BLOOD_FILE_ACTION_BACKUP_BANK)
                        ? "jt4000_bank32.syx"
                        : "jt4000_patch.syx";
                    blood_macos_save_syx_file(def_name, syx_buf, syx_len);
                }
            }
            g->in_file_dialog = false;
        }
    }
}
#endif

static void gui_render_frame(BloodClapGuiMac *g) {
    if (!g || !g->cmds) return;
#ifdef BLOOD_UI_METAL
    if (!g->metal && (!g->surface || !g->canvas_ctx)) return;
#else
    if (!g->surface || !g->canvas_ctx) return;
#endif
    uint32_t clen = 0u, slen = 0u, tlen = 0u, cur = BLOOD_CURSOR_ARROW;
    gui_shared_lock(g);
    int32_t changed = blood_dsp_v1_gui_build_canvas(
        g->shared_handle,
        g->cmds, CLAP_GUI_MAX_CMDS, &clen,
        g->segs, CLAP_GUI_MAX_SEGS, &slen,
        g->text, CLAP_GUI_MAX_TEXT, &tlen,
        &cur
    );
    gui_shared_unlock(g);
    gui_apply_cursor(g, cur);
    if (changed > 0 || !g->has_rendered_once) {
        if (changed > 0) {
            g->cmds_len = clen;
            g->segs_len = slen;
            g->text_len = tlen;
        }
        g->has_rendered_once = true;
        if (g->cmds_len > 0u) {
#ifdef BLOOD_UI_METAL
            if (g->metal) {
                if (blood_ui_metal_render(
                        g->metal,
                        g->cmds, g->cmds_len,
                        g->segs, g->segs_len,
                        g->text, g->text_len) == 0) {
                    g->metal_has_frame = true;
                    gui_sync_metal_layer(g, false, false);
                    gui_present_metal_if_ready(g);
                }
                return;
            }
#endif
            float area = blood_mac_surface_update(
                g->surface, g->canvas_ctx,
                g->cmds, g->cmds_len,
                g->segs, g->segs_len,
                g->text, g->text_len
            );
            if (area > 0.0f && g->view) {
                [g->view setNeedsDisplay:YES];
            }
        }
    }
#ifdef BLOOD_UI_METAL
    else if (g->metal && g->metal_has_frame && !g->metal_presented_once) {
        gui_sync_metal_layer(g, true, true);
    }
#endif
}

#ifdef BLOOD_PLUGIN_FILE_INPUT
/* File input: the editor asked for an open dialog. The panel does not block the host. */
static void gui_poll_file_request(BloodClapGuiMac *g) {
    if (g->open_panel_up) return;
    gui_shared_lock(g);
    int want = blood_ui_file_poll_request(g->shared_handle);
    gui_shared_unlock(g);
    if (want != 1) return;
    g->open_panel_up = true;
    NSMutableData *alive = g->panel_alive;
    BloodClapGuiMac *gp = g;
    blood_mac_file_open_panel(g->view ? [g->view window] : nil, ^(const char *path) {
        if (!alive || *(const uint8_t *)[alive bytes] == 0u) return;   /* the editor was destroyed */
        if (path) {
            gui_shared_lock(gp);
            blood_ui_file_deliver_path(gp->shared_handle, path, "dialog");
            gui_shared_unlock(gp);
        }
        gp->open_panel_up = false;
    });
}

static NSDragOperation imp_gui_draggingEntered(id self, SEL _cmd, id<NSDraggingInfo> info) {
    (void)self; (void)_cmd;
    return blood_mac_file_drag_operation(info);
}

static BOOL imp_gui_performDragOperation(id self, SEL _cmd, id<NSDraggingInfo> info) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return NO;
    gui_shared_lock(g);
    BOOL ok = blood_mac_file_perform_drop(g->shared_handle, info);
    gui_shared_unlock(g);
    return ok;
}
#endif

#ifdef BLOOD_PLUGIN_EXPORT
/* Editor export: clipboard text goes out at once, a file through a save sheet that does not block
 * the host. The sheet owns the bytes, so it may finish after this editor is gone. */
static void gui_poll_export(BloodClapGuiMac *g) {
    BloodUiExport ex;
    gui_shared_lock(g);
    int want = blood_ui_export_poll(g->shared_handle, &ex);
    gui_shared_unlock(g);
    if (want != 1) return;
    blood_mac_export_perform(&ex, g->view ? [g->view window] : nil, nil);
}
#endif

static void gui_tick_frame(BloodClapGuiMac *g) {
    if (!g) return;
#ifdef BLOOD_PLUGIN_FILE_INPUT
    gui_poll_file_request(g);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    gui_poll_export(g);
#endif
#ifdef BLOOD_PLUGIN_HW_MIDI
    gui_tick_hw_midi(g);
#else
    gui_drain_midi(g);
#endif
    gui_render_frame(g);
}

static void gui_start_timer(BloodClapGuiMac *g) {
    if (!g || g->timer || !g->timer_proxy) return;
    g->timer = [NSTimer timerWithTimeInterval:(1.0 / 60.0)
                                       target:g->timer_proxy
                                     selector:@selector(onTick:)
                                     userInfo:nil
                                      repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:g->timer forMode:NSRunLoopCommonModes];
}

static void gui_stop_timer(BloodClapGuiMac *g) {
    if (!g || !g->timer) return;
    [g->timer invalidate];
    g->timer = nil;
}

#include "blood_clap_a11y_macos.h"

/* --- Dynamic NSView IMPs --- */
static BOOL imp_gui_isFlipped(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL imp_gui_acceptsFirstMouse(id self, SEL _cmd, NSEvent *ev) {
    (void)self; (void)_cmd; (void)ev;
    return YES;
}

static BOOL imp_gui_acceptsFirstResponder(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static void imp_gui_drawRect(id self, SEL _cmd, NSRect dirty) {
    (void)_cmd; (void)dirty;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        if (!g->has_rendered_once) {
            gui_render_frame(g);
        } else {
            gui_sync_metal_layer(g, true, true);
        }
        return;
    }
#endif
    if (!g->surface) return;
    if (!g->has_rendered_once) gui_render_frame(g);
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;
    CGImageRef img = blood_mac_surface_create_image(g->surface);
    if (img) {
        NSRect b = [(NSView *)self bounds];
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, 0.0, b.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        bool is_exact_1x = (g->cur_w == g->logical_w && g->cur_h == g->logical_h)
            && (fabs(b.size.width - (CGFloat)g->logical_w) < 0.5)
            && (fabs(b.size.height - (CGFloat)g->logical_h) < 0.5);
        CGContextSetInterpolationQuality(ctx, is_exact_1x ? kCGInterpolationNone : kCGInterpolationHigh);
        CGContextDrawImage(ctx, b, img);
        CGContextRestoreGState(ctx);
        CGImageRelease(img);
    }
}

static void imp_gui_setFrameSize(id self, SEL _cmd, NSSize newSize) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL, NSSize))objc_msgSendSuper)(&sup, _cmd, newSize);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    if (newSize.width >= 1.0 && newSize.height >= 1.0) {
        g->cur_w = (uint32_t)llround((double)newSize.width);
        g->cur_h = (uint32_t)llround((double)newSize.height);
    }
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        gui_sync_metal_layer(g, true, false);
    }
#endif
}

static void imp_gui_viewDidMoveToWindow(id self, SEL _cmd) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        g->metal_presented_once = false;
        if ([(NSView *)self window] != nil) gui_sync_metal_layer(g, true, true);
    }
#endif
}

/* Sent when this view or any view above it is shown again. The layer has lost what it showed, and
 * the plugin may have nothing new to draw, so the last frame is presented again. */
static void imp_gui_viewDidUnhide(id self, SEL _cmd) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        g->metal_presented_once = false;
        gui_sync_metal_layer(g, true, true);
        return;
    }
#endif
    [(NSView *)self setNeedsDisplay:YES];
}

static void imp_gui_viewDidHide(id self, SEL _cmd) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
#ifdef BLOOD_UI_METAL
    g->metal_presented_once = false;
#endif
}

static void imp_gui_viewDidChangeBackingProperties(id self, SEL _cmd) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        gui_sync_metal_layer(g, true, true);
    }
#endif
}

static void imp_gui_updateTrackingAreas(id self, SEL _cmd) {
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, _cmd);
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSView *v = (NSView *)self;
    if (g->tracking_area) {
        [v removeTrackingArea:g->tracking_area];
        g->tracking_area = nil;
    }
    NSTrackingAreaOptions opts =
        NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited
        | NSTrackingActiveAlways | NSTrackingInVisibleRect;
    g->tracking_area = [[NSTrackingArea alloc] initWithRect:v.bounds options:opts owner:v userInfo:nil];
    [v addTrackingArea:g->tracking_area];
}

static void imp_gui_mouseExited(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    gui_shared_lock(g);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_LEAVE, -1.0f, -1.0f, 0.0f, gui_mods_from_event(ev));
    gui_shared_unlock(g);
    gui_render_frame(g);
}

static bool gui_try_context_menu(BloodClapGuiMac *g, NSView *v, NSEvent *ev) {
    if (!g || !g->ctx_menu_cb) return false;
    if (g->is_dragging) {
        gui_end_all_gestures(g);
    }
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    gui_shared_unlock(g);

    NSPoint vp = [v convertPoint:ev.locationInWindow fromView:nil];
    int32_t cx = (int32_t)llround((double)vp.x);
    int32_t cy = (int32_t)llround((double)vp.y);
    if (!g->ctx_menu_cb(
            g->ctx_menu_user_data,
            g->has_last_touched_param,
            g->last_touched_param_id,
            cx,
            cy)) {
        return false;
    }

    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->last_param_vals);
    gui_shared_unlock(g);
    gui_render_frame(g);
    return true;
}

static void imp_gui_rightMouseDown(id self, SEL _cmd, NSEvent *ev);

static void imp_gui_mouseDown(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    if ((ev.modifierFlags & NSEventModifierFlagControl) != 0) {
        imp_gui_rightMouseDown(self, _cmd, ev);
        return;
    }
    if (g->is_dragging) {
        gui_end_all_gestures(g);
    }
    NSView *v = (NSView *)self;
    if (v.window) [v.window makeFirstResponder:v];
    NSPoint p = gui_map_point(g, v, ev);
    bool is_dbl = (ev.clickCount == 2);
    uint32_t kind = is_dbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    blood_dsp_v1_gui_pointer(g->shared_handle, kind, (float)p.x, (float)p.y, 0.0f, gui_mods_from_event(ev));
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_shared_unlock(g);
    if (is_dbl) {
        gui_emit_param_diffs(g, false, 0u);
    } else {
        g->is_dragging = true;
        gui_emit_param_diffs(g, true, 2u);
    }
    gui_drain_midi(g);
    gui_render_frame(g);
}

static void imp_gui_rightMouseDown(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSView *v = (NSView *)self;
    if (v.window) [v.window makeFirstResponder:v];
    if (gui_try_context_menu(g, v, ev)) {
        return;
    }
    NSPoint p = gui_map_point(g, v, ev);
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_RIGHT_DOWN, (float)p.x, (float)p.y, 0.0f, gui_mods_from_event(ev));
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_shared_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    gui_drain_midi(g);
    gui_render_frame(g);
}

static void imp_gui_mouseMoved(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSPoint p = gui_map_point(g, (NSView *)self, ev);
    gui_shared_lock(g);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_MOVE, (float)p.x, (float)p.y, 0.0f, gui_mods_from_event(ev));
    gui_shared_unlock(g);
}

static void imp_gui_mouseDragged(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSPoint p = gui_map_point(g, (NSView *)self, ev);
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_DRAG, (float)p.x, (float)p.y, 0.0f, gui_mods_from_event(ev));
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_shared_unlock(g);
    g->is_dragging = true;
    gui_emit_param_diffs(g, true, UINT32_MAX);
    gui_drain_midi(g);
    gui_render_frame(g);
}

static void imp_gui_mouseUp(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSPoint p = gui_map_point(g, (NSView *)self, ev);
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_UP, (float)p.x, (float)p.y, 0.0f, gui_mods_from_event(ev));
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_shared_unlock(g);
    gui_emit_param_diffs(g, true, UINT32_MAX);
    gui_end_all_gestures(g);
    gui_drain_midi(g);
    gui_render_frame(g);
}

static void imp_gui_scrollWheel(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return;
    NSPoint p = gui_map_point(g, (NSView *)self, ev);
    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_SCROLL, (float)p.x, (float)p.y, (float)ev.scrollingDeltaY, gui_mods_from_event(ev));
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_shared_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    gui_drain_midi(g);
    gui_render_frame(g);
}

#ifdef BLOOD_UI_KEY_INPUT
static bool gui_dispatch_key_event(BloodClapGuiMac *g, NSEvent *ev) {
    if (!g || !ev) return false;
    NSEventModifierFlags flags = ev.modifierFlags;
    bool has_cmd  = (flags & NSEventModifierFlagCommand) != 0;
    bool has_ctrl = (flags & NSEventModifierFlagControl) != 0;

    bool has_key = true;
    uint32_t kind = BLOOD_KEY_CHAR;
    uint32_t cp = 0u;
    switch (ev.keyCode) {
        case 51:           kind = BLOOD_KEY_BACKSPACE; break;
        case 117:          kind = BLOOD_KEY_DELETE; break;
        case 115:          kind = BLOOD_KEY_HOME; break;
        case 119:          kind = BLOOD_KEY_END; break;
        case 36: case 76:  kind = BLOOD_KEY_ENTER; break;
        case 53:           kind = BLOOD_KEY_ESCAPE; break;
        case 126:          kind = BLOOD_KEY_UP; break;
        case 125:          kind = BLOOD_KEY_DOWN; break;
        case 123:          kind = BLOOD_KEY_LEFT; break;
        case 124:          kind = BLOOD_KEY_RIGHT; break;
        case 48:           kind = BLOOD_KEY_TAB; break;
        default: {
            NSString *chars = (has_cmd || has_ctrl) ? ev.charactersIgnoringModifiers : ev.characters;
            if ((!chars || chars.length == 0) && ev.characters.length > 0) {
                chars = ev.characters;
            }
            if (chars && chars.length > 0) {
                unichar ch = [chars characterAtIndex:0];
                if (ch >= 32 && ch <= 126) {
                    kind = BLOOD_KEY_CHAR;
                    cp = (uint32_t)ch;
                } else {
                    has_key = false;
                }
            } else {
                has_key = false;
            }
            break;
        }
    }
    if (!has_key) return false;

    /* With Cmd held, only offer Undo/Redo/Select-All shortcuts (Cmd+Z / Cmd+Shift+Z / Cmd+Y / Cmd+A)
     * to plugin UI; let all other Cmd shortcuts (Cmd+Q, Cmd+S, Cmd+W, etc.) pass straight through to the host! */
    if (has_cmd) {
        bool is_plugin_cmd = (kind == BLOOD_KEY_CHAR)
            && (cp == 'z' || cp == 'Z' || cp == 'y' || cp == 'Y' || cp == 'a' || cp == 'A');
        if (!is_plugin_cmd) return false;
    }

    gui_shared_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int32_t consumed = blood_dsp_v1_gui_key(g->shared_handle, kind, cp, gui_mods_from_event(ev));
    if (consumed > 0) {
        gui_snapshot_params_locked(g, g->post_param_vals);
    }
    gui_shared_unlock(g);
    if (consumed > 0) {
        gui_emit_param_diffs(g, false, 0u);
        gui_drain_midi(g);
        gui_render_frame(g);
        return true;
    }
    return false;
}
#endif

static void imp_gui_keyDown(id self, SEL _cmd, NSEvent *ev) {
    BloodClapGuiMac *g = gui_from_obj(self);
#ifdef BLOOD_UI_KEY_INPUT
    if (gui_dispatch_key_event(g, ev)) {
        return;
    }
#endif
    if (blood_a11y_handle_key_down(g, ev)) {
        return;
    }
    /* Polite DAW responder chain: pass unhandled keys (Spacebar, empty Cmd+Z, etc.) to host! */
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    ((void (*)(struct objc_super *, SEL, NSEvent *))objc_msgSendSuper)(&sup, _cmd, ev);
}

static BOOL imp_gui_performKeyEquivalent(id self, SEL _cmd, NSEvent *ev) {
#ifdef BLOOD_UI_KEY_INPUT
    BloodClapGuiMac *g = gui_from_obj(self);
    NSView *v = (NSView *)self;
    if (g && v.window && v.window.firstResponder == v
        && (ev.modifierFlags & NSEventModifierFlagCommand) != 0) {
        if (gui_dispatch_key_event(g, ev)) {
            return YES;
        }
    }
#endif
    struct objc_super sup = { .receiver = self, .super_class = [NSView class] };
    return ((BOOL (*)(struct objc_super *, SEL, NSEvent *))objc_msgSendSuper)(&sup, _cmd, ev);
}

static void imp_gui_onTick(id self, SEL _cmd, NSTimer *timer) {
    (void)_cmd; (void)timer;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g || !g->visible) return;
    gui_tick_frame(g);
}

static void ensure_gui_classes(void) {
    pthread_mutex_lock(&g_gui_cls_mutex);
    if (g_gui_view_cls == Nil) {
        pid_t pid = getpid();
        unsigned seq = atomic_fetch_add(&g_gui_cls_seq, 1u);
        char vname[80];
        char tname[80];
        snprintf(vname, sizeof(vname), "BloodClapCanvasView_%d_%u_%p", (int)pid, seq, (void *)&g_gui_cls_mutex);
        snprintf(tname, sizeof(tname), "BloodClapCanvasTimer_%d_%u_%p", (int)pid, seq, (void *)&g_gui_cls_mutex);

        Class vc = objc_allocateClassPair([NSView class], vname, 0);
        if (vc) {
            char sig_draw[64];
            char sig_set_frame_size[64];
            snprintf(sig_draw, sizeof(sig_draw), "v@:%s", @encode(NSRect));
            snprintf(sig_set_frame_size, sizeof(sig_set_frame_size), "v@:%s", @encode(NSSize));
            class_addMethod(vc, @selector(isFlipped), (IMP)imp_gui_isFlipped, "c@:");
            class_addMethod(vc, @selector(acceptsFirstMouse:), (IMP)imp_gui_acceptsFirstMouse, "c@:@");
            class_addMethod(vc, @selector(acceptsFirstResponder), (IMP)imp_gui_acceptsFirstResponder, "c@:");
            class_addMethod(vc, @selector(drawRect:), (IMP)imp_gui_drawRect, sig_draw);
            class_addMethod(vc, @selector(setFrameSize:), (IMP)imp_gui_setFrameSize, sig_set_frame_size);
            class_addMethod(vc, @selector(viewDidMoveToWindow), (IMP)imp_gui_viewDidMoveToWindow, "v@:");
            class_addMethod(vc, @selector(viewDidChangeBackingProperties), (IMP)imp_gui_viewDidChangeBackingProperties, "v@:");
            class_addMethod(vc, @selector(viewDidUnhide), (IMP)imp_gui_viewDidUnhide, "v@:");
            class_addMethod(vc, @selector(viewDidHide), (IMP)imp_gui_viewDidHide, "v@:");
            class_addMethod(vc, @selector(updateTrackingAreas), (IMP)imp_gui_updateTrackingAreas, "v@:");
            class_addMethod(vc, @selector(mouseDown:), (IMP)imp_gui_mouseDown, "v@:@");
            class_addMethod(vc, @selector(rightMouseDown:), (IMP)imp_gui_rightMouseDown, "v@:@");
            class_addMethod(vc, @selector(mouseMoved:), (IMP)imp_gui_mouseMoved, "v@:@");
            class_addMethod(vc, @selector(mouseExited:), (IMP)imp_gui_mouseExited, "v@:@");
            class_addMethod(vc, @selector(mouseDragged:), (IMP)imp_gui_mouseDragged, "v@:@");
            class_addMethod(vc, @selector(mouseUp:), (IMP)imp_gui_mouseUp, "v@:@");
            class_addMethod(vc, @selector(scrollWheel:), (IMP)imp_gui_scrollWheel, "v@:@");
            class_addMethod(vc, @selector(keyDown:), (IMP)imp_gui_keyDown, "v@:@");
#ifdef BLOOD_PLUGIN_FILE_INPUT
            {
                char sig_drag[32];
                char sig_drop[32];
                snprintf(sig_drag, sizeof(sig_drag), "%s@:@", @encode(NSDragOperation));
                snprintf(sig_drop, sizeof(sig_drop), "%s@:@", @encode(BOOL));
                class_addMethod(vc, @selector(draggingEntered:), (IMP)imp_gui_draggingEntered, sig_drag);
                class_addMethod(vc, @selector(draggingUpdated:), (IMP)imp_gui_draggingEntered, sig_drag);
                class_addMethod(vc, @selector(performDragOperation:), (IMP)imp_gui_performDragOperation, sig_drop);
            }
#endif
            class_addMethod(vc, @selector(performKeyEquivalent:), (IMP)imp_gui_performKeyEquivalent, "c@:@");
            blood_a11y_register_view_methods(vc);
            objc_registerClassPair(vc);
            g_gui_view_cls = vc;
        }

        Class tc = objc_allocateClassPair([NSObject class], tname, 0);
        if (tc) {
            class_addMethod(tc, @selector(onTick:), (IMP)imp_gui_onTick, "v@:@");
            objc_registerClassPair(tc);
            g_gui_timer_cls = tc;
        }
    }
    pthread_mutex_unlock(&g_gui_cls_mutex);
}

/* --- Public C API called by clap_entry_shim.c / lv2_ui_macos.m / direct_vst3_shim.c --- */
BloodClapGuiMac *blood_clap_gui_mac_create(
    uint64_t            shared_handle,
    pthread_mutex_t    *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
) {
    return blood_clap_gui_mac_create_ex(
        shared_handle, shared_mutex, plugin_name, midi_cb, midi_user_data,
        NULL, 0u, NULL, NULL
    );
}

BloodClapGuiMac *blood_clap_gui_mac_create_ex(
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
    ensure_gui_classes();
    if (!g_gui_view_cls || !g_gui_timer_cls) return NULL;

    uint32_t w = 800u, h = 600u;
    BLOOD_RT_THREAD_ENTER();
    if (shared_mutex) pthread_mutex_lock(shared_mutex);
    int32_t sz_rc = blood_dsp_v1_gui_size(shared_handle, &w, &h);
    if (shared_mutex) pthread_mutex_unlock(shared_mutex);
    if (sz_rc != BLOOD_OK || w == 0u || h == 0u) {
        return NULL;
    }

    BloodClapGuiMac *g = (BloodClapGuiMac *)calloc(1, sizeof(BloodClapGuiMac));
    if (!g) return NULL;

    g->shared_handle = shared_handle;
    g->shared_mutex = shared_mutex;
    g->logical_w = w;
    g->logical_h = h;
    g->cur_w = w;
    g->cur_h = h;
    g->midi_cb = midi_cb;
    g->midi_user_data = midi_user_data;
    g->param_cb = param_cb;
    g->param_user_data = param_user_data;
    g->last_cursor = BLOOD_CURSOR_ARROW;
    g->a11y_focus_idx = -1;
    snprintf(
        g->plugin_name,
        sizeof(g->plugin_name),
        "%s",
        (plugin_name && plugin_name[0] != '\0') ? plugin_name : "Blood DSP Plugin"
    );

    if (param_cb && param_count > 0u) {
        g->param_count = param_count;
        g->param_ids = (uint32_t *)calloc(param_count, sizeof(uint32_t));
        g->last_param_vals = (double *)calloc(param_count, sizeof(double));
        g->pre_param_vals = (double *)calloc(param_count, sizeof(double));
        g->post_param_vals = (double *)calloc(param_count, sizeof(double));
        g->active_gestures = (uint8_t *)calloc(param_count, sizeof(uint8_t));
        if (!g->param_ids || !g->last_param_vals || !g->pre_param_vals
            || !g->post_param_vals || !g->active_gestures) {
            blood_clap_gui_mac_destroy(g);
            return NULL;
        }
        for (uint32_t i = 0u; i < param_count; ++i) {
            g->param_ids[i] = param_ids ? param_ids[i] : i;
        }
        gui_shared_lock(g);
        gui_snapshot_params_locked(g, g->last_param_vals);
        gui_shared_unlock(g);
    }

    g->cmds = (BloodDrawCmdV1 *)calloc(CLAP_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1));
    g->segs = (BloodPathSegV1 *)calloc(CLAP_GUI_MAX_SEGS, sizeof(BloodPathSegV1));
    g->text = (uint8_t *)calloc(CLAP_GUI_MAX_TEXT, sizeof(uint8_t));

#ifdef BLOOD_UI_METAL
    if (!gui_metal_env_disabled()) {
        g->metal = blood_ui_metal_create(w, h, 2.0f);
    }
    if (!g->metal) {
        g->canvas_ctx = blood_mac_canvas_create();
        g->surface = blood_mac_surface_create(w, h, 2.0f);
    }
    if ((!g->metal && (!g->canvas_ctx || !g->surface)) || !g->cmds || !g->segs || !g->text) {
        blood_clap_gui_mac_destroy(g);
        return NULL;
    }
#else
    g->canvas_ctx = blood_mac_canvas_create();
    g->surface = blood_mac_surface_create(w, h, 2.0f);
    if (!g->canvas_ctx || !g->surface || !g->cmds || !g->segs || !g->text) {
        blood_clap_gui_mac_destroy(g);
        return NULL;
    }
#endif
    pthread_mutex_lock(&g_gui_frame_cache_mutex);
    blood_gui_frame_cache_take(g->shared_handle,
        g->cmds, CLAP_GUI_MAX_CMDS, &g->cmds_len,
        g->segs, CLAP_GUI_MAX_SEGS, &g->segs_len,
        g->text, CLAP_GUI_MAX_TEXT, &g->text_len);
    pthread_mutex_unlock(&g_gui_frame_cache_mutex);

    NSRect frame = NSMakeRect(0.0, 0.0, (CGFloat)w, (CGFloat)h);
    g->view = [[g_gui_view_cls alloc] initWithFrame:frame];
    g->timer_proxy = [[g_gui_timer_cls alloc] init];
    NSValue *boxed = [NSValue valueWithPointer:g];
    objc_setAssociatedObject(g->view, kGuiAssocKey, boxed, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(g->timer_proxy, kGuiAssocKey, boxed, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    g->open_panel_up = false;
    g->panel_alive = [NSMutableData dataWithLength:1u];
    *(uint8_t *)[g->panel_alive mutableBytes] = 1u;
    if (g->view) blood_mac_file_register_drop(g->view);
#endif

#ifdef BLOOD_UI_METAL
    if (g->metal && g->view) {
        CGFloat scale = gui_view_backing_scale(g->view);
        CAMetalLayer *ml = [CAMetalLayer layer];
        ml.pixelFormat = MTLPixelFormatBGRA8Unorm;
        ml.framebufferOnly = YES;
        ml.opaque = YES;
        ml.contentsScale = scale;
        ml.drawableSize = CGSizeMake(floor((CGFloat)w * scale + 0.5), floor((CGFloat)h * scale + 0.5));
        ml.frame = g->view.bounds;
        ml.needsDisplayOnBoundsChange = NO;
        ml.displaySyncEnabled = NO;
        /* AppKit layer-hosting order: setLayer: MUST precede setWantsLayer:YES! */
        [g->view setLayer:ml];
        [g->view setWantsLayer:YES];
        g->metal_layer = ml;
    }
#endif

#ifdef BLOOD_PLUGIN_HW_MIDI
    g->hw_midi = blood_midi_hw_mac_create(plugin_name ? plugin_name : "Blood DSP Plugin");
    if (g->hw_midi) {
        gui_sync_hw_ports(g);
    }
#endif

    return g;
}

void blood_clap_gui_mac_set_context_menu_cb(
    BloodClapGuiMac          *g,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
) {
    if (!g) return;
    g->ctx_menu_cb = cb;
    g->ctx_menu_user_data = user_data;
}

void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle);
void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle) {
    pthread_mutex_lock(&g_gui_frame_cache_mutex);
    blood_gui_frame_cache_drop(shared_handle);
    pthread_mutex_unlock(&g_gui_frame_cache_mutex);
}

void blood_clap_gui_mac_destroy(BloodClapGuiMac *g) {
    if (!g) return;
    pthread_mutex_lock(&g_gui_frame_cache_mutex);
    blood_gui_frame_cache_put(g->shared_handle, g->cmds, g->cmds_len, g->segs, g->segs_len, g->text, g->text_len);
    pthread_mutex_unlock(&g_gui_frame_cache_mutex);
#ifdef BLOOD_PLUGIN_FILE_INPUT
    if (g->panel_alive) {
        *(uint8_t *)[g->panel_alive mutableBytes] = 0u;   /* an open panel finishing later does nothing */
        g->panel_alive = nil;
    }
#endif
    gui_stop_timer(g);
    gui_end_all_gestures(g);
    blood_a11y_teardown(g);
    if (g->timer_proxy) {
        objc_setAssociatedObject(g->timer_proxy, kGuiAssocKey, nil, OBJC_ASSOCIATION_ASSIGN);
        g->timer_proxy = nil;
    }
    if (g->view) {
        objc_setAssociatedObject(g->view, kGuiAssocKey, nil, OBJC_ASSOCIATION_ASSIGN);
        if (g->tracking_area) {
            [g->view removeTrackingArea:g->tracking_area];
            g->tracking_area = nil;
        }
#ifdef BLOOD_UI_METAL
        if (g->metal_layer) {
            [g->view setLayer:nil];
            g->metal_layer = nil;
        }
#endif
        [g->view removeFromSuperview];
        g->view = nil;
    }
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        blood_ui_metal_destroy(g->metal);
        g->metal = NULL;
    }
#endif
#ifdef BLOOD_PLUGIN_HW_MIDI
    if (g->hw_midi) {
        blood_midi_hw_mac_destroy(g->hw_midi);
        g->hw_midi = NULL;
    }
#endif
    if (g->surface) blood_mac_surface_destroy(g->surface);
    if (g->canvas_ctx) blood_mac_canvas_destroy(g->canvas_ctx);
    free(g->param_ids);
    free(g->last_param_vals);
    free(g->pre_param_vals);
    free(g->post_param_vals);
    free(g->active_gestures);
    free(g->cmds);
    free(g->segs);
    free(g->text);
    free(g);
}

bool blood_clap_gui_mac_get_size(BloodClapGuiMac *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = (g->cur_w > 0u) ? g->cur_w : g->logical_w;
    *out_h = (g->cur_h > 0u) ? g->cur_h : g->logical_h;
    return true;
}

bool blood_clap_gui_mac_get_logical_size(BloodClapGuiMac *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = g->logical_w;
    *out_h = g->logical_h;
    return true;
}

bool blood_clap_gui_mac_set_size(BloodClapGuiMac *g, uint32_t w, uint32_t h) {
    if (!g || w == 0u || h == 0u) return false;
    g->cur_w = w;
    g->cur_h = h;
    if (g->view) {
        NSRect f = [g->view frame];
        f.size.width = (CGFloat)w;
        f.size.height = (CGFloat)h;
        [g->view setFrame:f];
#ifdef BLOOD_UI_METAL
        if (g->metal) {
            gui_sync_metal_layer(g, true, false);
        } else {
            [g->view setNeedsDisplay:YES];
        }
#else
        [g->view setNeedsDisplay:YES];
#endif
    }
    return true;
}

bool blood_clap_gui_mac_set_parent(BloodClapGuiMac *g, void *parent_nsview) {
    if (!g || !g->view || !parent_nsview) return false;
    NSView *parent = (__bridge NSView *)parent_nsview;
    uint32_t w = (g->cur_w > 0u) ? g->cur_w : g->logical_w;
    uint32_t h = (g->cur_h > 0u) ? g->cur_h : g->logical_h;
    [g->view removeFromSuperview];
    [g->view setFrame:NSMakeRect(0.0, 0.0, (CGFloat)w, (CGFloat)h)];
    [g->view setAutoresizingMask:NSViewNotSizable];
    [parent addSubview:g->view];
    g->attached = true;
    g->visible = true;
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        g->metal_presented_once = false;
        gui_sync_metal_layer(g, false, false);
    }
#endif
    gui_render_frame(g);
    gui_start_timer(g);
    return true;
}

bool blood_clap_gui_mac_show(BloodClapGuiMac *g) {
    if (!g || !g->view) return false;
    g->visible = true;
    [g->view setHidden:NO];
#ifdef BLOOD_UI_METAL
    if (g->metal) {
        g->metal_presented_once = false;
        gui_sync_metal_layer(g, false, false);
    }
#endif
    gui_render_frame(g);
    if (g->attached) gui_start_timer(g);
    return true;
}

bool blood_clap_gui_mac_hide(BloodClapGuiMac *g) {
    if (!g || !g->view) return false;
    g->visible = false;
    gui_stop_timer(g);
    gui_end_all_gestures(g);
    [g->view setHidden:YES];
    return true;
}

void *blood_clap_gui_mac_get_view(BloodClapGuiMac *g) {
    if (!g || !g->view) return NULL;
    g->attached = true;
    g->visible = true;
    gui_render_frame(g);
    gui_start_timer(g);
    return (__bridge void *)g->view;
}

void blood_clap_gui_mac_idle(BloodClapGuiMac *g) {
    if (!g || !g->visible) return;
    gui_tick_frame(g);
}

#endif /* __APPLE__ */
