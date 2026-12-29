/*
 * Blood DSP — Direct C99 LV2 1.18.10 Adapter (M1)
 *
 * Bridges LV2's C99 descriptor ABI onto Blood's `blood_dsp_v1_*` exports:
 *   - Deterministic ports 0..9:
 *       0: in_l, 1: in_r, 2: out_l, 3: out_r
 *       4: events_in  (atom:Sequence, midi:MidiEvent, rsz:minimumSize 8192)
 *       5: events_out (atom:Sequence, midi:MidiEvent, rsz:minimumSize 8192)
 *       6: latency    (ControlPort Output, lv2:latency — updated even on run(0)!)
 *       7: gain       (ControlPort Input, 0.0..2.0, default 1.0)
 *       8: enabled    (ControlPort Input, lv2:enabled, toggled, default 1.0 -> inverted to bypass!)
 *       9: freewheel  (ControlPort Input, lv2:freeWheeling, optional, default 0.0 -> OFFLINE!)
 *   - Required feature: LV2_URID__map
 *   - Optional features: LV2_OPTIONS__options (`buf-size:maxBlockLength`)
 *   - Extension data: LV2_STATE__interface (`atom:Chunk` with "BDSP" framing;
 *     explicitly NOT advertising `state:threadSafeRestore`)
 *   - Handles run(0), run(1), arbitrary oversized n_samples (chunked <= max_frames),
 *     in-place & cross-channel swapped buffers (R1 pairwise staging inside Blood),
 *     external FTZ/DAZ guard, and trap -> zero-alloc unstrand -> fault-latched silence.
 */

#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/buf-size/buf-size.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/options/options.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>

#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_LV2_URI          "https://helge.audio/plugins/blood-dsp-gain"
#define BLOOD_LV2_STATE_KEY    "https://helge.audio/plugins/blood-dsp-gain#state"
#define BLOOD_LV2_MAX_EVENTS   2048u
#define BLOOD_LV2_SYSEX_CAP    65536u
#define BLOOD_LV2_DEFAULT_MAXF 4096u

typedef enum BloodLv2Port {
    PORT_IN_L       = 0,
    PORT_IN_R       = 1,
    PORT_OUT_L      = 2,
    PORT_OUT_R      = 3,
    PORT_EVENTS_IN  = 4,
    PORT_EVENTS_OUT = 5,
    PORT_LATENCY    = 6,
    PORT_GAIN       = 7,
    PORT_ENABLED    = 8,
    PORT_FREEWHEEL  = 9,
} BloodLv2Port;

static pthread_mutex_t g_lv2_mod_mutex = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_lv2_instances = 0;

typedef struct BloodLv2StateBuf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    size_t   pos;
} BloodLv2StateBuf;

typedef struct BloodLv2Plugin {
    BloodInstanceHandlesV1 handles;
    double                 sample_rate;
    uint32_t               max_frames;
    atomic_int             fault_latched;

    /* URIDs */
    LV2_URID urid_atom_sequence;
    LV2_URID urid_atom_chunk;
    LV2_URID urid_atom_int;
    LV2_URID urid_midi_event;
    LV2_URID urid_max_block_length;
    LV2_URID urid_state_blob;

    /* Connected port pointers */
    const float             *in_l;
    const float             *in_r;
    float                   *out_l;
    float                   *out_r;
    const LV2_Atom_Sequence *events_in;
    LV2_Atom_Sequence       *events_out;
    float                   *latency_out;
    const float             *gain_in;
    const float             *enabled_in;
    const float             *freewheel_in;

    /* Control change tracking */
    bool  have_port_baseline;
    bool  state_restored_pending;
    float last_gain_port;
    float last_enabled_port;

    /* Instance-owned RT scratch (zero RT heap allocation!) */
    BloodEventV1 in_events[BLOOD_LV2_MAX_EVENTS];
    BloodEventV1 out_events[BLOOD_LV2_MAX_EVENTS];
    uint8_t      out_sysex_arena[BLOOD_LV2_SYSEX_CAP];
} BloodLv2Plugin;

static int64_t lv2_buf_write_cb(void *ctx, const uint8_t *buf, uint64_t len) {
    BloodLv2StateBuf *sb = (BloodLv2StateBuf *)ctx;
    if (len == 0) return 0;
    if (sb->len + (size_t)len > sb->cap) {
        size_t new_cap = sb->cap ? sb->cap * 2u : 256u;
        while (new_cap < sb->len + (size_t)len) new_cap *= 2u;
        uint8_t *next = (uint8_t *)realloc(sb->data, new_cap);
        if (!next) return -1;
        sb->data = next;
        sb->cap = new_cap;
    }
    memcpy(sb->data + sb->len, buf, (size_t)len);
    sb->len += (size_t)len;
    return (int64_t)len;
}

static int64_t lv2_buf_read_cb(void *ctx, uint8_t *buf, uint64_t cap) {
    BloodLv2StateBuf *sb = (BloodLv2StateBuf *)ctx;
    if (sb->pos >= sb->len) return 0;
    size_t avail = sb->len - sb->pos;
    size_t take = ((size_t)cap < avail) ? (size_t)cap : avail;
    memcpy(buf, sb->data + sb->pos, take);
    sb->pos += take;
    return (int64_t)take;
}

static LV2_Handle lv2_instantiate(
    const LV2_Descriptor *descriptor,
    double sample_rate,
    const char *bundle_path,
    const LV2_Feature *const *features
) {
    (void)descriptor;
    (void)bundle_path;
    if (!(sample_rate > 0.0) || !features) return NULL;

    LV2_URID_Map *map = NULL;
    const LV2_Options_Option *options = NULL;
    for (int i = 0; features[i]; ++i) {
        if (strcmp(features[i]->URI, LV2_URID__map) == 0) {
            map = (LV2_URID_Map *)features[i]->data;
        } else if (strcmp(features[i]->URI, LV2_OPTIONS__options) == 0) {
            options = (const LV2_Options_Option *)features[i]->data;
        }
    }
    if (!map || !map->map) return NULL;

    pthread_mutex_lock(&g_lv2_mod_mutex);
    if (g_lv2_instances == 0) {
        if (blood_dsp_v1_module_init() != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
            pthread_mutex_unlock(&g_lv2_mod_mutex);
            return NULL;
        }
    }
    ++g_lv2_instances;
    pthread_mutex_unlock(&g_lv2_mod_mutex);

    BloodLv2Plugin *p = (BloodLv2Plugin *)calloc(1, sizeof(BloodLv2Plugin));
    if (!p) goto fail_dec;

    p->sample_rate = sample_rate;
    p->max_frames = BLOOD_LV2_DEFAULT_MAXF;
    p->urid_atom_sequence    = map->map(map->handle, LV2_ATOM__Sequence);
    p->urid_atom_chunk       = map->map(map->handle, LV2_ATOM__Chunk);
    p->urid_atom_int         = map->map(map->handle, LV2_ATOM__Int);
    p->urid_midi_event       = map->map(map->handle, LV2_MIDI__MidiEvent);
    p->urid_max_block_length = map->map(map->handle, LV2_BUF_SIZE__maxBlockLength);
    p->urid_state_blob       = map->map(map->handle, BLOOD_LV2_STATE_KEY);

    if (options) {
        for (const LV2_Options_Option *opt = options; opt->key && opt->value; ++opt) {
            if (opt->key == p->urid_max_block_length && opt->type == p->urid_atom_int && opt->size == sizeof(int32_t)) {
                int32_t v = *(const int32_t *)opt->value;
                if (v > 0 && (uint32_t)v <= 65536u) {
                    p->max_frames = (uint32_t)v;
                }
            }
        }
    }

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(0u, &p->handles) != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        free(p);
        goto fail_dec;
    }

    BloodChannelPairConfigV1 layout = { 2u, 2u };
    if (blood_dsp_v1_activate(&p->handles, p->sample_rate, 1u, p->max_frames, &layout) != BLOOD_OK
        || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        blood_dsp_v1_destroy(&p->handles);
        free(p);
        goto fail_dec;
    }
    return (LV2_Handle)p;

fail_dec:
    pthread_mutex_lock(&g_lv2_mod_mutex);
    if (g_lv2_instances > 0 && --g_lv2_instances == 0) {
        blood_dsp_v1_module_deinit();
    }
    pthread_mutex_unlock(&g_lv2_mod_mutex);
    return NULL;
}

static void lv2_connect_port(LV2_Handle instance, uint32_t port, void *data_location) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;
    switch ((BloodLv2Port)port) {
        case PORT_IN_L:       p->in_l         = (const float *)data_location; break;
        case PORT_IN_R:       p->in_r         = (const float *)data_location; break;
        case PORT_OUT_L:      p->out_l        = (float *)data_location; break;
        case PORT_OUT_R:      p->out_r        = (float *)data_location; break;
        case PORT_EVENTS_IN:  p->events_in    = (const LV2_Atom_Sequence *)data_location; break;
        case PORT_EVENTS_OUT: p->events_out   = (LV2_Atom_Sequence *)data_location; break;
        case PORT_LATENCY:    p->latency_out  = (float *)data_location; break;
        case PORT_GAIN:       p->gain_in      = (const float *)data_location; break;
        case PORT_ENABLED:    p->enabled_in   = (const float *)data_location; break;
        case PORT_FREEWHEEL:  p->freewheel_in = (const float *)data_location; break;
        default: break;
    }
}

static void lv2_activate(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p || atomic_load_explicit(&p->fault_latched, memory_order_acquire) != 0) return;
    blood_dsp_v1_reset(p->handles.audio_handle);
    p->have_port_baseline = false;
}

static void lv2_deactivate(LV2_Handle instance) {
    (void)instance;
}

static void lv2_cleanup(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;
    blood_dsp_v1_destroy(&p->handles);
    free(p);
    pthread_mutex_lock(&g_lv2_mod_mutex);
    if (g_lv2_instances > 0 && --g_lv2_instances == 0) {
        blood_dsp_v1_module_deinit();
    }
    pthread_mutex_unlock(&g_lv2_mod_mutex);
}

static void zero_lv2_outputs(BloodLv2Plugin *p, uint32_t n_samples) {
    if (p->out_l && n_samples > 0u) memset(p->out_l, 0, (size_t)n_samples * sizeof(float));
    if (p->out_r && n_samples > 0u) memset(p->out_r, 0, (size_t)n_samples * sizeof(float));
}

static uint32_t pad8(uint32_t sz) {
    return (sz + 7u) & ~7u;
}

static void lv2_run(LV2_Handle instance, uint32_t sample_count) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;

    /* LV2 latency port MUST be updated even on run(0)! */
    if (p->latency_out) {
        *p->latency_out = (float)blood_dsp_v1_latency_samples(p->handles.shared_handle);
    }

    /* Capture host-supplied capacity of events_out BEFORE resetting sequence header */
    uint32_t out_seq_cap = 0u;
    if (p->events_out) {
        out_seq_cap = p->events_out->atom.size;
        p->events_out->atom.type = p->urid_atom_sequence;
        p->events_out->atom.size = sizeof(LV2_Atom_Sequence_Body);
        p->events_out->body.unit = 0u;
        p->events_out->body.pad = 0u;
    }

    if (atomic_load_explicit(&p->fault_latched, memory_order_acquire) != 0) {
        zero_lv2_outputs(p, sample_count);
        return;
    }

    /* Sync LV2 control ports (noting inverted lv2:enabled -> Blood bypass!) */
    uint32_t ev_count = 0u;
    float cur_gain = p->gain_in ? *p->gain_in : 1.0f;
    float cur_enabled = p->enabled_in ? *p->enabled_in : 1.0f;
    if (isnan(cur_gain) || isinf(cur_gain)) cur_gain = 1.0f;
    if (isnan(cur_enabled) || isinf(cur_enabled)) cur_enabled = 1.0f;

    if (!p->have_port_baseline) {
        p->last_gain_port = cur_gain;
        p->last_enabled_port = cur_enabled;
        p->have_port_baseline = true;
        if (!p->state_restored_pending) {
            BloodEventV1 *g_ev = &p->in_events[ev_count++];
            memset(g_ev, 0, sizeof(*g_ev));
            g_ev->kind = BLOOD_EVT_PARAM_VALUE;
            g_ev->target_id = 0u;
            g_ev->value = (double)cur_gain;

            BloodEventV1 *b_ev = &p->in_events[ev_count++];
            memset(b_ev, 0, sizeof(*b_ev));
            b_ev->kind = BLOOD_EVT_PARAM_VALUE;
            b_ev->target_id = 1u;
            b_ev->value = (cur_enabled < 0.5f) ? 1.0 : 0.0;
        }
        p->state_restored_pending = false;
    } else {
        if (cur_gain != p->last_gain_port && ev_count < BLOOD_LV2_MAX_EVENTS) {
            p->last_gain_port = cur_gain;
            BloodEventV1 *g_ev = &p->in_events[ev_count++];
            memset(g_ev, 0, sizeof(*g_ev));
            g_ev->kind = BLOOD_EVT_PARAM_VALUE;
            g_ev->target_id = 0u;
            g_ev->value = (double)cur_gain;
        }
        if (cur_enabled != p->last_enabled_port && ev_count < BLOOD_LV2_MAX_EVENTS) {
            p->last_enabled_port = cur_enabled;
            BloodEventV1 *b_ev = &p->in_events[ev_count++];
            memset(b_ev, 0, sizeof(*b_ev));
            b_ev->kind = BLOOD_EVT_PARAM_VALUE;
            b_ev->target_id = 1u;
            b_ev->value = (cur_enabled < 0.5f) ? 1.0 : 0.0;
        }
    }

    /* Decode incoming LV2 Atom MIDI / SysEx sequence */
    if (p->events_in && p->events_in->atom.type == p->urid_atom_sequence) {
        LV2_ATOM_SEQUENCE_FOREACH(p->events_in, ev) {
            if (ev_count >= BLOOD_LV2_MAX_EVENTS) break;
            if (ev->body.type != p->urid_midi_event) continue;
            const uint8_t *msg = (const uint8_t *)(ev + 1);
            uint32_t sz = ev->body.size;
            if (sz == 0u) continue;
            uint32_t frame = (ev->time.frames > 0) ? (uint32_t)ev->time.frames : 0u;
            if (sample_count > 0u && frame >= sample_count) frame = sample_count - 1u;

            BloodEventV1 *bev = &p->in_events[ev_count++];
            memset(bev, 0, sizeof(*bev));
            bev->sample_offset = frame;
            bev->port_index = 0;
            if (msg[0] == 0xF0u) {
                bev->kind = BLOOD_EVT_MIDI_SYSEX;
                bev->sysex_size = sz;
                bev->sysex_ptr = msg;
            } else {
                bev->kind = BLOOD_EVT_MIDI1;
                bev->midi_bytes[0] = msg[0];
                bev->midi_bytes[1] = (sz > 1u) ? msg[1] : 0u;
                bev->midi_bytes[2] = (sz > 2u) ? msg[2] : 0u;
            }
        }
    }

    uint32_t proc_flags = 0u;
    if (p->freewheel_in && *p->freewheel_in >= 0.5f) {
        proc_flags |= BLOOD_PROCESS_OFFLINE;
    }

    BloodFtzGuard ftz = blood_ftz_enter();

    uint32_t total_out_events = 0u;
    uint32_t total_sysex_used = 0u;
    uint32_t out_dropped = 0u;
    int32_t rc = BLOOD_PROC_CONTINUE;

    if (sample_count == 0u) {
        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = -1;
        bp.frames_count = 0u;
        bp.process_flags = proc_flags;
        bp.in_events = ev_count > 0u ? p->in_events : NULL;
        bp.in_event_count = ev_count;
        bp.out_event_cap = BLOOD_LV2_MAX_EVENTS;
        bp.out_events = p->out_events;
        bp.out_event_count = &total_out_events;
        bp.out_sysex_arena = p->out_sysex_arena;
        bp.out_sysex_cap = BLOOD_LV2_SYSEX_CAP;
        bp.out_sysex_used = &total_sysex_used;
        bp.out_dropped_events = &out_dropped;
        rc = blood_dsp_v1_process(p->handles.audio_handle, &bp);
    } else {
        /* Chunk if host passes sample_count > p->max_frames (zero RT alloc!) */
        uint32_t done = 0u;
        while (done < sample_count) {
            uint32_t chunk = sample_count - done;
            if (chunk > p->max_frames) chunk = p->max_frames;

            BloodInF32ChanV1 in_chs[2] = {
                { p->in_l ? (p->in_l + done) : NULL },
                { p->in_r ? (p->in_r + done) : NULL },
            };
            BloodOutF32ChanV1 out_chs[2] = {
                { p->out_l ? (p->out_l + done) : NULL },
                { p->out_r ? (p->out_r + done) : NULL },
            };
            BloodAudioBusPtrsV1 in_bus = { in_chs, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
            BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };

            uint32_t chunk_ev_out = 0u;
            uint32_t chunk_sx_used = 0u;
            BloodProcessV1 bp;
            memset(&bp, 0, sizeof(bp));
            bp.steady_time = -1;
            bp.frames_count = chunk;
            bp.process_flags = proc_flags;
            bp.audio_input_count = 1u;
            bp.audio_output_count = 1u;
            bp.audio_inputs = &in_bus;
            bp.audio_outputs = &out_bus;
            bp.in_events = (done == 0u && ev_count > 0u) ? p->in_events : NULL;
            bp.in_event_count = (done == 0u) ? ev_count : 0u;
            bp.out_event_cap = BLOOD_LV2_MAX_EVENTS - total_out_events;
            bp.out_events = p->out_events + total_out_events;
            bp.out_event_count = &chunk_ev_out;
            bp.out_sysex_arena = p->out_sysex_arena + total_sysex_used;
            bp.out_sysex_cap = BLOOD_LV2_SYSEX_CAP - total_sysex_used;
            bp.out_sysex_used = &chunk_sx_used;
            bp.out_dropped_events = &out_dropped;

            rc = blood_dsp_v1_process(p->handles.audio_handle, &bp);
            total_out_events += chunk_ev_out;
            total_sysex_used += chunk_sx_used;
            done += chunk;
            if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) break;
        }
    }

    blood_ftz_leave(ftz);

    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
        atomic_store_explicit(&p->fault_latched, 1, memory_order_release);
        blood_dsp_v1_unstrand_after_trap(p->handles.audio_handle);
        zero_lv2_outputs(p, sample_count);
        return;
    }

    if (rc < 0) {
        zero_lv2_outputs(p, sample_count);
        return;
    }

    /* Emit output MIDI/SysEx events respecting exact LV2 framing + 8-byte alignment budget! */
    if (p->events_out && total_out_events > 0u && out_seq_cap >= sizeof(LV2_Atom_Sequence_Body)) {
        uint8_t *base = (uint8_t *)&p->events_out->body;
        uint32_t used_body = sizeof(LV2_Atom_Sequence_Body);
        for (uint32_t i = 0u; i < total_out_events; ++i) {
            const BloodEventV1 *oe = &p->out_events[i];
            const uint8_t *payload = NULL;
            uint32_t payload_sz = 0u;
            if (oe->kind == BLOOD_EVT_MIDI_SYSEX && oe->sysex_ptr && oe->sysex_size > 0u) {
                payload = oe->sysex_ptr;
                payload_sz = oe->sysex_size;
            } else if (oe->kind == BLOOD_EVT_MIDI1) {
                payload = oe->midi_bytes;
                payload_sz = 3u;
            } else {
                continue;
            }
            uint32_t ev_bytes = (uint32_t)sizeof(LV2_Atom_Event) + pad8(payload_sz);
            if (used_body + ev_bytes > out_seq_cap) break;
            LV2_Atom_Event *aev = (LV2_Atom_Event *)(base + used_body);
            aev->time.frames = (int64_t)oe->sample_offset;
            aev->body.type = p->urid_midi_event;
            aev->body.size = payload_sz;
            memcpy(aev + 1, payload, payload_sz);
            uint32_t pad = pad8(payload_sz) - payload_sz;
            if (pad > 0u) memset(((uint8_t *)(aev + 1)) + payload_sz, 0, pad);
            used_body += ev_bytes;
        }
        p->events_out->atom.size = used_body;
    }
}

/* --- LV2 State Extension (explicitly NOT threadSafeRestore!) --- */
static LV2_State_Status lv2_state_save(
    LV2_Handle instance,
    LV2_State_Store_Function store,
    LV2_State_Handle handle,
    uint32_t flags,
    const LV2_Feature *const *features
) {
    (void)flags;
    (void)features;
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p || !store) return LV2_STATE_ERR_UNKNOWN;

    BloodLv2StateBuf sb = { NULL, 0u, 0u, 0u };
    BloodStreamV1 bs = { &sb, NULL, lv2_buf_write_cb };
    int32_t rc = blood_dsp_v1_state_save(p->handles.shared_handle, &bs, 0u);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK || !sb.data) {
        free(sb.data);
        return LV2_STATE_ERR_UNKNOWN;
    }
    LV2_State_Status st = store(
        handle,
        p->urid_state_blob,
        sb.data,
        sb.len,
        p->urid_atom_chunk,
        LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE
    );
    free(sb.data);
    return st;
}

static LV2_State_Status lv2_state_restore(
    LV2_Handle instance,
    LV2_State_Retrieve_Function retrieve,
    LV2_State_Handle handle,
    uint32_t flags,
    const LV2_Feature *const *features
) {
    (void)flags;
    (void)features;
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p || !retrieve) return LV2_STATE_ERR_UNKNOWN;

    size_t size = 0u;
    uint32_t type = 0u;
    uint32_t valflags = 0u;
    const void *data = retrieve(handle, p->urid_state_blob, &size, &type, &valflags);
    if (!data || size == 0u || type != p->urid_atom_chunk) {
        return LV2_STATE_ERR_NO_PROPERTY;
    }

    BloodLv2StateBuf sb = { (uint8_t *)data, size, size, 0u };
    BloodStreamV1 bs = { &sb, lv2_buf_read_cb, NULL };
    int32_t rc = blood_dsp_v1_state_load(&p->handles, &bs, 0u);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) {
        return LV2_STATE_ERR_BAD_TYPE;
    }
    p->state_restored_pending = true;
    p->have_port_baseline = false;
    return LV2_STATE_SUCCESS;
}

static const LV2_State_Interface kLv2StateInterface = {
    .save    = lv2_state_save,
    .restore = lv2_state_restore,
};

static const void *lv2_extension_data(const char *uri) {
    if (!uri) return NULL;
    if (strcmp(uri, LV2_STATE__interface) == 0) return &kLv2StateInterface;
    return NULL;
}

static const LV2_Descriptor kLv2Descriptor = {
    .URI            = BLOOD_LV2_URI,
    .instantiate    = lv2_instantiate,
    .connect_port   = lv2_connect_port,
    .activate       = lv2_activate,
    .run            = lv2_run,
    .deactivate     = lv2_deactivate,
    .cleanup        = lv2_cleanup,
    .extension_data = lv2_extension_data,
};

LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(uint32_t index) {
    return (index == 0u) ? &kLv2Descriptor : NULL;
}
