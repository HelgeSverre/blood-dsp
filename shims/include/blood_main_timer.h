#ifndef BLOOD_MAIN_TIMER_H
#define BLOOD_MAIN_TIMER_H

/*
 * Blood DSP — a repeating timer on the host's main (UI) thread, for format adapters whose plugin API
 * gives them no "call me back on the main thread" of its own (VST3, Audio Unit v2).
 *
 * The adapters use it to notice run-time changes of latency and tail: `blood_dsp_v1_latency_samples`
 * and `blood_dsp_v1_tail_samples` take the shared handle, which only the main side may touch, so the
 * comparison happens here and never on the audio thread.
 *
 *   macOS    CFRunLoopTimer on the main run loop, common modes (fires on the main thread whichever
 *            thread starts it)
 *   Windows  a message-only window with SetTimer; start it on the UI thread, which pumps messages
 *   Linux    not available: there is no process-wide main loop. VST3 uses the host's IRunLoop
 *            instead (see direct_vst3_shim.c). `blood_main_timer_start` returns false.
 *
 * Start and stop from the main thread.
 */

#include <stdbool.h>
#include <stdint.h>

typedef void (*BloodMainTimerFn)(void *user);

#if defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>

typedef struct BloodMainTimer {
    CFRunLoopTimerRef timer;
    BloodMainTimerFn  fn;
    void             *user;
} BloodMainTimer;

static void blood_main_timer_fire_cf(CFRunLoopTimerRef timer, void *info) {
    BloodMainTimer *t = (BloodMainTimer *)info;
    (void)timer;
    if (t && t->fn) t->fn(t->user);
}

static inline bool blood_main_timer_start(BloodMainTimer *t, uint32_t interval_ms, BloodMainTimerFn fn, void *user) {
    if (!t || !fn || t->timer) return false;
    t->fn = fn;
    t->user = user;
    CFRunLoopTimerContext ctx = { 0, t, NULL, NULL, NULL };
    double every = (double)interval_ms / 1000.0;
    t->timer = CFRunLoopTimerCreate(
        kCFAllocatorDefault, CFAbsoluteTimeGetCurrent() + every, every, 0, 0, blood_main_timer_fire_cf, &ctx
    );
    if (!t->timer) return false;
    CFRunLoopTimerSetTolerance(t->timer, every * 0.5);
    CFRunLoopAddTimer(CFRunLoopGetMain(), t->timer, kCFRunLoopCommonModes);
    return true;
}

static inline void blood_main_timer_stop(BloodMainTimer *t) {
    if (!t || !t->timer) return;
    CFRunLoopTimerInvalidate(t->timer);
    CFRelease(t->timer);
    t->timer = NULL;
    t->fn = NULL;
}

#elif defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#if defined(_MSC_VER)
#pragma comment(lib, "user32.lib")
#endif

typedef struct BloodMainTimer {
    HWND             hwnd;
    BloodMainTimerFn fn;
    void            *user;
} BloodMainTimer;

#define BLOOD_MAIN_TIMER_CLASS L"BloodDspMainTimerWindow"
#define BLOOD_MAIN_TIMER_ID    1u

static LRESULT CALLBACK blood_main_timer_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == BLOOD_MAIN_TIMER_ID) {
        BloodMainTimer *t = (BloodMainTimer *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        if (t && t->fn) t->fn(t->user);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* The module this code is linked into (the plugin DLL, not the host executable). */
static inline HINSTANCE blood_main_timer_module(void) {
    HMODULE mod = NULL;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCWSTR)(void *)&blood_main_timer_wndproc, &mod)) {
        mod = GetModuleHandleW(NULL);
    }
    return (HINSTANCE)mod;
}

static inline bool blood_main_timer_start(BloodMainTimer *t, uint32_t interval_ms, BloodMainTimerFn fn, void *user) {
    if (!t || !fn || t->hwnd) return false;
    HINSTANCE inst = blood_main_timer_module();
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = blood_main_timer_wndproc;
    wc.hInstance = inst;
    wc.lpszClassName = BLOOD_MAIN_TIMER_CLASS;
    /* Registered per module instance; a second plugin instance finds it already there. */
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    HWND hwnd = CreateWindowExW(0, BLOOD_MAIN_TIMER_CLASS, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, inst, NULL);
    if (!hwnd) return false;
    t->fn = fn;
    t->user = user;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)t);
    if (!SetTimer(hwnd, BLOOD_MAIN_TIMER_ID, interval_ms, NULL)) {
        DestroyWindow(hwnd);
        t->fn = NULL;
        return false;
    }
    t->hwnd = hwnd;
    return true;
}

static inline void blood_main_timer_stop(BloodMainTimer *t) {
    if (!t || !t->hwnd) return;
    KillTimer(t->hwnd, BLOOD_MAIN_TIMER_ID);
    SetWindowLongPtrW(t->hwnd, GWLP_USERDATA, 0);
    DestroyWindow(t->hwnd);
    t->hwnd = NULL;
    t->fn = NULL;
    /* Succeeds only once the last window of the class is gone, so the class never outlives the DLL. */
    UnregisterClassW(BLOOD_MAIN_TIMER_CLASS, blood_main_timer_module());
}

#else

typedef struct BloodMainTimer {
    int unused;
} BloodMainTimer;

static inline bool blood_main_timer_start(BloodMainTimer *t, uint32_t interval_ms, BloodMainTimerFn fn, void *user) {
    (void)t;
    (void)interval_ms;
    (void)fn;
    (void)user;
    return false;
}

static inline void blood_main_timer_stop(BloodMainTimer *t) {
    (void)t;
}

#endif

#endif /* BLOOD_MAIN_TIMER_H */
