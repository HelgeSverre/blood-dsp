/*
 * Blood DSP — Native CLAP 1.2.11 C Entry Shim (M0)
 *
 * Bridges CLAP's C99 `clap_entry` data symbol onto Blood's `blood_dsp_v1_*` exports:
 *   - Post-success mutex-guarded ref-counted init/deinit (CLAP 1.2.0+ compliant)
 *   - Explicit lifecycle state machine (guards clap.latency::changed to BEING_ACTIVATED)
 *   - External ARM64 FPCR.FZ / x86_64 MXCSR denormal guard outside Blood process()
 *   - Immediate same-thread trap check + zero-alloc unstrand_after_trap + fault latch
 *   - Ordered fixed-capacity event batching (zero RT heap allocation)
 *   - "BDSP" framed state I/O via @indirect BloodStreamV1 + CLAP_PARAM_RESCAN_VALUES
 */

#include <clap/clap.h>
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_SHIM_MAX_EVENTS 2048u

static pthread_mutex_t g_init_mutex = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_init_count = 0;

static const char *const kGainFeatures[] = {
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_UTILITY,
    CLAP_PLUGIN_FEATURE_STEREO,
    NULL
};

static const clap_plugin_descriptor_t kGainDesc = {
    .clap_version = CLAP_VERSION_INIT,
    .id           = "com.helgesverre.blood-dsp.gain",
    .name         = "Blood DSP Gain",
    .vendor       = "Helge Sverre",
    .url          = "https://github.com/HelgeSverre/blood-dsp",
    .manual_url   = "https://github.com/HelgeSverre/blood-dsp",
    .support_url  = "https://github.com/HelgeSverre/blood-dsp",
    .version      = "0.1.0",
    .description  = "M0 stereo gain reference plugin compiled with Blood 0.0.26",
    .features     = kGainFeatures,
};

typedef enum ShimState {
    SHIM_CREATED         = 0,
    SHIM_DEACTIVATED     = 1,
    SHIM_BEING_ACTIVATED = 2,
    SHIM_ACTIVE          = 3,
    SHIM_PROCESSING      = 4,
} ShimState;

typedef struct BloodClapPlugin {
    clap_plugin_t          plugin;
    const clap_host_t     *host;
    BloodInstanceHandlesV1 handles;
    ShimState              state;
    uint32_t               render_mode;
    uint32_t               cached_latency;
    atomic_int             fault_latched;
    int32_t                last_trap_code;
    char                   last_trap_msg[256];
    BloodEventV1           in_events_buf[BLOOD_SHIM_MAX_EVENTS];
} BloodClapPlugin;

/* --- CLAP stream trampolines for Blood @indirect HostStreamVtable --- */
static int64_t clap_istream_read_cb(void *ctx, uint8_t *buf, uint64_t cap) {
    const clap_istream_t *s = (const clap_istream_t *)ctx;
    return s->read(s, buf, cap);
}

static int64_t clap_ostream_write_cb(void *ctx, const uint8_t *buf, uint64_t len) {
    const clap_ostream_t *s = (const clap_ostream_t *)ctx;
    return s->write(s, buf, len);
}

/* --- Helpers --- */
static uint32_t convert_clap_events(
    const clap_input_events_t *in,
    uint32_t start_idx,
    uint32_t total,
    BloodEventV1 *dst,
    uint32_t cap
) {
    uint32_t written = 0;
    for (uint32_t i = start_idx; i < total && written < cap; ++i) {
        const clap_event_header_t *hdr = in->get(in, i);
        if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
        BloodEventV1 *ev = &dst[written];
        memset(ev, 0, sizeof(*ev));
        ev->sample_offset = hdr->time;
        ev->flags = hdr->flags;
        if (hdr->type == CLAP_EVENT_PARAM_VALUE) {
            const clap_event_param_value_t *p = (const clap_event_param_value_t *)hdr;
            ev->kind = BLOOD_EVT_PARAM_VALUE;
            ev->target_id = p->param_id;
            ev->note_id = p->note_id;
            ev->port_index = p->port_index;
            ev->channel = p->channel;
            ev->key = p->key;
            ev->value = p->value;
            written++;
        } else if (hdr->type == CLAP_EVENT_PARAM_MOD) {
            const clap_event_param_mod_t *m = (const clap_event_param_mod_t *)hdr;
            ev->kind = BLOOD_EVT_PARAM_MOD;
            ev->target_id = m->param_id;
            ev->note_id = m->note_id;
            ev->port_index = m->port_index;
            ev->channel = m->channel;
            ev->key = m->key;
            ev->value = m->amount;
            written++;
        } else if (hdr->type == CLAP_EVENT_MIDI) {
            const clap_event_midi_t *m = (const clap_event_midi_t *)hdr;
            ev->kind = BLOOD_EVT_MIDI1;
            ev->port_index = (int16_t)m->port_index;
            ev->midi_bytes[0] = m->data[0];
            ev->midi_bytes[1] = m->data[1];
            ev->midi_bytes[2] = m->data[2];
            written++;
        }
    }
    return written;
}

static void zero_clap_outputs(const clap_process_t *proc) {
    for (uint32_t b = 0; b < proc->audio_outputs_count; ++b) {
        const clap_audio_buffer_t *bus = &proc->audio_outputs[b];
        if (!bus->data32) continue;
        for (uint32_t c = 0; c < bus->channel_count; ++c) {
            if (bus->data32[c]) {
                memset(bus->data32[c], 0, (size_t)proc->frames_count * sizeof(float));
            }
        }
    }
}

/* --- clap.audio-ports --- */
static uint32_t CLAP_ABI ext_audio_ports_count(const clap_plugin_t *pl, bool is_input) {
    (void)pl; (void)is_input;
    return 1;
}

static bool CLAP_ABI ext_audio_ports_get(
    const clap_plugin_t *pl,
    uint32_t index,
    bool is_input,
    clap_audio_port_info_t *info
) {
    (void)pl;
    if (index != 0 || !info) return false;
    memset(info, 0, sizeof(*info));
    info->id = is_input ? 0u : 1u;
    snprintf(info->name, sizeof(info->name), "%s", is_input ? "Main Input" : "Main Output");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = is_input ? 1u : 0u;
    return true;
}

static const clap_plugin_audio_ports_t kExtAudioPorts = {
    .count = ext_audio_ports_count,
    .get   = ext_audio_ports_get,
};

/* --- clap.params --- */
static uint32_t CLAP_ABI ext_params_count(const clap_plugin_t *pl) {
    (void)pl;
    return 1;
}

static bool CLAP_ABI ext_params_get_info(
    const clap_plugin_t *pl,
    uint32_t param_index,
    clap_param_info_t *info
) {
    (void)pl;
    if (param_index != 0 || !info) return false;
    memset(info, 0, sizeof(*info));
    info->id = 0;
    info->flags = CLAP_PARAM_IS_AUTOMATABLE;
    info->cookie = (void *)(uintptr_t)1;
    snprintf(info->name, sizeof(info->name), "Gain");
    snprintf(info->module, sizeof(info->module), "Output");
    info->min_value = 0.0;
    info->max_value = 2.0;
    info->default_value = 1.0;
    return true;
}

static bool CLAP_ABI ext_params_get_value(const clap_plugin_t *pl, clap_id param_id, double *out_value) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!out_value || param_id != 0) return false;
    double val = 1.0;
    int32_t rc = blood_dsp_v1_param_get(p->handles.shared_handle, param_id, &val);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    *out_value = val;
    return true;
}

static bool CLAP_ABI ext_params_value_to_text(
    const clap_plugin_t *pl,
    clap_id param_id,
    double value,
    char *out_buffer,
    uint32_t out_buffer_capacity
) {
    (void)pl;
    if (param_id != 0 || !out_buffer || out_buffer_capacity == 0) return false;
    snprintf(out_buffer, out_buffer_capacity, "%.3f", value);
    return true;
}

static bool CLAP_ABI ext_params_text_to_value(
    const clap_plugin_t *pl,
    clap_id param_id,
    const char *param_value_text,
    double *out_value
) {
    (void)pl;
    if (param_id != 0 || !param_value_text || !out_value) return false;
    char norm[64];
    size_t n = strlen(param_value_text);
    if (n >= sizeof(norm)) n = sizeof(norm) - 1;
    for (size_t i = 0; i < n; ++i) {
        norm[i] = (param_value_text[i] == ',') ? '.' : param_value_text[i];
    }
    norm[n] = '\0';
    char *end = NULL;
    double v = strtod(norm, &end);
    if (end == norm || isnan(v) || isinf(v)) return false;
    if (v < 0.0) v = 0.0;
    if (v > 2.0) v = 2.0;
    *out_value = v;
    return true;
}

static void CLAP_ABI ext_params_flush(
    const clap_plugin_t *pl,
    const clap_input_events_t *in,
    const clap_output_events_t *out
) {
    (void)out;
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!in) return;
    uint32_t total = in->size(in);
    uint32_t off = 0;
    while (off < total) {
        uint32_t count = convert_clap_events(in, off, total, p->in_events_buf, BLOOD_SHIM_MAX_EVENTS);
        if (count == 0) break;
        uint8_t is_active = (p->state == SHIM_ACTIVE || p->state == SHIM_PROCESSING) ? 1u : 0u;
        blood_dsp_v1_flush(&p->handles, is_active, p->in_events_buf, count);
        off += count;
        if (count < BLOOD_SHIM_MAX_EVENTS) break;
    }
}

static const clap_plugin_params_t kExtParams = {
    .count         = ext_params_count,
    .get_info      = ext_params_get_info,
    .get_value     = ext_params_get_value,
    .value_to_text = ext_params_value_to_text,
    .text_to_value = ext_params_text_to_value,
    .flush         = ext_params_flush,
};

/* --- clap.latency & clap.tail & clap.render --- */
static uint32_t CLAP_ABI ext_latency_get(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return blood_dsp_v1_latency_samples(p->handles.shared_handle);
}
static const clap_plugin_latency_t kExtLatency = { .get = ext_latency_get };

static uint32_t CLAP_ABI ext_tail_get(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return blood_dsp_v1_tail_samples(p->handles.shared_handle);
}
static const clap_plugin_tail_t kExtTail = { .get = ext_tail_get };

static bool CLAP_ABI ext_render_has_hard_rt(const clap_plugin_t *pl) {
    (void)pl;
    return false;
}
static bool CLAP_ABI ext_render_set(const clap_plugin_t *pl, clap_plugin_render_mode mode) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    uint32_t blood_mode = (mode == CLAP_RENDER_OFFLINE) ? BLOOD_RENDER_OFFLINE : BLOOD_RENDER_REALTIME;
    int32_t rc = blood_dsp_v1_set_render_mode(&p->handles, blood_mode);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    p->render_mode = blood_mode;
    return true;
}
static const clap_plugin_render_t kExtRender = {
    .has_hard_realtime_requirement = ext_render_has_hard_rt,
    .set                           = ext_render_set,
};

/* --- clap.state --- */
static bool CLAP_ABI ext_state_save(const clap_plugin_t *pl, const clap_ostream_t *stream) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!stream || !stream->write) return false;
    BloodStreamV1 bs = {
        .ctx      = (void *)stream,
        .read_fn  = NULL,
        .write_fn = clap_ostream_write_cb,
    };
    int32_t rc = blood_dsp_v1_state_save(p->handles.shared_handle, &bs, 0u);
    return (BLOOD_RT_LAST_TRAP_CODE() == 0 && rc == BLOOD_OK);
}

static bool CLAP_ABI ext_state_load(const clap_plugin_t *pl, const clap_istream_t *stream) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!stream || !stream->read) return false;
    BloodStreamV1 bs = {
        .ctx      = (void *)stream,
        .read_fn  = clap_istream_read_cb,
        .write_fn = NULL,
    };
    int32_t rc = blood_dsp_v1_state_load(&p->handles, &bs, 0u);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    if (p->host && p->host->get_extension) {
        const clap_host_params_t *hp =
            (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
        if (hp && hp->rescan) {
            hp->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
        }
    }
    return true;
}
static const clap_plugin_state_t kExtState = {
    .save = ext_state_save,
    .load = ext_state_load,
};

/* --- Core clap_plugin_t lifecycle --- */
static bool CLAP_ABI plugin_init(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    BLOOD_RT_THREAD_ENTER();
    BloodInstanceHandlesV1 handles = { 0, 0 };
    int32_t rc = blood_dsp_v1_create(0u, &handles);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) {
        return false;
    }
    p->handles = handles;
    p->state = SHIM_DEACTIVATED;
    return true;
}

static void CLAP_ABI plugin_destroy(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (p->handles.shared_handle != 0 || p->handles.audio_handle != 0) {
        blood_dsp_v1_destroy(&p->handles);
        p->handles.shared_handle = 0;
        p->handles.audio_handle = 0;
    }
    free(p);
}

static bool CLAP_ABI plugin_activate(
    const clap_plugin_t *pl,
    double sample_rate,
    uint32_t min_frames_count,
    uint32_t max_frames_count
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    p->state = SHIM_BEING_ACTIVATED;
    BloodChannelPairConfigV1 layout = { 2u, 2u };
    int32_t rc = blood_dsp_v1_activate(&p->handles, sample_rate, min_frames_count, max_frames_count, &layout);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) {
        p->state = SHIM_DEACTIVATED;
        return false;
    }
    uint32_t new_lat = blood_dsp_v1_latency_samples(p->handles.shared_handle);
    if (new_lat != p->cached_latency) {
        p->cached_latency = new_lat;
        if (p->host && p->host->get_extension) {
            const clap_host_latency_t *hl =
                (const clap_host_latency_t *)p->host->get_extension(p->host, CLAP_EXT_LATENCY);
            if (hl && hl->changed) hl->changed(p->host);
        }
    }
    p->state = SHIM_ACTIVE;
    return true;
}

static void CLAP_ABI plugin_deactivate(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    blood_dsp_v1_deactivate(&p->handles);
    p->state = SHIM_DEACTIVATED;
}

static bool CLAP_ABI plugin_start_processing(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    p->state = SHIM_PROCESSING;
    return true;
}

static void CLAP_ABI plugin_stop_processing(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    p->state = SHIM_ACTIVE;
}

static void CLAP_ABI plugin_reset(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (atomic_load_explicit(&p->fault_latched, memory_order_acquire) != 0) return;
    blood_dsp_v1_reset(p->handles.audio_handle);
}

static clap_process_status CLAP_ABI plugin_process(const clap_plugin_t *pl, const clap_process_t *proc) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (atomic_load_explicit(&p->fault_latched, memory_order_acquire) != 0) {
        zero_clap_outputs(proc);
        return CLAP_PROCESS_SLEEP;
    }

    uint32_t ev_count = 0;
    if (proc->in_events) {
        uint32_t total = proc->in_events->size(proc->in_events);
        ev_count = convert_clap_events(proc->in_events, 0, total, p->in_events_buf, BLOOD_SHIM_MAX_EVENTS);
    }

    BloodInF32ChanV1 in_chs[2] = { { NULL }, { NULL } };
    BloodOutF32ChanV1 out_chs[2] = { { NULL }, { NULL } };
    BloodAudioBusPtrsV1 in_bus = { 0 };
    BloodAudioBusPtrsV1 out_bus = { 0 };

    if (proc->audio_inputs_count > 0 && proc->audio_inputs && proc->audio_inputs[0].data32) {
        uint32_t ic = proc->audio_inputs[0].channel_count;
        if (ic > 0) in_chs[0].ptr = proc->audio_inputs[0].data32[0];
        if (ic > 1) in_chs[1].ptr = proc->audio_inputs[0].data32[1];
        in_bus.in_f32 = in_chs;
        in_bus.channel_count = ic;
        in_bus.sample_bits = 32;
        in_bus.constant_mask = proc->audio_inputs[0].constant_mask;
    }
    if (proc->audio_outputs_count > 0 && proc->audio_outputs && proc->audio_outputs[0].data32) {
        uint32_t oc = proc->audio_outputs[0].channel_count;
        if (oc > 0) out_chs[0].ptr = proc->audio_outputs[0].data32[0];
        if (oc > 1) out_chs[1].ptr = proc->audio_outputs[0].data32[1];
        out_bus.out_f32 = out_chs;
        out_bus.channel_count = oc;
        out_bus.sample_bits = 32;
        out_bus.constant_mask = proc->audio_outputs[0].constant_mask;
    }

    uint32_t out_ev_count = 0;
    uint32_t out_sysex_used = 0;
    uint32_t out_dropped = 0;

    BloodProcessV1 bp = {
        .steady_time           = proc->steady_time,
        .frames_count          = proc->frames_count,
        .process_flags         = (p->render_mode == BLOOD_RENDER_OFFLINE) ? BLOOD_PROCESS_OFFLINE : 0u,
        .transport             = NULL,
        .event_transports      = NULL,
        .event_transport_count = 0,
        .audio_input_count     = proc->audio_inputs_count > 0 ? 1u : 0u,
        .audio_output_count    = proc->audio_outputs_count > 0 ? 1u : 0u,
        .audio_inputs          = proc->audio_inputs_count > 0 ? &in_bus : NULL,
        .audio_outputs         = proc->audio_outputs_count > 0 ? &out_bus : NULL,
        .in_events             = ev_count > 0 ? p->in_events_buf : NULL,
        .in_event_count        = ev_count,
        .out_event_cap         = 0,
        .out_events            = NULL,
        .out_event_count       = &out_ev_count,
        .out_sysex_arena       = NULL,
        .out_sysex_cap         = 0,
        .out_sysex_used        = &out_sysex_used,
        .out_dropped_events    = &out_dropped,
    };

    BloodFtzGuard ftz = blood_ftz_enter();
    int32_t rc = blood_dsp_v1_process(p->handles.audio_handle, &bp);
    blood_ftz_leave(ftz);

    /* Immediate same-thread trap check + zero-alloc unstrand + fault-latch silence! */
    int32_t trap_code = BLOOD_RT_LAST_TRAP_CODE();
    if (trap_code != 0 || rc == BLOOD_TRAP_OR_FAULT) {
        p->last_trap_code = trap_code;
        const char *msg = BLOOD_RT_LAST_TRAP_MSG();
        if (msg) {
            snprintf(p->last_trap_msg, sizeof(p->last_trap_msg), "%s", msg);
        }
        atomic_store_explicit(&p->fault_latched, 1, memory_order_release);
        blood_dsp_v1_unstrand_after_trap(p->handles.audio_handle);
        zero_clap_outputs(proc);
        if (p->host && p->host->request_callback) {
            p->host->request_callback(p->host);
        }
        return CLAP_PROCESS_SLEEP;
    }

    if (rc < 0) {
        zero_clap_outputs(proc);
        return CLAP_PROCESS_ERROR;
    }
    if (rc == BLOOD_PROC_SLEEP) return CLAP_PROCESS_SLEEP;
    if (rc == BLOOD_PROC_TAIL) return CLAP_PROCESS_TAIL;
    if (rc == BLOOD_PROC_CONTINUE_IF_NOT_QUIET) return CLAP_PROCESS_CONTINUE_IF_NOT_QUIET;
    return CLAP_PROCESS_CONTINUE;
}

static const void *CLAP_ABI plugin_get_extension(const clap_plugin_t *pl, const char *id) {
    (void)pl;
    if (!id) return NULL;
    if (strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) return &kExtAudioPorts;
    if (strcmp(id, CLAP_EXT_PARAMS) == 0)      return &kExtParams;
    if (strcmp(id, CLAP_EXT_LATENCY) == 0)     return &kExtLatency;
    if (strcmp(id, CLAP_EXT_TAIL) == 0)        return &kExtTail;
    if (strcmp(id, CLAP_EXT_RENDER) == 0)      return &kExtRender;
    if (strcmp(id, CLAP_EXT_STATE) == 0)       return &kExtState;
    return NULL;
}

static void CLAP_ABI plugin_on_main_thread(const clap_plugin_t *pl) {
    (void)pl;
}

/* --- Factory --- */
static uint32_t CLAP_ABI factory_get_plugin_count(const clap_plugin_factory_t *f) {
    (void)f;
    return blood_dsp_v1_plugin_count();
}

static const clap_plugin_descriptor_t *CLAP_ABI factory_get_plugin_descriptor(
    const clap_plugin_factory_t *f,
    uint32_t index
) {
    (void)f;
    return (index == 0) ? &kGainDesc : NULL;
}

static const clap_plugin_t *CLAP_ABI factory_create_plugin(
    const clap_plugin_factory_t *f,
    const clap_host_t *host,
    const char *plugin_id
) {
    (void)f;
    if (!host || !plugin_id || !clap_version_is_compatible(host->clap_version)) return NULL;
    if (strcmp(plugin_id, kGainDesc.id) != 0) return NULL;

    BloodClapPlugin *p = (BloodClapPlugin *)calloc(1, sizeof(BloodClapPlugin));
    if (!p) return NULL;
    p->host = host;
    p->state = SHIM_CREATED;
    p->plugin.desc             = &kGainDesc;
    p->plugin.plugin_data      = p;
    p->plugin.init             = plugin_init;
    p->plugin.destroy          = plugin_destroy;
    p->plugin.activate         = plugin_activate;
    p->plugin.deactivate       = plugin_deactivate;
    p->plugin.start_processing = plugin_start_processing;
    p->plugin.stop_processing  = plugin_stop_processing;
    p->plugin.reset            = plugin_reset;
    p->plugin.process          = plugin_process;
    p->plugin.get_extension    = plugin_get_extension;
    p->plugin.on_main_thread   = plugin_on_main_thread;
    return &p->plugin;
}

static const clap_plugin_factory_t kFactory = {
    .get_plugin_count      = factory_get_plugin_count,
    .get_plugin_descriptor = factory_get_plugin_descriptor,
    .create_plugin         = factory_create_plugin,
};

/* --- Entry Point (CLAP 1.2.0+ ref-counted, post-success increment only!) --- */
static bool CLAP_ABI entry_init(const char *plugin_path) {
    (void)plugin_path;
    pthread_mutex_lock(&g_init_mutex);
    if (g_init_count == 0) {
        int32_t rc = blood_dsp_v1_module_init();
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) {
            pthread_mutex_unlock(&g_init_mutex);
            return false;
        }
    }
    ++g_init_count;
    pthread_mutex_unlock(&g_init_mutex);
    return true;
}

static void CLAP_ABI entry_deinit(void) {
    pthread_mutex_lock(&g_init_mutex);
    if (g_init_count > 0 && --g_init_count == 0) {
        blood_dsp_v1_module_deinit();
    }
    pthread_mutex_unlock(&g_init_mutex);
}

static const void *CLAP_ABI entry_get_factory(const char *factory_id) {
    if (!factory_id) return NULL;
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0) return &kFactory;
    return NULL;
}

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = entry_init,
    .deinit       = entry_deinit,
    .get_factory  = entry_get_factory,
};
