/*
 * Blood DSP — Unified Native CLAP 1.2.11 Entry Shim (M1/M2/M3)
 *
 * Supports single plugins (`Gain`, `Reverberb`, `ThreeOhThree`) AND multi-plugin
 * suites (`PathogenSuite`: `PathogenFx` 4->2 sidechain + `PathogenArp` 0->0 MIDI out)
 * in one shared binary across CLAP, VST3, and AUv2 (`clap-wrapper`).
 */

#include <clap/clap.h>
#include "blood_clap_entry.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_SHIM_MAX_EVENTS 2048u
#define BLOOD_SHIM_MAX_TRANSPORTS 64u
#define BLOOD_SHIM_SYSEX_CAP 65536u
#define BLOOD_SHIM_MAX_SUITE 4u
#define BLOOD_SHIM_MAX_IN_BUSES 4u
#define BLOOD_SHIM_MAX_OUT_BUSES 12u

/* --- C11-compatible ABI mirrors of clapwrapper/vst3.h and clapwrapper/auv2.h --- */
static const char kClapFactoryInfoVst3Id[] = "clap.plugin-factory-info-as-vst3/0";
static const char kClapFactoryInfoAuv2Id[] = "clap.plugin-factory-info-as-auv2.draft0";
static const char kClapPluginAuv2ParamOrderingId[] = "clap.plugin-auv2-param-ordering/0";

typedef uint8_t blood_vst3_cid16_t[16];

typedef struct blood_clap_plugin_info_as_vst3 {
    const char *vendor;
    const blood_vst3_cid16_t *componentId;
    const char *features;
} blood_clap_plugin_info_as_vst3_t;

typedef struct blood_clap_plugin_factory_as_vst3 {
    const char *vendor;
    const char *vendor_url;
    const char *email_contact;
    const blood_clap_plugin_info_as_vst3_t *(CLAP_ABI *get_vst3_info)(
        const struct blood_clap_plugin_factory_as_vst3 *factory,
        uint32_t index);
} blood_clap_plugin_factory_as_vst3_t;

typedef struct blood_clap_plugin_info_as_auv2 {
    char au_type[5];
    char au_subt[5];
} blood_clap_plugin_info_as_auv2_t;

typedef struct blood_clap_plugin_factory_as_auv2 {
    const char *manufacturer_code;
    const char *manufacturer_name;
    bool (CLAP_ABI *get_auv2_info)(
        const struct blood_clap_plugin_factory_as_auv2 *factory,
        uint32_t index,
        blood_clap_plugin_info_as_auv2_t *info);
} blood_clap_plugin_factory_as_auv2_t;

typedef struct blood_clap_plugin_auv2_param_ordering {
    bool (CLAP_ABI *get_param_order)(const clap_plugin_t *plugin, size_t *order, size_t param_count);
} blood_clap_plugin_auv2_param_ordering_t;

/* Runtime-initialized descriptors for 1..BLOOD_PLUGIN_PROFILE_COUNT plugins */
static clap_plugin_descriptor_t g_descs[BLOOD_SHIM_MAX_SUITE];
static blood_clap_plugin_info_as_vst3_t g_vst3_infos[BLOOD_SHIM_MAX_SUITE];
static pthread_mutex_t g_init_mutex = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_init_count = 0;
static bool g_descs_ready = false;

static void ensure_descriptors(void) {
    if (g_descs_ready) return;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT && i < BLOOD_SHIM_MAX_SUITE; ++i) {
        const BloodPluginProfile *pr = &kBloodPlugins[i];
        g_descs[i].clap_version = (clap_version_t)CLAP_VERSION_INIT;
        g_descs[i].id           = pr->id;
        g_descs[i].name         = pr->name;
        g_descs[i].vendor       = "Helge Sverre";
        g_descs[i].url          = "https://github.com/HelgeSverre/blood-dsp";
        g_descs[i].manual_url   = "https://github.com/HelgeSverre/blood-dsp";
        g_descs[i].support_url  = "https://github.com/HelgeSverre/blood-dsp";
        g_descs[i].version      = "0.1.0";
        g_descs[i].description  = pr->desc;
        g_descs[i].features     = pr->clap_features;

        g_vst3_infos[i].vendor      = "Helge Sverre";
        g_vst3_infos[i].componentId = &pr->vst3_cid;
        g_vst3_infos[i].features    = pr->vst3_features;
    }
    g_descs_ready = true;
}

static const blood_clap_plugin_info_as_vst3_t *CLAP_ABI vst3_factory_get_info(
    const blood_clap_plugin_factory_as_vst3_t *factory,
    uint32_t index
) {
    (void)factory;
    ensure_descriptors();
    return (index < BLOOD_PLUGIN_PROFILE_COUNT) ? &g_vst3_infos[index] : NULL;
}

static const blood_clap_plugin_factory_as_vst3_t kVst3FactoryInfo = {
    .vendor        = "Helge Sverre",
    .vendor_url    = "https://github.com/HelgeSverre/blood-dsp",
    .email_contact = "https://github.com/HelgeSverre/blood-dsp",
    .get_vst3_info = vst3_factory_get_info,
};

static bool CLAP_ABI auv2_factory_get_info(
    const blood_clap_plugin_factory_as_auv2_t *factory,
    uint32_t index,
    blood_clap_plugin_info_as_auv2_t *info
) {
    (void)factory;
    if (index >= BLOOD_PLUGIN_PROFILE_COUNT || !info) return false;
    memcpy(info->au_type, kBloodPlugins[index].auv2_type, 5);
    memcpy(info->au_subt, kBloodPlugins[index].auv2_subt, 5);
    return true;
}

static const blood_clap_plugin_factory_as_auv2_t kAuv2FactoryInfo = {
    .manufacturer_code = "BlDs",
    .manufacturer_name = "Helge Sverre",
    .get_auv2_info     = auv2_factory_get_info,
};

typedef enum ShimState {
    SHIM_CREATED         = 0,
    SHIM_DEACTIVATED     = 1,
    SHIM_BEING_ACTIVATED = 2,
    SHIM_ACTIVE          = 3,
    SHIM_PROCESSING      = 4,
} ShimState;

typedef struct BloodClapPlugin {
    clap_plugin_t              plugin;
    const clap_host_t         *host;
    uint32_t                   plugin_index;
    const BloodPluginProfile  *profile;
    BloodInstanceHandlesV1     handles;
    ShimState                  state;
    uint32_t                   render_mode;
    uint32_t                   cached_latency;
    uint32_t                   active_main_channels; /* 2 by default; 1 when Mono config selected */
    atomic_int                 fault_latched;
    int32_t                    last_trap_code;
    char                       last_trap_msg[256];
    BloodEventV1               in_events_buf[BLOOD_SHIM_MAX_EVENTS];
    BloodEventV1               out_events_buf[BLOOD_SHIM_MAX_EVENTS];
    uint8_t                    out_sysex_arena[BLOOD_SHIM_SYSEX_CAP];
    BloodTransportV1           event_transports[BLOOD_SHIM_MAX_TRANSPORTS];
} BloodClapPlugin;

static bool CLAP_ABI ext_auv2_get_param_order(
    const clap_plugin_t *pl,
    size_t *order,
    size_t param_count
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !order || param_count != p->profile->param_count) return false;
    for (size_t i = 0; i < param_count; ++i) order[i] = i;
    return true;
}

static const blood_clap_plugin_auv2_param_ordering_t kExtAuv2ParamOrdering = {
    .get_param_order = ext_auv2_get_param_order,
};

/* --- CLAP stream trampolines --- */
static int64_t clap_istream_read_cb(void *ctx, uint8_t *buf, uint64_t cap) {
    const clap_istream_t *s = (const clap_istream_t *)ctx;
    return s->read(s, buf, cap);
}

static int64_t clap_ostream_write_cb(void *ctx, const uint8_t *buf, uint64_t len) {
    const clap_ostream_t *s = (const clap_ostream_t *)ctx;
    return s->write(s, buf, len);
}

/* --- Transport & Event Conversion Helpers --- */
static void convert_clap_transport(const clap_event_transport_t *src, BloodTransportV1 *dst) {
    memset(dst, 0, sizeof(*dst));
    if (!src) return;
    dst->flags = src->flags;
    dst->song_pos_beats = (double)src->song_pos_beats / (double)CLAP_BEATTIME_FACTOR;
    dst->song_pos_seconds = (double)src->song_pos_seconds / (double)CLAP_SECTIME_FACTOR;
    dst->tempo_bpm = src->tempo;
    dst->tempo_inc_per_sample = src->tempo_inc;
    dst->bar_start_beats = (double)src->bar_start / (double)CLAP_BEATTIME_FACTOR;
    dst->bar_number = src->bar_number;
    dst->loop_start_beats = (double)src->loop_start_beats / (double)CLAP_BEATTIME_FACTOR;
    dst->loop_end_beats = (double)src->loop_end_beats / (double)CLAP_BEATTIME_FACTOR;
    dst->tsig_num = src->tsig_num;
    dst->tsig_denom = src->tsig_denom;
}

static bool convert_one_clap_event(
    const clap_event_header_t *hdr,
    uint32_t sample_base,
    BloodEventV1 *ev,
    BloodTransportV1 *transports,
    uint32_t *transport_count
) {
    if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) return false;
    memset(ev, 0, sizeof(*ev));
    ev->sample_offset = (hdr->time >= sample_base) ? (hdr->time - sample_base) : 0u;
    ev->flags = hdr->flags;
    ev->note_id = -1;
    ev->port_index = -1;
    ev->channel = -1;
    ev->key = -1;

    switch (hdr->type) {
        case CLAP_EVENT_PARAM_VALUE: {
            const clap_event_param_value_t *pv = (const clap_event_param_value_t *)hdr;
            ev->kind = BLOOD_EVT_PARAM_VALUE;
            ev->target_id = pv->param_id;
            ev->note_id = pv->note_id;
            ev->port_index = pv->port_index;
            ev->channel = pv->channel;
            ev->key = pv->key;
            ev->value = pv->value;
            return true;
        }
        case CLAP_EVENT_PARAM_MOD: {
            const clap_event_param_mod_t *m = (const clap_event_param_mod_t *)hdr;
            ev->kind = BLOOD_EVT_PARAM_MOD;
            ev->target_id = m->param_id;
            ev->note_id = m->note_id;
            ev->port_index = m->port_index;
            ev->channel = m->channel;
            ev->key = m->key;
            ev->value = m->amount;
            return true;
        }
        case CLAP_EVENT_NOTE_ON: {
            const clap_event_note_t *n = (const clap_event_note_t *)hdr;
            ev->kind = BLOOD_EVT_NOTE_ON;
            ev->note_id = n->note_id;
            ev->port_index = n->port_index;
            ev->channel = n->channel;
            ev->key = n->key;
            ev->value = n->velocity;
            return true;
        }
        case CLAP_EVENT_NOTE_OFF: {
            const clap_event_note_t *n = (const clap_event_note_t *)hdr;
            ev->kind = BLOOD_EVT_NOTE_OFF;
            ev->note_id = n->note_id;
            ev->port_index = n->port_index;
            ev->channel = n->channel;
            ev->key = n->key;
            ev->value = n->velocity;
            return true;
        }
        case CLAP_EVENT_NOTE_CHOKE: {
            const clap_event_note_t *n = (const clap_event_note_t *)hdr;
            ev->kind = BLOOD_EVT_NOTE_CHOKE;
            ev->note_id = n->note_id;
            ev->port_index = n->port_index;
            ev->channel = n->channel;
            ev->key = n->key;
            return true;
        }
        case CLAP_EVENT_MIDI: {
            const clap_event_midi_t *m = (const clap_event_midi_t *)hdr;
            ev->kind = BLOOD_EVT_MIDI1;
            ev->port_index = (int16_t)m->port_index;
            ev->midi_bytes[0] = m->data[0];
            ev->midi_bytes[1] = m->data[1];
            ev->midi_bytes[2] = m->data[2];
            return true;
        }
        case CLAP_EVENT_MIDI_SYSEX: {
            const clap_event_midi_sysex_t *sx = (const clap_event_midi_sysex_t *)hdr;
            ev->kind = BLOOD_EVT_MIDI_SYSEX;
            ev->port_index = (int16_t)sx->port_index;
            ev->sysex_size = sx->size;
            ev->sysex_ptr = sx->buffer;
            return true;
        }
        case CLAP_EVENT_MIDI2: {
            const clap_event_midi2_t *m2 = (const clap_event_midi2_t *)hdr;
            ev->kind = BLOOD_EVT_MIDI2_UMP;
            ev->port_index = (int16_t)m2->port_index;
            ev->ump_word_count = 4u;
            ev->ump_words[0] = m2->data[0];
            ev->ump_words[1] = m2->data[1];
            ev->ump_words[2] = m2->data[2];
            ev->ump_words[3] = m2->data[3];
            return true;
        }
        case CLAP_EVENT_TRANSPORT: {
            if (!transports || !transport_count || *transport_count >= BLOOD_SHIM_MAX_TRANSPORTS) {
                return false;
            }
            const clap_event_transport_t *tr = (const clap_event_transport_t *)hdr;
            uint32_t tidx = *transport_count;
            convert_clap_transport(tr, &transports[tidx]);
            *transport_count = tidx + 1u;
            ev->kind = BLOOD_EVT_TRANSPORT;
            ev->target_id = tidx;
            return true;
        }
        default:
            return false;
    }
}

static void emit_clap_out_events(
    const clap_output_events_t *out,
    const BloodEventV1 *events,
    uint32_t count,
    uint32_t slice_start
) {
    if (!out || !out->try_push || !events || count == 0u) return;
    for (uint32_t i = 0u; i < count; ++i) {
        const BloodEventV1 *e = &events[i];
        uint32_t t = slice_start + e->sample_offset;
        if (e->kind == BLOOD_EVT_NOTE_ON || e->kind == BLOOD_EVT_NOTE_OFF) {
            clap_event_note_t ne;
            memset(&ne, 0, sizeof(ne));
            ne.header.size     = sizeof(ne);
            ne.header.time     = t;
            ne.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ne.header.type     = (e->kind == BLOOD_EVT_NOTE_ON) ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
            ne.header.flags    = e->flags;
            ne.note_id         = e->note_id;
            ne.port_index      = (e->port_index >= 0) ? e->port_index : 0;
            ne.channel         = (e->channel >= 0) ? e->channel : 0;
            ne.key             = (e->key >= 0) ? e->key : 60;
            ne.velocity        = e->value;
            out->try_push(out, &ne.header);
        } else if (e->kind == BLOOD_EVT_MIDI1) {
            clap_event_midi_t me;
            memset(&me, 0, sizeof(me));
            me.header.size     = sizeof(me);
            me.header.time     = t;
            me.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            me.header.type     = CLAP_EVENT_MIDI;
            me.header.flags    = e->flags;
            me.port_index      = (e->port_index >= 0) ? (uint16_t)e->port_index : 0u;
            me.data[0]         = e->midi_bytes[0];
            me.data[1]         = e->midi_bytes[1];
            me.data[2]         = e->midi_bytes[2];
            out->try_push(out, &me.header);
        } else if (e->kind == BLOOD_EVT_MIDI_SYSEX && e->sysex_ptr && e->sysex_size > 0u) {
            clap_event_midi_sysex_t sx;
            memset(&sx, 0, sizeof(sx));
            sx.header.size     = sizeof(sx);
            sx.header.time     = t;
            sx.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            sx.header.type     = CLAP_EVENT_MIDI_SYSEX;
            sx.header.flags    = e->flags;
            sx.port_index      = (e->port_index >= 0) ? (uint16_t)e->port_index : 0u;
            sx.buffer          = e->sysex_ptr;
            sx.size            = e->sysex_size;
            out->try_push(out, &sx.header);
        }
    }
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

/* --- clap.audio-ports (0->0, 0->2, 0->12 multi-out, 1->1/2->2 flexible, 4->2 sidechain) --- */
static uint32_t CLAP_ABI ext_audio_ports_count(const clap_plugin_t *pl, bool is_input) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return is_input ? p->profile->audio_in_buses : p->profile->audio_out_buses;
}

static bool CLAP_ABI ext_audio_ports_get(
    const clap_plugin_t *pl,
    uint32_t index,
    bool is_input,
    clap_audio_port_info_t *info
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!info) return false;
    uint32_t cnt = is_input ? p->profile->audio_in_buses : p->profile->audio_out_buses;
    if (index >= cnt) return false;
    memset(info, 0, sizeof(*info));
    uint32_t main_ch = (p->profile->supports_mono && p->active_main_channels == 1u) ? 1u : 2u;
    const char *main_type = (main_ch == 1u) ? CLAP_PORT_MONO : CLAP_PORT_STEREO;
    if (is_input) {
        if (index == 0u) {
            info->id = 0u;
            snprintf(info->name, sizeof(info->name), "Main Input");
            info->flags = CLAP_AUDIO_PORT_IS_MAIN;
            info->channel_count = main_ch;
            info->port_type = main_type;
            info->in_place_pair = (p->profile->audio_out_buses > 0u) ? 1u : CLAP_INVALID_ID;
        } else {
            info->id = 100u + index;
            snprintf(info->name, sizeof(info->name), "Sidechain Input");
            info->flags = 0u; /* Aux sidechain bus (!CLAP_AUDIO_PORT_IS_MAIN) */
            info->channel_count = 2u;
            info->port_type = CLAP_PORT_STEREO;
            info->in_place_pair = CLAP_INVALID_ID;
        }
    } else {
        if (index == 0u) {
            info->id = 1u;
            snprintf(info->name, sizeof(info->name), "Main Output");
            info->flags = CLAP_AUDIO_PORT_IS_MAIN;
            info->channel_count = main_ch;
            info->port_type = main_type;
            info->in_place_pair = (p->profile->audio_in_buses > 0u) ? 0u : CLAP_INVALID_ID;
        } else {
            info->id = 10u + index;
            const char *aname = (p->profile->aux_out_names && p->profile->aux_out_names[index - 1u])
                                    ? p->profile->aux_out_names[index - 1u]
                                    : "Aux Output";
            snprintf(info->name, sizeof(info->name), "%s", aname);
            info->flags = 0u; /* Aux mono individual output bus */
            info->channel_count = 1u;
            info->port_type = CLAP_PORT_MONO;
            info->in_place_pair = CLAP_INVALID_ID;
        }
    }
    return true;
}

static const clap_plugin_audio_ports_t kExtAudioPorts = {
    .count = ext_audio_ports_count,
    .get   = ext_audio_ports_get,
};

/* --- clap.audio-ports-config (2->2 Stereo + 1->1 Mono for flexible mono/stereo plugins) --- */
static uint32_t CLAP_ABI ext_audio_ports_config_count(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return p->profile->supports_mono ? 2u : 0u;
}

static bool CLAP_ABI ext_audio_ports_config_get(
    const clap_plugin_t *pl,
    uint32_t index,
    clap_audio_ports_config_t *config
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!config || !p->profile->supports_mono || index >= 2u) return false;
    memset(config, 0, sizeof(*config));
    uint32_t ch = (index == 0u) ? 2u : 1u;
    config->id = index;
    snprintf(config->name, sizeof(config->name), "%s", (ch == 2u) ? "Stereo" : "Mono");
    config->input_port_count = p->profile->audio_in_buses;
    config->output_port_count = p->profile->audio_out_buses;
    config->has_main_input = (p->profile->audio_in_buses > 0u);
    config->main_input_channel_count = config->has_main_input ? ch : 0u;
    config->main_input_port_type = config->has_main_input ? ((ch == 2u) ? CLAP_PORT_STEREO : CLAP_PORT_MONO) : NULL;
    config->has_main_output = (p->profile->audio_out_buses > 0u);
    config->main_output_channel_count = config->has_main_output ? ch : 0u;
    config->main_output_port_type = config->has_main_output ? ((ch == 2u) ? CLAP_PORT_STEREO : CLAP_PORT_MONO) : NULL;
    return true;
}

static bool CLAP_ABI ext_audio_ports_config_select(const clap_plugin_t *pl, clap_id config_id) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p->profile->supports_mono) return false;
    if (p->state == SHIM_ACTIVE || p->state == SHIM_PROCESSING) return false;
    if (config_id == 0u) {
        p->active_main_channels = 2u;
        return true;
    }
    if (config_id == 1u) {
        p->active_main_channels = 1u;
        return true;
    }
    return false;
}

static const clap_plugin_audio_ports_config_t kExtAudioPortsConfig = {
    .count  = ext_audio_ports_config_count,
    .get    = ext_audio_ports_config_get,
    .select = ext_audio_ports_config_select,
};

/* --- clap.note-ports --- */
static uint32_t CLAP_ABI ext_note_ports_count(const clap_plugin_t *pl, bool is_input) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return is_input ? (p->profile->has_note_in ? 1u : 0u) : (p->profile->has_note_out ? 1u : 0u);
}

static bool CLAP_ABI ext_note_ports_get(
    const clap_plugin_t *pl,
    uint32_t index,
    bool is_input,
    clap_note_port_info_t *info
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    bool has = is_input ? p->profile->has_note_in : p->profile->has_note_out;
    if (!has || index != 0u || !info) return false;
    memset(info, 0, sizeof(*info));
    info->id = 0u;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI2;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    snprintf(info->name, sizeof(info->name), "%s", is_input ? "MIDI / Note Input" : "MIDI / Note Output");
    return true;
}

static const clap_plugin_note_ports_t kExtNotePorts = {
    .count = ext_note_ports_count,
    .get   = ext_note_ports_get,
};

/* --- clap.params --- */
static uint32_t CLAP_ABI ext_params_count(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return p->profile->param_count;
}

static bool CLAP_ABI ext_params_get_info(
    const clap_plugin_t *pl,
    uint32_t param_index,
    clap_param_info_t *info
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!info || param_index >= p->profile->param_count) return false;
    const BloodParamMeta *m = &p->profile->params[param_index];
    memset(info, 0, sizeof(*info));
    info->id = m->id;
    info->flags = (m->is_automatable ? CLAP_PARAM_IS_AUTOMATABLE : 0u)
                | (m->is_stepped ? CLAP_PARAM_IS_STEPPED : 0u);
    info->cookie = (void *)(uintptr_t)(param_index + 1u);
    snprintf(info->name, sizeof(info->name), "%s", m->name);
    snprintf(info->module, sizeof(info->module), "%s", m->module);
    info->min_value = m->min_val;
    info->max_value = m->max_val;
    info->default_value = m->def_val;
    return true;
}

static bool CLAP_ABI ext_params_get_value(const clap_plugin_t *pl, clap_id param_id, double *out_value) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!out_value || param_id >= p->profile->param_count) return false;
    double val = 0.0;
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
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (param_id >= p->profile->param_count || !out_buffer || out_buffer_capacity == 0u) return false;
    int32_t rc = blood_dsp_v1_param_format(
        p->handles.shared_handle, param_id, value, (uint8_t *)out_buffer, out_buffer_capacity
    );
    return (BLOOD_RT_LAST_TRAP_CODE() == 0 && rc == BLOOD_OK);
}

static bool CLAP_ABI ext_params_text_to_value(
    const clap_plugin_t *pl,
    clap_id param_id,
    const char *param_value_text,
    double *out_value
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (param_id >= p->profile->param_count || !param_value_text || !out_value) return false;
    double v = 0.0;
    int32_t rc = blood_dsp_v1_param_parse(p->handles.shared_handle, param_id, param_value_text, &v);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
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
    uint32_t idx = 0u;
    uint8_t is_active = (p->state == SHIM_ACTIVE || p->state == SHIM_PROCESSING) ? 1u : 0u;
    while (idx < total) {
        uint32_t written = 0u;
        uint32_t tr_count = 0u;
        while (idx < total && written < BLOOD_SHIM_MAX_EVENTS) {
            const clap_event_header_t *hdr = in->get(in, idx++);
            if (convert_one_clap_event(hdr, 0u, &p->in_events_buf[written], p->event_transports, &tr_count)) {
                written++;
            }
        }
        if (written > 0u) {
            blood_dsp_v1_flush(&p->handles, is_active, p->in_events_buf, written);
        }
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

static bool CLAP_ABI ext_render_has_hard_rt(const clap_plugin_t *pl) { (void)pl; return false; }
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
    BloodStreamV1 bs = { (void *)stream, NULL, clap_ostream_write_cb };
    int32_t rc = blood_dsp_v1_state_save(p->handles.shared_handle, &bs, 0u);
    return (BLOOD_RT_LAST_TRAP_CODE() == 0 && rc == BLOOD_OK);
}

static bool CLAP_ABI ext_state_load(const clap_plugin_t *pl, const clap_istream_t *stream) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!stream || !stream->read) return false;
    BloodStreamV1 bs = { (void *)stream, clap_istream_read_cb, NULL };
    int32_t rc = blood_dsp_v1_state_load(&p->handles, &bs, 0u);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    if (p->host && p->host->get_extension) {
        const clap_host_params_t *hp =
            (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
        if (hp && hp->rescan) hp->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
    }
    return true;
}
static const clap_plugin_state_t kExtState = { .save = ext_state_save, .load = ext_state_load };

/* --- Core clap_plugin_t lifecycle --- */
static bool CLAP_ABI plugin_init(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    BLOOD_RT_THREAD_ENTER();
    BloodInstanceHandlesV1 handles = { 0, 0 };
    int32_t rc = blood_dsp_v1_create(p->plugin_index, &handles);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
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
    uint32_t main_ch = (p->profile->supports_mono && p->active_main_channels == 1u) ? 1u : 2u;
    uint32_t in_ch = (p->profile->audio_in_buses > 0u)
                         ? (main_ch + (p->profile->audio_in_buses - 1u) * 2u)
                         : 0u;
    uint32_t out_ch = (p->profile->audio_out_buses > 0u)
                          ? (main_ch + (p->profile->audio_out_buses - 1u))
                          : 0u;
    BloodChannelPairConfigV1 layout = { in_ch, out_ch };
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

static int32_t invoke_blood_slice(
    BloodClapPlugin *p,
    const clap_process_t *proc,
    uint32_t slice_start,
    uint32_t slice_frames,
    const BloodTransportV1 *block_tr,
    uint32_t ev_count,
    uint32_t tr_count
) {
    BloodInF32ChanV1 in_chs[BLOOD_SHIM_MAX_IN_BUSES][2];
    BloodOutF32ChanV1 out_chs[BLOOD_SHIM_MAX_OUT_BUSES][2];
    BloodAudioBusPtrsV1 in_buses[BLOOD_SHIM_MAX_IN_BUSES];
    BloodAudioBusPtrsV1 out_buses[BLOOD_SHIM_MAX_OUT_BUSES];
    memset(in_chs, 0, sizeof(in_chs));
    memset(out_chs, 0, sizeof(out_chs));
    memset(in_buses, 0, sizeof(in_buses));
    memset(out_buses, 0, sizeof(out_buses));

    uint32_t in_bus_n = 0u;
    if (proc->audio_inputs_count > 0u && proc->audio_inputs) {
        in_bus_n = (proc->audio_inputs_count > BLOOD_SHIM_MAX_IN_BUSES)
                       ? BLOOD_SHIM_MAX_IN_BUSES
                       : proc->audio_inputs_count;
        for (uint32_t b = 0u; b < in_bus_n; ++b) {
            if (proc->audio_inputs[b].data32) {
                uint32_t ic = proc->audio_inputs[b].channel_count;
                if (ic > 0u && proc->audio_inputs[b].data32[0]) in_chs[b][0].ptr = proc->audio_inputs[b].data32[0] + slice_start;
                if (ic > 1u && proc->audio_inputs[b].data32[1]) in_chs[b][1].ptr = proc->audio_inputs[b].data32[1] + slice_start;
                in_buses[b].in_f32 = in_chs[b];
                in_buses[b].channel_count = ic;
                in_buses[b].sample_bits = 32u;
                in_buses[b].constant_mask = proc->audio_inputs[b].constant_mask;
            }
        }
    }

    uint32_t out_bus_n = 0u;
    if (proc->audio_outputs_count > 0u && proc->audio_outputs) {
        out_bus_n = (proc->audio_outputs_count > BLOOD_SHIM_MAX_OUT_BUSES)
                        ? BLOOD_SHIM_MAX_OUT_BUSES
                        : proc->audio_outputs_count;
        for (uint32_t b = 0u; b < out_bus_n; ++b) {
            if (proc->audio_outputs[b].data32) {
                uint32_t oc = proc->audio_outputs[b].channel_count;
                if (oc > 0u && proc->audio_outputs[b].data32[0]) out_chs[b][0].ptr = proc->audio_outputs[b].data32[0] + slice_start;
                if (oc > 1u && proc->audio_outputs[b].data32[1]) out_chs[b][1].ptr = proc->audio_outputs[b].data32[1] + slice_start;
                out_buses[b].out_f32 = out_chs[b];
                out_buses[b].channel_count = oc;
                out_buses[b].sample_bits = 32u;
                out_buses[b].constant_mask = proc->audio_outputs[b].constant_mask;
            }
        }
    }

    uint32_t out_ev_count = 0u;
    uint32_t out_sysex_used = 0u;
    uint32_t out_dropped = 0u;

    BloodProcessV1 bp = {
        .steady_time           = proc->steady_time >= 0 ? (proc->steady_time + (int64_t)slice_start) : -1,
        .frames_count          = slice_frames,
        .process_flags         = (p->render_mode == BLOOD_RENDER_OFFLINE) ? BLOOD_PROCESS_OFFLINE : 0u,
        .transport             = (slice_start == 0u) ? block_tr : NULL,
        .event_transports      = tr_count > 0u ? p->event_transports : NULL,
        .event_transport_count = tr_count,
        .audio_input_count     = in_bus_n,
        .audio_output_count    = out_bus_n,
        .audio_inputs          = in_bus_n > 0u ? in_buses : NULL,
        .audio_outputs         = out_bus_n > 0u ? out_buses : NULL,
        .in_events             = ev_count > 0u ? p->in_events_buf : NULL,
        .in_event_count        = ev_count,
        .out_event_cap         = BLOOD_SHIM_MAX_EVENTS,
        .out_events            = p->out_events_buf,
        .out_event_count       = &out_ev_count,
        .out_sysex_arena       = p->out_sysex_arena,
        .out_sysex_cap         = BLOOD_SHIM_SYSEX_CAP,
        .out_sysex_used        = &out_sysex_used,
        .out_dropped_events    = &out_dropped,
    };

    int32_t rc = blood_dsp_v1_process(p->handles.audio_handle, &bp);
    if (BLOOD_RT_LAST_TRAP_CODE() == 0 && rc >= 0 && out_ev_count > 0u) {
        emit_clap_out_events(proc->out_events, p->out_events_buf, out_ev_count, slice_start);
    }
    return rc;
}

static clap_process_status CLAP_ABI plugin_process(const clap_plugin_t *pl, const clap_process_t *proc) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (atomic_load_explicit(&p->fault_latched, memory_order_acquire) != 0) {
        zero_clap_outputs(proc);
        return CLAP_PROCESS_SLEEP;
    }

    BloodTransportV1 block_tr;
    const BloodTransportV1 *block_tr_ptr = NULL;
    if (proc->transport) {
        convert_clap_transport(proc->transport, &block_tr);
        block_tr_ptr = &block_tr;
    }

    uint32_t total_in = proc->in_events ? proc->in_events->size(proc->in_events) : 0u;
    int32_t rc = BLOOD_PROC_CONTINUE;

    BloodFtzGuard ftz = blood_ftz_enter();

    if (total_in <= BLOOD_SHIM_MAX_EVENTS) {
        uint32_t ev_count = 0u;
        uint32_t tr_count = 0u;
        for (uint32_t i = 0u; i < total_in; ++i) {
            const clap_event_header_t *hdr = proc->in_events->get(proc->in_events, i);
            if (convert_one_clap_event(hdr, 0u, &p->in_events_buf[ev_count], p->event_transports, &tr_count)) {
                ev_count++;
            }
        }
        rc = invoke_blood_slice(p, proc, 0u, proc->frames_count, block_tr_ptr, ev_count, tr_count);
    } else {
        uint32_t ev_idx = 0u;
        uint32_t slice_start = 0u;
        while (ev_idx < total_in) {
            uint32_t ev_count = 0u;
            uint32_t tr_count = 0u;
            while (ev_idx < total_in && ev_count < BLOOD_SHIM_MAX_EVENTS) {
                const clap_event_header_t *hdr = proc->in_events->get(proc->in_events, ev_idx++);
                if (convert_one_clap_event(hdr, slice_start, &p->in_events_buf[ev_count], p->event_transports, &tr_count)) {
                    ev_count++;
                }
            }
            uint32_t slice_end = proc->frames_count;
            if (ev_idx < total_in) {
                const clap_event_header_t *next_hdr = proc->in_events->get(proc->in_events, ev_idx);
                if (next_hdr && next_hdr->time < slice_end) slice_end = next_hdr->time;
                if (slice_end < slice_start) slice_end = slice_start;
            }
            rc = invoke_blood_slice(p, proc, slice_start, slice_end - slice_start, block_tr_ptr, ev_count, tr_count);
            slice_start = slice_end;
            if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) break;
        }
        if (BLOOD_RT_LAST_TRAP_CODE() == 0 && rc >= 0 && slice_start < proc->frames_count) {
            rc = invoke_blood_slice(p, proc, slice_start, proc->frames_count - slice_start, NULL, 0u, 0u);
        }
    }

    blood_ftz_leave(ftz);

    int32_t trap_code = BLOOD_RT_LAST_TRAP_CODE();
    if (trap_code != 0 || rc == BLOOD_TRAP_OR_FAULT) {
        p->last_trap_code = trap_code;
        const char *msg = BLOOD_RT_LAST_TRAP_MSG();
        if (msg) snprintf(p->last_trap_msg, sizeof(p->last_trap_msg), "%s", msg);
        atomic_store_explicit(&p->fault_latched, 1, memory_order_release);
        blood_dsp_v1_unstrand_after_trap(p->handles.audio_handle);
        zero_clap_outputs(proc);
        if (p->host && p->host->request_callback) p->host->request_callback(p->host);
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
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!id) return NULL;
    if (strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0)         return &kExtAudioPorts;
    if (strcmp(id, CLAP_EXT_AUDIO_PORTS_CONFIG) == 0) {
        return p->profile->supports_mono ? &kExtAudioPortsConfig : NULL;
    }
    if (strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) {
        return (p->profile->has_note_in || p->profile->has_note_out) ? &kExtNotePorts : NULL;
    }
    if (strcmp(id, CLAP_EXT_PARAMS) == 0)              return &kExtParams;
    if (strcmp(id, CLAP_EXT_LATENCY) == 0)             return &kExtLatency;
    if (strcmp(id, CLAP_EXT_TAIL) == 0)                return &kExtTail;
    if (strcmp(id, CLAP_EXT_RENDER) == 0)              return &kExtRender;
    if (strcmp(id, CLAP_EXT_STATE) == 0)               return &kExtState;
    if (strcmp(id, kClapPluginAuv2ParamOrderingId) == 0) return &kExtAuv2ParamOrdering;
    return NULL;
}

static void CLAP_ABI plugin_on_main_thread(const clap_plugin_t *pl) { (void)pl; }

/* --- Factory --- */
static uint32_t CLAP_ABI factory_get_plugin_count(const clap_plugin_factory_t *f) {
    (void)f;
    return BLOOD_PLUGIN_PROFILE_COUNT;
}

static const clap_plugin_descriptor_t *CLAP_ABI factory_get_plugin_descriptor(
    const clap_plugin_factory_t *f,
    uint32_t index
) {
    (void)f;
    ensure_descriptors();
    return (index < BLOOD_PLUGIN_PROFILE_COUNT) ? &g_descs[index] : NULL;
}

static const clap_plugin_t *CLAP_ABI factory_create_plugin(
    const clap_plugin_factory_t *f,
    const clap_host_t *host,
    const char *plugin_id
) {
    (void)f;
    if (!host || !plugin_id || !clap_version_is_compatible(host->clap_version)) return NULL;
    ensure_descriptors();
    uint32_t found = BLOOD_PLUGIN_PROFILE_COUNT;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (strcmp(plugin_id, kBloodPlugins[i].id) == 0) {
            found = i;
            break;
        }
    }
    if (found >= BLOOD_PLUGIN_PROFILE_COUNT) return NULL;

    BloodClapPlugin *p = (BloodClapPlugin *)calloc(1, sizeof(BloodClapPlugin));
    if (!p) return NULL;
    p->host = host;
    p->plugin_index = found;
    p->profile = &kBloodPlugins[found];
    p->active_main_channels = 2u;
    p->state = SHIM_CREATED;
    p->plugin.desc             = &g_descs[found];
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

bool CLAP_ABI blood_clap_entry_init(const char *plugin_path) {
    (void)plugin_path;
    pthread_mutex_lock(&g_init_mutex);
    ensure_descriptors();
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

void CLAP_ABI blood_clap_entry_deinit(void) {
    pthread_mutex_lock(&g_init_mutex);
    if (g_init_count > 0 && --g_init_count == 0) {
        blood_dsp_v1_module_deinit();
    }
    pthread_mutex_unlock(&g_init_mutex);
}

const void *CLAP_ABI blood_clap_entry_get_factory(const char *factory_id) {
    if (!factory_id) return NULL;
    ensure_descriptors();
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0) return &kFactory;
    if (strcmp(factory_id, kClapFactoryInfoVst3Id) == 0) return &kVst3FactoryInfo;
    if (strcmp(factory_id, kClapFactoryInfoAuv2Id) == 0) return &kAuv2FactoryInfo;
    return NULL;
}

#ifndef BLOOD_CLAP_NO_EXPORT_ENTRY
CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = blood_clap_entry_init,
    .deinit       = blood_clap_entry_deinit,
    .get_factory  = blood_clap_entry_get_factory,
};
#endif
