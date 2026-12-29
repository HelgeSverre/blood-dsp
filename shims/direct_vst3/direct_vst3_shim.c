/*
 * Blood DSP — Phase-2 Direct Pure-C11 VST3 3.8.1+ Adapter (`GetPluginFactory`)
 *
 * Complete single-component COM implementation (`IComponent` + `IAudioProcessor` +
 * `IEditController` + `IPlugView` + `IBStream` + `IParameterChanges` + `IEventList` +
 * MIDI 2.0 `IMidiMapping2`) compiled directly over `blood_dsp_v1_*` with ZERO C++
 * and ZERO `clap-wrapper`.
 */

#include "blood_vst3_c_abi.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
#include "blood_clap_gui_macos.h"
#include <pthread.h>
#endif

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define BLOOD_UID(a, b, c, d) { \
    (uint8_t)((a) & 0xFFu), (uint8_t)(((a) >> 8) & 0xFFu), (uint8_t)(((a) >> 16) & 0xFFu), (uint8_t)(((a) >> 24) & 0xFFu), \
    (uint8_t)(((b) >> 16) & 0xFFu), (uint8_t)(((b) >> 24) & 0xFFu), (uint8_t)((b) & 0xFFu), (uint8_t)(((b) >> 8) & 0xFFu), \
    (uint8_t)(((c) >> 24) & 0xFFu), (uint8_t)(((c) >> 16) & 0xFFu), (uint8_t)(((c) >> 8) & 0xFFu), (uint8_t)((c) & 0xFFu), \
    (uint8_t)(((d) >> 24) & 0xFFu), (uint8_t)(((d) >> 16) & 0xFFu), (uint8_t)(((d) >> 8) & 0xFFu), (uint8_t)((d) & 0xFFu) \
}
#else
#define BLOOD_UID(a, b, c, d) { \
    (uint8_t)(((a) >> 24) & 0xFFu), (uint8_t)(((a) >> 16) & 0xFFu), (uint8_t)(((a) >> 8) & 0xFFu), (uint8_t)((a) & 0xFFu), \
    (uint8_t)(((b) >> 24) & 0xFFu), (uint8_t)(((b) >> 16) & 0xFFu), (uint8_t)(((b) >> 8) & 0xFFu), (uint8_t)((b) & 0xFFu), \
    (uint8_t)(((c) >> 24) & 0xFFu), (uint8_t)(((c) >> 16) & 0xFFu), (uint8_t)(((c) >> 8) & 0xFFu), (uint8_t)((c) & 0xFFu), \
    (uint8_t)(((d) >> 24) & 0xFFu), (uint8_t)(((d) >> 16) & 0xFFu), (uint8_t)(((d) >> 8) & 0xFFu), (uint8_t)((d) & 0xFFu) \
}
#endif

static const blood_tuid kFUnknownIID       = BLOOD_UID(0x00000000u, 0x00000000u, 0xC0000000u, 0x00000046u);
static const blood_tuid kIPluginFactoryIID = BLOOD_UID(0x7A4D811Cu, 0x52114A1Fu, 0xAED9D2EEu, 0x0B43BF9Fu);
static const blood_tuid kIPluginFactory2IID= BLOOD_UID(0x0007B650u, 0xF24B4C0Bu, 0xA464EDB9u, 0xF00B2ABBu);
static const blood_tuid kIComponentIID     = BLOOD_UID(0xE831FF31u, 0xF2D54301u, 0x928EBBEEu, 0x25697802u);
static const blood_tuid kIAudioProcessorIID= BLOOD_UID(0x42043F99u, 0xB7DA453Cu, 0xA569E79Du, 0x9AAEC33Du);
static const blood_tuid kIEditControllerIID= BLOOD_UID(0xDCD7BBE3u, 0x7742448Du, 0xA874AACCu, 0x979C759Eu);
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
static const blood_tuid kIPlugViewIID      = BLOOD_UID(0x5BC32507u, 0xD06049EAu, 0xA6151B52u, 0x2B755B29u);
#endif
static const blood_tuid kIMidiMapping2IID  = BLOOD_UID(0x06689DA4u, 0xC6104476u, 0x9DEA828Cu, 0x17AC1BF2u);

static bool tuid_eq(const blood_tuid a, const blood_tuid b) {
    return memcmp(a, b, 16) == 0;
}

static void ascii_to_utf16(blood_char16 *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] && i + 1 < cap) {
            dst[i] = (blood_char16)(unsigned char)src[i];
            ++i;
        }
    }
    dst[i] = 0u;
}

static const BloodParamMeta *vst3_find_param(const BloodPluginProfile *pr, uint32_t id) {
    if (id < pr->param_count && pr->params[id].id == id) return &pr->params[id];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == id) return &pr->params[i];
    }
    return NULL;
}

typedef struct BloodDirectVst3 {
    const void                   *comp_vtbl;
    const void                   *proc_vtbl;
    const void                   *ctrl_vtbl;
    const BloodIMidiMapping2Vtbl *midi2_vtbl;
    uint32_t                      ref_count;
    uint32_t                      plugin_index;
    const BloodPluginProfile     *profile;
    BloodInstanceHandlesV1        handles;
    double                        sample_rate;
    uint32_t                      max_block;
    bool                          initialized;
    bool                          active;
    void                         *comp_handler;
    BloodEventV1                  in_events[512];
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
    pthread_mutex_t               shared_mutex;
#endif
} BloodDirectVst3;

static BloodDirectVst3 *from_proc(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, proc_vtbl)); }
static BloodDirectVst3 *from_ctrl(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, ctrl_vtbl)); }
static BloodDirectVst3 *from_midi2(void *p) { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, midi2_vtbl)); }

static uint32_t BLOOD_VST3_API inst_add_ref(BloodDirectVst3 *d) { return ++d->ref_count; }

static uint32_t BLOOD_VST3_API inst_release(BloodDirectVst3 *d) {
    if (d->ref_count > 1u) return --d->ref_count;
    if (d->active) {
        blood_dsp_v1_deactivate(&d->handles);
        d->active = false;
    }
    if (d->handles.shared_handle != 0 || d->handles.audio_handle != 0) {
        blood_dsp_v1_destroy(&d->handles);
        d->handles.shared_handle = 0;
        d->handles.audio_handle = 0;
    }
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
    pthread_mutex_destroy(&d->shared_mutex);
#endif
    free(d);
    return 0u;
}

static blood_tresult BLOOD_VST3_API inst_qi(BloodDirectVst3 *d, const blood_tuid iid, void **obj) {
    if (!obj) return BLOOD_K_INVALID_ARG;
    if (tuid_eq(iid, kFUnknownIID) || tuid_eq(iid, kIComponentIID)) {
        *obj = &d->comp_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (tuid_eq(iid, kIAudioProcessorIID)) {
        *obj = &d->proc_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (tuid_eq(iid, kIEditControllerIID)) {
        *obj = &d->ctrl_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (tuid_eq(iid, kIMidiMapping2IID)) {
        *obj = &d->midi2_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}

/* --- IBStream <-> BloodStreamV1 bridge --- */
static int64_t vst3_ibstream_read(void *ctx, uint8_t *buf, uint64_t cap) {
    BloodIBStream *s = (BloodIBStream *)ctx;
    if (!s || !s->vtbl || !s->vtbl->read || cap == 0u) return 0;
    int32_t want = (cap > 65536u) ? 65536 : (int32_t)cap;
    int32_t got = 0;
    if (s->vtbl->read(s, buf, want, &got) != BLOOD_K_OK) return -1;
    return (int64_t)got;
}

static int64_t vst3_ibstream_write(void *ctx, const uint8_t *buf, uint64_t len) {
    BloodIBStream *s = (BloodIBStream *)ctx;
    if (!s || !s->vtbl || !s->vtbl->write || len == 0u) return 0;
    int32_t want = (len > 65536u) ? 65536 : (int32_t)len;
    int32_t wrote = 0;
    if (s->vtbl->write(s, (void *)buf, want, &wrote) != BLOOD_K_OK) return -1;
    return (int64_t)wrote;
}

/* --- Optional macOS IPlugView over `blood_clap_gui_macos.m` --- */
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
typedef struct BloodDirectPlugView {
    const BloodIPlugViewVtbl *vtbl;
    uint32_t                  ref_count;
    BloodDirectVst3          *owner;
    BloodClapGuiMac          *gui;
} BloodDirectPlugView;

static blood_tresult BLOOD_VST3_API pv_qi(void *s, const blood_tuid iid, void **obj) {
    if (!obj) return BLOOD_K_INVALID_ARG;
    if (tuid_eq(iid, kFUnknownIID) || tuid_eq(iid, kIPlugViewIID)) {
        *obj = s;
        ((BloodDirectPlugView *)s)->ref_count++;
        return BLOOD_K_OK;
    }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}
static uint32_t BLOOD_VST3_API pv_ar(void *s) { return ++((BloodDirectPlugView *)s)->ref_count; }
static uint32_t BLOOD_VST3_API pv_rl(void *s) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (v->ref_count > 1u) return --v->ref_count;
    if (v->gui) { blood_clap_gui_mac_destroy(v->gui); v->gui = NULL; }
    if (v->owner) { inst_release(v->owner); v->owner = NULL; }
    free(v);
    return 0u;
}
static blood_tresult BLOOD_VST3_API pv_supported(void *s, const char *type) {
    (void)s;
    return (type && strcmp(type, "NSView") == 0) ? BLOOD_K_OK : BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API pv_attached(void *s, void *parent, const char *type) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!parent || !type || strcmp(type, "NSView") != 0 || !v->gui) return BLOOD_K_INVALID_ARG;
    return blood_clap_gui_mac_set_parent(v->gui, parent) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}
static blood_tresult BLOOD_VST3_API pv_removed(void *s) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (v->gui) blood_clap_gui_mac_hide(v->gui);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_wheel(void *s, float d) { (void)s; (void)d; return BLOOD_K_FALSE; }
static blood_tresult BLOOD_VST3_API pv_key(void *s, blood_char16 k, int16_t kc, int16_t m) { (void)s; (void)k; (void)kc; (void)m; return BLOOD_K_FALSE; }
static blood_tresult BLOOD_VST3_API pv_get_size(void *s, BloodViewRect *r) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!r || !v->gui) return BLOOD_K_INVALID_ARG;
    uint32_t w = 0u, h = 0u;
    if (!blood_clap_gui_mac_get_size(v->gui, &w, &h)) return BLOOD_K_INTERNAL_ERR;
    r->left = 0; r->top = 0; r->right = (int32_t)w; r->bottom = (int32_t)h;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_on_size(void *s, BloodViewRect *r) { (void)s; (void)r; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API pv_focus(void *s, uint8_t st) { (void)s; (void)st; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API pv_frame(void *s, void *f) { (void)s; (void)f; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API pv_can_resize(void *s) { (void)s; return BLOOD_K_FALSE; }
static blood_tresult BLOOD_VST3_API pv_check(void *s, BloodViewRect *r) { return pv_get_size(s, r); }

static const BloodIPlugViewVtbl kPlugViewVtbl = {
    { pv_qi, pv_ar, pv_rl },
    pv_supported, pv_attached, pv_removed, pv_wheel, pv_key, pv_key,
    pv_get_size, pv_on_size, pv_focus, pv_frame, pv_can_resize, pv_check
};
#endif

/* --- IComponent vtable --- */
typedef struct BloodIComponentVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *initialize)(void *self, void *context);
    blood_tresult (BLOOD_VST3_API *terminate)(void *self);
    blood_tresult (BLOOD_VST3_API *getControllerClassId)(void *self, blood_tuid cid);
    blood_tresult (BLOOD_VST3_API *setIoMode)(void *self, int32_t mode);
    int32_t       (BLOOD_VST3_API *getBusCount)(void *self, int32_t type, int32_t dir);
    blood_tresult (BLOOD_VST3_API *getBusInfo)(void *self, int32_t type, int32_t dir, int32_t idx, BloodBusInfo *info);
    blood_tresult (BLOOD_VST3_API *getRoutingInfo)(void *self, void *inInfo, void *outInfo);
    blood_tresult (BLOOD_VST3_API *activateBus)(void *self, int32_t type, int32_t dir, int32_t idx, uint8_t state);
    blood_tresult (BLOOD_VST3_API *setActive)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *setState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *getState)(void *self, void *state);
} BloodIComponentVtbl;

static blood_tresult BLOOD_VST3_API comp_qi(void *s, const blood_tuid iid, void **o) { return inst_qi((BloodDirectVst3 *)s, iid, o); }
static uint32_t      BLOOD_VST3_API comp_ar(void *s) { return inst_add_ref((BloodDirectVst3 *)s); }
static uint32_t      BLOOD_VST3_API comp_rl(void *s) { return inst_release((BloodDirectVst3 *)s); }

static blood_tresult BLOOD_VST3_API comp_init(void *s, void *ctx) {
    (void)ctx;
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (d->initialized) return BLOOD_K_OK;
    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(d->plugin_index, &d->handles) != BLOOD_OK) return BLOOD_K_INTERNAL_ERR;
    d->initialized = true;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API comp_term(void *s) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (d->active) { blood_dsp_v1_deactivate(&d->handles); d->active = false; }
    if (d->handles.shared_handle || d->handles.audio_handle) {
        blood_dsp_v1_destroy(&d->handles);
        d->handles.shared_handle = 0;
        d->handles.audio_handle = 0;
    }
    d->initialized = false;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API comp_get_ctrl_cid(void *s, blood_tuid cid) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    memcpy(cid, d->profile->vst3_cid, 16);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API comp_set_io_mode(void *s, int32_t mode) { (void)s; (void)mode; return BLOOD_K_OK; }
static int32_t BLOOD_VST3_API comp_get_bus_count(void *s, int32_t type, int32_t dir) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (type == 0) return (dir == 0) ? (int32_t)d->profile->in_bus_count : (int32_t)d->profile->out_bus_count;
    if (type == 1) return (dir == 0) ? (d->profile->has_note_in ? 1 : 0) : (d->profile->has_note_out ? 1 : 0);
    return 0;
}
static blood_tresult BLOOD_VST3_API comp_get_bus_info(void *s, int32_t type, int32_t dir, int32_t idx, BloodBusInfo *info) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!info || idx < 0) return BLOOD_K_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    info->mediaType = type;
    info->direction = dir;
    info->flags = 1u;
    if (type == 0) {
        const BloodAudioBusMeta *buses = (dir == 0) ? d->profile->in_buses : d->profile->out_buses;
        uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
        if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
        info->channelCount = (int32_t)buses[idx].channel_count;
        info->busType = buses[idx].is_main ? 0 : 1;
        ascii_to_utf16(info->name, 128, buses[idx].name);
        return BLOOD_K_OK;
    }
    if (type == 1 && idx == 0) {
        info->channelCount = 16;
        ascii_to_utf16(info->name, 128, dir == 0 ? "Event In" : "Event Out");
        return BLOOD_K_OK;
    }
    return BLOOD_K_INVALID_ARG;
}
static blood_tresult BLOOD_VST3_API comp_get_routing(void *s, void *a, void *b) { (void)s; (void)a; (void)b; return BLOOD_K_NOT_IMPL; }
static blood_tresult BLOOD_VST3_API comp_activate_bus(void *s, int32_t t, int32_t d, int32_t i, uint8_t st) {
    (void)s; (void)t; (void)d; (void)i; (void)st; return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API comp_set_active(void *s, uint8_t state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (state && !d->active) {
        uint32_t in_ch = d->profile->in_bus_count > 0 ? d->profile->in_buses[0].channel_count : 0u;
        uint32_t out_ch = d->profile->out_bus_count > 0 ? d->profile->out_buses[0].channel_count : 0u;
        BloodChannelPairConfigV1 layout = { in_ch, out_ch };
        double sr = d->sample_rate > 0.0 ? d->sample_rate : 48000.0;
        uint32_t mb = d->max_block > 0u ? d->max_block : 1024u;
        if (blood_dsp_v1_activate(&d->handles, sr, 1u, mb, &layout) != BLOOD_OK) return BLOOD_K_INTERNAL_ERR;
        d->active = true;
    } else if (!state && d->active) {
        blood_dsp_v1_deactivate(&d->handles);
        d->active = false;
    }
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API comp_set_state(void *s, void *state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!state || !d->handles.shared_handle) return BLOOD_K_INVALID_ARG;
    BloodStreamV1 bs = { state, vst3_ibstream_read, NULL };
    int32_t rc = blood_dsp_v1_state_load(&d->handles, &bs, 0u);
    return (rc == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API comp_get_state(void *s, void *state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!state || !d->handles.shared_handle) return BLOOD_K_INVALID_ARG;
    BloodStreamV1 bs = { state, NULL, vst3_ibstream_write };
    int32_t rc = blood_dsp_v1_state_save(d->handles.shared_handle, &bs, 0u);
    return (rc == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}

static const BloodIComponentVtbl kCompVtbl = {
    { comp_qi, comp_ar, comp_rl },
    comp_init, comp_term, comp_get_ctrl_cid, comp_set_io_mode,
    comp_get_bus_count, comp_get_bus_info, comp_get_routing,
    comp_activate_bus, comp_set_active, comp_set_state, comp_get_state
};

/* --- IAudioProcessor vtable --- */
typedef struct BloodIAudioProcessorVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *setBusArrangements)(void *self, uint64_t *in, int32_t ni, uint64_t *out, int32_t no);
    blood_tresult (BLOOD_VST3_API *getBusArrangement)(void *self, int32_t dir, int32_t idx, uint64_t *arr);
    blood_tresult (BLOOD_VST3_API *canProcessSampleSize)(void *self, int32_t sz);
    uint32_t      (BLOOD_VST3_API *getLatencySamples)(void *self);
    blood_tresult (BLOOD_VST3_API *setupProcessing)(void *self, BloodProcessSetup *setup);
    blood_tresult (BLOOD_VST3_API *setProcessing)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *process)(void *self, BloodProcessData *data);
    uint32_t      (BLOOD_VST3_API *getTailSamples)(void *self);
} BloodIAudioProcessorVtbl;

static blood_tresult BLOOD_VST3_API proc_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_proc(s), iid, o); }
static uint32_t      BLOOD_VST3_API proc_ar(void *s) { return inst_add_ref(from_proc(s)); }
static uint32_t      BLOOD_VST3_API proc_rl(void *s) { return inst_release(from_proc(s)); }
static blood_tresult BLOOD_VST3_API proc_set_arr(void *s, uint64_t *in, int32_t ni, uint64_t *out, int32_t no) {
    BloodDirectVst3 *d = from_proc(s);
    (void)in; (void)out;
    if (ni != (int32_t)d->profile->in_bus_count || no != (int32_t)d->profile->out_bus_count) return BLOOD_K_FALSE;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_get_arr(void *s, int32_t dir, int32_t idx, uint64_t *arr) {
    BloodDirectVst3 *d = from_proc(s);
    if (!arr || idx < 0) return BLOOD_K_INVALID_ARG;
    const BloodAudioBusMeta *buses = (dir == 0) ? d->profile->in_buses : d->profile->out_buses;
    uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
    if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
    *arr = (buses[idx].channel_count == 1u) ? 0x04ull : 0x03ull;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_can_sz(void *s, int32_t sz) { (void)s; return (sz == 0) ? BLOOD_K_OK : BLOOD_K_FALSE; }
static uint32_t      BLOOD_VST3_API proc_lat(void *s) { return blood_dsp_v1_latency_samples(from_proc(s)->handles.shared_handle); }
static uint32_t      BLOOD_VST3_API proc_tail(void *s) { return blood_dsp_v1_tail_samples(from_proc(s)->handles.shared_handle); }
static blood_tresult BLOOD_VST3_API proc_setup(void *s, BloodProcessSetup *setup) {
    BloodDirectVst3 *d = from_proc(s);
    if (!setup) return BLOOD_K_INVALID_ARG;
    d->sample_rate = setup->sampleRate;
    d->max_block   = (uint32_t)setup->maxSamplesPerBlock;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_set_proc(void *s, uint8_t st) {
    BloodDirectVst3 *d = from_proc(s);
    if (!st && d->handles.audio_handle) blood_dsp_v1_reset(d->handles.audio_handle);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_process(void *s, BloodProcessData *data) {
    BloodDirectVst3 *d = from_proc(s);
    if (!data || !d->handles.audio_handle) return BLOOD_K_OK;

    uint32_t ev_count = 0u;
    if (data->inputParameterChanges && data->inputParameterChanges->vtbl) {
        int32_t pcnt = data->inputParameterChanges->vtbl->getParameterCount(data->inputParameterChanges);
        for (int32_t i = 0; i < pcnt && ev_count < 512u; ++i) {
            BloodIParamValueQueue *q = data->inputParameterChanges->vtbl->getParameterData(data->inputParameterChanges, i);
            if (!q || !q->vtbl) continue;
            uint32_t pid = q->vtbl->getParameterId(q);
            const BloodParamMeta *pm = vst3_find_param(d->profile, pid);
            if (!pm) continue;
            int32_t pts = q->vtbl->getPointCount(q);
            for (int32_t pi = 0; pi < pts && ev_count < 512u; ++pi) {
                int32_t off = 0;
                double norm = 0.0;
                if (q->vtbl->getPoint(q, pi, &off, &norm) == BLOOD_K_OK) {
                    BloodEventV1 *ev = &d->in_events[ev_count++];
                    memset(ev, 0, sizeof(*ev));
                    ev->kind = BLOOD_EVT_PARAM_VALUE;
                    ev->sample_offset = (off > 0) ? (uint32_t)off : 0u;
                    ev->target_id = pid;
                    ev->value = pm->min_val + norm * (pm->max_val - pm->min_val);
                }
            }
        }
    }
    if (data->inputEvents && data->inputEvents->vtbl) {
        int32_t ecnt = data->inputEvents->vtbl->getEventCount(data->inputEvents);
        for (int32_t i = 0; i < ecnt && ev_count < 512u; ++i) {
            BloodVst3Event ve;
            memset(&ve, 0, sizeof(ve));
            if (data->inputEvents->vtbl->getEvent(data->inputEvents, i, &ve) != BLOOD_K_OK) continue;
            BloodEventV1 *ev = &d->in_events[ev_count];
            memset(ev, 0, sizeof(*ev));
            ev->sample_offset = (ve.sampleOffset > 0) ? (uint32_t)ve.sampleOffset : 0u;
            if (ve.type == 0u) {
                ev->kind = BLOOD_EVT_NOTE_ON;
                ev->channel = ve.noteOn.channel;
                ev->key = ve.noteOn.pitch;
                ev->note_id = ve.noteOn.noteId;
                ev->value = (double)ve.noteOn.velocity;
                ev_count++;
            } else if (ve.type == 1u) {
                ev->kind = BLOOD_EVT_NOTE_OFF;
                ev->channel = ve.noteOff.channel;
                ev->key = ve.noteOff.pitch;
                ev->note_id = ve.noteOff.noteId;
                ev->value = (double)ve.noteOff.velocity;
                ev_count++;
            } else if (ve.type == 2u && ve.data.type == 0u && ve.data.bytes && ve.data.size > 0u) {
                ev->kind = BLOOD_EVT_MIDI_SYSEX;
                ev->sysex_ptr = ve.data.bytes;
                ev->sysex_size = ve.data.size;
                ev_count++;
            }
        }
    }

    if (data->numSamples <= 0 && ev_count == 0u) return BLOOD_K_OK;

    BloodInF32ChanV1 in_chs[4][8];
    BloodOutF32ChanV1 out_chs[4][8];
    BloodAudioBusPtrsV1 in_buses[4];
    BloodAudioBusPtrsV1 out_buses[4];
    memset(in_chs, 0, sizeof(in_chs));
    memset(out_chs, 0, sizeof(out_chs));
    memset(in_buses, 0, sizeof(in_buses));
    memset(out_buses, 0, sizeof(out_buses));

    uint32_t nib = (data->numInputs > 4) ? 4u : (uint32_t)(data->numInputs > 0 ? data->numInputs : 0);
    for (uint32_t b = 0u; b < nib && data->inputs; ++b) {
        uint32_t nc = (data->inputs[b].numChannels > 8) ? 8u : (uint32_t)(data->inputs[b].numChannels > 0 ? data->inputs[b].numChannels : 0);
        for (uint32_t c = 0u; c < nc && data->inputs[b].channelBuffers32; ++c) {
            in_chs[b][c].ptr = data->inputs[b].channelBuffers32[c];
        }
        in_buses[b].in_f32 = in_chs[b];
        in_buses[b].channel_count = nc;
        in_buses[b].sample_bits = 32u;
    }
    uint32_t nob = (data->numOutputs > 4) ? 4u : (uint32_t)(data->numOutputs > 0 ? data->numOutputs : 0);
    for (uint32_t b = 0u; b < nob && data->outputs; ++b) {
        uint32_t nc = (data->outputs[b].numChannels > 8) ? 8u : (uint32_t)(data->outputs[b].numChannels > 0 ? data->outputs[b].numChannels : 0);
        for (uint32_t c = 0u; c < nc && data->outputs[b].channelBuffers32; ++c) {
            out_chs[b][c].ptr = data->outputs[b].channelBuffers32[c];
        }
        out_buses[b].out_f32 = out_chs[b];
        out_buses[b].channel_count = nc;
        out_buses[b].sample_bits = 32u;
    }

    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;
    BloodProcessV1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.steady_time = -1;
    bp.frames_count = (data->numSamples > 0) ? (uint32_t)data->numSamples : 0u;
    bp.audio_input_count = nib;
    bp.audio_output_count = nob;
    bp.audio_inputs = nib ? in_buses : NULL;
    bp.audio_outputs = nob ? out_buses : NULL;
    bp.in_events = ev_count > 0u ? d->in_events : NULL;
    bp.in_event_count = ev_count;
    bp.out_event_count = &out_ev;
    bp.out_sysex_used = &out_sx;
    bp.out_dropped_events = &out_drop;

    BloodFtzGuard ftz = blood_ftz_enter();
    int32_t rc = blood_dsp_v1_process(d->handles.audio_handle, &bp);
    blood_ftz_leave(ftz);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) {
        blood_dsp_v1_unstrand_after_trap(d->handles.audio_handle);
        return BLOOD_K_INTERNAL_ERR;
    }
    return BLOOD_K_OK;
}

static const BloodIAudioProcessorVtbl kProcVtbl = {
    { proc_qi, proc_ar, proc_rl },
    proc_set_arr, proc_get_arr, proc_can_sz, proc_lat,
    proc_setup, proc_set_proc, proc_process, proc_tail
};

/* --- IEditController vtable (complete 16-slot VST3 3.8.1 layout) --- */
typedef struct BloodIEditControllerVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *initialize)(void *self, void *context);
    blood_tresult (BLOOD_VST3_API *terminate)(void *self);
    blood_tresult (BLOOD_VST3_API *setComponentState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *setState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *getState)(void *self, void *state);
    int32_t       (BLOOD_VST3_API *getParameterCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getParameterInfo)(void *self, int32_t idx, BloodParameterInfo *info);
    blood_tresult (BLOOD_VST3_API *getParamStringByValue)(void *self, uint32_t id, double norm, blood_char16 *str128);
    blood_tresult (BLOOD_VST3_API *getParamValueByString)(void *self, uint32_t id, blood_char16 *str, double *norm);
    double        (BLOOD_VST3_API *normalizedParamToPlain)(void *self, uint32_t id, double norm);
    double        (BLOOD_VST3_API *plainParamToNormalized)(void *self, uint32_t id, double plain);
    double        (BLOOD_VST3_API *getParamNormalized)(void *self, uint32_t id);
    blood_tresult (BLOOD_VST3_API *setParamNormalized)(void *self, uint32_t id, double norm);
    blood_tresult (BLOOD_VST3_API *setComponentHandler)(void *self, void *handler);
    void         *(BLOOD_VST3_API *createView)(void *self, const char *name);
} BloodIEditControllerVtbl;

static blood_tresult BLOOD_VST3_API ctrl_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_ctrl(s), iid, o); }
static uint32_t      BLOOD_VST3_API ctrl_ar(void *s) { return inst_add_ref(from_ctrl(s)); }
static uint32_t      BLOOD_VST3_API ctrl_rl(void *s) { return inst_release(from_ctrl(s)); }
static blood_tresult BLOOD_VST3_API ctrl_init(void *s, void *ctx) { return comp_init(from_ctrl(s), ctx); }
static blood_tresult BLOOD_VST3_API ctrl_term(void *s) { (void)s; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API ctrl_set_comp_state(void *s, void *st) { return comp_set_state(from_ctrl(s), st); }
static blood_tresult BLOOD_VST3_API ctrl_set_state(void *s, void *st) { (void)s; (void)st; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API ctrl_get_state(void *s, void *st) { (void)s; (void)st; return BLOOD_K_OK; }
static int32_t       BLOOD_VST3_API ctrl_pcount(void *s) { return (int32_t)from_ctrl(s)->profile->param_count; }
static blood_tresult BLOOD_VST3_API ctrl_pinfo(void *s, int32_t idx, BloodParameterInfo *info) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!info || idx < 0 || (uint32_t)idx >= d->profile->param_count) return BLOOD_K_INVALID_ARG;
    const BloodParamMeta *m = &d->profile->params[idx];
    memset(info, 0, sizeof(*info));
    info->id = m->id;
    ascii_to_utf16(info->title, 128, m->name);
    ascii_to_utf16(info->shortTitle, 128, m->symbol ? m->symbol : m->name);
    double span = m->max_val - m->min_val;
    info->stepCount = m->is_stepped ? (int32_t)llround(span) : 0;
    info->defaultNormalizedValue = (span > 1e-12) ? ((m->def_val - m->min_val) / span) : 0.0;
    info->flags = m->is_automatable ? 1 : 0;
    return BLOOD_K_OK;
}
static double BLOOD_VST3_API ctrl_n2p(void *s, uint32_t id, double norm) {
    const BloodParamMeta *m = vst3_find_param(from_ctrl(s)->profile, id);
    if (!m) return norm;
    if (norm < 0.0) norm = 0.0;
    if (norm > 1.0) norm = 1.0;
    return m->min_val + norm * (m->max_val - m->min_val);
}
static double BLOOD_VST3_API ctrl_p2n(void *s, uint32_t id, double plain) {
    const BloodParamMeta *m = vst3_find_param(from_ctrl(s)->profile, id);
    if (!m) return plain;
    double span = m->max_val - m->min_val;
    double n = (span > 1e-12) ? ((plain - m->min_val) / span) : 0.0;
    if (n < 0.0) n = 0.0;
    if (n > 1.0) n = 1.0;
    return n;
}
static blood_tresult BLOOD_VST3_API ctrl_v2s(void *s, uint32_t id, double norm, blood_char16 *out) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!out || !vst3_find_param(d->profile, id)) return BLOOD_K_INVALID_ARG;
    double plain = ctrl_n2p(s, id, norm);
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    if (d->handles.shared_handle && blood_dsp_v1_param_format(d->handles.shared_handle, id, plain, buf, sizeof(buf) - 1u) == BLOOD_OK) {
        ascii_to_utf16(out, 128, (const char *)buf);
    } else {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%.2f", plain);
        ascii_to_utf16(out, 128, tmp);
    }
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API ctrl_s2v(void *s, uint32_t id, blood_char16 *in, double *out_norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!in || !out_norm || !vst3_find_param(d->profile, id)) return BLOOD_K_INVALID_ARG;
    char asc[64];
    size_t i = 0;
    while (i + 1 < sizeof(asc) && in[i]) { asc[i] = (char)(in[i] & 0x7Fu); ++i; }
    asc[i] = '\0';
    double plain = 0.0;
    if (!d->handles.shared_handle || blood_dsp_v1_param_parse(d->handles.shared_handle, id, asc, &plain) != BLOOD_OK) {
        char *endp = NULL;
        plain = strtod(asc, &endp);
        if (endp == asc) return BLOOD_K_FALSE;
    }
    *out_norm = ctrl_p2n(s, id, plain);
    return BLOOD_K_OK;
}
static double BLOOD_VST3_API ctrl_get_norm(void *s, uint32_t id) {
    BloodDirectVst3 *d = from_ctrl(s);
    double plain = 0.0;
    if (d->handles.shared_handle) blood_dsp_v1_param_get(d->handles.shared_handle, id, &plain);
    return ctrl_p2n(s, id, plain);
}
static blood_tresult BLOOD_VST3_API ctrl_set_norm(void *s, uint32_t id, double norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!vst3_find_param(d->profile, id)) return BLOOD_K_INVALID_ARG;
    double plain = ctrl_n2p(s, id, norm);
    if (!d->handles.shared_handle) return BLOOD_K_OK;
    return (blood_dsp_v1_param_set(d->handles.shared_handle, id, plain) == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}
static blood_tresult BLOOD_VST3_API ctrl_set_handler(void *s, void *handler) {
    from_ctrl(s)->comp_handler = handler;
    return BLOOD_K_OK;
}
static void *BLOOD_VST3_API ctrl_create_view(void *s, const char *name) {
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
    BloodDirectVst3 *d = from_ctrl(s);
    if (!name || strcmp(name, "editor") != 0 || !d->handles.shared_handle) return NULL;
    BloodClapGuiMac *gui = blood_clap_gui_mac_create(d->handles.shared_handle, &d->shared_mutex, d->profile->name, NULL, NULL);
    if (!gui) return NULL;
    BloodDirectPlugView *v = (BloodDirectPlugView *)calloc(1, sizeof(BloodDirectPlugView));
    if (!v) { blood_clap_gui_mac_destroy(gui); return NULL; }
    v->vtbl = &kPlugViewVtbl;
    v->ref_count = 1u;
    v->owner = d;
    inst_add_ref(d);
    v->gui = gui;
    return v;
#else
    (void)s; (void)name;
    return NULL;
#endif
}

static const BloodIEditControllerVtbl kCtrlVtbl = {
    { ctrl_qi, ctrl_ar, ctrl_rl },
    ctrl_init, ctrl_term, ctrl_set_comp_state, ctrl_set_state, ctrl_get_state,
    ctrl_pcount, ctrl_pinfo, ctrl_v2s, ctrl_s2v,
    ctrl_n2p, ctrl_p2n, ctrl_get_norm, ctrl_set_norm,
    ctrl_set_handler, ctrl_create_view
};

/* --- MIDI 2.0 `IMidiMapping2` vtable --- */
static blood_tresult BLOOD_VST3_API m2_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_midi2(s), iid, o); }
static uint32_t      BLOOD_VST3_API m2_ar(void *s) { return inst_add_ref(from_midi2(s)); }
static uint32_t      BLOOD_VST3_API m2_rl(void *s) { return inst_release(from_midi2(s)); }
static blood_tresult BLOOD_VST3_API m2_num_assign(void *s, int32_t dir) {
    BloodDirectVst3 *d = from_midi2(s);
    return (dir == 0) ? (blood_tresult)d->profile->param_count : 0;
}
static blood_tresult BLOOD_VST3_API m2_get_assign(
    void *s, int32_t busIndex, int16_t channel, uint16_t cc, uint8_t isRegistered, uint32_t *outParamId
) {
    (void)busIndex; (void)channel; (void)isRegistered;
    BloodDirectVst3 *d = from_midi2(s);
    if (!outParamId || cc >= d->profile->param_count) return BLOOD_K_FALSE;
    *outParamId = d->profile->params[cc].id;
    return BLOOD_K_OK;
}

static const BloodIMidiMapping2Vtbl kMidi2Vtbl = {
    { m2_qi, m2_ar, m2_rl },
    m2_num_assign,
    m2_get_assign
};

/* --- Singleton IPluginFactory2 --- */
typedef struct BloodDirectVst3Factory {
    const BloodIPluginFactoryVtbl *vtbl;
    uint32_t                       ref_count;
} BloodDirectVst3Factory;

static blood_tresult BLOOD_VST3_API fac_qi(void *s, const blood_tuid iid, void **obj) {
    if (!obj) return BLOOD_K_INVALID_ARG;
    if (tuid_eq(iid, kFUnknownIID) || tuid_eq(iid, kIPluginFactoryIID) || tuid_eq(iid, kIPluginFactory2IID)) {
        *obj = s;
        ((BloodDirectVst3Factory *)s)->ref_count++;
        return BLOOD_K_OK;
    }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}
static uint32_t BLOOD_VST3_API fac_ar(void *s) { return ++((BloodDirectVst3Factory *)s)->ref_count; }
static uint32_t BLOOD_VST3_API fac_rl(void *s) {
    BloodDirectVst3Factory *f = (BloodDirectVst3Factory *)s;
    return (f->ref_count > 1u) ? --f->ref_count : 1u;
}
static blood_tresult BLOOD_VST3_API fac_info(void *s, BloodPFactoryInfo *info) {
    (void)s;
    if (!info) return BLOOD_K_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    snprintf(info->vendor, sizeof(info->vendor), "%s", kBloodPlugins[0].vendor ? kBloodPlugins[0].vendor : "Blood DSP");
    snprintf(info->url, sizeof(info->url), "%s", kBloodPlugins[0].url ? kBloodPlugins[0].url : "");
    info->flags = 16;
    return BLOOD_K_OK;
}
static int32_t BLOOD_VST3_API fac_count(void *s) { (void)s; return (int32_t)BLOOD_PLUGIN_PROFILE_COUNT; }
static blood_tresult BLOOD_VST3_API fac_cinfo(void *s, int32_t idx, BloodPClassInfo *info) {
    (void)s;
    if (!info || idx < 0 || (uint32_t)idx >= BLOOD_PLUGIN_PROFILE_COUNT) return BLOOD_K_INVALID_ARG;
    const BloodPluginProfile *pr = &kBloodPlugins[idx];
    memset(info, 0, sizeof(*info));
    memcpy(info->cid, pr->vst3_cid, 16);
    info->cardinality = 0x7FFFFFFF;
    snprintf(info->category, sizeof(info->category), "Audio Module Class");
    snprintf(info->name, sizeof(info->name), "%s", pr->name);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API fac_cinfo2(void *s, int32_t idx, BloodPClassInfo2 *info) {
    (void)s;
    if (!info || idx < 0 || (uint32_t)idx >= BLOOD_PLUGIN_PROFILE_COUNT) return BLOOD_K_INVALID_ARG;
    const BloodPluginProfile *pr = &kBloodPlugins[idx];
    memset(info, 0, sizeof(*info));
    memcpy(info->cid, pr->vst3_cid, 16);
    info->cardinality = 0x7FFFFFFF;
    snprintf(info->category, sizeof(info->category), "Audio Module Class");
    snprintf(info->name, sizeof(info->name), "%s", pr->name);
    snprintf(info->subCategories, sizeof(info->subCategories), "%s", pr->vst3_features ? pr->vst3_features : "Fx");
    snprintf(info->vendor, sizeof(info->vendor), "%s", pr->vendor ? pr->vendor : "Blood DSP");
    snprintf(info->version, sizeof(info->version), "%s", pr->version ? pr->version : "0.1.0");
    snprintf(info->sdkVersion, sizeof(info->sdkVersion), "VST 3.8.1");
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API fac_create(void *s, const char *cid, const char *iid, void **obj) {
    (void)s;
    if (!cid || !iid || !obj) return BLOOD_K_INVALID_ARG;
    uint32_t found = BLOOD_PLUGIN_PROFILE_COUNT;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (memcmp(cid, kBloodPlugins[i].vst3_cid, 16) == 0) { found = i; break; }
    }
    if (found >= BLOOD_PLUGIN_PROFILE_COUNT) return BLOOD_K_INVALID_ARG;
    BloodDirectVst3 *d = (BloodDirectVst3 *)calloc(1, sizeof(BloodDirectVst3));
    if (!d) return BLOOD_K_INTERNAL_ERR;
    d->comp_vtbl    = &kCompVtbl;
    d->proc_vtbl    = &kProcVtbl;
    d->ctrl_vtbl    = &kCtrlVtbl;
    d->midi2_vtbl   = &kMidi2Vtbl;
    d->ref_count    = 1u;
    d->plugin_index = found;
    d->profile      = &kBloodPlugins[found];
#if defined(__APPLE__) && defined(BLOOD_DIRECT_VST3_HAS_GUI)
    pthread_mutex_init(&d->shared_mutex, NULL);
#endif
    blood_tresult r = inst_qi(d, (const uint8_t *)iid, obj);
    inst_release(d);
    return r;
}

static const BloodIPluginFactoryVtbl kFactoryVtbl = {
    { fac_qi, fac_ar, fac_rl },
    fac_info, fac_count, fac_cinfo, fac_create, fac_cinfo2
};
static BloodDirectVst3Factory g_factory = { &kFactoryVtbl, 1u };

BLOOD_VST3_EXPORT void *BLOOD_VST3_API GetPluginFactory(void) {
    blood_dsp_v1_module_init();
    g_factory.ref_count++;
    return &g_factory;
}

#if defined(__APPLE__)
BLOOD_VST3_EXPORT bool bundleEntry(void *bundleRef) { (void)bundleRef; return blood_dsp_v1_module_init() == BLOOD_OK; }
BLOOD_VST3_EXPORT bool bundleExit(void)             { blood_dsp_v1_module_deinit(); return true; }
#endif
