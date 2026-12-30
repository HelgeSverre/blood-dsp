/*
 * Blood DSP — Pure Out-of-Process-Safe Windows LV2 1.18 `ui:WindowsUI` Adapter
 *
 * Compiled into a dedicated `<slug>_ui.dll` (exporting ONLY `lv2ui_descriptor`),
 * with ZERO `instance-access` and ZERO mixed DSP/UI symbols.
 *
 * Runs Blood's Tier-2 `BloodDrawCmdV1` Direct2D/DirectWrite Canvas2D UI on its own
 * UI-local `shared_handle`, synchronizing all parameters bidirectionally with the LV2
 * host through standard `port_event` / `write_function` (`ui:floatProtocol`) and
 * forwarding keybed MIDI via standard `atom:eventTransfer` on `events_in`.
 */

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

#include <windows.h>
#include <objbase.h>
#include <lv2/atom/atom.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/ui/ui.h>
#include <lv2/urid/urid.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "blood_clap_gui_win32.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

static SRWLOCK g_lv2_ui_mod_lock = SRWLOCK_INIT;
static int32_t g_lv2_ui_instances = 0;

struct BloodLv2UiWin {
    uint32_t                  plugin_index;
    const BloodPluginProfile *profile;
    uint32_t                  events_in_port;
    uint32_t                  param_base;
    LV2UI_Write_Function      write_fn;
    LV2UI_Controller          controller;
    LV2_URID                  urid_event_transfer;
    LV2_URID                  urid_midi_event;
    BloodInstanceHandlesV1    handles;
    CRITICAL_SECTION          shared_cs;
    BloodClapGuiWin          *gui;
    HWND                      fallback_parent;
    float                    *last_sent;
    bool                      com_inited;
};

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
    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(user_data);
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
    if (!descriptor || !widget) return nullptr;

    uint32_t pidx = BLOOD_PLUGIN_PROFILE_COUNT;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (plugin_uri && std::strcmp(plugin_uri, kBloodPlugins[i].lv2_uri) == 0) {
            pidx = i;
            break;
        }
    }
    if (pidx >= BLOOD_PLUGIN_PROFILE_COUNT) pidx = 0u;
    const BloodPluginProfile *pr = &kBloodPlugins[pidx];

    const LV2UI_Resize *resize = nullptr;
    LV2_URID_Map *urid_map = nullptr;
    HWND parent_hwnd = nullptr;
    if (features) {
        for (int i = 0; features[i]; ++i) {
            if (std::strcmp(features[i]->URI, LV2_UI__resize) == 0) {
                resize = static_cast<const LV2UI_Resize *>(features[i]->data);
            } else if (std::strcmp(features[i]->URI, LV2_URID__map) == 0) {
                urid_map = static_cast<LV2_URID_Map *>(features[i]->data);
            } else if (std::strcmp(features[i]->URI, LV2_UI__parent) == 0) {
                parent_hwnd = static_cast<HWND>(features[i]->data);
            }
        }
    }

    AcquireSRWLockExclusive(&g_lv2_ui_mod_lock);
    if (g_lv2_ui_instances == 0) {
        HMODULE pinned = nullptr;
        (void)GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&lv2ui_descriptor),
            &pinned
        );
        if (blood_dsp_v1_module_init() != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
            ReleaseSRWLockExclusive(&g_lv2_ui_mod_lock);
            return nullptr;
        }
    }
    ++g_lv2_ui_instances;
    ReleaseSRWLockExclusive(&g_lv2_ui_mod_lock);

    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(std::calloc(1, sizeof(BloodLv2UiWin)));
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
    InitializeCriticalSection(&u->shared_cs);
    {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        u->com_inited = (hr == S_OK || hr == S_FALSE);
    }

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(pidx, &u->handles) != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        goto fail_u;
    }

    if (pr->param_count > 0u) {
        u->last_sent = static_cast<float *>(std::calloc(pr->param_count, sizeof(float)));
        if (!u->last_sent) goto fail_handles;
        for (uint32_t i = 0u; i < pr->param_count; ++i) {
            double v = pr->params[i].def_val;
            blood_dsp_v1_param_get(u->handles.shared_handle, pr->params[i].id, &v);
            u->last_sent[i] = (float)v;
        }
    }

    u->gui = blood_clap_gui_win_create(
        u->handles.shared_handle, &u->shared_cs, pr->name, on_lv2_gui_midi, u
    );
    if (!u->gui) goto fail_handles;

    if (!parent_hwnd) {
        u->fallback_parent = CreateWindowExW(
            0, L"STATIC", L"", WS_POPUP, 0, 0, 640, 400,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr
        );
        parent_hwnd = u->fallback_parent;
    }
    if (!parent_hwnd || !blood_clap_gui_win_set_parent(u->gui, parent_hwnd)) {
        blood_clap_gui_win_destroy(u->gui);
        u->gui = nullptr;
        goto fail_handles;
    }
    blood_clap_gui_win_show(u->gui);

    void *child_hwnd = blood_clap_gui_win_get_hwnd(u->gui);
    if (!child_hwnd) {
        blood_clap_gui_win_destroy(u->gui);
        u->gui = nullptr;
        goto fail_handles;
    }
    *widget = child_hwnd;

    if (resize && resize->ui_resize) {
        uint32_t w = 0u, h = 0u;
        if (blood_clap_gui_win_get_size(u->gui, &w, &h)) {
            resize->ui_resize(resize->handle, (int)w, (int)h);
        }
    }
    return static_cast<LV2UI_Handle>(u);

fail_handles:
    if (u->fallback_parent) { DestroyWindow(u->fallback_parent); u->fallback_parent = nullptr; }
    blood_dsp_v1_destroy(&u->handles);
fail_u:
    if (u->com_inited) CoUninitialize();
    DeleteCriticalSection(&u->shared_cs);
    std::free(u->last_sent);
    std::free(u);
fail_mod:
    AcquireSRWLockExclusive(&g_lv2_ui_mod_lock);
    if (g_lv2_ui_instances > 0 && --g_lv2_ui_instances == 0) blood_dsp_v1_module_deinit();
    ReleaseSRWLockExclusive(&g_lv2_ui_mod_lock);
    return nullptr;
}

static void lv2_ui_cleanup(LV2UI_Handle ui) {
    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(ui);
    if (!u) return;
    if (u->gui) blood_clap_gui_win_destroy(u->gui);
    if (u->fallback_parent) { DestroyWindow(u->fallback_parent); u->fallback_parent = nullptr; }
    blood_dsp_v1_destroy(&u->handles);
    if (u->com_inited) CoUninitialize();
    DeleteCriticalSection(&u->shared_cs);
    std::free(u->last_sent);
    std::free(u);
    AcquireSRWLockExclusive(&g_lv2_ui_mod_lock);
    if (g_lv2_ui_instances > 0 && --g_lv2_ui_instances == 0) blood_dsp_v1_module_deinit();
    ReleaseSRWLockExclusive(&g_lv2_ui_mod_lock);
}

static void lv2_ui_port_event(
    LV2UI_Handle ui,
    uint32_t     port_index,
    uint32_t     buffer_size,
    uint32_t     format,
    const void  *buffer
) {
    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(ui);
    if (!u || !u->profile || format != 0u || buffer_size != sizeof(float) || !buffer) return;
    if (port_index < u->param_base) return;
    uint32_t idx = port_index - u->param_base;
    if (idx >= u->profile->param_count) return;
    float fv = *static_cast<const float *>(buffer);
    const BloodParamMeta *pm = &u->profile->params[idx];
    double plain = pm->lv2_invert_enabled ? (fv >= 0.5f ? 0.0 : 1.0) : (double)fv;
    EnterCriticalSection(&u->shared_cs);
    blood_dsp_v1_param_set(u->handles.shared_handle, pm->id, plain);
    LeaveCriticalSection(&u->shared_cs);
    if (u->last_sent) u->last_sent[idx] = (float)plain;
}

static int lv2_ui_idle(LV2UI_Handle ui) {
    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(ui);
    if (!u || !u->gui) return 1;
    if (u->write_fn && u->profile && u->last_sent) {
        for (uint32_t i = 0u; i < u->profile->param_count; ++i) {
            const BloodParamMeta *pm = &u->profile->params[i];
            double cur = (double)u->last_sent[i];
            EnterCriticalSection(&u->shared_cs);
            int32_t rc = blood_dsp_v1_param_get(u->handles.shared_handle, pm->id, &cur);
            LeaveCriticalSection(&u->shared_cs);
            if (rc == BLOOD_OK && std::fabs((float)cur - u->last_sent[i]) > 1.0e-5f) {
                u->last_sent[i] = (float)cur;
                float host_v = pm->lv2_invert_enabled ? (cur >= 0.5 ? 0.0f : 1.0f) : (float)cur;
                u->write_fn(u->controller, u->param_base + i, sizeof(float), 0u, &host_v);
            }
        }
    }
    return 0;
}

static int lv2_ui_resize_cb(LV2UI_Feature_Handle ui, int width, int height) {
    BloodLv2UiWin *u = static_cast<BloodLv2UiWin *>(ui);
    if (!u || !u->gui || width <= 0 || height <= 0) return 1;
    return blood_clap_gui_win_set_size(u->gui, (uint32_t)width, (uint32_t)height) ? 0 : 1;
}

static const LV2UI_Idle_Interface kLv2UiIdle = { lv2_ui_idle };
static const LV2UI_Resize kLv2UiResize = { nullptr, lv2_ui_resize_cb };

static const void *lv2_ui_extension_data(const char *uri) {
    if (!uri) return nullptr;
    if (std::strcmp(uri, LV2_UI__idleInterface) == 0) return &kLv2UiIdle;
    if (std::strcmp(uri, LV2_UI__resize) == 0) return &kLv2UiResize;
    return nullptr;
}

static char g_lv2_ui_uris[BLOOD_SHIM_MAX_SUITE][256];
static LV2UI_Descriptor g_lv2_ui_descs[BLOOD_SHIM_MAX_SUITE];
static bool g_lv2_ui_inited = false;

LV2_SYMBOL_EXPORT const LV2UI_Descriptor *lv2ui_descriptor(uint32_t index) {
    if (!g_lv2_ui_inited) {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT && i < BLOOD_SHIM_MAX_SUITE; ++i) {
            std::snprintf(g_lv2_ui_uris[i], sizeof(g_lv2_ui_uris[i]), "%s#ui", kBloodPlugins[i].lv2_uri);
            g_lv2_ui_descs[i].URI = g_lv2_ui_uris[i];
            g_lv2_ui_descs[i].instantiate = lv2_ui_instantiate;
            g_lv2_ui_descs[i].cleanup = lv2_ui_cleanup;
            g_lv2_ui_descs[i].port_event = lv2_ui_port_event;
            g_lv2_ui_descs[i].extension_data = lv2_ui_extension_data;
        }
        g_lv2_ui_inited = true;
    }
    if (index >= BLOOD_PLUGIN_PROFILE_COUNT || index >= BLOOD_SHIM_MAX_SUITE) return nullptr;
    return &g_lv2_ui_descs[index];
}

#endif /* _WIN32 */
