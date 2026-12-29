#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "blood_clap_gui_win32.h"
#include "blood_dsp_v1.h"
#include "blood_ui_win32.h"

#include <windows.h>
#include <windowsx.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#define WIN_GUI_MAX_CMDS 16384u
#define WIN_GUI_MAX_SEGS 65536u
#define WIN_GUI_MAX_TEXT 65536u
#define WIN_GUI_TIMER_ID 101u

struct BloodClapGuiWin {
    uint64_t                shared_handle;
    CRITICAL_SECTION       *shared_cs;
    uint32_t                logical_w;
    uint32_t                logical_h;
    float                   dpi_scale;
    BloodClapGuiMidiFn      midi_cb;
    void                   *midi_user_data;

    HWND                    hwnd;
    BloodWinCanvasCtx      *canvas_ctx;
    ID2D1HwndRenderTarget  *rt;

    BloodDrawCmdV1         *cmds;
    BloodPathSegV1         *segs;
    uint8_t                *text;
    uint32_t                cmds_len;
    uint32_t                segs_len;
    uint32_t                text_len;
    uint32_t                last_cursor;
    bool                    dragging;
    bool                    has_frame;
};

static std::atomic<uint32_t> g_win_cls_seq{0u};
static wchar_t g_win_cls_name[64] = {0};
static bool g_win_cls_registered = false;

static inline void gui_lock(BloodClapGuiWin *g) {
    BLOOD_RT_THREAD_ENTER();
    if (g && g->shared_cs) EnterCriticalSection(g->shared_cs);
}
static inline void gui_unlock(BloodClapGuiWin *g) {
    if (g && g->shared_cs) LeaveCriticalSection(g->shared_cs);
}

static uint32_t win_mods(void) {
    uint32_t m = 0u;
    if (GetKeyState(VK_SHIFT) & 0x8000)   m |= 1u << 0;
    if (GetKeyState(VK_MENU) & 0x8000)    m |= 1u << 1;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= 1u << 2;
    return m;
}

static void gui_drain_midi_locked(BloodClapGuiWin *g) {
    if (!g || !g->midi_cb) return;
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(g->shared_handle, &st, &d1, &d2) > 0) {
        g->midi_cb(g->midi_user_data, st, d1, d2);
    }
}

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
    g->rt->SetTransform(D2D1::Matrix3x2F::Identity());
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

static LRESULT CALLBACK blood_win_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    BloodClapGuiWin *g = reinterpret_cast<BloodClapGuiWin *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!g) return DefWindowProcW(hwnd, msg, wParam, lParam);

    float inv = (g->dpi_scale > 0.01f) ? (1.0f / g->dpi_scale) : 1.0f;
    switch (msg) {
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
            if (wParam == WIN_GUI_TIMER_ID && gui_rebuild_frame(g)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            SetFocus(hwnd);
            SetCapture(hwnd);
            g->dragging = true;
            float x = (float)GET_X_LPARAM(lParam) * inv;
            float y = (float)GET_Y_LPARAM(lParam) * inv;
            uint32_t kind = (msg == WM_LBUTTONDBLCLK) ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
            gui_lock(g);
            blood_dsp_v1_gui_pointer(g->shared_handle, kind, x, y, 0.0f, win_mods());
            gui_drain_midi_locked(g);
            gui_unlock(g);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_RBUTTONDOWN: {
            float x = (float)GET_X_LPARAM(lParam) * inv;
            float y = (float)GET_Y_LPARAM(lParam) * inv;
            gui_lock(g);
            blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_RIGHT_DOWN, x, y, 0.0f, win_mods());
            gui_drain_midi_locked(g);
            gui_unlock(g);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_MOUSEMOVE: {
            float x = (float)GET_X_LPARAM(lParam) * inv;
            float y = (float)GET_Y_LPARAM(lParam) * inv;
            uint32_t kind = g->dragging ? BLOOD_PTR_DRAG : BLOOD_PTR_MOVE;
            gui_lock(g);
            blood_dsp_v1_gui_pointer(g->shared_handle, kind, x, y, 0.0f, win_mods());
            gui_drain_midi_locked(g);
            gui_unlock(g);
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
                float x = (float)GET_X_LPARAM(lParam) * inv;
                float y = (float)GET_Y_LPARAM(lParam) * inv;
                gui_lock(g);
                blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_UP, x, y, 0.0f, win_mods());
                gui_drain_midi_locked(g);
                gui_unlock(g);
                if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hwnd, &pt);
            float delta = (float)GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f;
            gui_lock(g);
            blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_SCROLL, (float)pt.x * inv, (float)pt.y * inv, delta, win_mods());
            gui_drain_midi_locked(g);
            gui_unlock(g);
            if (gui_rebuild_frame(g)) { InvalidateRect(hwnd, nullptr, FALSE); UpdateWindow(hwnd); }
            return 0;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                LPCWSTR cid = IDC_ARROW;
                if (g->last_cursor == BLOOD_CURSOR_HAND) cid = IDC_HAND;
                else if (g->last_cursor == BLOOD_CURSOR_UP_DOWN) cid = IDC_SIZENS;
                else if (g->last_cursor == BLOOD_CURSOR_LEFT_RIGHT) cid = IDC_SIZEWE;
                else if (g->last_cursor == BLOOD_CURSOR_CROSSHAIR) cid = IDC_CROSS;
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
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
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
    (void)plugin_name;
    ensure_win_class();
    BloodClapGuiWin *g = new BloodClapGuiWin();
    std::memset(g, 0, sizeof(*g));
    g->shared_handle  = shared_handle;
    g->shared_cs      = static_cast<CRITICAL_SECTION *>(shared_mutex);
    g->midi_cb        = midi_cb;
    g->midi_user_data = midi_user_data;
    g->dpi_scale      = 1.0f;
    g->logical_w      = 1040u;
    g->logical_h      = 600u;

    gui_lock(g);
    blood_dsp_v1_gui_size(shared_handle, &g->logical_w, &g->logical_h);
    gui_unlock(g);

    g->canvas_ctx = blood_win_canvas_create();
    g->cmds = static_cast<BloodDrawCmdV1 *>(std::calloc(WIN_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1)));
    g->segs = static_cast<BloodPathSegV1 *>(std::calloc(WIN_GUI_MAX_SEGS, sizeof(BloodPathSegV1)));
    g->text = static_cast<uint8_t *>(std::calloc(WIN_GUI_MAX_TEXT, 1));
    return g;
}

void blood_clap_gui_win_destroy(BloodClapGuiWin *g) {
    if (!g) return;
    if (g->hwnd) {
        KillTimer(g->hwnd, WIN_GUI_TIMER_ID);
        DestroyWindow(g->hwnd);
        g->hwnd = nullptr;
    }
    if (g->rt) { g->rt->Release(); g->rt = nullptr; }
    if (g->canvas_ctx) { blood_win_canvas_destroy(g->canvas_ctx); g->canvas_ctx = nullptr; }
    std::free(g->cmds);
    std::free(g->segs);
    std::free(g->text);
    delete g;
}

bool blood_clap_gui_win_get_size(BloodClapGuiWin *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = g->logical_w;
    *out_h = g->logical_h;
    return true;
}

bool blood_clap_gui_win_set_parent(BloodClapGuiWin *g, void *parent_hwnd) {
    if (!g || !parent_hwnd) return false;
    HWND parent = static_cast<HWND>(parent_hwnd);
    UINT dpi = GetDpiForWindow(parent);
    g->dpi_scale = (dpi > 0u) ? ((float)dpi / 96.0f) : 1.0f;
    int pw = (int)(g->logical_w * g->dpi_scale + 0.5f);
    int ph = (int)(g->logical_h * g->dpi_scale + 0.5f);

    g->hwnd = CreateWindowExW(
        0, g_win_cls_name, L"Blood DSP",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, pw, ph,
        parent, nullptr, GetModuleHandleW(nullptr), nullptr
    );
    if (!g->hwnd) return false;
    SetWindowLongPtrW(g->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(g));
    SetTimer(g->hwnd, WIN_GUI_TIMER_ID, 16u, nullptr);
    gui_rebuild_frame(g);
    InvalidateRect(g->hwnd, nullptr, FALSE);
    return true;
}

bool blood_clap_gui_win_show(BloodClapGuiWin *g) {
    if (!g || !g->hwnd) return false;
    ShowWindow(g->hwnd, SW_SHOW);
    InvalidateRect(g->hwnd, nullptr, FALSE);
    return true;
}

bool blood_clap_gui_win_hide(BloodClapGuiWin *g) {
    if (!g || !g->hwnd) return false;
    ShowWindow(g->hwnd, SW_HIDE);
    return true;
}

#endif /* _WIN32 */
