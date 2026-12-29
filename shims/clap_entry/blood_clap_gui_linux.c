#if defined(__linux__)

#include "blood_clap_gui_linux.h"
#include "blood_dsp_v1.h"
#include "blood_ui_linux.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/cursorfont.h>
#include <cairo/cairo-xlib.h>
#include <math.h>
#include <stdatomic.h>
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
    uint32_t              logical_w;
    uint32_t              logical_h;
    BloodClapGuiMidiFn    midi_cb;
    void                 *midi_user_data;

    Display              *dpy;
    Window                win;
    cairo_surface_t      *xlib_surf;
    cairo_surface_t      *back_surf;
    BloodLinuxCanvasCtx  *canvas_ctx;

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
};

static inline void gui_lock(BloodClapGuiLinux *g) {
    BLOOD_RT_THREAD_ENTER();
    if (g && g->shared_mutex) pthread_mutex_lock(g->shared_mutex);
}
static inline void gui_unlock(BloodClapGuiLinux *g) {
    if (g && g->shared_mutex) pthread_mutex_unlock(g->shared_mutex);
}

static uint32_t x11_mods(unsigned int st) {
    uint32_t m = 0u;
    if (st & ShiftMask)   m |= 1u << 0;
    if (st & Mod1Mask)    m |= 1u << 1;
    if (st & ControlMask) m |= 1u << 2;
    return m;
}

static void gui_drain_midi_locked(BloodClapGuiLinux *g) {
    if (!g || !g->midi_cb) return;
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(g->shared_handle, &st, &d1, &d2) > 0) {
        g->midi_cb(g->midi_user_data, st, d1, d2);
    }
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

static void gui_present(BloodClapGuiLinux *g, bool force_build) {
    if (!g || !g->xlib_surf || !g->back_surf) return;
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

        cairo_t *xcr = cairo_create(g->xlib_surf);
        cairo_set_source_surface(xcr, g->back_surf, 0.0, 0.0);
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
        while (XPending(g->dpy) > 0) {
            XEvent ev;
            XNextEvent(g->dpy, &ev);
            if (ev.type == Expose && ev.xexpose.count == 0) {
                need_paint = true;
            } else if (ev.type == ButtonPress) {
                float x = (float)ev.xbutton.x;
                float y = (float)ev.xbutton.y;
                uint32_t mods = x11_mods(ev.xbutton.state);
                if (ev.xbutton.button == Button1) {
                    g->dragging = true;
                    Time dt = ev.xbutton.time - g->last_click_time;
                    int dx = ev.xbutton.x - g->last_click_x;
                    int dy = ev.xbutton.y - g->last_click_y;
                    bool is_dbl = (dt > 0 && dt < 320 && (dx * dx + dy * dy) <= 36);
                    g->last_click_time = is_dbl ? 0 : ev.xbutton.time;
                    g->last_click_x = ev.xbutton.x;
                    g->last_click_y = ev.xbutton.y;
                    gui_lock(g);
                    blood_dsp_v1_gui_pointer(
                        g->shared_handle, is_dbl ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN, x, y, 0.0f, mods
                    );
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    need_paint = true;
                } else if (ev.xbutton.button == Button3) {
                    gui_lock(g);
                    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_RIGHT_DOWN, x, y, 0.0f, mods);
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    need_paint = true;
                } else if (ev.xbutton.button == Button4 || ev.xbutton.button == Button5) {
                    float delta = (ev.xbutton.button == Button4) ? 1.0f : -1.0f;
                    gui_lock(g);
                    blood_dsp_v1_gui_pointer(g->shared_handle, BLOOD_PTR_SCROLL, x, y, delta, mods);
                    gui_drain_midi_locked(g);
                    gui_unlock(g);
                    need_paint = true;
                }
            } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                g->dragging = false;
                gui_lock(g);
                blood_dsp_v1_gui_pointer(
                    g->shared_handle, BLOOD_PTR_UP, (float)ev.xbutton.x, (float)ev.xbutton.y, 0.0f, x11_mods(ev.xbutton.state)
                );
                gui_drain_midi_locked(g);
                gui_unlock(g);
                need_paint = true;
            } else if (ev.type == MotionNotify) {
                uint32_t kind = g->dragging ? BLOOD_PTR_DRAG : BLOOD_PTR_MOVE;
                gui_lock(g);
                blood_dsp_v1_gui_pointer(
                    g->shared_handle, kind, (float)ev.xmotion.x, (float)ev.xmotion.y, 0.0f, x11_mods(ev.xmotion.state)
                );
                gui_drain_midi_locked(g);
                gui_unlock(g);
                need_paint = true;
            }
        }
        gui_present(g, need_paint);
        struct timespec ts = { 0, 16000000L };
        nanosleep(&ts, NULL);
    }
    return NULL;
}

BloodClapGuiLinux *blood_clap_gui_linux_create(
    uint64_t            shared_handle,
    pthread_mutex_t    *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
) {
    (void)plugin_name;
    BloodClapGuiLinux *g = (BloodClapGuiLinux *)calloc(1, sizeof(BloodClapGuiLinux));
    if (!g) return NULL;
    g->shared_handle  = shared_handle;
    g->shared_mutex   = shared_mutex;
    g->midi_cb        = midi_cb;
    g->midi_user_data = midi_user_data;
    g->logical_w      = 1040u;
    g->logical_h      = 600u;

    gui_lock(g);
    blood_dsp_v1_gui_size(shared_handle, &g->logical_w, &g->logical_h);
    gui_unlock(g);

    g->canvas_ctx = blood_linux_canvas_create();
    g->cmds = (BloodDrawCmdV1 *)calloc(LINUX_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1));
    g->segs = (BloodPathSegV1 *)calloc(LINUX_GUI_MAX_SEGS, sizeof(BloodPathSegV1));
    g->text = (uint8_t *)calloc(LINUX_GUI_MAX_TEXT, 1);
    return g;
}

void blood_clap_gui_linux_destroy(BloodClapGuiLinux *g) {
    if (!g) return;
    if (g->thread_started) {
        atomic_store_explicit(&g->running, false, memory_order_release);
        pthread_join(g->thread, NULL);
        g->thread_started = false;
    }
    if (g->back_surf) { cairo_surface_destroy(g->back_surf); g->back_surf = NULL; }
    if (g->xlib_surf) { cairo_surface_destroy(g->xlib_surf); g->xlib_surf = NULL; }
    if (g->dpy && g->win) { XDestroyWindow(g->dpy, g->win); g->win = 0; }
    if (g->dpy) { XCloseDisplay(g->dpy); g->dpy = NULL; }
    if (g->canvas_ctx) { blood_linux_canvas_destroy(g->canvas_ctx); g->canvas_ctx = NULL; }
    free(g->cmds);
    free(g->segs);
    free(g->text);
    free(g);
}

bool blood_clap_gui_linux_get_size(BloodClapGuiLinux *g, uint32_t *out_w, uint32_t *out_h) {
    if (!g || !out_w || !out_h) return false;
    *out_w = g->logical_w;
    *out_h = g->logical_h;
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

    g->win = XCreateWindow(
        g->dpy, (Window)parent_x11_win,
        0, 0, g->logical_w, g->logical_h, 0,
        depth, InputOutput, vis,
        CWColormap | CWBorderPixel | CWEventMask, &swa
    );
    if (!g->win) return false;

    /* Set _XEMBED_INFO so X11 DAW hosts map and focus our child window cleanly */
    Atom xembed_info = XInternAtom(g->dpy, "_XEMBED_INFO", False);
    uint32_t info[2] = { 0u, 1u /* XEMBED_MAPPED */ };
    XChangeProperty(g->dpy, g->win, xembed_info, xembed_info, 32, PropModeReplace, (unsigned char *)info, 2);

    g->xlib_surf = cairo_xlib_surface_create(g->dpy, g->win, vis, (int)g->logical_w, (int)g->logical_h);
    g->back_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)g->logical_w, (int)g->logical_h);
    XMapWindow(g->dpy, g->win);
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

bool blood_clap_gui_linux_hide(BloodClapGuiLinux *g) {
    if (!g || !g->dpy || !g->win) return false;
    XUnmapWindow(g->dpy, g->win);
    XFlush(g->dpy);
    return true;
}

#endif /* __linux__ */
