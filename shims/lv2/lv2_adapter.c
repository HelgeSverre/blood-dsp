/*
 * Blood DSP — Plugin-Agnostic Direct C99 LV2 1.18.10 Adapter
 *
 * Zero demo-specific knowledge: driven entirely by the generated profile header
 * included via `-DBLOOD_PLUGIN_MANIFEST_HEADER=...` (`tools/gen_plugin_meta.py`).
 *
 * Supports arbitrary bus layouts (0->0, 1->1, 1->2, 2->2, 4->2 sidechain,
 * 0->12 multi-out, multi-stereo aux, quad/5.1/7.1 surround), arbitrary parameter
 * counts (no static cap, allocated once in instantiate), and arbitrary 31-bit
 * non-sequential parameter IDs with zero RT heap allocations.
 */

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#endif

#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/buf-size/buf-size.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/options/options.h>
#include <lv2/state/state.h>
#include <lv2/urid/urid.h>

#include "blood_dsp_v1.h"
#include "blood_event_order.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static SRWLOCK g_lv2_mod_mutex = SRWLOCK_INIT;
#define LV2_MOD_LOCK()   AcquireSRWLockExclusive(&g_lv2_mod_mutex)
#define LV2_MOD_UNLOCK() ReleaseSRWLockExclusive(&g_lv2_mod_mutex)
typedef CRITICAL_SECTION BloodLv2Mutex;
#define LV2_MUTEX_INIT(m)    InitializeCriticalSection(m)
#define LV2_MUTEX_DESTROY(m) DeleteCriticalSection(m)
typedef volatile LONG BloodLv2AtomicInt;
typedef volatile LONG BloodLv2AtomicUint;
static inline void lv2_atomic_i_init(BloodLv2AtomicInt *a, int v) { *a = (LONG)v; }
static inline int lv2_atomic_i_load(BloodLv2AtomicInt *a) { return (int)InterlockedCompareExchange(a, 0, 0); }
static inline void lv2_atomic_i_store(BloodLv2AtomicInt *a, int v) { InterlockedExchange(a, (LONG)v); }
static inline void lv2_atomic_u_init(BloodLv2AtomicUint *a, uint32_t v) { *a = (LONG)v; }
static inline uint32_t lv2_atomic_u_load(BloodLv2AtomicUint *a) { return (uint32_t)InterlockedCompareExchange(a, 0, 0); }
static inline void lv2_atomic_u_store(BloodLv2AtomicUint *a, uint32_t v) { InterlockedExchange(a, (LONG)v); }
#else
#include <pthread.h>
#include <stdatomic.h>
static pthread_mutex_t g_lv2_mod_mutex = PTHREAD_MUTEX_INITIALIZER;
#define LV2_MOD_LOCK()   pthread_mutex_lock(&g_lv2_mod_mutex)
#define LV2_MOD_UNLOCK() pthread_mutex_unlock(&g_lv2_mod_mutex)
typedef pthread_mutex_t BloodLv2Mutex;
#define LV2_MUTEX_INIT(m)    pthread_mutex_init(m, NULL)
#define LV2_MUTEX_DESTROY(m) pthread_mutex_destroy(m)
typedef atomic_int BloodLv2AtomicInt;
typedef atomic_uint BloodLv2AtomicUint;
static inline void lv2_atomic_i_init(BloodLv2AtomicInt *a, int v) { atomic_init(a, v); }
static inline int lv2_atomic_i_load(BloodLv2AtomicInt *a) { return atomic_load_explicit(a, memory_order_acquire); }
static inline void lv2_atomic_i_store(BloodLv2AtomicInt *a, int v) { atomic_store_explicit(a, v, memory_order_release); }
static inline void lv2_atomic_u_init(BloodLv2AtomicUint *a, uint32_t v) { atomic_init(a, v); }
static inline uint32_t lv2_atomic_u_load(BloodLv2AtomicUint *a) { return atomic_load_explicit(a, memory_order_acquire); }
static inline void lv2_atomic_u_store(BloodLv2AtomicUint *a, uint32_t v) { atomic_store_explicit(a, v, memory_order_release); }
#endif

#define BLOOD_LV2_MAX_EVENTS   2048u
#define BLOOD_LV2_SYSEX_CAP    65536u
#define BLOOD_LV2_DEFAULT_MAXF 4096u

static int32_t g_lv2_instances = 0;

typedef struct BloodLv2StateBuf {
    uint8_t *data;
    size_t   len;
    size_t   cap;
    size_t   pos;
} BloodLv2StateBuf;

/* Bytes in a MIDI 1.0 message with this status byte. A midi:MidiEvent atom holds exactly one
 * complete message, so a program change is two bytes and a clock tick is one. */
static inline uint32_t lv2_midi1_length(uint8_t status) {
    if (status < 0x80u) return 3u;
    if (status < 0xF0u) {
        uint8_t hi = (uint8_t)(status & 0xF0u);
        return (hi == 0xC0u || hi == 0xD0u) ? 2u : 3u;
    }
    if (status == 0xF2u) return 3u;
    if (status == 0xF1u || status == 0xF3u) return 2u;
    return 1u;
}

typedef struct BloodLv2PortMap {
    int32_t  in_port[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    uint32_t in_ch[BLOOD_SHIM_MAX_BUSES];
    uint32_t in_bus_count;
    int32_t  out_port[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    uint32_t out_ch[BLOOD_SHIM_MAX_BUSES];
    uint32_t out_bus_count;
    uint32_t events_in;
    uint32_t events_out;
    uint32_t latency;
    uint32_t param_base;
    uint32_t freewheel;
} BloodLv2PortMap;

static BloodLv2PortMap compute_port_map(const BloodPluginProfile *pr) {
    BloodLv2PortMap pm;
    memset(&pm, 0, sizeof(pm));
    for (uint32_t b = 0u; b < BLOOD_SHIM_MAX_BUSES; ++b) {
        for (uint32_t c = 0u; c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
            pm.in_port[b][c] = -1;
            pm.out_port[b][c] = -1;
        }
    }

    uint32_t idx = 0u;
    pm.in_bus_count = (pr->in_bus_count > BLOOD_SHIM_MAX_BUSES) ? BLOOD_SHIM_MAX_BUSES : pr->in_bus_count;
    for (uint32_t b = 0u; b < pm.in_bus_count; ++b) {
        uint32_t ch = pr->in_buses[b].channel_count;
        if (ch > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) ch = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
        pm.in_ch[b] = ch;
        for (uint32_t c = 0u; c < ch; ++c) pm.in_port[b][c] = (int32_t)idx++;
    }

    pm.out_bus_count = (pr->out_bus_count > BLOOD_SHIM_MAX_BUSES) ? BLOOD_SHIM_MAX_BUSES : pr->out_bus_count;
    for (uint32_t b = 0u; b < pm.out_bus_count; ++b) {
        uint32_t ch = pr->out_buses[b].channel_count;
        if (ch > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) ch = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
        pm.out_ch[b] = ch;
        for (uint32_t c = 0u; c < ch; ++c) pm.out_port[b][c] = (int32_t)idx++;
    }

    pm.events_in  = idx++;
    pm.events_out = idx++;
    pm.latency    = idx++;
    pm.param_base = idx;
    idx += pr->param_count;
    pm.freewheel  = idx;
    return pm;
}

typedef struct BloodLv2Plugin {
    uint32_t                  plugin_index;
    const BloodPluginProfile *profile;
    BloodLv2PortMap           pmap;
    BloodInstanceHandlesV1    handles;
    double                    sample_rate;
    uint32_t                  max_frames;
    BloodLv2AtomicInt         fault_latched;

    /* URIDs */
    LV2_URID urid_atom_sequence;
    LV2_URID urid_atom_chunk;
    LV2_URID urid_atom_int;
    LV2_URID urid_midi_event;
    LV2_URID urid_max_block_length;
    LV2_URID urid_state_blob;

    /* Connected audio & event port pointers */
    const float             *in_ptrs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    float                   *out_ptrs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    const LV2_Atom_Sequence *events_in;
    LV2_Atom_Sequence       *events_out;
    float                   *latency_out;
    uint32_t                 latency_reported;  /* value written to the latency port */
    uint32_t                 latency_candidate; /* last value read, when it differed */
    const float            **param_ports;      /* allocated once in instantiate */
    const float             *freewheel_in;

    /* Control change tracking (allocated once in instantiate) */
    bool   have_port_baseline;
    bool   state_restored_pending;
    float *last_param_port;

    /* Shared UI synchronization & wait-free GUI -> RT MIDI ring */
    BloodLv2Mutex      shared_mutex;
    uint32_t           gui_midi_ring[64];
    BloodLv2AtomicUint gui_midi_w;
    BloodLv2AtomicUint gui_midi_r;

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
    (void)bundle_path;
    if (!descriptor || !descriptor->URI || !(sample_rate > 0.0) || !features) return NULL;

    uint32_t pidx = BLOOD_PLUGIN_PROFILE_COUNT;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (strcmp(descriptor->URI, kBloodPlugins[i].lv2_uri) == 0) {
            pidx = i;
            break;
        }
    }
    if (pidx >= BLOOD_PLUGIN_PROFILE_COUNT) return NULL;
    const BloodPluginProfile *pr = &kBloodPlugins[pidx];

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

    LV2_MOD_LOCK();
    if (g_lv2_instances == 0) {
#ifdef _WIN32
        HMODULE pinned = NULL;
        (void)GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            (LPCWSTR)&lv2_descriptor,
            &pinned
        );
#endif
        if (blood_dsp_v1_module_init() != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
            LV2_MOD_UNLOCK();
            return NULL;
        }
    }
    ++g_lv2_instances;
    LV2_MOD_UNLOCK();

    BloodLv2Plugin *p = (BloodLv2Plugin *)calloc(1, sizeof(BloodLv2Plugin));
    if (!p) goto fail_dec;

    if (pr->param_count > 0u) {
        p->param_ports = (const float **)calloc(pr->param_count, sizeof(const float *));
        p->last_param_port = (float *)calloc(pr->param_count, sizeof(float));
        if (!p->param_ports || !p->last_param_port) goto fail_free;
    }

    p->plugin_index = pidx;
    p->profile = pr;
    p->pmap = compute_port_map(pr);
    p->sample_rate = sample_rate;
    p->max_frames = BLOOD_LV2_DEFAULT_MAXF;
    LV2_MUTEX_INIT(&p->shared_mutex);
    lv2_atomic_i_init(&p->fault_latched, 0);
    lv2_atomic_u_init(&p->gui_midi_w, 0u);
    lv2_atomic_u_init(&p->gui_midi_r, 0u);
    p->urid_atom_sequence    = map->map(map->handle, LV2_ATOM__Sequence);
    p->urid_atom_chunk       = map->map(map->handle, LV2_ATOM__Chunk);
    p->urid_atom_int         = map->map(map->handle, LV2_ATOM__Int);
    p->urid_midi_event       = map->map(map->handle, LV2_MIDI__MidiEvent);
    p->urid_max_block_length = map->map(map->handle, LV2_BUF_SIZE__maxBlockLength);
    p->urid_state_blob       = map->map(map->handle, pr->lv2_state_key);

    if (options) {
        for (const LV2_Options_Option *opt = options; opt->key && opt->value; ++opt) {
            if (opt->key == p->urid_max_block_length && opt->type == p->urid_atom_int && opt->size == sizeof(int32_t)) {
                int32_t v = *(const int32_t *)opt->value;
                if (v > 0 && (uint32_t)v <= 65536u) p->max_frames = (uint32_t)v;
            }
        }
    }

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(pidx, &p->handles) != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        goto fail_free;
    }

    uint32_t total_in_ch = 0u;
    for (uint32_t b = 0u; b < p->pmap.in_bus_count; ++b) total_in_ch += p->pmap.in_ch[b];
    uint32_t total_out_ch = 0u;
    for (uint32_t b = 0u; b < p->pmap.out_bus_count; ++b) total_out_ch += p->pmap.out_ch[b];
    BloodChannelPairConfigV1 layout = { total_in_ch, total_out_ch };
    if (blood_dsp_v1_activate(&p->handles, p->sample_rate, 1u, p->max_frames, &layout) != BLOOD_OK
        || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        blood_dsp_v1_destroy(&p->handles);
        goto fail_free;
    }
    return (LV2_Handle)p;

fail_free:
    free(p->param_ports);
    free(p->last_param_port);
    free(p);
fail_dec:
    LV2_MOD_LOCK();
    if (g_lv2_instances > 0 && --g_lv2_instances == 0) blood_dsp_v1_module_deinit();
    LV2_MOD_UNLOCK();
    return NULL;
}

static void lv2_connect_port(LV2_Handle instance, uint32_t port, void *data_location) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;
    int32_t ip = (int32_t)port;
    for (uint32_t b = 0u; b < p->pmap.in_bus_count; ++b) {
        for (uint32_t c = 0u; c < p->pmap.in_ch[b]; ++c) {
            if (ip == p->pmap.in_port[b][c]) {
                p->in_ptrs[b][c] = (const float *)data_location;
                return;
            }
        }
    }
    for (uint32_t b = 0u; b < p->pmap.out_bus_count; ++b) {
        for (uint32_t c = 0u; c < p->pmap.out_ch[b]; ++c) {
            if (ip == p->pmap.out_port[b][c]) {
                p->out_ptrs[b][c] = (float *)data_location;
                return;
            }
        }
    }
    if (port == p->pmap.events_in)  { p->events_in   = (const LV2_Atom_Sequence *)data_location; return; }
    if (port == p->pmap.events_out) { p->events_out  = (LV2_Atom_Sequence *)data_location; return; }
    if (port == p->pmap.latency)    { p->latency_out = (float *)data_location; return; }
    if (port == p->pmap.freewheel)  { p->freewheel_in = (const float *)data_location; return; }
    if (port >= p->pmap.param_base && port < p->pmap.param_base + p->profile->param_count) {
        p->param_ports[port - p->pmap.param_base] = (const float *)data_location;
    }
}

static void lv2_activate(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p || lv2_atomic_i_load(&p->fault_latched) != 0) return;
    blood_dsp_v1_reset(p->handles.audio_handle);
    p->have_port_baseline = false;
    /* Not the audio thread yet: nothing else holds the shared state, so this read is exact. */
    p->latency_reported = blood_dsp_v1_latency_samples(p->handles.shared_handle);
    p->latency_candidate = p->latency_reported;
}

static void lv2_deactivate(LV2_Handle instance) { (void)instance; }

static void lv2_cleanup(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;
    blood_dsp_v1_destroy(&p->handles);
    LV2_MUTEX_DESTROY(&p->shared_mutex);
    free(p->param_ports);
    free(p->last_param_port);
    free(p);
    LV2_MOD_LOCK();
    if (g_lv2_instances > 0 && --g_lv2_instances == 0) blood_dsp_v1_module_deinit();
    LV2_MOD_UNLOCK();
}

static void zero_lv2_outputs(BloodLv2Plugin *p, uint32_t n_samples) {
    if (n_samples == 0u) return;
    for (uint32_t b = 0u; b < p->pmap.out_bus_count; ++b) {
        for (uint32_t c = 0u; c < p->pmap.out_ch[b]; ++c) {
            if (p->out_ptrs[b][c]) {
                memset(p->out_ptrs[b][c], 0, (size_t)n_samples * sizeof(float));
            }
        }
    }
}

static uint32_t pad8(uint32_t sz) { return (sz + 7u) & ~7u; }

static void lv2_run(LV2_Handle instance, uint32_t sample_count) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;

    /*
     * LV2 reports latency through an output control port (lv2:reportsLatency), so "telling the host"
     * is writing the port on every run. The getter answers 0 for an instant while another thread
     * holds the shared state (a state save, for example); a host would take that for a latency
     * change. A new value is therefore written once two runs in a row agree on it.
     */
    if (p->latency_out) {
        uint32_t lat = blood_dsp_v1_latency_samples(p->handles.shared_handle);
        if (lat != p->latency_reported) {
            if (lat == p->latency_candidate) p->latency_reported = lat;
            p->latency_candidate = lat;
        } else {
            p->latency_candidate = lat;
        }
        *p->latency_out = (float)p->latency_reported;
    }

    uint32_t out_seq_cap = 0u;
    if (p->events_out) {
        out_seq_cap = p->events_out->atom.size;
        p->events_out->atom.type = p->urid_atom_sequence;
        p->events_out->atom.size = sizeof(LV2_Atom_Sequence_Body);
        p->events_out->body.unit = 0u;
        p->events_out->body.pad = 0u;
    }

    if (lv2_atomic_i_load(&p->fault_latched) != 0) {
        zero_lv2_outputs(p, sample_count);
        return;
    }

    uint32_t ev_count = 0u;
    uint32_t pcnt = p->profile->param_count;
    if (!p->have_port_baseline) {
        for (uint32_t i = 0u; i < pcnt; ++i) {
            const BloodParamMeta *m = &p->profile->params[i];
            float def_lv2 = m->lv2_invert_enabled ? 1.0f : (float)m->def_val;
            float cur = p->param_ports[i] ? *p->param_ports[i] : def_lv2;
            if (isnan(cur) || isinf(cur)) cur = def_lv2;
            p->last_param_port[i] = cur;
            if (!p->state_restored_pending && ev_count < BLOOD_LV2_MAX_EVENTS) {
                BloodEventV1 *ev = &p->in_events[ev_count++];
                memset(ev, 0, sizeof(*ev));
                ev->kind = BLOOD_EVT_PARAM_VALUE;
                ev->target_id = m->id;
                ev->value = m->lv2_invert_enabled ? ((cur < 0.5f) ? 1.0 : 0.0) : (double)cur;
            }
        }
        p->have_port_baseline = true;
        p->state_restored_pending = false;
    } else {
        for (uint32_t i = 0u; i < pcnt; ++i) {
            const BloodParamMeta *m = &p->profile->params[i];
            float def_lv2 = m->lv2_invert_enabled ? 1.0f : (float)m->def_val;
            float cur = p->param_ports[i] ? *p->param_ports[i] : def_lv2;
            if (isnan(cur) || isinf(cur)) cur = def_lv2;
            if (cur != p->last_param_port[i] && ev_count < BLOOD_LV2_MAX_EVENTS) {
                p->last_param_port[i] = cur;
                BloodEventV1 *ev = &p->in_events[ev_count++];
                memset(ev, 0, sizeof(*ev));
                ev->kind = BLOOD_EVT_PARAM_VALUE;
                ev->target_id = m->id;
                ev->value = m->lv2_invert_enabled ? ((cur < 0.5f) ? 1.0 : 0.0) : (double)cur;
            }
        }
    }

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

    /* Drain lock-free MIDI from embedded LV2 UI keybed / buttons */
    {
        uint32_t r = lv2_atomic_u_load(&p->gui_midi_r);
        uint32_t w = lv2_atomic_u_load(&p->gui_midi_w);
        while (r != w && ev_count < BLOOD_LV2_MAX_EVENTS) {
            uint32_t packed = p->gui_midi_ring[r & 63u];
            r++;
            BloodEventV1 *bev = &p->in_events[ev_count++];
            memset(bev, 0, sizeof(*bev));
            bev->kind = BLOOD_EVT_MIDI1;
            bev->sample_offset = 0u;
            bev->port_index = 0;
            bev->midi_bytes[0] = (uint8_t)(packed & 0xFFu);
            bev->midi_bytes[1] = (uint8_t)((packed >> 8u) & 0xFFu);
            bev->midi_bytes[2] = (uint8_t)((packed >> 16u) & 0xFFu);
        }
        lv2_atomic_u_store(&p->gui_midi_r, r);
    }
    blood_order_events(p->in_events, p->out_events, ev_count);

    uint32_t proc_flags = 0u;
    if (p->freewheel_in && *p->freewheel_in >= 0.5f) proc_flags |= BLOOD_PROCESS_OFFLINE;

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
        if (total_out_events > BLOOD_LV2_MAX_EVENTS) total_out_events = BLOOD_LV2_MAX_EVENTS;
    } else {
        uint32_t done = 0u;
        while (done < sample_count) {
            uint32_t chunk = sample_count - done;
            if (chunk > p->max_frames) chunk = p->max_frames;

            BloodInF32ChanV1 in_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
            BloodOutF32ChanV1 out_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
            BloodAudioBusPtrsV1 in_buses[BLOOD_SHIM_MAX_BUSES];
            BloodAudioBusPtrsV1 out_buses[BLOOD_SHIM_MAX_BUSES];
            memset(in_chs, 0, sizeof(in_chs));
            memset(out_chs, 0, sizeof(out_chs));
            memset(in_buses, 0, sizeof(in_buses));
            memset(out_buses, 0, sizeof(out_buses));

            for (uint32_t b = 0u; b < p->pmap.in_bus_count; ++b) {
                for (uint32_t c = 0u; c < p->pmap.in_ch[b]; ++c) {
                    in_chs[b][c].ptr = p->in_ptrs[b][c] ? (p->in_ptrs[b][c] + done) : NULL;
                }
                in_buses[b].in_f32 = in_chs[b];
                in_buses[b].channel_count = p->pmap.in_ch[b];
                in_buses[b].sample_bits = 32u;
            }
            for (uint32_t b = 0u; b < p->pmap.out_bus_count; ++b) {
                for (uint32_t c = 0u; c < p->pmap.out_ch[b]; ++c) {
                    out_chs[b][c].ptr = p->out_ptrs[b][c] ? (p->out_ptrs[b][c] + done) : NULL;
                }
                out_buses[b].out_f32 = out_chs[b];
                out_buses[b].channel_count = p->pmap.out_ch[b];
                out_buses[b].sample_bits = 32u;
            }

            uint32_t chunk_ev_out = 0u;
            uint32_t chunk_sx_used = 0u;
            BloodProcessV1 bp;
            memset(&bp, 0, sizeof(bp));
            bp.steady_time = -1;
            bp.frames_count = chunk;
            bp.process_flags = proc_flags;
            bp.audio_input_count = p->pmap.in_bus_count;
            bp.audio_output_count = p->pmap.out_bus_count;
            bp.audio_inputs = (p->pmap.in_bus_count > 0u) ? in_buses : NULL;
            bp.audio_outputs = (p->pmap.out_bus_count > 0u) ? out_buses : NULL;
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
            if (chunk_ev_out > BLOOD_LV2_MAX_EVENTS - total_out_events) {
                chunk_ev_out = BLOOD_LV2_MAX_EVENTS - total_out_events;
            }
            for (uint32_t k = 0u; k < chunk_ev_out; ++k) {
                p->out_events[total_out_events + k].sample_offset += done;
            }
            total_out_events += chunk_ev_out;
            if (chunk_sx_used > BLOOD_LV2_SYSEX_CAP - total_sysex_used) {
                chunk_sx_used = BLOOD_LV2_SYSEX_CAP - total_sysex_used;
            }
            total_sysex_used += chunk_sx_used;
            done += chunk;
            if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) break;
        }
    }

    blood_ftz_leave(ftz);

    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
        lv2_atomic_i_store(&p->fault_latched, 1);
        blood_dsp_v1_unstrand_after_trap(p->handles.audio_handle);
        zero_lv2_outputs(p, sample_count);
        return;
    }

    if (rc < 0) {
        zero_lv2_outputs(p, sample_count);
        return;
    }

    if (p->events_out && total_out_events > 0u && out_seq_cap >= sizeof(LV2_Atom_Sequence_Body)) {
        uint8_t *base = (uint8_t *)&p->events_out->body;
        uint32_t used_body = sizeof(LV2_Atom_Sequence_Body);
        for (uint32_t i = 0u; i < total_out_events; ++i) {
            const BloodEventV1 *oe = &p->out_events[i];
            uint8_t tmp3[3];
            const uint8_t *payload = NULL;
            uint32_t payload_sz = 0u;
            if (oe->kind == BLOOD_EVT_MIDI_SYSEX && oe->sysex_ptr && oe->sysex_size > 0u) {
                payload = oe->sysex_ptr;
                payload_sz = oe->sysex_size;
            } else if (oe->kind == BLOOD_EVT_MIDI1) {
                payload = oe->midi_bytes;
                payload_sz = lv2_midi1_length(oe->midi_bytes[0]);
            } else if (oe->kind == BLOOD_EVT_NOTE_ON || oe->kind == BLOOD_EVT_NOTE_OFF) {
                uint8_t st = (oe->kind == BLOOD_EVT_NOTE_ON) ? 0x90u : 0x80u;
                uint8_t ch = (oe->channel >= 0) ? (uint8_t)(oe->channel & 0x0F) : 0u;
                uint8_t key = (oe->key >= 0) ? (uint8_t)(oe->key & 0x7F) : 60u;
                int v = (int)lround(oe->value * 127.0);
                if (v < 0) v = 0;
                if (v > 127) v = 127;
                tmp3[0] = (uint8_t)(st | ch);
                tmp3[1] = key;
                tmp3[2] = (uint8_t)v;
                payload = tmp3;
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

/* --- LV2 State Extension --- */
static LV2_State_Status lv2_state_save(
    LV2_Handle instance,
    LV2_State_Store_Function store,
    LV2_State_Handle handle,
    uint32_t flags,
    const LV2_Feature *const *features
) {
    (void)flags; (void)features;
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
        handle, p->urid_state_blob, sb.data, sb.len, p->urid_atom_chunk,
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
    (void)flags; (void)features;
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p || !retrieve) return LV2_STATE_ERR_UNKNOWN;

    size_t size = 0u;
    uint32_t type = 0u;
    uint32_t valflags = 0u;
    const void *data = retrieve(handle, p->urid_state_blob, &size, &type, &valflags);
    if (!data || size == 0u || type != p->urid_atom_chunk) return LV2_STATE_ERR_NO_PROPERTY;

    BloodLv2StateBuf sb = { (uint8_t *)data, size, size, 0u };
    BloodStreamV1 bs = { &sb, lv2_buf_read_cb, NULL };
    int32_t rc = blood_dsp_v1_state_load(&p->handles, &bs, 0u);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) return LV2_STATE_ERR_BAD_TYPE;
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

static LV2_Descriptor g_lv2_descs[BLOOD_SHIM_MAX_SUITE];
static bool g_lv2_descs_ready = false;

LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(uint32_t index) {
    if (!g_lv2_descs_ready) {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT && i < BLOOD_SHIM_MAX_SUITE; ++i) {
            g_lv2_descs[i].URI            = kBloodPlugins[i].lv2_uri;
            g_lv2_descs[i].instantiate    = lv2_instantiate;
            g_lv2_descs[i].connect_port   = lv2_connect_port;
            g_lv2_descs[i].activate       = lv2_activate;
            g_lv2_descs[i].run            = lv2_run;
            g_lv2_descs[i].deactivate     = lv2_deactivate;
            g_lv2_descs[i].cleanup        = lv2_cleanup;
            g_lv2_descs[i].extension_data = lv2_extension_data;
        }
        g_lv2_descs_ready = true;
    }
    return (index < BLOOD_PLUGIN_PROFILE_COUNT) ? &g_lv2_descs[index] : NULL;
}

/* Internal in-bundle accessors used by `shims/lv2/lv2_ui_macos.m` (not exported). */
uint64_t blood_lv2_shared_handle(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    return p ? p->handles.shared_handle : 0u;
}

BloodLv2Mutex *blood_lv2_shared_mutex(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    return p ? &p->shared_mutex : NULL;
}

uint32_t blood_lv2_param_port_base(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    return p ? p->pmap.param_base : 0u;
}

const BloodPluginProfile *blood_lv2_profile(LV2_Handle instance) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    return p ? p->profile : NULL;
}

void blood_lv2_push_gui_midi(LV2_Handle instance, uint8_t st, uint8_t d1, uint8_t d2) {
    BloodLv2Plugin *p = (BloodLv2Plugin *)instance;
    if (!p) return;
    uint32_t w = lv2_atomic_u_load(&p->gui_midi_w);
    uint32_t r = lv2_atomic_u_load(&p->gui_midi_r);
    if ((w - r) < 64u) {
        p->gui_midi_ring[w & 63u] = (uint32_t)st | ((uint32_t)d1 << 8u) | ((uint32_t)d2 << 16u);
        lv2_atomic_u_store(&p->gui_midi_w, w + 1u);
    }
}
