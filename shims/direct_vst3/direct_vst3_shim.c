/*
 * Blood DSP — Phase-2 Direct Pure-C11 VST3 3.8.1+ Adapter (`GetPluginFactory`)
 *
 * Single-component COM implementation (`IComponent` + `IAudioProcessor` +
 * `IEditController` + MIDI 2.0 `IMidiMapping2`) compiled directly over
 * `blood_dsp_v1_*` with ZERO C++ and ZERO `clap-wrapper`.
 */

#include "blood_vst3_c_abi.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Standard Steinberg VST3 Interface IIDs (little-endian COM layout on Win, big-endian byte layout on POSIX) */
static const blood_tuid kFUnknownIID = {
    0x00,0x00,0x00,0x00, 0x00,0x00,0x00,0x00, 0xC0,0x00,0x00,0x00, 0x00,0x00,0x00,0x46
};
static const blood_tuid kIPluginFactoryIID = {
    0x7A,0x4D,0x81,0x1C, 0x52,0x11,0x4A,0x1F, 0xAE,0xD9,0xD2,0xEE, 0x0B,0x43,0xBF,0x9F
};
static const blood_tuid kIPluginFactory2IID = {
    0x00,0x07,0xB6,0x50, 0xF2,0x4B,0x4C,0x0B, 0xA4,0x64,0xED,0xB9, 0xF0,0x0B,0x2A,0xBB
};
static const blood_tuid kIComponentIID = {
    0xE8,0x31,0xFF,0x31, 0xF2,0xD5,0x43,0x01, 0x92,0x8E,0xBB,0xEE, 0x25,0x69,0x78,0x02
};
static const blood_tuid kIAudioProcessorIID = {
    0x42,0x04,0x3F,0x99, 0xB7,0xDA,0x45,0x3C, 0xA5,0x69,0xE7,0x9D, 0x9A,0xAE,0xC3,0x3D
};
static const blood_tuid kIEditControllerIID = {
    0xDC,0xD7,0xBB,0xE3, 0x77,0x42,0x44,0x8D, 0xA8,0x74,0xAA,0xCC, 0x97,0x9C,0x75,0x9E
};
static const blood_tuid kIMidiMapping2IID = {
    0x06,0x68,0x9D,0xA4, 0xC6,0x10,0x44,0x76, 0x9D,0xEA,0x82,0x8C, 0x17,0xAC,0x1B,0xF2
};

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

/* --- Direct VST3 Component/Processor/Controller/MidiMapping2 Instance --- */
typedef struct BloodDirectVst3 {
    const void               *comp_vtbl;
    const void               *proc_vtbl;
    const void               *ctrl_vtbl;
    const BloodIMidiMapping2Vtbl *midi2_vtbl;
    uint32_t                  ref_count;
    uint32_t                  plugin_index;
    const BloodPluginProfile *profile;
    BloodInstanceHandlesV1    handles;
    double                    sample_rate;
    uint32_t                  max_block;
    bool                      active;
} BloodDirectVst3;

static BloodDirectVst3 *from_proc(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, proc_vtbl)); }
static BloodDirectVst3 *from_ctrl(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, ctrl_vtbl)); }
static BloodDirectVst3 *from_midi2(void *p) { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, midi2_vtbl)); }

static uint32_t BLOOD_VST3_API inst_add_ref(BloodDirectVst3 *d) {
    return ++d->ref_count;
}

static uint32_t BLOOD_VST3_API inst_release(BloodDirectVst3 *d) {
    if (d->ref_count > 1u) return --d->ref_count;
    if (d->active) {
        blood_dsp_v1_deactivate(&d->handles);
        d->active = false;
    }
    if (d->handles.shared_handle != 0 || d->handles.audio_handle != 0) {
        blood_dsp_v1_destroy(&d->handles);
    }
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

/* IComponent vtable */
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
    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(d->plugin_index, &d->handles) != BLOOD_OK) return BLOOD_K_INTERNAL_ERR;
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
static blood_tresult BLOOD_VST3_API comp_state_stub(void *s, void *st) { (void)s; (void)st; return BLOOD_K_OK; }

static const BloodIComponentVtbl kCompVtbl = {
    { comp_qi, comp_ar, comp_rl },
    comp_init, comp_term, comp_get_ctrl_cid, comp_set_io_mode,
    comp_get_bus_count, comp_get_bus_info, comp_get_routing,
    comp_activate_bus, comp_set_active, comp_state_stub, comp_state_stub
};

/* IAudioProcessor vtable */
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
static blood_tresult BLOOD_VST3_API proc_set_arr(void *s, uint64_t *i, int32_t ni, uint64_t *o, int32_t no) {
    (void)s; (void)i; (void)ni; (void)o; (void)no; return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_get_arr(void *s, int32_t dir, int32_t idx, uint64_t *arr) {
    BloodDirectVst3 *d = from_proc(s);
    if (!arr || idx < 0) return BLOOD_K_INVALID_ARG;
    const BloodAudioBusMeta *buses = (dir == 0) ? d->profile->in_buses : d->profile->out_buses;
    uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
    if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
    *arr = (buses[idx].channel_count == 1u) ? 0x04ull : 0x03ull; /* Mono / Stereo speaker arrangement */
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
    if (!st) blood_dsp_v1_reset(d->handles.audio_handle);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API proc_process(void *s, BloodProcessData *data) {
    BloodDirectVst3 *d = from_proc(s);
    if (!data || data->numSamples <= 0) return BLOOD_K_OK;

    BloodInF32ChanV1 in_chs[4][8];
    BloodOutF32ChanV1 out_chs[4][8];
    BloodAudioBusPtrsV1 in_buses[4];
    BloodAudioBusPtrsV1 out_buses[4];
    memset(in_chs, 0, sizeof(in_chs));
    memset(out_chs, 0, sizeof(out_chs));
    memset(in_buses, 0, sizeof(in_buses));
    memset(out_buses, 0, sizeof(out_buses));

    uint32_t nib = (data->numInputs > 4) ? 4u : (uint32_t)data->numInputs;
    for (uint32_t b = 0u; b < nib && data->inputs; ++b) {
        uint32_t nc = (data->inputs[b].numChannels > 8) ? 8u : (uint32_t)data->inputs[b].numChannels;
        for (uint32_t c = 0u; c < nc; ++c) in_chs[b][c].ptr = data->inputs[b].channelBuffers32[c];
        in_buses[b].in_f32 = in_chs[b];
        in_buses[b].channel_count = nc;
        in_buses[b].sample_bits = 32u;
    }
    uint32_t nob = (data->numOutputs > 4) ? 4u : (uint32_t)data->numOutputs;
    for (uint32_t b = 0u; b < nob && data->outputs; ++b) {
        uint32_t nc = (data->outputs[b].numChannels > 8) ? 8u : (uint32_t)data->outputs[b].numChannels;
        for (uint32_t c = 0u; c < nc; ++c) out_chs[b][c].ptr = data->outputs[b].channelBuffers32[c];
        out_buses[b].out_f32 = out_chs[b];
        out_buses[b].channel_count = nc;
        out_buses[b].sample_bits = 32u;
    }

    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;
    BloodProcessV1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.steady_time = -1;
    bp.frames_count = (uint32_t)data->numSamples;
    bp.audio_input_count = nib;
    bp.audio_output_count = nob;
    bp.audio_inputs = nib ? in_buses : NULL;
    bp.audio_outputs = nob ? out_buses : NULL;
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

/* IEditController vtable */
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
} BloodIEditControllerVtbl;

static const BloodParamMeta *vst3_find_param(const BloodPluginProfile *pr, uint32_t id) {
    if (id < pr->param_count && pr->params[id].id == id) return &pr->params[id];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == id) return &pr->params[i];
    }
    return NULL;
}

static blood_tresult BLOOD_VST3_API ctrl_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_ctrl(s), iid, o); }
static uint32_t      BLOOD_VST3_API ctrl_ar(void *s) { return inst_add_ref(from_ctrl(s)); }
static uint32_t      BLOOD_VST3_API ctrl_rl(void *s) { return inst_release(from_ctrl(s)); }
static blood_tresult BLOOD_VST3_API ctrl_noop(void *s, void *a) { (void)s; (void)a; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API ctrl_term(void *s) { (void)s; return BLOOD_K_OK; }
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
    info->defaultNormalizedValue = (span > 1e-12) ? ((m->def_val - m->min_val) / span) : 0.0;
    info->flags = 1; /* kCanAutomate */
    return BLOOD_K_OK;
}
static double BLOOD_VST3_API ctrl_n2p(void *s, uint32_t id, double norm) {
    const BloodParamMeta *m = vst3_find_param(from_ctrl(s)->profile, id);
    if (!m) return norm;
    return m->min_val + norm * (m->max_val - m->min_val);
}
static double BLOOD_VST3_API ctrl_p2n(void *s, uint32_t id, double plain) {
    const BloodParamMeta *m = vst3_find_param(from_ctrl(s)->profile, id);
    if (!m) return plain;
    double span = m->max_val - m->min_val;
    return (span > 1e-12) ? ((plain - m->min_val) / span) : 0.0;
}
static blood_tresult BLOOD_VST3_API ctrl_v2s(void *s, uint32_t id, double norm, blood_char16 *out) {
    BloodDirectVst3 *d = from_ctrl(s);
    double plain = ctrl_n2p(s, id, norm);
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    int32_t n = blood_dsp_v1_param_format(d->handles.shared_handle, id, plain, buf, sizeof(buf) - 1u);
    if (n > 0) ascii_to_utf16(out, 128, (const char *)buf);
    else {
        char tmp[32];
        snprintf(tmp, sizeof(tmp), "%.2f", plain);
        ascii_to_utf16(out, 128, tmp);
    }
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API ctrl_s2v(void *s, uint32_t id, blood_char16 *in, double *out_norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!in || !out_norm) return BLOOD_K_INVALID_ARG;
    char asc[64];
    size_t i = 0;
    while (i + 1 < sizeof(asc) && in[i]) { asc[i] = (char)(in[i] & 0x7Fu); ++i; }
    asc[i] = '\0';
    double plain = 0.0;
    if (blood_dsp_v1_param_parse(d->handles.shared_handle, id, asc, &plain) != BLOOD_OK) {
        plain = strtod(asc, NULL);
    }
    *out_norm = ctrl_p2n(s, id, plain);
    return BLOOD_K_OK;
}
static double BLOOD_VST3_API ctrl_get_norm(void *s, uint32_t id) {
    BloodDirectVst3 *d = from_ctrl(s);
    double plain = 0.0;
    blood_dsp_v1_param_get(d->handles.shared_handle, id, &plain);
    return ctrl_p2n(s, id, plain);
}
static blood_tresult BLOOD_VST3_API ctrl_set_norm(void *s, uint32_t id, double norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    double plain = ctrl_n2p(s, id, norm);
    return (blood_dsp_v1_param_set(d->handles.shared_handle, id, plain) == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}

static const BloodIEditControllerVtbl kCtrlVtbl = {
    { ctrl_qi, ctrl_ar, ctrl_rl },
    ctrl_noop, ctrl_term, ctrl_noop, ctrl_noop, ctrl_noop,
    ctrl_pcount, ctrl_pinfo, ctrl_v2s, ctrl_s2v,
    ctrl_n2p, ctrl_p2n, ctrl_get_norm, ctrl_set_norm
};

/* MIDI 2.0 `IMidiMapping2` vtable (maps 32-bit Registered/Assignable Controllers directly to Blood ParamIDs) */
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
    info->flags = 16; /* kUnicode */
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
