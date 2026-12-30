/*
 * Blood DSP — Pure Out-of-Process-Safe Linux LV2 1.18 `ui:X11UI` Adapter
 *
 * Compiled into a dedicated `<slug>_ui.so` (exporting ONLY `lv2ui_descriptor`),
 * with ZERO `instance-access` and ZERO mixed DSP/UI symbols (`lv2lint -Ewarn` clean!).
 *
 * Runs Blood's Tier-2 `BloodDrawCmdV1` Cairo/Pango Canvas2D UI on its own UI-local
 * `shared_handle`, synchronizing all parameters bidirectionally with the LV2 host
 * through standard `port_event` / `write_function` (`ui:floatProtocol`) and
 * forwarding keybed MIDI via standard `atom:eventTransfer` on `events_in`.
 */

#if defined(__linux__)

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <X11/Xlib.h>
#include <lv2/atom/atom.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/ui/ui.h>
#include <lv2/urid/urid.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "blood_clap_gui_linux.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

static pthread_mutex_t g_lv2_ui_mod_mutex = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_lv2_ui_instances = 0;

typedef struct BloodLv2UiLinux {
    uint32_t                  plugin_index;
    const BloodPluginProfile *profile;
    uint32_t                  events_in_port;
    uint32_t                  param_base;
    LV2UI_Write_Function      write_fn;
    LV2UI_Controller          controller;
    LV2_URID                  urid_event_transfer;
    LV2_URID                  urid_midi_event;
    BloodInstanceHandlesV1    handles;
    pthread_mutex_t           shared_mutex;
    BloodClapGuiLinux        *gui;
    Display                  *fallback_dpy;
    float                    *last_sent;
} BloodLv2UiLinux;

static uint32_t compute_events_in_port(const BloodPluginProfile *pr) {
    uint32_t idx = 0u;
    for (uint32_t b = 0u; b < pr->in_bus_count && b < BLOOD_SHIM_MAX_BUSES; ++b) {
        idx += pr->in_buses[b].channel_count;
    }
    for (uint32_t b = 0u; b < pr->out_bus_count && b < BLOOD_SHIM_MAX_BUSES; ++b) {
        idx += pr->out_buses[b].channel_count;
    }
    return idx;
}

static void on_lv2_gui_midi(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    BloodLv2UiLinux *u = (BloodLv2UiLinux *)user_data;
    if (!u || !u->write_fn || u->urid_event_transfer == 0u || u->urid_midi_event == 0u) return;
    struct {
        LV2_Atom atom;
        uint8_t  msg[4];
    } ev;
    ev.atom.size = 3u;
    ev.atom.type = u->urid_midi_event;
    ev.msg[0] = st;
    ev.msg[1] = d1;
    ev.msg[2] = d2;
    ev.msg[3] = 0u;
    u->write_fn(
        u->controller,
        u->events_in_port,
        (uint32_t)sizeof(LV2_Atom) + 3u,
        u->urid_event_transfer,
        &ev
    );
}

static LV2UI_Handle lv2_ui_instantiate(
    const LV2UI_Descriptor   *descriptor,
    const char               *plugin_uri,
    const char               *bundle_path,
    LV2UI_Write_Function      write_function,
    LV2UI_Controller          controller,
    LV2UI_Widget             *widget,
    const LV2_Feature *const *features
) {
    (void)bundle_path;
    if (!descriptor || !widget) return NULL;

    uint32_t pidx = BLOOD_PLUGIN_PROFILE_COUNT;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (plugin_uri && strcmp(plugin_uri, kBloodPlugins[i].lv2_uri) == 0) {
            pidx = i;
            break;
        }
    }
    if (pidx >= BLOOD_PLUGIN_PROFILE_COUNT) pidx = 0u;
    const BloodPluginProfile *pr = &kBloodPlugins[pidx];

    const LV2UI_Resize *resize = NULL;
    LV2_URID_Map *urid_map = NULL;
    unsigned long parent_win = 0ul;
    if (features) {
        for (int i = 0; features[i]; ++i) {
            if (strcmp(features[i]->URI, LV2_UI__resize) == 0) {
                resize = (const LV2UI_Resize *)features[i]->data;
            } else if (strcmp(features[i]->URI, LV2_URID__map) == 0) {
                urid_map = (LV2_URID_Map *)features[i]->data;
            } else if (strcmp(features[i]->URI, LV2_UI__parent) == 0) {
                parent_win = (unsigned long)(uintptr_t)features[i]->data;
            }
        }
    }

    pthread_mutex_lock(&g_lv2_ui_mod_mutex);
    if (g_lv2_ui_instances == 0) {
        if (blood_dsp_v1_module_init() != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
            pthread_mutex_unlock(&g_lv2_ui_mod_mutex);
            return NULL;
        }
    }
    ++g_lv2_ui_instances;
    pthread_mutex_unlock(&g_lv2_ui_mod_mutex);

    BloodLv2UiLinux *u = (BloodLv2UiLinux *)calloc(1, sizeof(BloodLv2UiLinux));
    if (!u) goto fail_mod;
    u->plugin_index   = pidx;
    u->profile        = pr;
    u->events_in_port = compute_events_in_port(pr);
    u->param_base     = u->events_in_port + 3u;
    u->write_fn       = write_function;
    u->controller     = controller;
    if (urid_map && urid_map->map) {
        u->urid_event_transfer = urid_map->map(urid_map->handle, LV2_ATOM__eventTransfer);
        u->urid_midi_event     = urid_map->map(urid_map->handle, LV2_MIDI__MidiEvent);
    }
    pthread_mutex_init(&u->shared_mutex, NULL);

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(pidx, &u->handles) != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        goto fail_u;
    }

    if (pr->param_count > 0u) {
        u->last_sent = (float *)calloc(pr->param_count, sizeof(float));
        if (!u->last_sent) goto fail_handles;
        for (uint32_t i = 0u; i < pr->param_count; ++i) {
            double v = pr->params[i].def_val;
            blood_dsp_v1_param_get(u->handles.shared_handle, pr->params[i].id, &v);
            u->last_sent[i] = (float)v;
        }
    }

    u->gui = blood_clap_gui_linux_create(
        u->handles.shared_handle, &u->shared_mutex, pr->name, on_lv2_gui_midi, u
    );
    if (!u->gui) goto fail_handles;

    if (parent_win == 0ul) {
        u->fallback_dpy = XOpenDisplay(NULL);
        if (u->fallback_dpy) {
            parent_win = (unsigned long)DefaultRootWindow(u->fallback_dpy);
        }
    }
    if (parent_win == 0ul || !blood_clap_gui_linux_set_parent(u->gui, parent_win)) {
        blood_clap_gui_linux_destroy(u->gui);
        u->gui = NULL;
        goto fail_handles;
    }

    unsigned long child_xwin = blood_clap_gui_linux_get_xwindow(u->gui);
    if (child_xwin == 0ul) {
        blood_clap_gui_linux_destroy(u->gui);
        u->gui = NULL;
        goto fail_handles;
    }
    *widget = (LV2UI_Widget)(uintptr_t)child_xwin;

    if (resize && resize->ui_resize) {
        uint32_t w = 0u, h = 0u;
        if (blood_clap_gui_linux_get_size(u->gui, &w, &h)) {
            resize->ui_resize(resize->handle, (int)w, (int)h);
        }
    }
    return (LV2UI_Handle)u;

fail_handles:
    if (u->fallback_dpy) { XCloseDisplay(u->fallback_dpy); u->fallback_dpy = NULL; }
    blood_dsp_v1_destroy(&u->handles);
fail_u:
    pthread_mutex_destroy(&u->shared_mutex);
    free(u->last_sent);
    free(u);
fail_mod:
    pthread_mutex_lock(&g_lv2_ui_mod_mutex);
    if (g_lv2_ui_instances > 0 && --g_lv2_ui_instances == 0) blood_dsp_v1_module_deinit();
    pthread_mutex_unlock(&g_lv2_ui_mod_mutex);
    return NULL;
}

static void lv2_ui_cleanup(LV2UI_Handle ui) {
    BloodLv2UiLinux *u = (BloodLv2UiLinux *)ui;
    if (!u) return;
    if (u->gui) blood_clap_gui_linux_destroy(u->gui);
    if (u->fallback_dpy) { XCloseDisplay(u->fallback_dpy); u->fallback_dpy = NULL; }
    blood_dsp_v1_destroy(&u->handles);
    pthread_mutex_destroy(&u->shared_mutex);
    free(u->last_sent);
    free(u);
    pthread_mutex_lock(&g_lv2_ui_mod_mutex);
    if (g_lv2_ui_instances > 0 && --g_lv2_ui_instances == 0) blood_dsp_v1_module_deinit();
    pthread_mutex_unlock(&g_lv2_ui_mod_mutex);
}

static void lv2_ui_port_event(
    LV2UI_Handle ui,
    uint32_t     port_index,
    uint32_t     buffer_size,
    uint32_t     format,
    const void  *buffer
) {
    BloodLv2UiLinux *u = (BloodLv2UiLinux *)ui;
    if (!u || !u->profile || format != 0u || buffer_size != sizeof(float) || !buffer) return;
    if (port_index < u->param_base) return;
    uint32_t idx = port_index - u->param_base;
    if (idx >= u->profile->param_count) return;
    float fv = *(const float *)buffer;
    const BloodParamMeta *pm = &u->profile->params[idx];
    double plain = pm->lv2_invert_enabled ? (fv >= 0.5f ? 0.0 : 1.0) : (double)fv;
    pthread_mutex_lock(&u->shared_mutex);
    blood_dsp_v1_param_set(u->handles.shared_handle, pm->id, plain);
    pthread_mutex_unlock(&u->shared_mutex);
    if (u->last_sent) u->last_sent[idx] = (float)plain;
}

static int lv2_ui_idle(LV2UI_Handle ui) {
    BloodLv2UiLinux *u = (BloodLv2UiLinux *)ui;
    if (!u || !u->gui) return 1;
    if (u->write_fn && u->profile && u->last_sent) {
        for (uint32_t i = 0u; i < u->profile->param_count; ++i) {
            const BloodParamMeta *pm = &u->profile->params[i];
            double cur = (double)u->last_sent[i];
            pthread_mutex_lock(&u->shared_mutex);
            int32_t rc = blood_dsp_v1_param_get(u->handles.shared_handle, pm->id, &cur);
            pthread_mutex_unlock(&u->shared_mutex);
            if (rc == BLOOD_OK && fabsf((float)cur - u->last_sent[i]) > 1.0e-5f) {
                u->last_sent[i] = (float)cur;
                float host_v = pm->lv2_invert_enabled ? (cur >= 0.5 ? 0.0f : 1.0f) : (float)cur;
                u->write_fn(u->controller, u->param_base + i, sizeof(float), 0u, &host_v);
            }
        }
    }
    return 0;
}

static int lv2_ui_resize_cb(LV2UI_Feature_Handle ui, int width, int height) {
    BloodLv2UiLinux *u = (BloodLv2UiLinux *)ui;
    if (!u || !u->gui || width <= 0 || height <= 0) return 1;
    return blood_clap_gui_linux_set_size(u->gui, (uint32_t)width, (uint32_t)height) ? 0 : 1;
}

static const LV2UI_Idle_Interface kLv2UiIdle = { .idle = lv2_ui_idle };
static const LV2UI_Resize kLv2UiResize = { .handle = NULL, .ui_resize = lv2_ui_resize_cb };

static const void *lv2_ui_extension_data(const char *uri) {
    if (!uri) return NULL;
    if (strcmp(uri, LV2_UI__idleInterface) == 0) return &kLv2UiIdle;
    if (strcmp(uri, LV2_UI__resize) == 0) return &kLv2UiResize;
    return NULL;
}

static char g_lv2_ui_uris[BLOOD_SHIM_MAX_SUITE][256];
static LV2UI_Descriptor g_lv2_ui_descs[BLOOD_SHIM_MAX_SUITE];
static bool g_lv2_ui_inited = false;

LV2_SYMBOL_EXPORT const LV2UI_Descriptor *lv2ui_descriptor(uint32_t index) {
    if (!g_lv2_ui_inited) {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT && i < BLOOD_SHIM_MAX_SUITE; ++i) {
            snprintf(g_lv2_ui_uris[i], sizeof(g_lv2_ui_uris[i]), "%s#ui", kBloodPlugins[i].lv2_uri);
            g_lv2_ui_descs[i].URI = g_lv2_ui_uris[i];
            g_lv2_ui_descs[i].instantiate = lv2_ui_instantiate;
            g_lv2_ui_descs[i].cleanup = lv2_ui_cleanup;
            g_lv2_ui_descs[i].port_event = lv2_ui_port_event;
            g_lv2_ui_descs[i].extension_data = lv2_ui_extension_data;
        }
        g_lv2_ui_inited = true;
    }
    if (index >= BLOOD_PLUGIN_PROFILE_COUNT || index >= BLOOD_SHIM_MAX_SUITE) return NULL;
    return &g_lv2_ui_descs[index];
}

#endif /* __linux__ */
