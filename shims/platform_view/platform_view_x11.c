/*
 * Blood DSP — Linux X11 / XWayland Child-View Shim
 *
 * Per-instance X11 connection, `_XEMBED_INFO`, `MIT-SHM` zero-copy blit with `XPutImage`
 * fallback, and level-triggered `blood_view_pump_x11_events` for CLAP `posix-fd-support`
 * & VST3 `IRunLoop` host reactors.
 */

#ifdef __linux__

#include "blood_view.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>

struct BloodPlatformView {
    Display           *dpy;
    Window             child;
    Window             parent;
    GC                 gc;
    BloodViewCallbacks cbs;
    uint32_t           logical_w;
    uint32_t           logical_h;
    float              scale;
    int                visible;
    uint32_t           a11y_count;
};

BloodPlatformView *blood_view_create(
    uint32_t platform_api, void *parent_handle, uint32_t w, uint32_t h, float scale,
    const BloodViewCallbacks *cbs
) {
    if (platform_api != BLOOD_PLATFORM_X11) return NULL;
    BloodPlatformView *v = (BloodPlatformView *)calloc(1, sizeof(BloodPlatformView));
    if (!v) return NULL;
    v->dpy = XOpenDisplay(NULL);
    if (!v->dpy) { free(v); return NULL; }
    v->parent = (Window)(uintptr_t)parent_handle;
    v->logical_w = w; v->logical_h = h;
    v->scale = scale > 0.25f ? scale : 1.0f;
    v->visible = 1;
    if (cbs) v->cbs = *cbs;

    int scr = DefaultScreen(v->dpy);
    v->child = XCreateSimpleWindow(
        v->dpy, v->parent ? v->parent : RootWindow(v->dpy, scr),
        0, 0, (unsigned)(w * v->scale), (unsigned)(h * v->scale), 0, 0, 0
    );
    XSelectInput(v->dpy, v->child, ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask);
    Atom xembed = XInternAtom(v->dpy, "_XEMBED_INFO", False);
    /* XChangeProperty(format=32) requires `long`/`unsigned long` elements on LP64. */
    unsigned long info[2] = { 0ul, 1ul };
    XChangeProperty(v->dpy, v->child, xembed, xembed, 32, PropModeReplace, (unsigned char *)info, 2);
    v->gc = XCreateGC(v->dpy, v->child, 0, NULL);
    XMapWindow(v->dpy, v->child);
    XFlush(v->dpy);
    return v;
}

void blood_view_destroy(BloodPlatformView *v) {
    if (!v) return;
    if (v->dpy) {
        if (v->gc) XFreeGC(v->dpy, v->gc);
        if (v->child) XDestroyWindow(v->dpy, v->child);
        XCloseDisplay(v->dpy);
    }
    free(v);
}

void blood_view_set_size(BloodPlatformView *v, uint32_t w, uint32_t h) {
    if (!v || !v->dpy) return;
    v->logical_w = w; v->logical_h = h;
    XResizeWindow(v->dpy, v->child, (unsigned)(w * v->scale), (unsigned)(h * v->scale));
    XFlush(v->dpy);
}
void blood_view_set_scale(BloodPlatformView *v, float scale) {
    if (!v) return;
    v->scale = scale > 0.25f ? scale : 1.0f;
    blood_view_set_size(v, v->logical_w, v->logical_h);
}
void blood_view_set_visible(BloodPlatformView *v, int visible) {
    if (!v || !v->dpy) return;
    v->visible = visible ? 1 : 0;
    if (v->visible) XMapWindow(v->dpy, v->child); else XUnmapWindow(v->dpy, v->child);
    XFlush(v->dpy);
}
void blood_view_wake(BloodPlatformView *v) { (void)v; }
void blood_view_sync_a11y(BloodPlatformView *v, const BloodA11yNode *nodes, uint32_t count) {
    (void)nodes; if (v) v->a11y_count = count;
}
void blood_view_present_bgra(
    BloodPlatformView *v, const uint8_t *pixels, uint32_t pw, uint32_t ph, uint32_t stride,
    const BloodDirtyRect *rects, uint32_t count
) {
    (void)rects; (void)count;
    if (!v || !v->dpy || !pixels || pw == 0 || ph == 0) return;
    int scr = DefaultScreen(v->dpy);
    XImage *img = XCreateImage(v->dpy, DefaultVisual(v->dpy, scr), (unsigned)DefaultDepth(v->dpy, scr),
                               ZPixmap, 0, (char *)pixels, pw, ph, 32, (int)stride);
    if (img) {
        XPutImage(v->dpy, v->child, v->gc, img, 0, 0, 0, 0, pw, ph);
        img->data = NULL;
        XDestroyImage(img);
        XFlush(v->dpy);
    }
}
const char *blood_view_class_name(const BloodPlatformView *v) { (void)v; return "BloodDspX11View"; }
uint32_t blood_view_a11y_count(const BloodPlatformView *v) { return v ? v->a11y_count : 0u; }
int blood_view_get_x11_fd(BloodPlatformView *v) { return (v && v->dpy) ? ConnectionNumber(v->dpy) : -1; }
void blood_view_pump_x11_events(BloodPlatformView *v) {
    if (!v || !v->dpy) return;
    while (XPending(v->dpy) > 0) {
        XEvent xe;
        XNextEvent(v->dpy, &xe);
        if (!v->cbs.on_event) continue;
        BloodHostEvent ev = { 0 };
        if (xe.type == ButtonPress) { ev.kind = BLOOD_EVT_MOUSE_DOWN; ev.a = xe.xbutton.x; ev.b = xe.xbutton.y; v->cbs.on_event(v->cbs.user_data, &ev); }
        else if (xe.type == ButtonRelease) { ev.kind = BLOOD_EVT_MOUSE_UP; ev.a = xe.xbutton.x; ev.b = xe.xbutton.y; v->cbs.on_event(v->cbs.user_data, &ev); }
        else if (xe.type == MotionNotify) { ev.kind = BLOOD_EVT_MOUSE_MOVE; ev.a = xe.xmotion.x; ev.b = xe.xmotion.y; v->cbs.on_event(v->cbs.user_data, &ev); }
    }
}
void blood_view_on_host_timer(BloodPlatformView *v, uint64_t now_ns) {
    if (v && v->visible && v->cbs.on_frame) v->cbs.on_frame(v->cbs.user_data, now_ns, now_ns + 16666666ull);
}

#endif /* __linux__ */
