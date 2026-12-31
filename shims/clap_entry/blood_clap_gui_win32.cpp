#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "blood_clap_gui_win32.h"
#include "blood_dsp_v1.h"
#include "blood_ui_win32.h"
#include "blood_ui_file_win32.h"
#include "blood_ui_export_win32.h"
#ifdef BLOOD_PLUGIN_HW_MIDI
#include "blood_midi_hw_win32.h"
#endif

#include <windows.h>
#include <windowsx.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define WIN_GUI_MAX_CMDS 16384u
#define WIN_GUI_MAX_SEGS 65536u
#define WIN_GUI_MAX_TEXT 65536u
#define WIN_GUI_TIMER_ID 101u

class BloodWinA11yRoot;

struct BloodClapGuiWin {
    uint64_t                shared_handle;
    CRITICAL_SECTION       *shared_cs;
    char                    plugin_name[128];
    uint32_t                logical_w;
    uint32_t                logical_h;
    uint32_t                cur_w;
    uint32_t                cur_h;
    float                   dpi_scale;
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

    HWND                    hwnd;
    BloodWinCanvasCtx      *canvas_ctx;
    ID2D1HwndRenderTarget  *rt;
    BloodWinA11yRoot       *a11y_root;

    BloodDrawCmdV1         *cmds;
    BloodPathSegV1         *segs;
    uint8_t                *text;
    uint32_t                cmds_len;
    uint32_t                segs_len;
    uint32_t                text_len;
    uint32_t                last_cursor;
    bool                    dragging;
    bool                    has_frame;
#ifdef BLOOD_PLUGIN_HW_MIDI
    BloodMidiHwWin         *hw_midi;
    ULONGLONG               last_hw_tick_ms;
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
    BloodWinFileInput       file_in;
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    BloodWinExportState     export_state;
#endif
};

static std::atomic<uint32_t> g_win_cls_seq{0u};
static wchar_t g_win_cls_name[64] = {0};
static bool g_win_cls_registered = false;
static SRWLOCK g_win_frame_cache_lock = SRWLOCK_INIT;

static inline void gui_lock(BloodClapGuiWin *g) {
    BLOOD_RT_THREAD_ENTER();
    if (g && g->shared_cs) EnterCriticalSection(g->shared_cs);
}
static inline void gui_unlock(BloodClapGuiWin *g) {
    if (g && g->shared_cs) LeaveCriticalSection(g->shared_cs);
}

static uint32_t win_mods(void) {
    uint32_t m = 0u;
    if (GetKeyState(VK_SHIFT) & 0x8000)   m |= 1u << 0; /* MOD_SHIFT */
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= 1u << 1; /* MOD_CTRL  */
    if (GetKeyState(VK_MENU) & 0x8000)    m |= 1u << 2; /* MOD_ALT   */
    if ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) m |= 1u << 3; /* MOD_CMD */
    return m;
}

static void gui_drain_midi_locked(BloodClapGuiWin *g) {
    if (!g) return;
#ifdef BLOOD_PLUGIN_HW_MIDI
    uint32_t sel_port = 0u;
    bool has_hw_port = (g->hw_midi != nullptr && blood_dsp_v1_hw_get_selected_port(g->shared_handle, &sel_port) > 0
                        && blood_midi_hw_win_port_is_valid_hw(g->hw_midi, sel_port));
#endif
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(g->shared_handle, &st, &d1, &d2) > 0) {
        if (g->midi_cb) g->midi_cb(g->midi_user_data, st, d1, d2);
#ifdef BLOOD_PLUGIN_HW_MIDI
        if (has_hw_port) blood_midi_hw_win_send_midi(g->hw_midi, sel_port, st, d1, d2);
#endif
    }
}

static void gui_snapshot_params_locked(BloodClapGuiWin *g, double *dst) {
    if (!g || !dst || !g->param_ids || g->param_count == 0u) return;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        double v = g->last_param_vals ? g->last_param_vals[i] : 0.0;
        if (blood_dsp_v1_param_get(g->shared_handle, g->param_ids[i], &v) == BLOOD_OK && std::isfinite(v)) {
            dst[i] = v;
        } else {
            dst[i] = g->last_param_vals ? g->last_param_vals[i] : 0.0;
        }
    }
}

static void gui_end_all_gestures(BloodClapGuiWin *g) {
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

static void gui_emit_param_diffs(BloodClapGuiWin *g, bool hold_gesture, uint32_t max_hold_params) {
    if (!g || !g->param_cb || !g->param_ids || !g->pre_param_vals || !g->post_param_vals
        || !g->last_param_vals || !g->active_gestures || g->param_count == 0u) {
        return;
    }
    uint32_t changed_count = 0u;
    for (uint32_t i = 0u; i < g->param_count; ++i) {
        if (std::fabs(g->post_param_vals[i] - g->pre_param_vals[i]) > 1.0e-9) {
            changed_count++;
        }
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
        if (std::fabs(nv - ov) <= 1.0e-9) continue;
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
static void gui_win_sync_hw_ports(BloodClapGuiWin *g) {
    if (!g || !g->hw_midi) return;
    blood_midi_hw_win_refresh_ports(g->hw_midi);
    uint8_t names[4096];
    uint32_t nlen = 0u;
    uint32_t count = blood_midi_hw_win_copy_port_names_nul(g->hw_midi, names, sizeof(names), &nlen);
    gui_lock(g);
    blood_dsp_v1_hw_sync_ports(g->shared_handle, count, names, nlen);
    gui_unlock(g);
}

static void gui_win_tick_hw_midi(BloodClapGuiWin *g) {
    if (!g || !g->hw_midi) return;
    if (blood_midi_hw_win_ports_dirty(g->hw_midi)) {
        gui_win_sync_hw_ports(g);
    }
    uint8_t rx_buf[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
    uint32_t rx_len = 0u;
    while (blood_midi_hw_win_pop_rx_sysex(g->hw_midi, rx_buf, sizeof(rx_buf), &rx_len) > 0 && rx_len > 0u) {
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
        while (blood_midi_hw_win_pop_rx_midi(g->hw_midi, sel_port, &st, &d1, &d2) > 0) {
            gui_lock(g);
            gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_hw_push_rx_midi(g->shared_handle, st, d1, d2);
            gui_snapshot_params_locked(g, g->post_param_vals);
            gui_unlock(g);
            gui_emit_param_diffs(g, false, 0u);
        }
    }
    ULONGLONG now = GetTickCount64();
    uint32_t dt_ms = (g->last_hw_tick_ms > 0ull && now > g->last_hw_tick_ms) ? (uint32_t)(now - g->last_hw_tick_ms) : 16u;
    if (dt_ms > 100u) dt_ms = 100u;
    g->last_hw_tick_ms = now;
    gui_lock(g);
    blood_dsp_v1_hw_tick(g->shared_handle, dt_ms);
    uint8_t tx_buf[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
    uint32_t tx_len = 0u;
    while (blood_dsp_v1_hw_pop_tx_sysex(g->shared_handle, tx_buf, sizeof(tx_buf), &tx_len) > 0 && tx_len > 0u) {
        if (has_sel && blood_midi_hw_win_port_is_valid_hw(g->hw_midi, sel_port)) {
            blood_midi_hw_win_send_sysex(g->hw_midi, sel_port, tx_buf, tx_len);
        }
    }
    uint32_t fact = BLOOD_FILE_ACTION_NONE;
    int32_t fpop = blood_dsp_v1_hw_pop_file_action(g->shared_handle, &fact);
    gui_unlock(g);
    if (fpop > 0 && fact != BLOOD_FILE_ACTION_NONE) {
        if (fact == BLOOD_FILE_ACTION_IMPORT_SYX) {
            uint8_t ibuf[65536];
            uint32_t ilen = 0u;
            if (blood_win_open_syx_file(ibuf, sizeof(ibuf), &ilen) > 0 && ilen > 0u) {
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
                blood_win_save_syx_file(def_name, ebuf, elen);
            }
        }
    }
}
#endif

static void gui_map_client_xy(BloodClapGuiWin *g, HWND hwnd, int raw_x, int raw_y, float *out_x, float *out_y) {
    RECT rc;
    float cw = (float)g->cur_w;
    float ch = (float)g->cur_h;
    if (GetClientRect(hwnd, &rc) && (rc.right - rc.left) > 0 && (rc.bottom - rc.top) > 0) {
        cw = (float)(rc.right - rc.left);
        ch = (float)(rc.bottom - rc.top);
    }
    *out_x = (cw > 0.0f) ? ((float)raw_x * (float)g->logical_w / cw) : (float)raw_x;
    *out_y = (ch > 0.0f) ? ((float)raw_y * (float)g->logical_h / ch) : (float)raw_y;
}

#include "blood_gui_frame_cache.h"

static bool gui_rebuild_frame(BloodClapGuiWin *g) {
    if (!g) return false;
    uint32_t cl = 0, sl = 0, tl = 0, cur = 0;
    gui_lock(g);
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        g->shared_handle,
        g->cmds, WIN_GUI_MAX_CMDS, &cl,
        g->segs, WIN_GUI_MAX_SEGS, &sl,
        g->text, WIN_GUI_MAX_TEXT, &tl,
        &cur
    );
    gui_drain_midi_locked(g);
    gui_unlock(g);
    g->last_cursor = cur;
    if (rc > 0 && cl > 0u) {
        g->cmds_len = cl;
        g->segs_len = sl;
        g->text_len = tl;
        g->has_frame = true;
        return true;
    }
    return false;
}

/* Native Windows UI Automation (UIA) accessibility bridge */
#include "blood_clap_a11y_win32.h"

static void gui_ensure_rt(BloodClapGuiWin *g) {
    if (!g || !g->hwnd || g->rt || !g->canvas_ctx) return;
    ID2D1Factory *fac = blood_win_canvas_d2d_factory(g->canvas_ctx);
    if (!fac) return;
    RECT rc;
    GetClientRect(g->hwnd, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU((UINT32)(rc.right - rc.left), (UINT32)(rc.bottom - rc.top));
    fac->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(g->hwnd, sz, D2D1_PRESENT_OPTIONS_NONE),
        &g->rt
    );
}

static void gui_paint(BloodClapGuiWin *g) {
    if (!g || !g->hwnd) return;
    gui_ensure_rt(g);
    if (!g->rt) return;
    if (!g->has_frame) gui_rebuild_frame(g);

    g->rt->BeginDraw();
    D2D1_SIZE_F rt_sz = g->rt->GetSize();
    float sx = (g->logical_w > 0u && rt_sz.width > 0.0f) ? (rt_sz.width / (float)g->logical_w) : 1.0f;
    float sy = (g->logical_h > 0u && rt_sz.height > 0.0f) ? (rt_sz.height / (float)g->logical_h) : 1.0f;
    g->rt->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy));
    if (g->cmds_len > 0u) {
        blood_win_canvas_draw(
            g->canvas_ctx, g->rt,
            g->cmds, g->cmds_len,
            g->segs, g->segs_len,
            g->text, g->text_len
        );
    }
    HRESULT hr = g->rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        g->rt->Release();
        g->rt = nullptr;
    }
}

#ifdef BLOOD_UI_KEY_INPUT
static bool gui_dispatch_key_event(BloodClapGuiWin *g, HWND hwnd, uint32_t kind, uint32_t codepoint, uint32_t mods) {
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int32_t consumed = blood_dsp_v1_gui_key(g->shared_handle, kind, codepoint, mods);
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_drain_midi_locked(g);
    gui_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    if (consumed > 0) {
        if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
        return true;
    }
    return false;
}
#endif

#ifdef BLOOD_PLUGIN_FILE_INPUT
/* Every file route (drop, dialog) ends here, on the editor's UI thread. */
static int gui_deliver_file_path(BloodClapGuiWin *g, const char *utf8_path, const char *via) {
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int rc = blood_ui_file_deliver_path(g->shared_handle, utf8_path, via);
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_drain_midi_locked(g);
    gui_unlock(g);
    gui_emit_param_diffs(g, false, 0u);
    if (g->hwnd && gui_rebuild_frame(g)) InvalidateRect(g->hwnd, nullptr, FALSE);
    return rc;
}

/* IDropTarget::Drop and WM_DROPFILES both arrive here with an HDROP. */
static bool gui_deliver_hdrop(void *user, HDROP drop) {
    BloodClapGuiWin *g = static_cast<BloodClapGuiWin *>(user);
    if (!g) return false;
    std::string path = blood_win_file_pick_from_hdrop(drop, nullptr);
    if (path.empty()) return false;
    return gui_deliver_file_path(g, path.c_str(), "drop") == BLOOD_FILE_ACCEPTED;
}

/* Once per frame: asks the plugin whether its editor wants the open dialog. */
static void gui_poll_file_request(BloodClapGuiWin *g, HWND hwnd) {
    if (g->file_in.dialog_up) return;
    gui_lock(g);
    gui_snapshot_params_locked(g, g->pre_param_vals);
    int req = blood_ui_file_poll_request(g->shared_handle);
    gui_snapshot_params_locked(g, g->post_param_vals);
    gui_unlock(g);
    if (req == 2) {
        gui_emit_param_diffs(g, false, 0u);
    } else if (req == 1) {
        /* Shown from a posted message: the dialog runs its own message loop. */
        g->file_in.dialog_up = true;
        PostMessageW(hwnd, BLOOD_WM_FILE_DIALOG, 0, 0);
    }
}

static void gui_run_file_dialog(BloodClapGuiWin *g, HWND hwnd) {
    BloodWinFileAlive *alive = g->file_in.alive;
    if (!alive) {
        g->file_in.dialog_up = false;
        return;
    }
    alive->refs++;
    std::wstring title = blood_win_utf8_to_wide(g->plugin_name);
    std::wstring picked;
    HWND owner = GetAncestor(hwnd, GA_ROOT);
    bool ok = blood_win_file_open_dialog(owner ? owner : hwnd, title.c_str(), &picked);
    /* The host may have destroyed the editor while the dialog was open. */
    bool live = alive->alive;
    if (--alive->refs == 0) delete alive;
    if (!live) return;
    g->file_in.dialog_up = false;
    if (ok) {
        std::string path = blood_win_file_to_utf8(picked.c_str());
        if (!path.empty()) gui_deliver_file_path(g, path.c_str(), "dialog");
    }
}
#endif

#ifdef BLOOD_PLUGIN_EXPORT
/* Once per frame: clipboard text goes out at once, a file is posted to the save dialog. */
static void gui_poll_export(BloodClapGuiWin *g, HWND hwnd) {
    if (g->export_state.dialog_up) return;
    BloodUiExport ex;
    gui_lock(g);
    int req = blood_ui_export_poll(g->shared_handle, &ex);
    gui_unlock(g);
    if (req == 1 && blood_win_export_perform(&ex, hwnd)) {
        g->export_state.dialog_up = true;
    }
}
#endif

static LRESULT CALLBACK blood_win_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BloodClapGuiWin *g = reinterpret_cast<BloodClapGuiWin *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
#ifdef BLOOD_PLUGIN_EXPORT
    if (msg == BLOOD_WM_EXPORT_SAVE) {
        /* Carries its own data and runs a modal loop: hold `alive` across the dialog so we only
         * clear `export_state.dialog_up` when the editor still exists. */
        BloodWinExportAlive *alive = g ? g->export_state.alive : nullptr;
        if (alive) alive->refs++;
        std::wstring title = g ? blood_win_utf8_to_wide(g->plugin_name) : std::wstring();
        blood_win_export_run_save(hwnd, lParam, title.c_str());
        if (alive) {
            bool live = alive->alive;
            if (--alive->refs == 0) delete alive;
            if (live) g->export_state.dialog_up = false;
        }
        return 0;
    }
#endif
    if (!g) return DefWindowProcW(hwnd, msg, wParam, lParam);

    switch (msg) {
        case WM_GETOBJECT:
            return blood_win_a11y_handle_getobject(g, hwnd, wParam, lParam);
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            gui_paint(g);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wParam == WIN_GUI_TIMER_ID) {
#ifdef BLOOD_PLUGIN_HW_MIDI
                gui_win_tick_hw_midi(g);
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
                gui_poll_file_request(g, hwnd);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
                gui_poll_export(g, hwnd);
#endif
                if (gui_rebuild_frame(g)) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
#ifdef BLOOD_PLUGIN_FILE_INPUT
        case BLOOD_WM_FILE_DIALOG:
            /* `g` may be gone when this returns; nothing below may touch it. */
            gui_run_file_dialog(g, hwnd);
            return 0;
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            gui_deliver_hdrop(g, drop);
            DragFinish(drop);
            return 0;
        }
#endif
        case WM_KEYDOWN: {
            uint32_t mods = win_mods();
#ifdef BLOOD_UI_KEY_INPUT
            uint32_t kind = UINT32_MAX;
            uint32_t cp = 0u;
            switch (wParam) {
                case VK_BACK:   kind = BLOOD_KEY_BACKSPACE; break;
                case VK_RETURN: kind = BLOOD_KEY_ENTER; break;
                case VK_ESCAPE: kind = BLOOD_KEY_ESCAPE; break;
                case VK_UP:     kind = BLOOD_KEY_UP; break;
                case VK_DOWN:   kind = BLOOD_KEY_DOWN; break;
                case VK_LEFT:   kind = BLOOD_KEY_LEFT; break;
                case VK_RIGHT:  kind = BLOOD_KEY_RIGHT; break;
                case VK_TAB:    kind = BLOOD_KEY_TAB; break;
                case VK_DELETE: kind = BLOOD_KEY_DELETE; break;
                case VK_HOME:   kind = BLOOD_KEY_HOME; break;
                case VK_END:    kind = BLOOD_KEY_END; break;
                default:
                    if ((mods & ((1u << 1) | (1u << 3))) != 0u && wParam >= 'A' && wParam <= 'Z') {
                        kind = BLOOD_KEY_CHAR;
                        cp = (uint32_t)((mods & 1u) ? wParam : (wParam + 32));
                    }
                    break;
            }
            if (kind != UINT32_MAX && gui_dispatch_key_event(g, hwnd, kind, cp, mods)) {
                return 0;
            }
#endif
            if (blood_win_a11y_handle_keydown(g, wParam, mods)) {
                return 0;
            }
            break;
        }
        case WM_CHAR: {
#ifdef BLOOD_UI_KEY_INPUT
            uint32_t cp = (uint32_t)wParam;
            if (cp >= 32u && cp != 127u && gui_dispatch_key_event(g, hwnd, BLOOD_KEY_CHAR, cp, win_mods())) {
                return 0;
            }
#endif
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            if (g->dragging) {
                gui_end_all_gestures(g);
                g->dragging = false;
            }
            SetFocus(hwnd);
            bool is_dbl = (msg == WM_LBUTTONDBLCLK);
            if (!is_dbl) {
                SetCapture(hwnd);
                g->dragging = true;
            }
            float x = 0.0f, y = 0.0f;
            gui_map_client_xy(g, hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), &x, &y);
            uint32_t kind = is_dbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
            gui_lock(g);
            gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_gui_pointer(g->shared_handle, kind, x, y, 0.0f, win_mods());
            gui_snapshot_params_locked(g, g->post_param_vals);
            gui_drain_midi_locked(g);
            gui_unlock(g);
            gui_emit_param_diffs(g, !is_dbl, is_dbl ? 0u : 2u);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            int raw_x = GET_X_LPARAM(lParam);
            int raw_y = GET_Y_LPARAM(lParam);
            if (g->ctx_menu_cb) {
                if (g->dragging) {
                    ReleaseCapture();
                    g->dragging = false;
                    gui_end_all_gestures(g);
                }
                gui_lock(g);
                gui_snapshot_params_locked(g, g->pre_param_vals);
                gui_unlock(g);
                if (g->ctx_menu_cb(
                        g->ctx_menu_user_data,
                        g->has_last_touched_param,
                        g->last_touched_param_id,
                        (int32_t)raw_x,
                        (int32_t)raw_y)) {
                    gui_lock(g);
                    gui_snapshot_params_locked(g, g->last_param_vals);
                    gui_unlock(g);
                    if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
                    return 0;
                }
            }
            float x = 0.0f, y = 0.0f;
            gui_map_client_xy(g, hwnd, raw_x, raw_y, &x, &y);
            gui_lock(g);
            gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_RIGHT_DOWN, x, y, 0.0f, win_mods());
            gui_snapshot_params_locked(g, g->post_param_vals);
            gui_drain_midi_locked(g);
            gui_unlock(g);
            gui_emit_param_diffs(g, false, 0u);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_MOUSEMOVE: {
            float x = 0.0f, y = 0.0f;
            gui_map_client_xy(g, hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), &x, &y);
            uint32_t kind = g->dragging ? BLOOD_PTR_DRAG : BLOOD_PTR_MOVE;
            gui_lock(g);
            if (g->dragging) gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_gui_pointer(g->shared_handle, kind, x, y, 0.0f, win_mods());
            if (g->dragging) gui_snapshot_params_locked(g, g->post_param_vals);
            gui_drain_midi_locked(g);
            gui_unlock(g);
            if (g->dragging) gui_emit_param_diffs(g, true, UINT32_MAX);
            if (gui_rebuild_frame(g)) {
                InvalidateRect(hwnd, nullptr, FALSE);
                if (g->dragging) UpdateWindow(hwnd);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            if (g->dragging) {
                ReleaseCapture();
                g->dragging = false;
                float x = 0.0f, y = 0.0f;
                gui_map_client_xy(g, hwnd, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam), &x, &y);
                gui_lock(g);
                gui_snapshot_params_locked(g, g->pre_param_vals);
                blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_UP, x, y, 0.0f, win_mods());
                gui_snapshot_params_locked(g, g->post_param_vals);
                gui_drain_midi_locked(g);
                gui_unlock(g);
                gui_emit_param_diffs(g, true, UINT32_MAX);
                gui_end_all_gestures(g);
                if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            float x = 0.0f, y = 0.0f;
            gui_map_client_xy(g, hwnd, pt.x, pt.y, &x, &y);
            float delta = (float)GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f;
            gui_lock(g);
            gui_snapshot_params_locked(g, g->pre_param_vals);
            blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_SCROLL, x, y, delta, win_mods());
            gui_snapshot_params_locked(g, g->post_param_vals);
            gui_drain_midi_locked(g);
            gui_unlock(g);
            gui_emit_param_diffs(g, false, 0u);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                LPCWSTR cid = MAKEINTRESOURCEW((ULONG_PTR)IDC_ARROW);
                if (g->last_cursor == BLOOD_CURSOR_HAND) cid = MAKEINTRESOURCEW((ULONG_PTR)IDC_HAND);
                else if (g->last_cursor == BLOOD_CURSOR_UP_DOWN) cid = MAKEINTRESOURCEW((ULONG_PTR)IDC_SIZENS);
                else if (g->last_cursor == BLOOD_CURSOR_LEFT_RIGHT) cid = MAKEINTRESOURCEW((ULONG_PTR)IDC_SIZEWE);
                else if (g->last_cursor == BLOOD_CURSOR_CROSSHAIR) cid = MAKEINTRESOURCEW((ULONG_PTR)IDC_CROSS);
                SetCursor(LoadCursorW(nullptr, cid));
                return TRUE;
            }
            break;
        }
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ensure_win_class(void) {
    if (g_win_cls_registered) return;
    uint32_t seq = g_win_cls_seq.fetch_add(1u) + 1u;
    swprintf(g_win_cls_name, 64, L"BloodDspCanvas_%lu_%u", (unsigned long)GetCurrentProcessId(), seq);
    WNDCLASSW wc;
    std::memset(&wc, 0, sizeof(wc));
    wc.style         = CS_DBLCLKS | CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = blood_win_wndproc;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW((ULONG_PTR)IDC_ARROW));
    wc.lpszClassName = g_win_cls_name;
    if (RegisterClassW(&wc) != 0) g_win_cls_registered = true;
}

BloodClapGuiWin *blood_clap_gui_win_create(
    uint64_t            shared_handle,
    void               *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
) {
    return blood_clap_gui_win_create_ex(
        shared_handle, shared_mutex, plugin_name, midi_cb, midi_user_data,
        nullptr, 0u, nullptr, nullptr
    );
}

BloodClapGuiWin *blood_clap_gui_win_create_ex(
    uint64_t             shared_handle,
    void                *shared_mutex,
    const char          *plugin_name,
    BloodClapGuiMidiFn   midi_cb,
    void                *midi_user_data,
    const uint32_t      *param_ids,
    uint32_t             param_count,
    BloodClapGuiParamFn  param_cb,
    void                *param_user_data
) {
    ensure_win_class();
    BloodClapGuiWin *g = new BloodClapGuiWin();
    std::memset(g, 0, sizeof(*g));
    g->shared_handle   = shared_handle;
    g->shared_cs       = static_cast<CRITICAL_SECTION *>(shared_mutex);
    if (plugin_name && plugin_name[0] != '\0') {
        std::snprintf(g->plugin_name, sizeof(g->plugin_name), "%s", plugin_name);
    } else {
        std::snprintf(g->plugin_name, sizeof(g->plugin_name), "%s", "Blood DSP Plugin");
    }
    g->midi_cb         = midi_cb;
    g->midi_user_data  = midi_user_data;
    g->param_cb        = param_cb;
    g->param_user_data = param_user_data;
    g->dpi_scale       = 1.0f;
    g->logical_w       = 1040u;
    g->logical_h       = 600u;

    gui_lock(g);
    blood_dsp_v1_gui_size(shared_handle, &g->logical_w, &g->logical_h);
    gui_unlock(g);
    g->cur_w = g->logical_w;
    g->cur_h = g->logical_h;

    if (param_count > 0u) {
        g->param_count     = param_count;
        g->param_ids       = static_cast<uint32_t *>(std::calloc(param_count, sizeof(uint32_t)));
        g->last_param_vals = static_cast<double *>(std::calloc(param_count, sizeof(double)));
        g->pre_param_vals  = static_cast<double *>(std::calloc(param_count, sizeof(double)));
        g->post_param_vals = static_cast<double *>(std::calloc(param_count, sizeof(double)));
        g->active_gestures = static_cast<uint8_t *>(std::calloc(param_count, sizeof(uint8_t)));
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

    g->canvas_ctx = blood_win_canvas_create();
    g->cmds = static_cast<BloodDrawCmdV1 *>(std::calloc(WIN_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1)));
    g->segs = static_cast<BloodPathSegV1 *>(std::calloc(WIN_GUI_MAX_SEGS, sizeof(BloodPathSegV1)));
    g->text = static_cast<uint8_t *>(std::calloc(WIN_GUI_MAX_TEXT, 1));
    AcquireSRWLockExclusive(&g_win_frame_cache_lock);
    if (blood_gui_frame_cache_take(g->shared_handle,
            g->cmds, WIN_GUI_MAX_CMDS, &g->cmds_len,
            g->segs, WIN_GUI_MAX_SEGS, &g->segs_len,
            g->text, WIN_GUI_MAX_TEXT, &g->text_len)) {
        g->has_frame = true;
    }
    ReleaseSRWLockExclusive(&g_win_frame_cache_lock);
#ifdef BLOOD_PLUGIN_HW_MIDI
    g->hw_midi = blood_midi_hw_win_create(g->plugin_name);
    g->last_hw_tick_ms = GetTickCount64();
    if (g->hw_midi) gui_win_sync_hw_ports(g);
#endif
    return g;
}

void blood_clap_gui_win_set_context_menu_cb(
    BloodClapGuiWin          *g,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
) {
    if (!g) return;
    g->ctx_menu_cb = cb;
    g->ctx_menu_user_data = user_data;
}

extern "C" void blood_clap_gui_win_drop_frame_cache(uint64_t shared_handle) {
    AcquireSRWLockExclusive(&g_win_frame_cache_lock);
    blood_gui_frame_cache_drop(shared_handle);
    ReleaseSRWLockExclusive(&g_win_frame_cache_lock);
}

void blood_clap_gui_win_destroy(BloodClapGuiWin *g) {
    if (!g) return;
    gui_end_all_gestures(g);
    if (g->a11y_root) {
        g->a11y_root->Detach();
        g->a11y_root->Release();
        g->a11y_root = nullptr;
    }
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_win_file_detach(&g->file_in, g->hwnd);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    blood_win_export_detach(&g->export_state, g->hwnd);
#endif
    if (g->hwnd) {
        KillTimer(g->hwnd, WIN_GUI_TIMER_ID);
        DestroyWindow(g->hwnd);
        g->hwnd = nullptr;
    }
    if (g->rt) { g->rt->Release(); g->rt = nullptr; }
    if (g->canvas_ctx) { blood_win_canvas_destroy(g->canvas_ctx); g->canvas_ctx = nullptr; }
#ifdef BLOOD_PLUGIN_HW_MIDI
    if (g->hw_midi) { blood_midi_hw_win_destroy(g->hw_midi); g->hw_midi = nullptr; }
#endif
    std::free(g->param_ids);
    std::free(g->last_param_vals);
    std::free(g->pre_param_vals);
    std::free(g->post_param_vals);
    std::free(g->active_gestures);
    AcquireSRWLockExclusive(&g_win_frame_cache_lock);
    blood_gui_frame_cache_put(g->shared_handle, g->cmds, g->cmds_len, g->segs, g->segs_len, g->text, g->text_len);
    ReleaseSRWLockExclusive(&g_win_frame_cache_lock);
    std::free(g->cmds);
    std::free(g->segs);
    std::free(g->text);
    delete g;
}

bool blood_clap_gui_win_get_size(BloodClapGuiWin *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = (g->cur_w > 0u) ? g->cur_w : g->logical_w;
    *out_h = (g->cur_h > 0u) ? g->cur_h : g->logical_h;
    return true;
}

bool blood_clap_gui_win_get_logical_size(BloodClapGuiWin *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = g->logical_w;
    *out_h = g->logical_h;
    return true;
}

bool blood_clap_gui_win_set_size(BloodClapGuiWin *g, uint32_t w, uint32_t h) {
    if (!g || w == 0u || h == 0u) return false;
    g->cur_w = w;
    g->cur_h = h;
    if (g->hwnd) {
        SetWindowPos(g->hwnd, nullptr, 0, 0, (int)w, (int)h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (g->rt) {
            g->rt->Resize(D2D1::SizeU(w, h));
        }
        InvalidateRect(g->hwnd, nullptr, FALSE);
    }
    return true;
}

bool blood_clap_gui_win_set_parent(BloodClapGuiWin *g, void *parent_hwnd) {
    if (!g || !parent_hwnd) return false;
    HWND parent = static_cast<HWND>(parent_hwnd);
    UINT dpi = GetDpiForWindow(parent);
    g->dpi_scale = (dpi > 0u) ? ((float)dpi / 96.0f) : 1.0f;
    int pw = (g->cur_w != g->logical_w && g->cur_w > 0u)
        ? (int)g->cur_w
        : (int)(g->logical_w * g->dpi_scale + 0.5f);
    int ph = (g->cur_h != g->logical_h && g->cur_h > 0u)
        ? (int)g->cur_h
        : (int)(g->logical_h * g->dpi_scale + 0.5f);
    g->cur_w = (uint32_t)pw;
    g->cur_h = (uint32_t)ph;

    std::wstring wtitle = blood_win_utf8_to_wide(g->plugin_name);
    g->hwnd = CreateWindowExW(
        0, g_win_cls_name, wtitle.empty() ? L"Blood DSP" : wtitle.c_str(),
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_TABSTOP,
        0, 0, pw, ph,
        parent, nullptr, GetModuleHandleW(nullptr), nullptr
    );
    if (!g->hwnd) return false;
    SetWindowLongPtrW(g->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(g));
#ifdef BLOOD_PLUGIN_FILE_INPUT
    blood_win_file_attach(&g->file_in, g->hwnd, gui_deliver_hdrop, g);
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    blood_win_export_attach(&g->export_state);
#endif
    SetTimer(g->hwnd, WIN_GUI_TIMER_ID, 16u, nullptr);
    gui_rebuild_frame(g);
    InvalidateRect(g->hwnd, nullptr, FALSE);
    return true;
}

void *blood_clap_gui_win_get_hwnd(BloodClapGuiWin *g) {
    return g ? static_cast<void *>(g->hwnd) : nullptr;
}

bool blood_clap_gui_win_show(BloodClapGuiWin *g) {
    if (!g || !g->hwnd) return false;
    ShowWindow(g->hwnd, SW_SHOW);
    InvalidateRect(g->hwnd, nullptr, FALSE);
    return true;
}

bool blood_clap_gui_win_hide(BloodClapGuiWin *g) {
    if (!g || !g->hwnd) return false;
    gui_end_all_gestures(g);
    ShowWindow(g->hwnd, SW_HIDE);
    return true;
}

bool blood_clap_gui_win_test_action(BloodClapGuiWin *g, int kind, const char *utf8_path, float x, float y) {
    if (!g || !g->hwnd) return false;
    if (kind == BLOOD_CLAP_GUI_TEST_CLICK) {
        RECT rc;
        if (!GetClientRect(g->hwnd, &rc) || g->logical_w == 0u || g->logical_h == 0u) return false;
        int px = (int)(x * (float)(rc.right - rc.left) / (float)g->logical_w);
        int py = (int)(y * (float)(rc.bottom - rc.top) / (float)g->logical_h);
        SendMessageW(g->hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(px, py));
        SendMessageW(g->hwnd, WM_LBUTTONUP, 0, MAKELPARAM(px, py));
        return true;
    }
#ifdef BLOOD_PLUGIN_FILE_INPUT
    if (kind == BLOOD_CLAP_GUI_TEST_WM_DROPFILES) {
        HDROP drop = blood_win_file_make_hdrop(utf8_path);
        if (!drop) return false;
        if (!PostMessageW(g->hwnd, WM_DROPFILES, reinterpret_cast<WPARAM>(drop), 0)) {
            GlobalFree(drop);
            return false;
        }
        return true;
    }
    if (kind == BLOOD_CLAP_GUI_TEST_OLE_DROP) {
        if (!g->file_in.target) return false;
        IDataObject *data = blood_win_file_shell_data_object(utf8_path);
        if (!data) {
            if (blood_ui_file_log_enabled()) {
                std::fprintf(stderr, "[blood-file] ole-drop: no shell data object for \"%s\"\n", utf8_path ? utf8_path : "");
                std::fflush(stderr);
            }
            return false;
        }
        POINT pt{ 0, 0 };
        ClientToScreen(g->hwnd, &pt);
        POINTL ptl{ pt.x + 4, pt.y + 4 };
        DWORD effect = DROPEFFECT_COPY;
        BloodWinDropTarget *target = g->file_in.target;
        target->AddRef();
        target->DragEnter(data, MK_LBUTTON, ptl, &effect);
        DWORD enter_effect = effect;
        effect = DROPEFFECT_COPY;
        target->DragOver(MK_LBUTTON, ptl, &effect);
        if (enter_effect == DROPEFFECT_NONE) {
            target->DragLeave();
        } else {
            effect = DROPEFFECT_COPY;
            target->Drop(data, 0u, ptl, &effect);
        }
        if (blood_ui_file_log_enabled()) {
            std::fprintf(stderr, "[blood-file] ole-drop: enter_effect=%lu drop_effect=%lu\n",
                         (unsigned long)enter_effect,
                         (unsigned long)((enter_effect == DROPEFFECT_NONE) ? DROPEFFECT_NONE : effect));
            std::fflush(stderr);
        }
        target->Release();
        data->Release();
        return enter_effect != DROPEFFECT_NONE && effect != DROPEFFECT_NONE;
    }
#else
    (void)utf8_path;
#endif
    return false;
}

uint32_t blood_clap_gui_win_get_a11y_count(BloodClapGuiWin *g) {
    BloodWinA11yRoot *root = blood_win_a11y_ensure_root(g);
    return root ? root->ChildCount() : 0u;
}

#endif /* _WIN32 */
