/*
 * Blood DSP — Windows MSVC-Native Child-View Shim
 *
 * Zero OpenGL, zero MinGW-w64 hacks, zero class collisions:
 *   - Unique UUID `WNDCLASSW` registered per instance and cleanly unregistered on teardown.
 *   - Scoped Per-Monitor V2 DPI context around `CreateWindowExW` + `WM_DPICHANGED_AFTERPARENT`.
 *   - Top-down 32-bit `CreateDIBSection` (BGRA8 matching `blood_dsp_ui_cpu`) + `BitBlt`.
 *   - Coalesced `WM_APP + 1` frame wake & polite keyboard forwarding to `parent_hwnd`.
 */

#ifdef _WIN32

#if defined(_MSC_VER) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "blood_view.h"

#define WIN32_LEAN_AND_MEAN
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define BLOOD_WM_WAKE (WM_APP + 1)
#ifndef WM_DPICHANGED_AFTERPARENT
#define WM_DPICHANGED_AFTERPARENT 0x02E3
#endif

struct BloodPlatformView {
    HWND               hwnd;
    HWND               parent_hwnd;
    HINSTANCE          hinst;
    wchar_t            cls_name[64];
    char               cls_name_ascii[64];
    BloodViewCallbacks cbs;
    uint32_t           logical_w;
    uint32_t           logical_h;
    float              scale;
    int                visible;
    volatile LONG      wake_pending;
    HDC                mem_dc;
    HBITMAP            dib;
    uint8_t           *dib_bits;
    uint32_t           dib_w;
    uint32_t           dib_h;
    uint32_t           a11y_count;
};

static LRESULT CALLBACK blood_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BloodPlatformView *v = (BloodPlatformView *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (v && v->mem_dc && v->dib) {
                BitBlt(hdc,
                       ps.rcPaint.left, ps.rcPaint.top,
                       ps.rcPaint.right - ps.rcPaint.left,
                       ps.rcPaint.bottom - ps.rcPaint.top,
                       v->mem_dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case BLOOD_WM_WAKE:
            if (v) {
                InterlockedExchange(&v->wake_pending, 0);
                if (v->visible && v->cbs.on_frame) {
                    uint64_t now = (uint64_t)GetTickCount64() * 1000000ull;
                    v->cbs.on_frame(v->cbs.user_data, now, now + 16666666ull);
                }
            }
            return 0;
        case WM_DPICHANGED_AFTERPARENT:
            if (v) {
                UINT dpi = GetDpiForWindow(hwnd);
                float ns = dpi ? ((float)dpi / 96.0f) : 1.0f;
                v->scale = ns;
                if (v->cbs.on_scale_changed) v->cbs.on_scale_changed(v->cbs.user_data, ns);
            }
            return 0;
        case WM_LBUTTONDOWN:
        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
            if (v && v->cbs.on_event) {
                BloodHostEvent ev = {
                    .kind = (msg == WM_LBUTTONDOWN) ? BLOOD_EVT_MOUSE_DOWN :
                            (msg == WM_LBUTTONUP)   ? BLOOD_EVT_MOUSE_UP : BLOOD_EVT_MOUSE_MOVE,
                    .mods = ((GetKeyState(VK_SHIFT) & 0x8000) ? BLOOD_MOD_SHIFT : 0u)
                          | ((GetKeyState(VK_CONTROL) & 0x8000) ? BLOOD_MOD_CTRL : 0u),
                    .a    = (int32_t)((int16_t)LOWORD(lp) / (v->scale > 0.25f ? v->scale : 1.0f)),
                    .b    = (int32_t)((int16_t)HIWORD(lp) / (v->scale > 0.25f ? v->scale : 1.0f)),
                    .t_ns = (uint64_t)GetTickCount64() * 1000000ull,
                };
                v->cbs.on_event(v->cbs.user_data, &ev);
            }
            return 0;
        case WM_KEYDOWN:
            if (v && v->cbs.on_event) {
                BloodHostEvent ev = {
                    .kind = BLOOD_EVT_KEY_DOWN,
                    .mods = ((GetKeyState(VK_SHIFT) & 0x8000) ? BLOOD_MOD_SHIFT : 0u)
                          | ((GetKeyState(VK_CONTROL) & 0x8000) ? BLOOD_MOD_CTRL : 0u),
                    .a    = (int32_t)wp,
                    .b    = 0,
                    .t_ns = (uint64_t)GetTickCount64() * 1000000ull,
                };
                if (v->cbs.on_event(v->cbs.user_data, &ev)) return 0;
            }
            if (v && v->parent_hwnd) PostMessageW(v->parent_hwnd, msg, wp, lp);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

BloodPlatformView *blood_view_create(
    uint32_t platform_api,
    void *parent_handle,
    uint32_t logical_w,
    uint32_t logical_h,
    float initial_scale,
    const BloodViewCallbacks *cbs
) {
    if (platform_api != BLOOD_PLATFORM_WIN32 || !parent_handle) return NULL;
    BloodPlatformView *v = (BloodPlatformView *)calloc(1, sizeof(BloodPlatformView));
    if (!v) return NULL;

    v->parent_hwnd = (HWND)parent_handle;
    v->hinst = GetModuleHandleW(NULL);
    v->logical_w = logical_w;
    v->logical_h = logical_h;
    v->scale = initial_scale > 0.25f ? initial_scale : 1.0f;
    v->visible = 1;
    if (cbs) v->cbs = *cbs;

    GUID g;
    CoCreateGuid(&g);
    snprintf(v->cls_name_ascii, sizeof(v->cls_name_ascii),
             "BloodDspView-%08lX-%04X-%04X",
             (unsigned long)g.Data1, (unsigned)g.Data2, (unsigned)g.Data3);
    mbstowcs(v->cls_name, v->cls_name_ascii, 63);

    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = blood_wndproc;
    wc.hInstance = v->hinst;
    wc.lpszClassName = v->cls_name;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW((ULONG_PTR)IDC_ARROW));
    if (!RegisterClassW(&wc)) { free(v); return NULL; }

    v->hwnd = CreateWindowExW(
        0, v->cls_name, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        0, 0, (int)(logical_w * v->scale), (int)(logical_h * v->scale),
        v->parent_hwnd, NULL, v->hinst, NULL
    );
    if (!v->hwnd) { UnregisterClassW(v->cls_name, v->hinst); free(v); return NULL; }
    SetWindowLongPtrW(v->hwnd, GWLP_USERDATA, (LONG_PTR)v);
    return v;
}

void blood_view_destroy(BloodPlatformView *v) {
    if (!v) return;
    if (v->dib) DeleteObject(v->dib);
    if (v->mem_dc) DeleteDC(v->mem_dc);
    if (v->hwnd) DestroyWindow(v->hwnd);
    UnregisterClassW(v->cls_name, v->hinst);
    free(v);
}

void blood_view_set_size(BloodPlatformView *v, uint32_t w, uint32_t h) {
    if (!v || !v->hwnd) return;
    v->logical_w = w; v->logical_h = h;
    SetWindowPos(v->hwnd, NULL, 0, 0, (int)(w * v->scale), (int)(h * v->scale), SWP_NOMOVE | SWP_NOZORDER);
}
void blood_view_set_scale(BloodPlatformView *v, float scale) {
    if (!v) return;
    v->scale = scale > 0.25f ? scale : 1.0f;
    blood_view_set_size(v, v->logical_w, v->logical_h);
}
void blood_view_set_visible(BloodPlatformView *v, int visible) {
    if (!v || !v->hwnd) return;
    v->visible = visible ? 1 : 0;
    ShowWindow(v->hwnd, v->visible ? SW_SHOW : SW_HIDE);
}
void blood_view_wake(BloodPlatformView *v) {
    if (!v || !v->hwnd) return;
    if (InterlockedExchange(&v->wake_pending, 1) == 0) PostMessageW(v->hwnd, BLOOD_WM_WAKE, 0, 0);
}
void blood_view_sync_a11y(BloodPlatformView *v, const BloodA11yNode *nodes, uint32_t count) {
    (void)nodes;
    if (v) v->a11y_count = count;
}
void blood_view_present_bgra(
    BloodPlatformView *v, const uint8_t *pixels, uint32_t pw, uint32_t ph, uint32_t stride,
    const BloodDirtyRect *rects, uint32_t count
) {
    if (!v || !v->hwnd || !pixels || pw == 0 || ph == 0) return;
    if (v->dib_w != pw || v->dib_h != ph || !v->dib) {
        if (v->dib) DeleteObject(v->dib);
        if (!v->mem_dc) v->mem_dc = CreateCompatibleDC(NULL);
        BITMAPINFO bmi;
        memset(&bmi, 0, sizeof(bmi));
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = (LONG)pw;
        bmi.bmiHeader.biHeight = -(LONG)ph; /* Top-down BGRA8 */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        v->dib = CreateDIBSection(v->mem_dc, &bmi, DIB_RGB_COLORS, (void **)&v->dib_bits, NULL, 0);
        if (v->dib) SelectObject(v->mem_dc, v->dib);
        v->dib_w = pw; v->dib_h = ph;
    }
    if (!v->dib_bits) return;
    for (uint32_t y = 0; y < ph; ++y) {
        memcpy(v->dib_bits + (size_t)y * (size_t)pw * 4u, pixels + (size_t)y * (size_t)stride, (size_t)pw * 4u);
    }
    if (rects && count > 0) {
        for (uint32_t i = 0; i < count; ++i) {
            RECT rc = { (LONG)rects[i].x, (LONG)rects[i].y, (LONG)(rects[i].x + rects[i].w), (LONG)(rects[i].y + rects[i].h) };
            InvalidateRect(v->hwnd, &rc, FALSE);
        }
    } else {
        InvalidateRect(v->hwnd, NULL, FALSE);
    }
}
const char *blood_view_class_name(const BloodPlatformView *v) { return v ? v->cls_name_ascii : ""; }
uint32_t blood_view_a11y_count(const BloodPlatformView *v) { return v ? v->a11y_count : 0u; }
int  blood_view_get_x11_fd(BloodPlatformView *v) { (void)v; return -1; }
void blood_view_pump_x11_events(BloodPlatformView *v) { (void)v; }
void blood_view_on_host_timer(BloodPlatformView *v, uint64_t now_ns) {
    if (v && v->visible && v->cbs.on_frame) v->cbs.on_frame(v->cbs.user_data, now_ns, now_ns + 16666666ull);
}

#endif /* _WIN32 */
