/*
 * Blood DSP — Plugin-Agnostic Native & WCLAP32 CLAP 1.2.11 Entry Shim
 *
 * Zero demo-specific knowledge: driven entirely by the generated profile header
 * included via `-DBLOOD_PLUGIN_MANIFEST_HEADER=...` (`tools/gen_plugin_meta.py`).
 *
 * Compiles BOTH as:
 *   1. Native desktop CLAP / VST3 / AUv2 (via `clap-wrapper`, pthread-guarded)
 *   2. Zero-import freestanding WCLAP32 (`-target wasm32-unknown`, `__wasm__`)
 *
 * Supports arbitrary plugin topologies:
 *   - 1..16 plugins per binary (`--suite`)
 *   - Up to 16 input buses & 16 output buses, 1..8 channels per bus (mono, stereo,
 *     mono->stereo, multi-stereo aux, mono aux, sidechains, quad/5.1/7.1 surround)
 *   - Arbitrary non-sequential 31-bit parameter IDs (`clap_id`)
 *   - CLAP poly-mod, NOTE_EXPRESSION, NOTE_END, voice-info, remote-controls/2,
 *     and preset-discovery-factory/2
 */

#include <clap/clap.h>
#include <clap/ext/draft/tuning.h>
#include "blood_clap_entry.h"
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"
#if defined(BLOOD_CLAP_HAS_CANVAS_GUI)
#if defined(__APPLE__)
#include "blood_clap_gui_macos.h"
extern void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle);
#define BLOOD_CLAP_HAS_NATIVE_GUI 1
#elif defined(_WIN32)
#include "blood_clap_gui_win32.h"
extern void blood_clap_gui_win_drop_frame_cache(uint64_t shared_handle);
#define BLOOD_CLAP_HAS_NATIVE_GUI 1
#elif defined(__linux__)
#include "blood_clap_gui_linux.h"
extern void blood_clap_gui_linux_drop_frame_cache(uint64_t shared_handle);
#define BLOOD_CLAP_HAS_NATIVE_GUI 1
#endif
#endif

#include <stddef.h>
#include <stdint.h>

#ifdef __wasm__
/* Freestanding zero-import wasm32 support for WCLAP32 (`--formats wclap`).
 * Uses Blood 0.0.26's built-in freestanding `malloc` / `free`! */
extern void *malloc(size_t size);
extern void  free(void *ptr);
extern const uint32_t *__blood_last_trap_ptr(void);

static inline void blood_shim_lock(void) {}
static inline void blood_shim_unlock(void) {}

static void *blood_memset(void *dst, int c, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) p[i] = (uint8_t)c;
    return dst;
}
static void *blood_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
static int blood_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
static void blood_cstr_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (i + 1 < cap && src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}
static void *blood_calloc(size_t n, size_t sz) {
    size_t bytes = n * sz;
    void *p = malloc(bytes);
    if (p) blood_memset(p, 0, bytes);
    return p;
}
static int32_t blood_shim_last_trap_code(void) {
    const uint32_t *tp = __blood_last_trap_ptr();
    return tp ? (int32_t)(*tp) : 0;
}
static const char *blood_shim_last_trap_msg(void) { return "wasm32 trap"; }
static int32_t blood_shim_thread_enter(void) { return 1; }
static inline int blood_wasm_xchg_int(int *p, int v) {
    int prev = *p;
    *p = v;
    return prev;
}
#define BLOOD_ATOMIC_INT          int
#define BLOOD_ATOMIC_LOAD(p)      (*(p))
#define BLOOD_ATOMIC_STORE(p, v)  (*(p) = (v))
#define BLOOD_ATOMIC_XCHG_INT(p,v) blood_wasm_xchg_int((p), (v))
#define BLOOD_ATOMIC_UINT         uint32_t
#define BLOOD_ATOMIC_ULOAD(p)     (*(p))
#define BLOOD_ATOMIC_USTORE(p, v) (*(p) = (v))
#define SHIM_MEMSET               blood_memset
#define SHIM_MEMCPY               blood_memcpy
#define SHIM_STRCMP               blood_strcmp
#define SHIM_CALLOC               blood_calloc
#define SHIM_FREE                 free
#define SHIM_TRAP_CODE()          blood_shim_last_trap_code()
#define SHIM_TRAP_MSG()           blood_shim_last_trap_msg()
#define SHIM_THREAD_ENTER()       blood_shim_thread_enter()
#else
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
static SRWLOCK g_init_lock = SRWLOCK_INIT;
static inline void blood_shim_lock(void)   { AcquireSRWLockExclusive(&g_init_lock); }
static inline void blood_shim_unlock(void) { ReleaseSRWLockExclusive(&g_init_lock); }
#define BLOOD_MUTEX_T             CRITICAL_SECTION
#define BLOOD_MUTEX_INIT(m)       InitializeCriticalSection((m))
#define BLOOD_MUTEX_DESTROY(m)    DeleteCriticalSection((m))
#define BLOOD_MUTEX_LOCK(m)       EnterCriticalSection((m))
#define BLOOD_MUTEX_UNLOCK(m)     LeaveCriticalSection((m))
#define BLOOD_ATOMIC_INT          volatile LONG
#define BLOOD_ATOMIC_LOAD(p)      InterlockedCompareExchange((p), 0, 0)
#define BLOOD_ATOMIC_STORE(p, v)  InterlockedExchange((p), (LONG)(v))
#define BLOOD_ATOMIC_XCHG_INT(p,v) InterlockedExchange((p), (LONG)(v))
#define BLOOD_ATOMIC_UINT         volatile LONG
#define BLOOD_ATOMIC_ULOAD(p)     ((uint32_t)InterlockedCompareExchange((p), 0, 0))
#define BLOOD_ATOMIC_USTORE(p, v) InterlockedExchange((p), (LONG)(v))
#define BLOOD_ATOMIC_U64          volatile LONGLONG
#define BLOOD_ATOMIC_U64_LOAD(p)  ((uint64_t)InterlockedCompareExchange64((p), 0, 0))
#define BLOOD_ATOMIC_U64_STORE(p,v) InterlockedExchange64((p), (LONGLONG)(v))
#else
#include <pthread.h>
#include <stdatomic.h>
static pthread_mutex_t g_init_mutex = PTHREAD_MUTEX_INITIALIZER;
static inline void blood_shim_lock(void)   { pthread_mutex_lock(&g_init_mutex); }
static inline void blood_shim_unlock(void) { pthread_mutex_unlock(&g_init_mutex); }
#define BLOOD_MUTEX_T             pthread_mutex_t
#define BLOOD_MUTEX_INIT(m)       pthread_mutex_init((m), NULL)
#define BLOOD_MUTEX_DESTROY(m)    pthread_mutex_destroy((m))
#define BLOOD_MUTEX_LOCK(m)       pthread_mutex_lock((m))
#define BLOOD_MUTEX_UNLOCK(m)     pthread_mutex_unlock((m))
#define BLOOD_ATOMIC_INT          atomic_int
#define BLOOD_ATOMIC_LOAD(p)      atomic_load_explicit((p), memory_order_acquire)
#define BLOOD_ATOMIC_STORE(p, v)  atomic_store_explicit((p), (v), memory_order_release)
#define BLOOD_ATOMIC_XCHG_INT(p,v) atomic_exchange_explicit((p), (v), memory_order_seq_cst)
#define BLOOD_ATOMIC_UINT         atomic_uint
#define BLOOD_ATOMIC_ULOAD(p)     atomic_load_explicit((p), memory_order_acquire)
#define BLOOD_ATOMIC_USTORE(p, v) atomic_store_explicit((p), (v), memory_order_release)
#define BLOOD_ATOMIC_U64          _Atomic uint64_t
#define BLOOD_ATOMIC_U64_LOAD(p)  atomic_load_explicit((p), memory_order_acquire)
#define BLOOD_ATOMIC_U64_STORE(p,v) atomic_store_explicit((p), (v), memory_order_release)
#endif
static void blood_cstr_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}
#define SHIM_MEMSET               memset
#define SHIM_MEMCPY               memcpy
#define SHIM_STRCMP               strcmp
#define SHIM_CALLOC               calloc
#define SHIM_FREE                 free
#define SHIM_TRAP_CODE()          BLOOD_RT_LAST_TRAP_CODE()
#define SHIM_TRAP_MSG()           BLOOD_RT_LAST_TRAP_MSG()
#define SHIM_THREAD_ENTER()       BLOOD_RT_THREAD_ENTER()
#endif

#define BLOOD_SHIM_MAX_EVENTS 2048u
#define BLOOD_SHIM_MAX_TRANSPORTS 64u
#define BLOOD_SHIM_SYSEX_CAP 65536u
#define BLOOD_PARAM_OUT_RING_CAP  2048u
#define BLOOD_PARAM_OUT_RING_MASK (BLOOD_PARAM_OUT_RING_CAP - 1u)

typedef struct BloodOutParamEvent {
    uint16_t clap_type;
    uint32_t param_id;
    void    *cookie;
    double   value;
} BloodOutParamEvent;

#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
static inline uint64_t blood_f64_to_bits(double v) {
    uint64_t b = 0u;
    SHIM_MEMCPY(&b, &v, sizeof(b));
    return b;
}

static inline double blood_bits_to_f64(uint64_t b) {
    double v = 0.0;
    SHIM_MEMCPY(&v, &b, sizeof(v));
    return v;
}
#endif

/* --- C11-compatible ABI mirrors of clapwrapper/vst3.h and clapwrapper/auv2.h --- */
static const char kClapFactoryInfoVst3Id[] = "clap.plugin-factory-info-as-vst3/0";
static const char kClapFactoryInfoAuv2Id[] = "clap.plugin-factory-info-as-auv2.draft0";
static const char kClapPluginAsVst3Id[] = "clap.plugin-info-as-vst3/0";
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

/* clap-wrapper's per-plugin VST3 extension ("clap.plugin-info-as-vst3/0" asked of the plugin). */
typedef struct blood_clap_plugin_as_vst3 {
    uint32_t (CLAP_ABI *getNumMIDIChannels)(const clap_plugin_t *plugin, uint32_t note_port);
    uint32_t (CLAP_ABI *supportedNoteExpressions)(const clap_plugin_t *plugin);
} blood_clap_plugin_as_vst3_t;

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

static clap_plugin_descriptor_t g_descs[BLOOD_SHIM_MAX_SUITE];
static blood_clap_plugin_info_as_vst3_t g_vst3_infos[BLOOD_SHIM_MAX_SUITE];
static blood_clap_plugin_factory_as_vst3_t g_vst3_factory;
static blood_clap_plugin_factory_as_auv2_t g_auv2_factory;
static int32_t g_init_count = 0;
static bool g_descs_ready = false;

static const blood_clap_plugin_info_as_vst3_t *CLAP_ABI vst3_factory_get_info(
    const blood_clap_plugin_factory_as_vst3_t *factory,
    uint32_t index
) {
    (void)factory;
    return (index < BLOOD_PLUGIN_PROFILE_COUNT) ? &g_vst3_infos[index] : NULL;
}

static bool CLAP_ABI auv2_factory_get_info(
    const blood_clap_plugin_factory_as_auv2_t *factory,
    uint32_t index,
    blood_clap_plugin_info_as_auv2_t *info
) {
    (void)factory;
    if (index >= BLOOD_PLUGIN_PROFILE_COUNT || !info) return false;
    SHIM_MEMCPY(info->au_type, kBloodPlugins[index].auv2_type, 5);
    SHIM_MEMCPY(info->au_subt, kBloodPlugins[index].auv2_subt, 5);
    return true;
}

static void ensure_descriptors(void) {
    if (g_descs_ready) return;
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT && i < BLOOD_SHIM_MAX_SUITE; ++i) {
        const BloodPluginProfile *pr = &kBloodPlugins[i];
        const char *vendor = pr->vendor ? pr->vendor : "Blood DSP";
        const char *url    = pr->url ? pr->url : "";
        const char *ver    = pr->version ? pr->version : "0.1.0";
        g_descs[i].clap_version = (clap_version_t)CLAP_VERSION_INIT;
        g_descs[i].id           = pr->id;
        g_descs[i].name         = pr->name;
        g_descs[i].vendor       = vendor;
        g_descs[i].url          = url;
        g_descs[i].manual_url   = url;
        g_descs[i].support_url  = url;
        g_descs[i].version      = ver;
        g_descs[i].description  = pr->desc;
        g_descs[i].features     = pr->clap_features;

        g_vst3_infos[i].vendor      = vendor;
        g_vst3_infos[i].componentId = &pr->vst3_cid;
        /* A note effect is listed as an instrument: hosts refuse a VST3 "Fx" with no audio input. */
        g_vst3_infos[i].features    = (pr->in_bus_count == 0u && pr->out_bus_count == 0u && pr->has_note_out)
                                          ? "Instrument" : pr->vst3_features;
    }
    const BloodPluginProfile *p0 = &kBloodPlugins[0];
    g_vst3_factory.vendor        = p0->vendor ? p0->vendor : "Blood DSP";
    g_vst3_factory.vendor_url    = p0->url ? p0->url : "";
    g_vst3_factory.email_contact = p0->url ? p0->url : "";
    g_vst3_factory.get_vst3_info = vst3_factory_get_info;

    g_auv2_factory.manufacturer_code = p0->auv2_manufacturer ? p0->auv2_manufacturer : "BlDs";
    g_auv2_factory.manufacturer_name = p0->vendor ? p0->vendor : "Blood DSP";
    g_auv2_factory.get_auv2_info     = auv2_factory_get_info;
    g_descs_ready = true;
}

typedef enum ShimState {
    SHIM_CREATED         = 0,
    SHIM_DEACTIVATED     = 1,
    SHIM_BEING_ACTIVATED = 2,
    SHIM_ACTIVE          = 3,
    SHIM_PROCESSING      = 4,
} ShimState;

typedef struct BloodClapPlugin {
    clap_plugin_t                   plugin;
    const clap_host_t              *host;
    const clap_host_context_menu_t *host_ctx_menu;
    const clap_host_tuning_t       *host_tuning;
    const clap_host_thread_pool_t  *host_thread_pool;
    uint32_t                        plugin_index;
    const BloodPluginProfile       *profile;
    BloodInstanceHandlesV1          handles;
    ShimState                       state;
    uint32_t                        render_mode;
    uint32_t                        cached_latency;     /* the latency at the last activation */
    bool                            host_read_latency;  /* `latency.get` was called at least once */
    bool                            activated_once;
    /* Latency / tail changes while running. The getters take the shared handle, which the audio
     * thread must not touch, so the audio thread only decides when to ask for a main-thread look
     * (`rt_watch_pending` + `request_callback`). The main thread compares; a new latency becomes
     * `request_restart` (CLAP allows `latency.changed` only inside `activate`), a new tail is handed
     * back to the audio thread, where `clap_host_tail.changed` belongs. */
    uint32_t                        cached_tail;
    const clap_host_tail_t         *host_tail;
    /* State serial (`blood_dsp_v1_state_serial`), main thread only: when it moves, state outside
     * the parameters changed and the host is told the project has unsaved changes. The first
     * value read, and the first after a state load, is the baseline and tells the host nothing. */
    const clap_host_state_t        *host_state;
    uint32_t                        seen_state_serial;
    bool                            state_serial_known;
    uint32_t                        seen_latency;       /* main thread: last value compared */
    bool                            silent_out;         /* see `shim_wants_silent_out` */
    uint32_t                        rt_watch_period;    /* frames per second of the active config */
    uint32_t                        rt_watch_frames;    /* audio thread only */
    uint32_t                        rt_watch_followups; /* audio thread only */
    BLOOD_ATOMIC_INT                rt_watch_pending;   /* audio -> main */
    BLOOD_ATOMIC_INT                tail_changed_pending; /* main -> audio */
    uint32_t                        active_main_in_ch;
    uint32_t                        active_main_out_ch;
    uint16_t                        tuning_event_space_id;
    bool                            has_tuning_event_space;
    BLOOD_ATOMIC_UINT               active_tuning_id;
    BLOOD_ATOMIC_UINT               tuning_count;
    BLOOD_ATOMIC_INT                tuning_dirty;
    BLOOD_ATOMIC_UINT               thread_pool_task_limit;
    BLOOD_ATOMIC_INT                fault_latched;
    int32_t                         last_trap_code;
    char                            last_trap_msg[256];
    BloodEventV1                    in_events_buf[BLOOD_SHIM_MAX_EVENTS];
    BloodEventV1                    out_events_buf[BLOOD_SHIM_MAX_EVENTS];
    BloodEventV1                    flush_events_buf[BLOOD_SHIM_MAX_EVENTS];
    uint8_t                         out_sysex_arena[BLOOD_SHIM_SYSEX_CAP];
    BloodTransportV1                event_transports[BLOOD_SHIM_MAX_TRANSPORTS];
    BloodOutParamEvent              param_out_ring[BLOOD_PARAM_OUT_RING_CAP];
    BLOOD_ATOMIC_UINT               param_out_w;
    BLOOD_ATOMIC_UINT               param_out_r;
    BLOOD_ATOMIC_INT                param_flush_pending;
#ifndef __wasm__
    BLOOD_MUTEX_T                   shared_mutex;
    bool                            shared_mutex_ready;
#endif
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
#if defined(__APPLE__)
    BloodClapGuiMac                *gui;
#elif defined(_WIN32)
    BloodClapGuiWin                *gui;
#elif defined(__linux__)
    BloodClapGuiLinux              *gui;
#endif
    uint32_t                        gui_midi_ring[64];
    BLOOD_ATOMIC_UINT               gui_midi_w;
    BLOOD_ATOMIC_UINT               gui_midi_r;
    uint32_t                       *gui_param_ids;
    BLOOD_ATOMIC_UINT              *gui_param_gesturing;
    BLOOD_ATOMIC_UINT              *gui_param_echo_armed;
    BLOOD_ATOMIC_UINT              *gui_param_host_active;
    BLOOD_ATOMIC_U64               *gui_param_last_ui_bits;
    BLOOD_ATOMIC_U64               *gui_param_host_val_bits;
#endif
} BloodClapPlugin;

static inline void blood_inst_lock(BloodClapPlugin *p) {
    SHIM_THREAD_ENTER();
#ifndef __wasm__
    if (p && p->shared_mutex_ready) BLOOD_MUTEX_LOCK(&p->shared_mutex);
#else
    (void)p;
#endif
}

static inline void blood_inst_unlock(BloodClapPlugin *p) {
#ifndef __wasm__
    if (p && p->shared_mutex_ready) BLOOD_MUTEX_UNLOCK(&p->shared_mutex);
#else
    (void)p;
#endif
}

static const char *port_type_for_channels(uint32_t ch) {
    if (ch == 1u) return CLAP_PORT_MONO;
    if (ch == 2u) return CLAP_PORT_STEREO;
    return NULL; /* Multichannel / surround */
}

static uint32_t effective_bus_channels(const BloodClapPlugin *p, bool is_input, uint32_t index) {
    const BloodPluginProfile *pr = p->profile;
    const BloodAudioBusMeta *bus = is_input ? &pr->in_buses[index] : &pr->out_buses[index];
    if (index == 0u && bus->is_main && pr->bus_config_count > 0u) {
        return is_input ? p->active_main_in_ch : p->active_main_out_ch;
    }
    return bus->channel_count;
}

static int32_t find_param_index_by_id(const BloodPluginProfile *pr, clap_id param_id) {
    if (!pr || !pr->params || pr->param_count == 0u) return -1;
    /* O(1) fast path for sequential IDs; O(N) fallback for arbitrary hashed 31-bit IDs */
    if (param_id < pr->param_count && pr->params[param_id].id == param_id) {
        return (int32_t)param_id;
    }
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == param_id) return (int32_t)i;
    }
    return -1;
}

static const BloodParamMeta *find_param_by_id(const BloodPluginProfile *pr, clap_id param_id) {
    int32_t idx = find_param_index_by_id(pr, param_id);
    return (idx >= 0) ? &pr->params[idx] : NULL;
}

static void shim_request_param_flush(BloodClapPlugin *p) {
    if (!p) return;
    if (BLOOD_ATOMIC_XCHG_INT(&p->param_flush_pending, 1) == 0) {
        if (p->host && p->host->get_extension) {
            const clap_host_params_t *hp =
                (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
            if (hp && hp->request_flush) {
                hp->request_flush(p->host);
            }
        }
    }
}

static bool shim_queue_param_gesture_triple(BloodClapPlugin *p, uint32_t param_idx, double val) {
    if (!p || !p->profile || param_idx >= p->profile->param_count) return false;
    const BloodParamMeta *meta = &p->profile->params[param_idx];
    uint32_t w = BLOOD_ATOMIC_ULOAD(&p->param_out_w);
    uint32_t r = BLOOD_ATOMIC_ULOAD(&p->param_out_r);
    uint32_t used = w - r;
    uint32_t free_slots = (used < BLOOD_PARAM_OUT_RING_CAP) ? (BLOOD_PARAM_OUT_RING_CAP - used) : 0u;
    if (free_slots < 3u) return false;

#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    if (p->gui_param_last_ui_bits && p->gui_param_echo_armed) {
        BLOOD_ATOMIC_U64_STORE(&p->gui_param_last_ui_bits[param_idx], blood_f64_to_bits(val));
        BLOOD_ATOMIC_USTORE(&p->gui_param_echo_armed[param_idx], 1u);
    }
#endif

    void *cookie = (void *)(uintptr_t)(param_idx + 1u);
    BloodOutParamEvent *s0 = &p->param_out_ring[(w + 0u) & BLOOD_PARAM_OUT_RING_MASK];
    s0->clap_type = CLAP_EVENT_PARAM_GESTURE_BEGIN;
    s0->param_id  = meta->id;
    s0->cookie    = cookie;
    s0->value     = val;

    BloodOutParamEvent *s1 = &p->param_out_ring[(w + 1u) & BLOOD_PARAM_OUT_RING_MASK];
    s1->clap_type = CLAP_EVENT_PARAM_VALUE;
    s1->param_id  = meta->id;
    s1->cookie    = cookie;
    s1->value     = val;

    BloodOutParamEvent *s2 = &p->param_out_ring[(w + 2u) & BLOOD_PARAM_OUT_RING_MASK];
    s2->clap_type = CLAP_EVENT_PARAM_GESTURE_END;
    s2->param_id  = meta->id;
    s2->cookie    = cookie;
    s2->value     = val;

    BLOOD_ATOMIC_USTORE(&p->param_out_w, w + 3u);
    return true;
}

static void drain_param_out_ring(BloodClapPlugin *p, const clap_output_events_t *out) {
    if (!p || !out || !out->try_push) return;
    uint32_t r = BLOOD_ATOMIC_ULOAD(&p->param_out_r);
    uint32_t w = BLOOD_ATOMIC_ULOAD(&p->param_out_w);
    if (r == w && BLOOD_ATOMIC_LOAD(&p->param_flush_pending) == 0) return;
    (void)BLOOD_ATOMIC_XCHG_INT(&p->param_flush_pending, 0);
    w = BLOOD_ATOMIC_ULOAD(&p->param_out_w);
    while (r != w) {
        const BloodOutParamEvent *ev = &p->param_out_ring[r & BLOOD_PARAM_OUT_RING_MASK];
        bool pushed = true;
        if (ev->clap_type == CLAP_EVENT_PARAM_GESTURE_BEGIN
            || ev->clap_type == CLAP_EVENT_PARAM_GESTURE_END) {
            clap_event_param_gesture_t ge;
            SHIM_MEMSET(&ge, 0, sizeof(ge));
            ge.header.size     = sizeof(ge);
            ge.header.time     = 0u;
            ge.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ge.header.type     = ev->clap_type;
            ge.header.flags    = CLAP_EVENT_IS_LIVE;
            ge.param_id        = ev->param_id;
            pushed = out->try_push(out, &ge.header);
        } else if (ev->clap_type == CLAP_EVENT_PARAM_VALUE) {
            clap_event_param_value_t pe;
            SHIM_MEMSET(&pe, 0, sizeof(pe));
            pe.header.size     = sizeof(pe);
            pe.header.time     = 0u;
            pe.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            pe.header.type     = CLAP_EVENT_PARAM_VALUE;
            pe.header.flags    = CLAP_EVENT_IS_LIVE;
            pe.param_id        = ev->param_id;
            pe.cookie          = ev->cookie;
            pe.note_id         = -1;
            pe.port_index      = -1;
            pe.channel         = -1;
            pe.key             = -1;
            pe.value           = ev->value;
            pushed = out->try_push(out, &pe.header);
        }
        if (!pushed) break;
        ++r;
    }
    BLOOD_ATOMIC_USTORE(&p->param_out_r, r);
}

#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
static void clear_gui_param_echo_guards(BloodClapPlugin *p) {
    if (!p || !p->profile || !p->gui_param_echo_armed) return;
    for (uint32_t i = 0u; i < p->profile->param_count; ++i) {
        BLOOD_ATOMIC_USTORE(&p->gui_param_echo_armed[i], 0u);
    }
}

static bool should_filter_host_param_echo(BloodClapPlugin *p, const clap_event_header_t *hdr) {
    if (!p || !hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID || hdr->type != CLAP_EVENT_PARAM_VALUE) {
        return false;
    }
    if (!p->gui_param_gesturing || !p->gui_param_echo_armed || !p->gui_param_last_ui_bits) {
        return false;
    }
    const clap_event_param_value_t *pv = (const clap_event_param_value_t *)hdr;
    int32_t idx = find_param_index_by_id(p->profile, pv->param_id);
    if (idx < 0 || (uint32_t)idx >= p->profile->param_count) return false;
    uint32_t u = (uint32_t)idx;

    /* While user is actively dragging this parameter in UI, suppress stale host echoes */
    if (BLOOD_ATOMIC_ULOAD(&p->gui_param_gesturing[u]) != 0u) {
        return true;
    }

    /* Right after a UI edit, suppress host echoing back the same value (within float/norm tol) */
    if (BLOOD_ATOMIC_ULOAD(&p->gui_param_echo_armed[u]) != 0u) {
        double last_ui = blood_bits_to_f64(BLOOD_ATOMIC_U64_LOAD(&p->gui_param_last_ui_bits[u]));
        const BloodParamMeta *meta = &p->profile->params[u];
        double span = fabs(meta->max_val - meta->min_val);
        double tol = meta->is_stepped ? 0.01 : (span > 1.0 ? span * 1.0e-5 : 1.0e-5);
        BLOOD_ATOMIC_USTORE(&p->gui_param_echo_armed[u], 0u);
        if (fabs(pv->value - last_ui) <= tol) {
            return true;
        }
    }
    return false;
}

static void mark_host_params_active(
    BloodClapPlugin *p,
    const BloodEventV1 *events,
    uint32_t count,
    bool active
) {
    if (!p || !events || count == 0u || !p->gui_param_host_active || !p->gui_param_host_val_bits) return;
    for (uint32_t i = 0u; i < count; ++i) {
        if (events[i].kind != BLOOD_EVT_PARAM_VALUE) continue;
        int32_t idx = find_param_index_by_id(p->profile, events[i].target_id);
        if (idx < 0 || (uint32_t)idx >= p->profile->param_count) continue;
        uint32_t u = (uint32_t)idx;
        if (active) {
            BLOOD_ATOMIC_U64_STORE(&p->gui_param_host_val_bits[u], blood_f64_to_bits(events[i].value));
            BLOOD_ATOMIC_USTORE(&p->gui_param_host_active[u], 1u);
        } else {
            BLOOD_ATOMIC_USTORE(&p->gui_param_host_active[u], 0u);
        }
    }
}
#endif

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
    SHIM_MEMSET(dst, 0, sizeof(*dst));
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

static inline bool maybe_handle_tuning_event(BloodClapPlugin *p, const clap_event_header_t *hdr) {
    if (!p || !hdr || !p->has_tuning_event_space) return false;
    if (hdr->space_id != p->tuning_event_space_id) return false;
    if (hdr->size >= sizeof(clap_event_tuning_t)) {
        const clap_event_tuning_t *te = (const clap_event_tuning_t *)hdr;
        BLOOD_ATOMIC_USTORE(&p->active_tuning_id, te->tunning_id);
        BLOOD_ATOMIC_STORE(&p->tuning_dirty, 1);
    }
    return true;
}

static bool convert_one_clap_event(
    const clap_event_header_t *hdr,
    uint32_t sample_base,
    BloodEventV1 *ev,
    BloodTransportV1 *transports,
    uint32_t *transport_count
) {
    if (!hdr || hdr->space_id != CLAP_CORE_EVENT_SPACE_ID) return false;
    SHIM_MEMSET(ev, 0, sizeof(*ev));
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
        case CLAP_EVENT_NOTE_EXPRESSION: {
            const clap_event_note_expression_t *ne = (const clap_event_note_expression_t *)hdr;
            ev->kind = BLOOD_EVT_NOTE_EXPR;
            ev->target_id = (uint32_t)ne->expression_id;
            ev->note_id = ne->note_id;
            ev->port_index = ne->port_index;
            ev->channel = ne->channel;
            ev->key = ne->key;
            ev->value = ne->value;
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
        if (e->kind == BLOOD_EVT_NOTE_ON || e->kind == BLOOD_EVT_NOTE_OFF || e->kind == BLOOD_EVT_NOTE_END) {
            clap_event_note_t ne;
            SHIM_MEMSET(&ne, 0, sizeof(ne));
            ne.header.size     = sizeof(ne);
            ne.header.time     = t;
            ne.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ne.header.type     = (e->kind == BLOOD_EVT_NOTE_ON) ? CLAP_EVENT_NOTE_ON
                               : (e->kind == BLOOD_EVT_NOTE_OFF) ? CLAP_EVENT_NOTE_OFF
                               : CLAP_EVENT_NOTE_END;
            ne.header.flags    = e->flags;
            ne.note_id         = e->note_id;
            ne.port_index      = (e->port_index >= 0) ? e->port_index : 0;
            ne.channel         = (e->channel >= 0) ? e->channel : 0;
            ne.key             = (e->key >= 0) ? e->key : 60;
            ne.velocity        = e->value;
            out->try_push(out, &ne.header);
        } else if (e->kind == BLOOD_EVT_NOTE_CHOKE) {
            clap_event_note_t ne;
            SHIM_MEMSET(&ne, 0, sizeof(ne));
            ne.header.size     = sizeof(ne);
            ne.header.time     = t;
            ne.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            ne.header.type     = CLAP_EVENT_NOTE_CHOKE;
            ne.header.flags    = e->flags;
            /* A choke may address every note of a port, channel or key with -1: keep them. */
            ne.note_id         = e->note_id;
            ne.port_index      = e->port_index;
            ne.channel         = e->channel;
            ne.key             = e->key;
            out->try_push(out, &ne.header);
        } else if (e->kind == BLOOD_EVT_NOTE_EXPR) {
            clap_event_note_expression_t xe;
            SHIM_MEMSET(&xe, 0, sizeof(xe));
            xe.header.size     = sizeof(xe);
            xe.header.time     = t;
            xe.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            xe.header.type     = CLAP_EVENT_NOTE_EXPRESSION;
            xe.header.flags    = e->flags;
            xe.expression_id   = (clap_note_expression)e->target_id;
            xe.note_id         = e->note_id;
            xe.port_index      = e->port_index;
            xe.channel         = e->channel;
            xe.key             = e->key;
            xe.value           = e->value;
            out->try_push(out, &xe.header);
        } else if (e->kind == BLOOD_EVT_MIDI2_UMP) {
            clap_event_midi2_t m2;
            SHIM_MEMSET(&m2, 0, sizeof(m2));
            m2.header.size     = sizeof(m2);
            m2.header.time     = t;
            m2.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
            m2.header.type     = CLAP_EVENT_MIDI2;
            m2.header.flags    = e->flags;
            m2.port_index      = (e->port_index >= 0) ? (uint16_t)e->port_index : 0u;
            m2.data[0]         = e->ump_words[0];
            m2.data[1]         = e->ump_words[1];
            m2.data[2]         = e->ump_words[2];
            m2.data[3]         = e->ump_words[3];
            out->try_push(out, &m2.header);
        } else if (e->kind == BLOOD_EVT_MIDI1) {
            clap_event_midi_t me;
            SHIM_MEMSET(&me, 0, sizeof(me));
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
            SHIM_MEMSET(&sx, 0, sizeof(sx));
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
    if (!proc || !proc->audio_outputs) return;
    for (uint32_t b = 0; b < proc->audio_outputs_count; ++b) {
        const clap_audio_buffer_t *bus = &proc->audio_outputs[b];
        if (!bus->data32) continue;
        for (uint32_t c = 0; c < bus->channel_count; ++c) {
            if (bus->data32[c]) {
                SHIM_MEMSET(bus->data32[c], 0, (size_t)proc->frames_count * sizeof(float));
            }
        }
    }
}

/* A note effect has no audio buses. VST3 has no such plugin kind: Ableton Live refuses a VST3 that
 * has no audio output, so under clap-wrapper's VST3 host one stereo output is declared and kept
 * silent. CLAP and Audio Unit hosts see the plugin as declared, with no audio ports. */
#define BLOOD_SILENT_OUT_PORT_ID 0x534C4E54u /* 'SLNT' */

/* strstr for the one host-name test below; the freestanding WCLAP build has no <string.h>. */
static bool shim_name_contains(const char *s, const char *needle) {
    if (!s || !needle) return false;
    for (; *s; ++s) {
        size_t k = 0u;
        while (needle[k] && s[k] == needle[k]) ++k;
        if (!needle[k]) return true;
    }
    return false;
}

static bool shim_wants_silent_out(const BloodPluginProfile *pr, const clap_host_t *host) {
    if (!pr || pr->in_bus_count != 0u || pr->out_bus_count != 0u || !pr->has_note_out) return false;
    return host && shim_name_contains(host->name, "VST3");
}

/* --- clap.audio-ports (declarative arbitrary bus topology) --- */
static uint32_t CLAP_ABI ext_audio_ports_count(const clap_plugin_t *pl, bool is_input) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (p->silent_out) return is_input ? 0u : 1u;
    return is_input ? p->profile->in_bus_count : p->profile->out_bus_count;
}

static bool CLAP_ABI ext_audio_ports_get(
    const clap_plugin_t *pl,
    uint32_t index,
    bool is_input,
    clap_audio_port_info_t *info
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!info) return false;
    const BloodPluginProfile *pr = p->profile;
    if (p->silent_out) {
        if (is_input || index != 0u) return false;
        SHIM_MEMSET(info, 0, sizeof(*info));
        info->id = BLOOD_SILENT_OUT_PORT_ID;
        blood_cstr_copy(info->name, sizeof(info->name), "Output");
        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
        info->channel_count = 2u;
        info->port_type = CLAP_PORT_STEREO;
        info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }
    uint32_t cnt = is_input ? pr->in_bus_count : pr->out_bus_count;
    if (index >= cnt) return false;
    const BloodAudioBusMeta *bus = is_input ? &pr->in_buses[index] : &pr->out_buses[index];
    uint32_t ch = effective_bus_channels(p, is_input, index);

    SHIM_MEMSET(info, 0, sizeof(*info));
    info->id = bus->id;
    blood_cstr_copy(info->name, sizeof(info->name), bus->name ? bus->name : "Audio");
    info->flags = bus->is_main ? CLAP_AUDIO_PORT_IS_MAIN : 0u;
    info->channel_count = ch;
    info->port_type = port_type_for_channels(ch);
    info->in_place_pair = CLAP_INVALID_ID;
    if (bus->is_main && pr->in_bus_count > 0u && pr->out_bus_count > 0u
        && pr->in_buses[0].is_main && pr->out_buses[0].is_main) {
        uint32_t in_ch0 = effective_bus_channels(p, true, 0u);
        uint32_t out_ch0 = effective_bus_channels(p, false, 0u);
        if (in_ch0 == out_ch0) {
            info->in_place_pair = is_input ? pr->out_buses[0].id : pr->in_buses[0].id;
        }
    }
    return true;
}

static const clap_plugin_audio_ports_t kExtAudioPorts = {
    .count = ext_audio_ports_count,
    .get   = ext_audio_ports_get,
};

/* --- clap.audio-ports-config (declarative multi-config: e.g. 2->2, 1->1, 1->2, ...) --- */
static uint32_t CLAP_ABI ext_audio_ports_config_count(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return p->profile->bus_config_count;
}

static bool CLAP_ABI ext_audio_ports_config_get(
    const clap_plugin_t *pl,
    uint32_t index,
    clap_audio_ports_config_t *config
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    const BloodPluginProfile *pr = p->profile;
    if (!config || !pr->bus_configs || index >= pr->bus_config_count) return false;
    const BloodBusConfigMeta *cfg = &pr->bus_configs[index];
    SHIM_MEMSET(config, 0, sizeof(*config));
    config->id = cfg->id;
    blood_cstr_copy(config->name, sizeof(config->name), cfg->name ? cfg->name : "Config");
    config->input_port_count = pr->in_bus_count;
    config->output_port_count = pr->out_bus_count;
    config->has_main_input = (pr->in_bus_count > 0u && pr->in_buses[0].is_main && cfg->main_in_channels > 0u);
    config->main_input_channel_count = config->has_main_input ? cfg->main_in_channels : 0u;
    config->main_input_port_type = config->has_main_input ? port_type_for_channels(cfg->main_in_channels) : NULL;
    config->has_main_output = (pr->out_bus_count > 0u && pr->out_buses[0].is_main && cfg->main_out_channels > 0u);
    config->main_output_channel_count = config->has_main_output ? cfg->main_out_channels : 0u;
    config->main_output_port_type = config->has_main_output ? port_type_for_channels(cfg->main_out_channels) : NULL;
    return true;
}

static bool CLAP_ABI ext_audio_ports_config_select(const clap_plugin_t *pl, clap_id config_id) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    const BloodPluginProfile *pr = p->profile;
    if (!pr->bus_configs || pr->bus_config_count == 0u) return false;
    if (p->state == SHIM_ACTIVE || p->state == SHIM_PROCESSING) return false;
    for (uint32_t i = 0u; i < pr->bus_config_count; ++i) {
        if (pr->bus_configs[i].id == config_id) {
            p->active_main_in_ch = pr->bus_configs[i].main_in_channels;
            p->active_main_out_ch = pr->bus_configs[i].main_out_channels;
            return true;
        }
    }
    return false;
}

static const clap_plugin_audio_ports_config_t kExtAudioPortsConfig = {
    .count  = ext_audio_ports_config_count,
    .get    = ext_audio_ports_config_get,
    .select = ext_audio_ports_config_select,
};

/* --- clap.plugin-info-as-vst3 (clap-wrapper), for note effects ---
 * A note effect passes MIDI on, so the wrapper must hand it MIDI: all 16 channels, and no VST3
 * note expression mapping (with one, poly pressure would arrive as a CLAP note expression that
 * the wrapper cannot turn back into a VST3 event on the way out). */
static uint32_t CLAP_ABI ext_as_vst3_midi_channels(const clap_plugin_t *pl, uint32_t note_port) {
    (void)pl;
    (void)note_port;
    return 16u;
}
static uint32_t CLAP_ABI ext_as_vst3_note_expressions(const clap_plugin_t *pl) {
    (void)pl;
    return 0u;
}
static const blood_clap_plugin_as_vst3_t kExtAsVst3 = {
    .getNumMIDIChannels = ext_as_vst3_midi_channels,
    .supportedNoteExpressions = ext_as_vst3_note_expressions,
};

static bool shim_is_note_effect(const BloodPluginProfile *pr) {
    return pr && pr->in_bus_count == 0u && pr->out_bus_count == 0u && pr->has_note_in && pr->has_note_out;
}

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
    SHIM_MEMSET(info, 0, sizeof(*info));
    info->id = 0u;
    info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI2;
    info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
    /* A note effect (no audio, notes in and out) works on the MIDI stream itself, so it asks for
     * MIDI: a host or wrapper that honours this hands over the bytes instead of note events with
     * a float velocity, which do not survive the trip back to 7 bits in every wrapper. Both
     * dialects are still accepted. */
    if (shim_is_note_effect(p->profile)) info->preferred_dialect = CLAP_NOTE_DIALECT_MIDI;
    blood_cstr_copy(info->name, sizeof(info->name), is_input ? "MIDI / Note Input" : "MIDI / Note Output");
    return true;
}

static const clap_plugin_note_ports_t kExtNotePorts = {
    .count = ext_note_ports_count,
    .get   = ext_note_ports_get,
};

/* --- clap.voice-info --- */
static bool CLAP_ABI ext_voice_info_get(const clap_plugin_t *pl, clap_voice_info_t *info) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!info || p->profile->voice_count == 0u) return false;
    info->voice_count = p->profile->voice_count;
    info->voice_capacity = p->profile->voice_count;
    info->flags = (p->profile->voice_count > 1u) ? CLAP_VOICE_INFO_SUPPORTS_OVERLAPPING_NOTES : 0u;
    return true;
}

static const clap_plugin_voice_info_t kExtVoiceInfo = {
    .get = ext_voice_info_get,
};

/* --- clap.remote-controls/2 --- */
static uint32_t CLAP_ABI ext_remote_controls_count(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return p->profile->remote_page_count;
}

static bool CLAP_ABI ext_remote_controls_get(
    const clap_plugin_t *pl,
    uint32_t page_index,
    clap_remote_controls_page_t *page
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!page || !p->profile->remote_pages || page_index >= p->profile->remote_page_count) return false;
    const BloodRemotePageMeta *rp = &p->profile->remote_pages[page_index];
    SHIM_MEMSET(page, 0, sizeof(*page));
    blood_cstr_copy(page->section_name, sizeof(page->section_name), rp->section_name);
    page->page_id = rp->page_id;
    blood_cstr_copy(page->page_name, sizeof(page->page_name), rp->page_name);
    for (uint32_t i = 0u; i < CLAP_REMOTE_CONTROLS_COUNT; ++i) {
        page->param_ids[i] = rp->param_ids[i];
    }
    page->is_for_preset = false;
    return true;
}

static const clap_plugin_remote_controls_t kExtRemoteControls = {
    .count = ext_remote_controls_count,
    .get   = ext_remote_controls_get,
};

/* --- clap.params (supports arbitrary non-sequential 31-bit param_ids) --- */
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
    SHIM_MEMSET(info, 0, sizeof(*info));
    info->id = m->id;
    info->flags = (m->is_automatable ? CLAP_PARAM_IS_AUTOMATABLE : 0u)
                | (m->is_stepped ? CLAP_PARAM_IS_STEPPED : 0u)
                | (m->is_poly_mod ? (CLAP_PARAM_IS_MODULATABLE | CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID) : 0u);
    info->cookie = (void *)(uintptr_t)(param_index + 1u);
    blood_cstr_copy(info->name, sizeof(info->name), m->name);
    blood_cstr_copy(info->module, sizeof(info->module), m->module);
    info->min_value = m->min_val;
    info->max_value = m->max_val;
    info->default_value = m->def_val;
    return true;
}

static bool CLAP_ABI ext_params_get_value(const clap_plugin_t *pl, clap_id param_id, double *out_value) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!out_value || !find_param_by_id(p->profile, param_id)) return false;
    double val = 0.0;
    blood_inst_lock(p);
    int32_t rc = blood_dsp_v1_param_get(p->handles.shared_handle, param_id, &val);
    int32_t trap = SHIM_TRAP_CODE();
    blood_inst_unlock(p);
    if (trap != 0 || rc != BLOOD_OK) return false;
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
    if (!find_param_by_id(p->profile, param_id) || !out_buffer || out_buffer_capacity == 0u) return false;
    blood_inst_lock(p);
    int32_t rc = blood_dsp_v1_param_format(
        p->handles.shared_handle, param_id, value, (uint8_t *)out_buffer, out_buffer_capacity
    );
    int32_t trap = SHIM_TRAP_CODE();
    blood_inst_unlock(p);
    return (trap == 0 && rc == BLOOD_OK);
}

static bool CLAP_ABI ext_params_text_to_value(
    const clap_plugin_t *pl,
    clap_id param_id,
    const char *param_value_text,
    double *out_value
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!find_param_by_id(p->profile, param_id) || !param_value_text || !out_value) return false;
    double v = 0.0;
    blood_inst_lock(p);
    int32_t rc = blood_dsp_v1_param_parse(p->handles.shared_handle, param_id, param_value_text, &v);
    int32_t trap = SHIM_TRAP_CODE();
    blood_inst_unlock(p);
    if (trap != 0 || rc != BLOOD_OK) return false;
    *out_value = v;
    return true;
}

static void CLAP_ABI ext_params_flush(
    const clap_plugin_t *pl,
    const clap_input_events_t *in,
    const clap_output_events_t *out
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p) return;
    if (in) {
        uint32_t total = in->size(in);
        uint32_t idx = 0u;
        uint8_t is_active = (p->state == SHIM_ACTIVE || p->state == SHIM_PROCESSING) ? 1u : 0u;
        blood_inst_lock(p);
        while (idx < total) {
            uint32_t written = 0u;
            uint32_t tr_count = 0u;
            BloodTransportV1 flush_tr[BLOOD_SHIM_MAX_TRANSPORTS];
            while (idx < total && written < BLOOD_SHIM_MAX_EVENTS) {
                const clap_event_header_t *hdr = in->get(in, idx++);
                if (maybe_handle_tuning_event(p, hdr)) continue;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
                if (should_filter_host_param_echo(p, hdr)) continue;
#endif
                if (convert_one_clap_event(hdr, 0u, &p->flush_events_buf[written], flush_tr, &tr_count)) {
                    written++;
                }
            }
            if (written > 0u) {
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
                mark_host_params_active(p, p->flush_events_buf, written, true);
#endif
                blood_dsp_v1_flush(&p->handles, is_active, p->flush_events_buf, written);
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
                mark_host_params_active(p, p->flush_events_buf, written, false);
#endif
            }
        }
        blood_inst_unlock(p);
    }
    drain_param_out_ring(p, out);
}

/* --- clap.context-menu/1 --- */
enum {
    BLOOD_CTX_ACTION_RESET_PARAM = 1u,
    BLOOD_CTX_ACTION_RESET_ALL   = 2u,
};

static bool CLAP_ABI ext_context_menu_populate(
    const clap_plugin_t *pl,
    const clap_context_menu_target_t *target,
    const clap_context_menu_builder_t *builder
) {
    if (!pl || !pl->plugin_data || !builder || !builder->add_item) return false;
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p->profile) return false;
    if (builder->supports && !builder->supports(builder, CLAP_CONTEXT_MENU_ITEM_ENTRY)) {
        return true;
    }

    bool is_safe = (p->handles.shared_handle != 0u && BLOOD_ATOMIC_LOAD(&p->fault_latched) == 0);
    if (target && target->kind == CLAP_CONTEXT_MENU_TARGET_KIND_PARAM) {
        const BloodParamMeta *meta = find_param_by_id(p->profile, target->id);
        if (!meta) return false;
        clap_context_menu_entry_t entry;
        SHIM_MEMSET(&entry, 0, sizeof(entry));
        entry.label      = "Reset to Default";
        entry.is_enabled = is_safe;
        entry.action_id  = BLOOD_CTX_ACTION_RESET_PARAM;
        return builder->add_item(builder, CLAP_CONTEXT_MENU_ITEM_ENTRY, &entry);
    }
    if (!target || target->kind == CLAP_CONTEXT_MENU_TARGET_KIND_GLOBAL) {
        if (p->profile->param_count == 0u || !is_safe) return true;
        clap_context_menu_entry_t entry;
        SHIM_MEMSET(&entry, 0, sizeof(entry));
        entry.label      = "Reset All Parameters to Default";
        entry.is_enabled = true;
        entry.action_id  = BLOOD_CTX_ACTION_RESET_ALL;
        return builder->add_item(builder, CLAP_CONTEXT_MENU_ITEM_ENTRY, &entry);
    }
    return false;
}

static bool CLAP_ABI ext_context_menu_perform(
    const clap_plugin_t *pl,
    const clap_context_menu_target_t *target,
    clap_id action_id
) {
    if (!pl || !pl->plugin_data) return false;
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p->profile || p->handles.shared_handle == 0u || BLOOD_ATOMIC_LOAD(&p->fault_latched) != 0) {
        return false;
    }

    uint32_t kind = target ? target->kind : CLAP_CONTEXT_MENU_TARGET_KIND_GLOBAL;
    if (action_id == BLOOD_CTX_ACTION_RESET_PARAM) {
        if (!target || kind != CLAP_CONTEXT_MENU_TARGET_KIND_PARAM) return false;
        int32_t idx = find_param_index_by_id(p->profile, target->id);
        if (idx < 0 || (uint32_t)idx >= p->profile->param_count) return false;
        const BloodParamMeta *meta = &p->profile->params[(uint32_t)idx];
        blood_inst_lock(p);
        int32_t rc = blood_dsp_v1_param_set(p->handles.shared_handle, meta->id, meta->def_val);
        int32_t trap = SHIM_TRAP_CODE();
        blood_inst_unlock(p);
        if (trap != 0 || rc != BLOOD_OK) return false;
        (void)shim_queue_param_gesture_triple(p, (uint32_t)idx, meta->def_val);
        shim_request_param_flush(p);
        return true;
    }

    if (action_id == BLOOD_CTX_ACTION_RESET_ALL) {
        if (kind != CLAP_CONTEXT_MENU_TARGET_KIND_GLOBAL || p->profile->param_count == 0u) return false;
        bool ok = true;
        blood_inst_lock(p);
        for (uint32_t i = 0u; i < p->profile->param_count; ++i) {
            const BloodParamMeta *m = &p->profile->params[i];
            int32_t rc = blood_dsp_v1_param_set(p->handles.shared_handle, m->id, m->def_val);
            if (SHIM_TRAP_CODE() != 0 || rc != BLOOD_OK) {
                ok = false;
                break;
            }
        }
        blood_inst_unlock(p);
        if (!ok) return false;

        bool overflow = false;
        for (uint32_t i = 0u; i < p->profile->param_count; ++i) {
            if (!shim_queue_param_gesture_triple(p, i, p->profile->params[i].def_val)) {
                overflow = true;
            }
        }
        shim_request_param_flush(p);
        if (overflow && p->host && p->host->get_extension) {
            const clap_host_params_t *hp =
                (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
            if (hp && hp->rescan) hp->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
        }
        return true;
    }

    return false;
}

static const clap_plugin_context_menu_t kExtContextMenu = {
    .populate = ext_context_menu_populate,
    .perform  = ext_context_menu_perform,
};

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
    p->host_read_latency = true;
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
    if (SHIM_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    p->render_mode = blood_mode;
    return true;
}
static const clap_plugin_render_t kExtRender = {
    .has_hard_realtime_requirement = ext_render_has_hard_rt,
    .set                           = ext_render_set,
};

/* --- clap.tuning/2 (draft) --- */
static void shim_refresh_tuning_pool(BloodClapPlugin *p, bool mark_dirty) {
    if (!p) return;
    const clap_host_tuning_t *ht = p->host_tuning;
    if (!ht && p->host && p->host->get_extension) {
        ht = (const clap_host_tuning_t *)p->host->get_extension(p->host, CLAP_EXT_TUNING);
        p->host_tuning = ht;
    }
    if (!ht || !ht->get_tuning_count) {
        BLOOD_ATOMIC_USTORE(&p->tuning_count, 0u);
        BLOOD_ATOMIC_USTORE(&p->active_tuning_id, CLAP_INVALID_ID);
        if (mark_dirty) BLOOD_ATOMIC_STORE(&p->tuning_dirty, 1);
        return;
    }
    uint32_t count = ht->get_tuning_count(p->host);
    BLOOD_ATOMIC_USTORE(&p->tuning_count, count);
    clap_id cur_id = BLOOD_ATOMIC_ULOAD(&p->active_tuning_id);
    clap_id first_id = CLAP_INVALID_ID;
    bool cur_found = false;
    if (ht->get_info) {
        for (uint32_t i = 0u; i < count; ++i) {
            clap_tuning_info_t info;
            SHIM_MEMSET(&info, 0, sizeof(info));
            if (ht->get_info(p->host, i, &info)) {
                if (first_id == CLAP_INVALID_ID) first_id = info.tuning_id;
                if (cur_id != CLAP_INVALID_ID && info.tuning_id == cur_id) {
                    cur_found = true;
                }
            }
        }
    }
    if (count == 0u) {
        BLOOD_ATOMIC_USTORE(&p->active_tuning_id, CLAP_INVALID_ID);
    } else if (!cur_found) {
        BLOOD_ATOMIC_USTORE(&p->active_tuning_id, first_id);
    }
    if (mark_dirty || count > 0u) {
        BLOOD_ATOMIC_STORE(&p->tuning_dirty, 1);
    }
}

static void CLAP_ABI ext_tuning_changed(const clap_plugin_t *pl) {
    if (!pl || !pl->plugin_data) return;
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    shim_refresh_tuning_pool(p, true);
}

static const clap_plugin_tuning_t kExtTuning = {
    .changed = ext_tuning_changed,
};

/* --- clap.thread-pool --- */
static void CLAP_ABI ext_thread_pool_exec(const clap_plugin_t *pl, uint32_t task_index) {
    if (!pl || !pl->plugin_data) return;
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (BLOOD_ATOMIC_LOAD(&p->fault_latched) != 0) return;
    if (p->state != SHIM_PROCESSING) return;
    uint32_t limit = BLOOD_ATOMIC_ULOAD(&p->thread_pool_task_limit);
    if (task_index >= limit) return;
    /* Safe bounds-checked hook: Blood DSP currently renders deterministically inline. */
}

static const clap_plugin_thread_pool_t kExtThreadPool = {
    .exec = ext_thread_pool_exec,
};

/* --- clap.state --- */
static bool CLAP_ABI ext_state_save(const clap_plugin_t *pl, const clap_ostream_t *stream) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!stream || !stream->write) return false;
    BloodStreamV1 bs = { (void *)stream, NULL, clap_ostream_write_cb };
    blood_inst_lock(p);
    int32_t rc = blood_dsp_v1_state_save(p->handles.shared_handle, &bs, 0u);
    int32_t trap = SHIM_TRAP_CODE();
    blood_inst_unlock(p);
    return (trap == 0 && rc == BLOOD_OK);
}

static bool CLAP_ABI ext_state_load(const clap_plugin_t *pl, const clap_istream_t *stream) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!stream || !stream->read) return false;
    BloodStreamV1 bs = { (void *)stream, clap_istream_read_cb, NULL };
    blood_inst_lock(p);
    int32_t rc = blood_dsp_v1_state_load(&p->handles, &bs, 0u);
    int32_t trap = SHIM_TRAP_CODE();
    blood_inst_unlock(p);
    if (trap != 0 || rc != BLOOD_OK) return false;
    p->state_serial_known = false; /* a loaded state is the new baseline, not an unsaved change */
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    clear_gui_param_echo_guards(p);
#endif
    if (p->host && p->host->get_extension) {
        const clap_host_params_t *hp =
            (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
        if (hp && hp->rescan) hp->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
    }
    return true;
}
static const clap_plugin_state_t kExtState = { .save = ext_state_save, .load = ext_state_load };

/* --- clap.preset-discovery-factory/2 + clap.preset-load/2 --- */
static clap_preset_discovery_provider_descriptor_t g_preset_prov_desc;
static char g_preset_prov_id[192];
static char g_plugin_path[1024];
static char g_presets_dir[1152];
static bool g_preset_prov_ready = false;

static bool suite_has_presets(void) {
    for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
        if (kBloodPlugins[i].presets && kBloodPlugins[i].preset_count > 0u) return true;
    }
    return false;
}

#if defined(_WIN32) && !defined(S_ISDIR)
#define S_ISDIR(m) (((m) & _S_IFDIR) != 0)
#endif

static bool has_bundled_presets_dir(void) {
#ifdef __wasm__
    return false;
#else
    if (g_plugin_path[0] == '\0') return false;
    snprintf(g_presets_dir, sizeof(g_presets_dir), "%s/Contents/Resources/Presets", g_plugin_path);
    struct stat st;
    if (stat(g_presets_dir, &st) == 0 && S_ISDIR(st.st_mode)) return true;
    /* Fallback: if plugin_path points to the binary inside Contents/MacOS/<Name> */
    const char *marker = strstr(g_plugin_path, "/Contents/");
    if (marker) {
        size_t base_len = (size_t)(marker - g_plugin_path);
        if (base_len + 32 < sizeof(g_presets_dir)) {
            memcpy(g_presets_dir, g_plugin_path, base_len);
            snprintf(g_presets_dir + base_len, sizeof(g_presets_dir) - base_len, "/Contents/Resources/Presets");
            if (stat(g_presets_dir, &st) == 0 && S_ISDIR(st.st_mode)) return true;
        }
    }
    g_presets_dir[0] = '\0';
    return false;
#endif
}

static void ensure_preset_provider_desc(void) {
    if (g_preset_prov_ready) return;
    const BloodPluginProfile *p0 = &kBloodPlugins[0];
    size_t i = 0;
    const char *base = p0->id ? p0->id : "blood-dsp";
    while (base[i] && i + 10 < sizeof(g_preset_prov_id)) { g_preset_prov_id[i] = base[i]; ++i; }
    const char *sfx = ".presets";
    size_t j = 0;
    while (sfx[j] && i + 1 < sizeof(g_preset_prov_id)) { g_preset_prov_id[i++] = sfx[j++]; }
    g_preset_prov_id[i] = '\0';

    g_preset_prov_desc.clap_version = (clap_version_t)CLAP_VERSION_INIT;
    g_preset_prov_desc.id           = g_preset_prov_id;
    g_preset_prov_desc.name         = "Factory Presets";
    g_preset_prov_desc.vendor       = p0->vendor ? p0->vendor : "Blood DSP";
    g_preset_prov_ready = true;
}

typedef struct BloodPresetProvider {
    clap_preset_discovery_provider_t       provider;
    const clap_preset_discovery_indexer_t *indexer;
} BloodPresetProvider;

static bool CLAP_ABI preset_prov_init(const clap_preset_discovery_provider_t *prov) {
    BloodPresetProvider *bp = (BloodPresetProvider *)prov->provider_data;
    if (!bp || !bp->indexer) return false;
    clap_preset_discovery_filetype_t ft = {
        .name           = "Blood DSP Preset",
        .description    = "Cross-format Blood DSP preset (.bdsp-preset)",
        .file_extension = "bdsp-preset",
    };
    if (bp->indexer->declare_filetype && !bp->indexer->declare_filetype(bp->indexer, &ft)) {
        return false;
    }
    if (has_bundled_presets_dir()) {
        clap_preset_discovery_location_t loc = {
            .flags    = CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT,
            .name     = "Factory Presets",
            .kind     = CLAP_PRESET_DISCOVERY_LOCATION_FILE,
            .location = g_presets_dir,
        };
        if (bp->indexer->declare_location && !bp->indexer->declare_location(bp->indexer, &loc)) {
            return false;
        }
    } else {
        clap_preset_discovery_location_t loc = {
            .flags    = CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT,
            .name     = "Factory Presets",
            .kind     = CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN,
            .location = NULL,
        };
        if (bp->indexer->declare_location && !bp->indexer->declare_location(bp->indexer, &loc)) {
            return false;
        }
    }
    return true;
}

static void CLAP_ABI preset_prov_destroy(const clap_preset_discovery_provider_t *prov) {
    BloodPresetProvider *bp = (BloodPresetProvider *)prov->provider_data;
    SHIM_FREE(bp);
}

static bool CLAP_ABI preset_prov_get_metadata(
    const clap_preset_discovery_provider_t *prov,
    uint32_t location_kind,
    const char *location,
    const clap_preset_discovery_metadata_receiver_t *receiver
) {
    (void)prov;
    if (!receiver || !receiver->begin_preset || !suite_has_presets()) return false;
#ifndef __wasm__
    if (location_kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location != NULL) {
        FILE *f = fopen(location, "rb");
        if (!f) {
            if (receiver->on_error) receiver->on_error(receiver, 0, "Failed to open .bdsp-preset file");
            return false;
        }
        char line[256];
        char name[128] = "Preset";
        char cat[64] = "synth";
        char pid[160] = "";
        char vendor[128] = "";
        bool valid_hdr = false;
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (strcmp(line, "format=bdsp-preset-v1") == 0) valid_hdr = true;
            else if (strncmp(line, "name=", 5) == 0) blood_cstr_copy(name, sizeof(name), line + 5);
            else if (strncmp(line, "category=", 9) == 0) blood_cstr_copy(cat, sizeof(cat), line + 9);
            else if (strncmp(line, "plugin_id=", 10) == 0) blood_cstr_copy(pid, sizeof(pid), line + 10);
            else if (strncmp(line, "vendor=", 7) == 0) blood_cstr_copy(vendor, sizeof(vendor), line + 7);
        }
        fclose(f);
        if (!valid_hdr) return false;
        if (pid[0] == '\0') blood_cstr_copy(pid, sizeof(pid), kBloodPlugins[0].id);
        if (vendor[0] == '\0' && kBloodPlugins[0].vendor) blood_cstr_copy(vendor, sizeof(vendor), kBloodPlugins[0].vendor);
        if (receiver->begin_preset(receiver, name, NULL)) {
            clap_universal_plugin_id_t upid = { .abi = "clap", .id = pid };
            if (receiver->add_plugin_id) receiver->add_plugin_id(receiver, &upid);
            if (receiver->set_flags) receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
            if (receiver->add_creator && vendor[0]) receiver->add_creator(receiver, vendor);
            if (receiver->add_feature && cat[0]) receiver->add_feature(receiver, cat);
        }
        return true;
    }
#endif
    if (location_kind != CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN || location != NULL) return false;
    for (uint32_t pi = 0u; pi < BLOOD_PLUGIN_PROFILE_COUNT; ++pi) {
        const BloodPluginProfile *pr = &kBloodPlugins[pi];
        if (!pr->presets || pr->preset_count == 0u) continue;
        clap_universal_plugin_id_t upid = { .abi = "clap", .id = pr->id };
        for (uint32_t i = 0u; i < pr->preset_count; ++i) {
            const BloodPresetMeta *pm = &pr->presets[i];
            if (!receiver->begin_preset(receiver, pm->name, pm->load_key)) return true;
            if (receiver->add_plugin_id) receiver->add_plugin_id(receiver, &upid);
            if (receiver->set_flags) receiver->set_flags(receiver, CLAP_PRESET_DISCOVERY_IS_FACTORY_CONTENT);
            if (receiver->add_creator && pr->vendor) receiver->add_creator(receiver, pr->vendor);
            if (receiver->add_feature && pm->category) receiver->add_feature(receiver, pm->category);
        }
    }
    return true;
}

static bool CLAP_ABI ext_preset_load_from_location(
    const clap_plugin_t *pl,
    uint32_t location_kind,
    const char *location,
    const char *load_key
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p) return false;
    /* Reset params to profile defaults before applying overrides */
    for (uint32_t i = 0u; i < p->profile->param_count; ++i) {
        const BloodParamMeta *m = &p->profile->params[i];
        blood_dsp_v1_param_set(p->handles.shared_handle, m->id, m->def_val);
    }
#ifndef __wasm__
    if (location_kind == CLAP_PRESET_DISCOVERY_LOCATION_FILE && location != NULL) {
        FILE *f = fopen(location, "rb");
        if (!f) return false;
        char line[256];
        bool valid_hdr = false;
        while (fgets(line, sizeof(line), f)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (strcmp(line, "format=bdsp-preset-v1") == 0) {
                valid_hdr = true;
            } else if (strncmp(line, "param.", 6) == 0) {
                char *eq = strchr(line + 6, '=');
                if (eq) {
                    *eq = '\0';
                    uint32_t pid = (uint32_t)strtoul(line + 6, NULL, 10);
                    double val = strtod(eq + 1, NULL);
                    if (find_param_by_id(p->profile, pid)) {
                        blood_dsp_v1_param_set(p->handles.shared_handle, pid, val);
                    }
                }
            }
        }
        fclose(f);
        if (!valid_hdr) return false;
    } else
#endif
    if (location_kind == CLAP_PRESET_DISCOVERY_LOCATION_PLUGIN) {
        (void)load_key;
    } else {
        return false;
    }
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    clear_gui_param_echo_guards(p);
#endif
    if (p->host && p->host->get_extension) {
        const clap_host_params_t *hp =
            (const clap_host_params_t *)p->host->get_extension(p->host, CLAP_EXT_PARAMS);
        if (hp && hp->rescan) hp->rescan(p->host, CLAP_PARAM_RESCAN_VALUES);
        const clap_host_preset_load_t *hpl =
            (const clap_host_preset_load_t *)p->host->get_extension(p->host, CLAP_EXT_PRESET_LOAD);
        if (hpl && hpl->loaded) hpl->loaded(p->host, location_kind, location, load_key);
    }
    return true;
}

static const clap_plugin_preset_load_t kExtPresetLoad = {
    .from_location = ext_preset_load_from_location,
};

static const void *CLAP_ABI preset_prov_get_extension(
    const clap_preset_discovery_provider_t *prov,
    const char *extension_id
) {
    (void)prov; (void)extension_id;
    return NULL;
}

static uint32_t CLAP_ABI preset_factory_count(const clap_preset_discovery_factory_t *f) {
    (void)f;
    return suite_has_presets() ? 1u : 0u;
}

static const clap_preset_discovery_provider_descriptor_t *CLAP_ABI preset_factory_get_desc(
    const clap_preset_discovery_factory_t *f,
    uint32_t index
) {
    (void)f;
    if (!suite_has_presets() || index != 0u) return NULL;
    ensure_preset_provider_desc();
    return &g_preset_prov_desc;
}

static const clap_preset_discovery_provider_t *CLAP_ABI preset_factory_create(
    const clap_preset_discovery_factory_t *f,
    const clap_preset_discovery_indexer_t *indexer,
    const char *provider_id
) {
    (void)f;
    if (!suite_has_presets() || !indexer || !provider_id) return NULL;
    if (!clap_version_is_compatible(indexer->clap_version)) return NULL;
    ensure_preset_provider_desc();
    if (SHIM_STRCMP(provider_id, g_preset_prov_desc.id) != 0) return NULL;
    BloodPresetProvider *bp = (BloodPresetProvider *)SHIM_CALLOC(1, sizeof(BloodPresetProvider));
    if (!bp) return NULL;
    bp->indexer = indexer;
    bp->provider.desc          = &g_preset_prov_desc;
    bp->provider.provider_data = bp;
    bp->provider.init          = preset_prov_init;
    bp->provider.destroy       = preset_prov_destroy;
    bp->provider.get_metadata  = preset_prov_get_metadata;
    bp->provider.get_extension = preset_prov_get_extension;
    return &bp->provider;
}

static const clap_preset_discovery_factory_t kPresetDiscoveryFactory = {
    .count          = preset_factory_count,
    .get_descriptor = preset_factory_get_desc,
    .create         = preset_factory_create,
};

/* --- Core clap_plugin_t lifecycle --- */
static bool CLAP_ABI plugin_init(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    SHIM_THREAD_ENTER();
#ifndef __wasm__
    if (!p->shared_mutex_ready) {
        BLOOD_MUTEX_INIT(&p->shared_mutex);
        p->shared_mutex_ready = true;
    }
#endif
    BloodInstanceHandlesV1 handles = { 0, 0 };
    int32_t rc = blood_dsp_v1_create(p->plugin_index, &handles);
    if (SHIM_TRAP_CODE() != 0 || rc != BLOOD_OK) return false;
    p->handles = handles;
    BLOOD_ATOMIC_USTORE(&p->active_tuning_id, CLAP_INVALID_ID);
    BLOOD_ATOMIC_USTORE(&p->tuning_count, 0u);
    BLOOD_ATOMIC_STORE(&p->tuning_dirty, 0);
    BLOOD_ATOMIC_USTORE(&p->thread_pool_task_limit, 0u);
    p->tuning_event_space_id = UINT16_MAX;
    p->has_tuning_event_space = false;
    if (p->host && p->host->get_extension) {
        p->host_ctx_menu =
            (const clap_host_context_menu_t *)p->host->get_extension(p->host, CLAP_EXT_CONTEXT_MENU);
        if (!p->host_ctx_menu) {
            p->host_ctx_menu = (const clap_host_context_menu_t *)p->host->get_extension(
                p->host, CLAP_EXT_CONTEXT_MENU_COMPAT
            );
        }
        p->host_tuning =
            (const clap_host_tuning_t *)p->host->get_extension(p->host, CLAP_EXT_TUNING);
        p->host_thread_pool =
            (const clap_host_thread_pool_t *)p->host->get_extension(p->host, CLAP_EXT_THREAD_POOL);
        p->host_tail = (const clap_host_tail_t *)p->host->get_extension(p->host, CLAP_EXT_TAIL);
        p->host_state = (const clap_host_state_t *)p->host->get_extension(p->host, CLAP_EXT_STATE);
        const clap_host_event_registry_t *her =
            (const clap_host_event_registry_t *)p->host->get_extension(p->host, CLAP_EXT_EVENT_REGISTRY);
        if (her && her->query) {
            uint16_t sid = UINT16_MAX;
            if (her->query(p->host, CLAP_EXT_TUNING, &sid)
                && sid != CLAP_CORE_EVENT_SPACE_ID && sid != UINT16_MAX) {
                p->tuning_event_space_id = sid;
                p->has_tuning_event_space = true;
            }
        }
        if (p->host_tuning) {
            shim_refresh_tuning_pool(p, false);
        }
    }
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    if (p->profile && p->profile->param_count > 0u) {
        uint32_t n = p->profile->param_count;
        p->gui_param_ids           = (uint32_t *)SHIM_CALLOC(n, sizeof(uint32_t));
        p->gui_param_gesturing     = (BLOOD_ATOMIC_UINT *)SHIM_CALLOC(n, sizeof(BLOOD_ATOMIC_UINT));
        p->gui_param_echo_armed    = (BLOOD_ATOMIC_UINT *)SHIM_CALLOC(n, sizeof(BLOOD_ATOMIC_UINT));
        p->gui_param_host_active   = (BLOOD_ATOMIC_UINT *)SHIM_CALLOC(n, sizeof(BLOOD_ATOMIC_UINT));
        p->gui_param_last_ui_bits  = (BLOOD_ATOMIC_U64 *)SHIM_CALLOC(n, sizeof(BLOOD_ATOMIC_U64));
        p->gui_param_host_val_bits = (BLOOD_ATOMIC_U64 *)SHIM_CALLOC(n, sizeof(BLOOD_ATOMIC_U64));
        if (!p->gui_param_ids || !p->gui_param_gesturing || !p->gui_param_echo_armed
            || !p->gui_param_host_active || !p->gui_param_last_ui_bits
            || !p->gui_param_host_val_bits) {
            SHIM_FREE(p->gui_param_ids);                     p->gui_param_ids = NULL;
            SHIM_FREE((void *)p->gui_param_gesturing);       p->gui_param_gesturing = NULL;
            SHIM_FREE((void *)p->gui_param_echo_armed);      p->gui_param_echo_armed = NULL;
            SHIM_FREE((void *)p->gui_param_host_active);     p->gui_param_host_active = NULL;
            SHIM_FREE((void *)p->gui_param_last_ui_bits);    p->gui_param_last_ui_bits = NULL;
            SHIM_FREE((void *)p->gui_param_host_val_bits);   p->gui_param_host_val_bits = NULL;
            blood_dsp_v1_destroy(&p->handles);
            p->handles.shared_handle = 0;
            p->handles.audio_handle = 0;
            return false;
        }
        for (uint32_t i = 0u; i < n; ++i) {
            p->gui_param_ids[i] = p->profile->params[i].id;
        }
    }
#endif
    p->state = SHIM_DEACTIVATED;
    return true;
}

static void CLAP_ABI plugin_destroy(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    if (p->gui) {
#if defined(__APPLE__)
        blood_clap_gui_mac_destroy(p->gui);
#elif defined(_WIN32)
        blood_clap_gui_win_destroy(p->gui);
#elif defined(__linux__)
        blood_clap_gui_linux_destroy(p->gui);
#endif
        p->gui = NULL;
    }
#endif
    if (p->handles.shared_handle != 0 || p->handles.audio_handle != 0) {
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
#if defined(__APPLE__)
        if (p->handles.shared_handle != 0) blood_clap_gui_mac_drop_frame_cache(p->handles.shared_handle);
#elif defined(_WIN32)
        if (p->handles.shared_handle != 0) blood_clap_gui_win_drop_frame_cache(p->handles.shared_handle);
#elif defined(__linux__)
        if (p->handles.shared_handle != 0) blood_clap_gui_linux_drop_frame_cache(p->handles.shared_handle);
#endif
#endif
        blood_inst_lock(p);
        blood_dsp_v1_destroy(&p->handles);
        p->handles.shared_handle = 0;
        p->handles.audio_handle = 0;
        blood_inst_unlock(p);
    }
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    SHIM_FREE(p->gui_param_ids);
    SHIM_FREE((void *)p->gui_param_gesturing);
    SHIM_FREE((void *)p->gui_param_echo_armed);
    SHIM_FREE((void *)p->gui_param_host_active);
    SHIM_FREE((void *)p->gui_param_last_ui_bits);
    SHIM_FREE((void *)p->gui_param_host_val_bits);
#endif
#ifndef __wasm__
    if (p->shared_mutex_ready) {
        BLOOD_MUTEX_DESTROY(&p->shared_mutex);
        p->shared_mutex_ready = false;
    }
#endif
    SHIM_FREE(p);
}

static bool CLAP_ABI plugin_activate(
    const clap_plugin_t *pl,
    double sample_rate,
    uint32_t min_frames_count,
    uint32_t max_frames_count
) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    p->state = SHIM_BEING_ACTIVATED;
    uint32_t in_ch = 0u;
    for (uint32_t b = 0u; b < p->profile->in_bus_count; ++b) {
        in_ch += effective_bus_channels(p, true, b);
    }
    uint32_t out_ch = 0u;
    for (uint32_t b = 0u; b < p->profile->out_bus_count; ++b) {
        out_ch += effective_bus_channels(p, false, b);
    }
    BloodChannelPairConfigV1 layout = { in_ch, out_ch };
    int32_t rc = blood_dsp_v1_activate(&p->handles, sample_rate, min_frames_count, max_frames_count, &layout);
    if (SHIM_TRAP_CODE() != 0 || rc != BLOOD_OK) {
        p->state = SHIM_DEACTIVATED;
        return false;
    }
    p->rt_watch_period = (sample_rate >= 1000.0 && sample_rate <= 4.0e6) ? (uint32_t)sample_rate : 48000u;
    p->rt_watch_frames = 0u;
    p->rt_watch_followups = 0u;
    BLOOD_ATOMIC_STORE(&p->rt_watch_pending, 0);
    BLOOD_ATOMIC_STORE(&p->tail_changed_pending, 0);
    p->cached_tail = blood_dsp_v1_tail_samples(p->handles.shared_handle);
    uint32_t new_lat = blood_dsp_v1_latency_samples(p->handles.shared_handle);
    p->seen_latency = new_lat;
    /* Tell the host when it holds a different value. On the first activation a host that has not
     * read the latency yet holds none and reads it afterwards; announcing a change there makes
     * Bitwig restart processing while it is still setting the plugin up. */
    bool tell_host = new_lat != p->cached_latency && (p->activated_once || p->host_read_latency);
    p->cached_latency = new_lat;
    p->activated_once = true;
    if (tell_host) {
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

/*
 * Audio thread, once per block. Asks for a main-thread look at latency and tail:
 *   - shortly after parameter traffic (host events or editor edits), twice, because the DSP may
 *     apply an editor edit one block after the shim sees it;
 *   - otherwise once a second, which catches changes with any other cause.
 * No shared-handle call, no lock, no allocation: one counter and, when due, one atomic exchange.
 */
static inline void shim_rt_watch_tick(BloodClapPlugin *p, uint32_t frames, bool param_traffic) {
    if (param_traffic) p->rt_watch_followups = 2u;
    p->rt_watch_frames += frames;
    uint32_t period = p->rt_watch_period ? p->rt_watch_period : 48000u;
    bool due = p->rt_watch_frames >= period
        || (p->rt_watch_followups > 0u && p->rt_watch_frames >= period / 16u);
    if (due) {
        p->rt_watch_frames = 0u;
        if (p->rt_watch_followups > 0u) p->rt_watch_followups--;
        if (BLOOD_ATOMIC_XCHG_INT(&p->rt_watch_pending, 1) == 0
            && p->host && p->host->request_callback) {
            p->host->request_callback(p->host);
        }
    }
    if (BLOOD_ATOMIC_LOAD(&p->tail_changed_pending) != 0
        && BLOOD_ATOMIC_XCHG_INT(&p->tail_changed_pending, 0) != 0
        && p->host_tail && p->host_tail->changed) {
        p->host_tail->changed(p->host); /* [audio-thread] per clap/ext/tail.h */
    }
}

/* Main thread: tells the host the state has unsaved changes when the plugin's state serial moved. */
static void shim_main_check_state_dirty(BloodClapPlugin *p) {
    blood_inst_lock(p);
    uint32_t serial = blood_dsp_v1_state_serial(p->handles.shared_handle);
    blood_inst_unlock(p);
    if (SHIM_TRAP_CODE() != 0 || serial == BLOOD_STATE_SERIAL_UNKNOWN) return;
    if (!p->state_serial_known) {
        p->state_serial_known = true;
        p->seen_state_serial = serial;
        return;
    }
    if (serial == p->seen_state_serial) return;
    p->seen_state_serial = serial;
    if (p->host_state && p->host_state->mark_dirty) p->host_state->mark_dirty(p->host);
}

/* Main thread (`on_main_thread`): compares what the plugin reports now with what the host knows. */
static void shim_main_check_latency_tail(BloodClapPlugin *p) {
    if (BLOOD_ATOMIC_XCHG_INT(&p->rt_watch_pending, 0) == 0) return;
    if (BLOOD_ATOMIC_LOAD(&p->fault_latched) != 0) return;
    shim_main_check_state_dirty(p);
    if (p->state != SHIM_ACTIVE && p->state != SHIM_PROCESSING) return; /* `activate` reports it */
    blood_inst_lock(p);
    uint32_t lat = blood_dsp_v1_latency_samples(p->handles.shared_handle);
    uint32_t tail = blood_dsp_v1_tail_samples(p->handles.shared_handle);
    blood_inst_unlock(p);
    if (SHIM_TRAP_CODE() != 0) return;
    if (tail != p->cached_tail) {
        p->cached_tail = tail;
        BLOOD_ATOMIC_STORE(&p->tail_changed_pending, 1);
    }
    if (lat != p->seen_latency) {
        /* One request per new value. The host deactivates and activates again, and
         * `plugin_activate` then calls `latency.changed`. A wrapper that cannot restart (clap-wrapper
         * as an Audio Unit) reads `latency.get` instead, so a value that goes back is requested too. */
        p->seen_latency = lat;
        if (p->host && p->host->request_restart) p->host->request_restart(p->host);
    }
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
    if (BLOOD_ATOMIC_LOAD(&p->fault_latched) != 0) return;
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
    BloodInF32ChanV1 in_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodOutF32ChanV1 out_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodAudioBusPtrsV1 in_buses[BLOOD_SHIM_MAX_BUSES];
    BloodAudioBusPtrsV1 out_buses[BLOOD_SHIM_MAX_BUSES];
    SHIM_MEMSET(in_chs, 0, sizeof(in_chs));
    SHIM_MEMSET(out_chs, 0, sizeof(out_chs));
    SHIM_MEMSET(in_buses, 0, sizeof(in_buses));
    SHIM_MEMSET(out_buses, 0, sizeof(out_buses));

    uint32_t in_bus_n = 0u;
    if (proc->audio_inputs_count > 0u && proc->audio_inputs) {
        in_bus_n = (proc->audio_inputs_count > BLOOD_SHIM_MAX_BUSES)
                       ? BLOOD_SHIM_MAX_BUSES
                       : proc->audio_inputs_count;
        for (uint32_t b = 0u; b < in_bus_n; ++b) {
            if (proc->audio_inputs[b].data32) {
                uint32_t ic = proc->audio_inputs[b].channel_count;
                uint32_t cap = (ic > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) ? BLOOD_SHIM_MAX_CHANNELS_PER_BUS : ic;
                for (uint32_t c = 0u; c < cap; ++c) {
                    if (proc->audio_inputs[b].data32[c]) {
                        in_chs[b][c].ptr = proc->audio_inputs[b].data32[c] + slice_start;
                    }
                }
                in_buses[b].in_f32 = in_chs[b];
                in_buses[b].channel_count = cap;
                in_buses[b].sample_bits = 32u;
                in_buses[b].constant_mask = proc->audio_inputs[b].constant_mask;
            }
        }
    }

    uint32_t out_bus_n = 0u;
    if (p->silent_out) {
        zero_clap_outputs(proc); /* the core has no output bus: it is not handed this one */
    } else if (proc->audio_outputs_count > 0u && proc->audio_outputs) {
        out_bus_n = (proc->audio_outputs_count > BLOOD_SHIM_MAX_BUSES)
                        ? BLOOD_SHIM_MAX_BUSES
                        : proc->audio_outputs_count;
        for (uint32_t b = 0u; b < out_bus_n; ++b) {
            if (proc->audio_outputs[b].data32) {
                uint32_t oc = proc->audio_outputs[b].channel_count;
                uint32_t cap = (oc > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) ? BLOOD_SHIM_MAX_CHANNELS_PER_BUS : oc;
                for (uint32_t c = 0u; c < cap; ++c) {
                    if (proc->audio_outputs[b].data32[c]) {
                        out_chs[b][c].ptr = proc->audio_outputs[b].data32[c] + slice_start;
                    }
                }
                out_buses[b].out_f32 = out_chs[b];
                out_buses[b].channel_count = cap;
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
    if (SHIM_TRAP_CODE() == 0 && rc >= 0 && out_ev_count > 0u) {
        uint32_t n_emit = (out_ev_count > BLOOD_SHIM_MAX_EVENTS) ? BLOOD_SHIM_MAX_EVENTS : out_ev_count;
        emit_clap_out_events(proc->out_events, p->out_events_buf, n_emit, slice_start);
    }
    return rc;
}

static clap_process_status CLAP_ABI plugin_process(const clap_plugin_t *pl, const clap_process_t *proc) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (BLOOD_ATOMIC_LOAD(&p->fault_latched) != 0) {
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

    /* Emit time=0 GUI / context-menu parameter gestures/values first to keep out_events sample-sorted. */
    bool param_traffic = total_in > 0u
        || BLOOD_ATOMIC_ULOAD(&p->param_out_w) != BLOOD_ATOMIC_ULOAD(&p->param_out_r);
    drain_param_out_ring(p, proc->out_events);

    if (total_in <= BLOOD_SHIM_MAX_EVENTS) {
        uint32_t ev_count = 0u;
        uint32_t tr_count = 0u;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
        {
            uint32_t r = BLOOD_ATOMIC_ULOAD(&p->gui_midi_r);
            uint32_t w = BLOOD_ATOMIC_ULOAD(&p->gui_midi_w);
            while (r != w && ev_count < BLOOD_SHIM_MAX_EVENTS) {
                uint32_t packed = p->gui_midi_ring[r & 63u];
                BloodEventV1 *mev = &p->in_events_buf[ev_count++];
                SHIM_MEMSET(mev, 0, sizeof(*mev));
                mev->kind = BLOOD_EVT_MIDI1;
                mev->sample_offset = 0u;
                mev->midi_bytes[0] = (uint8_t)(packed & 0xFFu);
                mev->midi_bytes[1] = (uint8_t)((packed >> 8u) & 0xFFu);
                mev->midi_bytes[2] = (uint8_t)((packed >> 16u) & 0xFFu);
                ++r;
            }
            BLOOD_ATOMIC_USTORE(&p->gui_midi_r, r);
        }
#endif
        for (uint32_t i = 0u; i < total_in && ev_count < BLOOD_SHIM_MAX_EVENTS; ++i) {
            const clap_event_header_t *hdr = proc->in_events->get(proc->in_events, i);
            if (maybe_handle_tuning_event(p, hdr)) continue;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
            if (should_filter_host_param_echo(p, hdr)) continue;
#endif
            if (convert_one_clap_event(hdr, 0u, &p->in_events_buf[ev_count], p->event_transports, &tr_count)) {
                ev_count++;
            }
        }
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
        mark_host_params_active(p, p->in_events_buf, ev_count, true);
#endif
        rc = invoke_blood_slice(p, proc, 0u, proc->frames_count, block_tr_ptr, ev_count, tr_count);
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
        mark_host_params_active(p, p->in_events_buf, ev_count, false);
#endif
    } else {
        uint32_t ev_idx = 0u;
        uint32_t slice_start = 0u;
        while (ev_idx < total_in) {
            uint32_t ev_count = 0u;
            uint32_t tr_count = 0u;
            while (ev_idx < total_in && ev_count < BLOOD_SHIM_MAX_EVENTS) {
                const clap_event_header_t *hdr = proc->in_events->get(proc->in_events, ev_idx++);
                if (maybe_handle_tuning_event(p, hdr)) continue;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
                if (should_filter_host_param_echo(p, hdr)) continue;
#endif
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
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
            mark_host_params_active(p, p->in_events_buf, ev_count, true);
#endif
            rc = invoke_blood_slice(p, proc, slice_start, slice_end - slice_start, block_tr_ptr, ev_count, tr_count);
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
            mark_host_params_active(p, p->in_events_buf, ev_count, false);
#endif
            slice_start = slice_end;
            if (SHIM_TRAP_CODE() != 0 || rc < 0) break;
        }
        if (SHIM_TRAP_CODE() == 0 && rc >= 0 && slice_start < proc->frames_count) {
            rc = invoke_blood_slice(p, proc, slice_start, proc->frames_count - slice_start, NULL, 0u, 0u);
        }
    }

    blood_ftz_leave(ftz);

    int32_t trap_code = SHIM_TRAP_CODE();
    if (trap_code != 0 || rc == BLOOD_TRAP_OR_FAULT) {
        p->last_trap_code = trap_code;
        const char *msg = SHIM_TRAP_MSG();
        if (msg) blood_cstr_copy(p->last_trap_msg, sizeof(p->last_trap_msg), msg);
        BLOOD_ATOMIC_STORE(&p->fault_latched, 1);
        blood_dsp_v1_unstrand_after_trap(p->handles.audio_handle);
        zero_clap_outputs(proc);
        if (p->host && p->host->request_callback) p->host->request_callback(p->host);
        return CLAP_PROCESS_SLEEP;
    }

    if (rc < 0) {
        zero_clap_outputs(proc);
        return CLAP_PROCESS_ERROR;
    }
    shim_rt_watch_tick(p, proc->frames_count, param_traffic);
    if (rc == BLOOD_PROC_SLEEP) return CLAP_PROCESS_SLEEP;
    if (rc == BLOOD_PROC_TAIL) return CLAP_PROCESS_TAIL;
    if (rc == BLOOD_PROC_CONTINUE_IF_NOT_QUIET) return CLAP_PROCESS_CONTINUE_IF_NOT_QUIET;
    return CLAP_PROCESS_CONTINUE;
}

#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
static void on_clap_gui_midi(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    BloodClapPlugin *p = (BloodClapPlugin *)user_data;
    if (!p) return;
    uint32_t w = BLOOD_ATOMIC_ULOAD(&p->gui_midi_w);
    uint32_t r = BLOOD_ATOMIC_ULOAD(&p->gui_midi_r);
    if ((w - r) < 64u) {
        p->gui_midi_ring[w & 63u] = (uint32_t)st | ((uint32_t)d1 << 8u) | ((uint32_t)d2 << 16u);
        BLOOD_ATOMIC_USTORE(&p->gui_midi_w, w + 1u);
    }
}

static void on_clap_gui_param(void *user_data, uint32_t kind, uint32_t param_id, double value) {
    BloodClapPlugin *p = (BloodClapPlugin *)user_data;
    if (!p || !p->profile || !p->gui_param_gesturing
        || !p->gui_param_echo_armed || !p->gui_param_last_ui_bits) {
        return;
    }
    int32_t idx = find_param_index_by_id(p->profile, param_id);
    if (idx < 0 || (uint32_t)idx >= p->profile->param_count) return;
    uint32_t u = (uint32_t)idx;
    const BloodParamMeta *meta = &p->profile->params[u];

    uint32_t w = BLOOD_ATOMIC_ULOAD(&p->param_out_w);
    uint32_t r = BLOOD_ATOMIC_ULOAD(&p->param_out_r);
    uint32_t used = w - r;
    uint32_t free_slots = (used < BLOOD_PARAM_OUT_RING_CAP) ? (BLOOD_PARAM_OUT_RING_CAP - used) : 0u;

    uint16_t clap_type = 0u;
    if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN) {
        if (BLOOD_ATOMIC_ULOAD(&p->gui_param_gesturing[u]) != 0u) return;
        if (p->gui_param_host_active && p->gui_param_host_val_bits
            && BLOOD_ATOMIC_ULOAD(&p->gui_param_host_active[u]) != 0u) {
            double hv = blood_bits_to_f64(BLOOD_ATOMIC_U64_LOAD(&p->gui_param_host_val_bits[u]));
            double span = fabs(meta->max_val - meta->min_val);
            double tol = meta->is_stepped ? 0.01 : (span > 1.0 ? span * 1.0e-5 : 1.0e-5);
            if (isfinite(value) && fabs(value - hv) <= tol) return;
        }
        if (free_slots < 3u) return;
        BLOOD_ATOMIC_USTORE(&p->gui_param_gesturing[u], 1u);
        clap_type = CLAP_EVENT_PARAM_GESTURE_BEGIN;
    } else if (kind == BLOOD_CLAP_GUI_PARAM_VALUE) {
        if (BLOOD_ATOMIC_ULOAD(&p->gui_param_gesturing[u]) == 0u) return;
        if (!isfinite(value)) return;
        if (value < meta->min_val) value = meta->min_val;
        if (value > meta->max_val) value = meta->max_val;
        BLOOD_ATOMIC_U64_STORE(&p->gui_param_last_ui_bits[u], blood_f64_to_bits(value));
        BLOOD_ATOMIC_USTORE(&p->gui_param_echo_armed[u], 1u);
        if (free_slots < 2u) return;
        clap_type = CLAP_EVENT_PARAM_VALUE;
    } else if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_END) {
        if (BLOOD_ATOMIC_ULOAD(&p->gui_param_gesturing[u]) == 0u) return;
        BLOOD_ATOMIC_USTORE(&p->gui_param_gesturing[u], 0u);
        if (free_slots < 1u) return;
        clap_type = CLAP_EVENT_PARAM_GESTURE_END;
    } else {
        return;
    }

    BloodOutParamEvent *slot = &p->param_out_ring[w & BLOOD_PARAM_OUT_RING_MASK];
    slot->clap_type = clap_type;
    slot->param_id  = param_id;
    slot->cookie    = (void *)(uintptr_t)(u + 1u);
    slot->value     = value;
    BLOOD_ATOMIC_USTORE(&p->param_out_w, w + 1u);

    shim_request_param_flush(p);
}

static bool on_clap_gui_context_menu(
    void    *user_data,
    bool     has_param,
    uint32_t param_id,
    int32_t  x,
    int32_t  y
) {
    BloodClapPlugin *p = (BloodClapPlugin *)user_data;
    if (!p || !p->host) return false;
    const clap_host_context_menu_t *hcm = p->host_ctx_menu;
    if (!hcm && p->host->get_extension) {
        hcm = (const clap_host_context_menu_t *)p->host->get_extension(p->host, CLAP_EXT_CONTEXT_MENU);
        if (!hcm) {
            hcm = (const clap_host_context_menu_t *)p->host->get_extension(
                p->host, CLAP_EXT_CONTEXT_MENU_COMPAT
            );
        }
        p->host_ctx_menu = hcm;
    }
    if (!hcm || !hcm->popup) return false;
    if (hcm->can_popup && !hcm->can_popup(p->host)) return false;

    clap_context_menu_target_t target;
    SHIM_MEMSET(&target, 0, sizeof(target));
    if (has_param && find_param_by_id(p->profile, param_id) != NULL) {
        target.kind = CLAP_CONTEXT_MENU_TARGET_KIND_PARAM;
        target.id   = param_id;
    } else {
        target.kind = CLAP_CONTEXT_MENU_TARGET_KIND_GLOBAL;
        target.id   = CLAP_INVALID_ID;
    }
    return hcm->popup(p->host, &target, 0, x, y);
}

static bool native_gui_get_logical_size(const BloodClapPlugin *p, uint32_t *out_w, uint32_t *out_h) {
    if (!p || !p->gui || !out_w || !out_h) return false;
#if defined(__APPLE__)
    return blood_clap_gui_mac_get_logical_size(p->gui, out_w, out_h);
#elif defined(_WIN32)
    return blood_clap_gui_win_get_logical_size(p->gui, out_w, out_h);
#elif defined(__linux__)
    return blood_clap_gui_linux_get_logical_size(p->gui, out_w, out_h);
#endif
}

static const char *native_gui_api_name(void) {
#if defined(__APPLE__)
    return CLAP_WINDOW_API_COCOA;
#elif defined(_WIN32)
    return CLAP_WINDOW_API_WIN32;
#elif defined(__linux__)
    return CLAP_WINDOW_API_X11;
#endif
}

static bool CLAP_ABI ext_gui_is_api_supported(const clap_plugin_t *pl, const char *api, bool is_floating) {
    (void)pl;
    if (is_floating || !api) return false;
    return SHIM_STRCMP(api, native_gui_api_name()) == 0;
}

static bool CLAP_ABI ext_gui_get_preferred_api(const clap_plugin_t *pl, const char **api, bool *is_floating) {
    (void)pl;
    if (!api || !is_floating) return false;
    *api = native_gui_api_name();
    *is_floating = false;
    return true;
}

static bool CLAP_ABI ext_gui_create(const clap_plugin_t *pl, const char *api, bool is_floating) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || is_floating) return false;
    if (api && SHIM_STRCMP(api, native_gui_api_name()) != 0) return false;
    if (p->gui) {
#if defined(__APPLE__)
        blood_clap_gui_mac_destroy(p->gui);
#elif defined(_WIN32)
        blood_clap_gui_win_destroy(p->gui);
#elif defined(__linux__)
        blood_clap_gui_linux_destroy(p->gui);
#endif
        p->gui = NULL;
    }
    const uint32_t *pids = p->gui_param_ids;
    uint32_t pcnt = (pids && p->profile) ? p->profile->param_count : 0u;
#if defined(__APPLE__)
    p->gui = blood_clap_gui_mac_create_ex(
        p->handles.shared_handle, &p->shared_mutex, p->profile->name,
        on_clap_gui_midi, p, pids, pcnt, on_clap_gui_param, p
    );
    if (p->gui) blood_clap_gui_mac_set_context_menu_cb(p->gui, on_clap_gui_context_menu, p);
#elif defined(_WIN32)
    p->gui = blood_clap_gui_win_create_ex(
        p->handles.shared_handle, &p->shared_mutex, p->profile->name,
        on_clap_gui_midi, p, pids, pcnt, on_clap_gui_param, p
    );
    if (p->gui) blood_clap_gui_win_set_context_menu_cb(p->gui, on_clap_gui_context_menu, p);
#elif defined(__linux__)
    p->gui = blood_clap_gui_linux_create_ex(
        p->handles.shared_handle, &p->shared_mutex, p->profile->name,
        on_clap_gui_midi, p, pids, pcnt, on_clap_gui_param, p
    );
    if (p->gui) blood_clap_gui_linux_set_context_menu_cb(p->gui, on_clap_gui_context_menu, p);
#endif
    return p->gui != NULL;
}

static void CLAP_ABI ext_gui_destroy(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui) return;
#if defined(__APPLE__)
    blood_clap_gui_mac_destroy(p->gui);
#elif defined(_WIN32)
    blood_clap_gui_win_destroy(p->gui);
#elif defined(__linux__)
    blood_clap_gui_linux_destroy(p->gui);
#endif
    p->gui = NULL;
}

static bool CLAP_ABI ext_gui_set_scale(const clap_plugin_t *pl, double scale) {
    (void)pl; (void)scale;
    return false;
}

static bool CLAP_ABI ext_gui_get_size(const clap_plugin_t *pl, uint32_t *w, uint32_t *h) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui) return false;
#if defined(__APPLE__)
    return blood_clap_gui_mac_get_size(p->gui, w, h);
#elif defined(_WIN32)
    return blood_clap_gui_win_get_size(p->gui, w, h);
#elif defined(__linux__)
    return blood_clap_gui_linux_get_size(p->gui, w, h);
#endif
}

static bool CLAP_ABI ext_gui_can_resize(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    return p != NULL;
}

static bool CLAP_ABI ext_gui_get_resize_hints(const clap_plugin_t *pl, clap_gui_resize_hints_t *hints) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui || !hints) return false;
    uint32_t lw = 0u, lh = 0u;
    if (!native_gui_get_logical_size(p, &lw, &lh) || lw == 0u || lh == 0u) return false;
    hints->can_resize_horizontally = true;
    hints->can_resize_vertically   = true;
    hints->preserve_aspect_ratio   = true;
    hints->aspect_ratio_width      = lw;
    hints->aspect_ratio_height     = lh;
    return true;
}

static bool CLAP_ABI ext_gui_adjust_size(const clap_plugin_t *pl, uint32_t *w, uint32_t *h) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui || !w || !h) return false;
    uint32_t lw = 0u, lh = 0u;
    if (!native_gui_get_logical_size(p, &lw, &lh) || lw == 0u || lh == 0u) return false;

    if (*w == 0u && *h == 0u) {
        *w = lw;
        *h = lh;
        return true;
    }

    uint32_t cw = lw, ch = lh;
    (void)ext_gui_get_size(pl, &cw, &ch);

    double scale = 1.0;
    if (*w == 0u) {
        scale = (double)(*h) / (double)lh;
    } else if (*h == 0u) {
        scale = (double)(*w) / (double)lw;
    } else {
        double sx = (double)(*w) / (double)lw;
        double sy = (double)(*h) / (double)lh;
        double dx = fabs((double)(*w) - (double)cw) / (double)lw;
        double dy = fabs((double)(*h) - (double)ch) / (double)lh;
        if (dx > dy + 1.0e-6) {
            scale = sx;
        } else if (dy > dx + 1.0e-6) {
            scale = sy;
        } else {
            scale = 0.5 * (sx + sy);
        }
    }

    if (scale < 0.6) scale = 0.6;
    if (scale > 1.6) scale = 1.6;

    uint32_t min_w = (uint32_t)((double)lw * 0.6 + 0.5);
    uint32_t max_w = (uint32_t)((double)lw * 1.6 + 0.5);
    if (min_w < 1u) min_w = 1u;
    if (max_w < min_w) max_w = min_w;

    uint32_t nw = (uint32_t)((double)lw * scale + 0.5);
    if (nw < min_w) nw = min_w;
    if (nw > max_w) nw = max_w;
    uint32_t nh = (uint32_t)((double)nw * (double)lh / (double)lw + 0.5);
    if (nh < 1u) nh = 1u;

    *w = nw;
    *h = nh;
    return true;
}

static bool CLAP_ABI ext_gui_set_size(const clap_plugin_t *pl, uint32_t w, uint32_t h) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui || w == 0u || h == 0u) return false;
#if defined(__APPLE__)
    return blood_clap_gui_mac_set_size(p->gui, w, h);
#elif defined(_WIN32)
    return blood_clap_gui_win_set_size(p->gui, w, h);
#elif defined(__linux__)
    return blood_clap_gui_linux_set_size(p->gui, w, h);
#endif
}

static bool CLAP_ABI ext_gui_set_parent(const clap_plugin_t *pl, const clap_window_t *window) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui || !window) return false;
#if defined(__APPLE__)
    if (!window->cocoa) return false;
    return blood_clap_gui_mac_set_parent(p->gui, window->cocoa);
#elif defined(_WIN32)
    if (!window->win32) return false;
    return blood_clap_gui_win_set_parent(p->gui, window->win32);
#elif defined(__linux__)
    if (window->x11 == 0) return false;
    return blood_clap_gui_linux_set_parent(p->gui, (unsigned long)window->x11);
#endif
}

static bool CLAP_ABI ext_gui_set_transient(const clap_plugin_t *pl, const clap_window_t *window) {
    (void)pl; (void)window;
    return false;
}

static void CLAP_ABI ext_gui_suggest_title(const clap_plugin_t *pl, const char *title) {
    (void)pl; (void)title;
}

static bool CLAP_ABI ext_gui_show(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui) return false;
#if defined(__APPLE__)
    return blood_clap_gui_mac_show(p->gui);
#elif defined(_WIN32)
    return blood_clap_gui_win_show(p->gui);
#elif defined(__linux__)
    return blood_clap_gui_linux_show(p->gui);
#endif
}

static bool CLAP_ABI ext_gui_hide(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!p || !p->gui) return false;
#if defined(__APPLE__)
    return blood_clap_gui_mac_hide(p->gui);
#elif defined(_WIN32)
    return blood_clap_gui_win_hide(p->gui);
#elif defined(__linux__)
    return blood_clap_gui_linux_hide(p->gui);
#endif
}

static const clap_plugin_gui_t kExtGui = {
    .is_api_supported  = ext_gui_is_api_supported,
    .get_preferred_api = ext_gui_get_preferred_api,
    .create            = ext_gui_create,
    .destroy           = ext_gui_destroy,
    .set_scale         = ext_gui_set_scale,
    .get_size          = ext_gui_get_size,
    .can_resize        = ext_gui_can_resize,
    .get_resize_hints  = ext_gui_get_resize_hints,
    .adjust_size       = ext_gui_adjust_size,
    .set_size          = ext_gui_set_size,
    .set_parent        = ext_gui_set_parent,
    .set_transient     = ext_gui_set_transient,
    .suggest_title     = ext_gui_suggest_title,
    .show              = ext_gui_show,
    .hide              = ext_gui_hide,
};
#endif

static const void *CLAP_ABI plugin_get_extension(const clap_plugin_t *pl, const char *id) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (!id) return NULL;
#ifdef BLOOD_CLAP_HAS_NATIVE_GUI
    if (SHIM_STRCMP(id, CLAP_EXT_GUI) == 0)                 return &kExtGui;
#endif
    if (SHIM_STRCMP(id, CLAP_EXT_AUDIO_PORTS) == 0)         return &kExtAudioPorts;
    if (SHIM_STRCMP(id, CLAP_EXT_AUDIO_PORTS_CONFIG) == 0) {
        return (p->profile->bus_config_count > 0u) ? &kExtAudioPortsConfig : NULL;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_NOTE_PORTS) == 0) {
        return (p->profile->has_note_in || p->profile->has_note_out) ? &kExtNotePorts : NULL;
    }
    if (SHIM_STRCMP(id, kClapPluginAsVst3Id) == 0) {
        return shim_is_note_effect(p->profile) ? &kExtAsVst3 : NULL;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_VOICE_INFO) == 0) {
        return (p->profile->voice_count > 0u) ? &kExtVoiceInfo : NULL;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_REMOTE_CONTROLS) == 0
        || SHIM_STRCMP(id, CLAP_EXT_REMOTE_CONTROLS_COMPAT) == 0) {
        return (p->profile->remote_page_count > 0u) ? &kExtRemoteControls : NULL;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_PARAMS) == 0) {
        /* A plugin without parameters has no parameter extension (hosts and validators need not
         * handle an empty list). The VST3 wrapper is the exception: it builds its MIDI controller
         * parameters (IMidiMapping) only for a plugin that has the extension. */
        if (p->profile->param_count > 0u) return &kExtParams;
        return (p->host && shim_name_contains(p->host->name, "VST3")) ? &kExtParams : NULL;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_CONTEXT_MENU) == 0
        || SHIM_STRCMP(id, CLAP_EXT_CONTEXT_MENU_COMPAT) == 0) {
        return &kExtContextMenu;
    }
    if (SHIM_STRCMP(id, CLAP_EXT_LATENCY) == 0)             return &kExtLatency;
    if (SHIM_STRCMP(id, CLAP_EXT_TAIL) == 0)                return &kExtTail;
    if (SHIM_STRCMP(id, CLAP_EXT_RENDER) == 0)              return &kExtRender;
    if (SHIM_STRCMP(id, CLAP_EXT_TUNING) == 0)              return &kExtTuning;
    if (SHIM_STRCMP(id, CLAP_EXT_THREAD_POOL) == 0)         return &kExtThreadPool;
    if (SHIM_STRCMP(id, CLAP_EXT_STATE) == 0)               return &kExtState;
    if (SHIM_STRCMP(id, CLAP_EXT_PRESET_LOAD) == 0
        || SHIM_STRCMP(id, CLAP_EXT_PRESET_LOAD_COMPAT) == 0) {
        return (p->profile->preset_count > 0u) ? &kExtPresetLoad : NULL;
    }
    if (SHIM_STRCMP(id, kClapPluginAuv2ParamOrderingId) == 0) return &kExtAuv2ParamOrdering;
    return NULL;
}

static void CLAP_ABI plugin_on_main_thread(const clap_plugin_t *pl) {
    BloodClapPlugin *p = (BloodClapPlugin *)pl->plugin_data;
    if (p) shim_main_check_latency_tail(p);
}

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
        if (SHIM_STRCMP(plugin_id, kBloodPlugins[i].id) == 0) {
            found = i;
            break;
        }
    }
    if (found >= BLOOD_PLUGIN_PROFILE_COUNT) return NULL;

    BloodClapPlugin *p = (BloodClapPlugin *)SHIM_CALLOC(1, sizeof(BloodClapPlugin));
    if (!p) return NULL;
    p->host = host;
    p->plugin_index = found;
    p->profile = &kBloodPlugins[found];
    p->silent_out = shim_wants_silent_out(p->profile, host);
    if (p->profile->bus_config_count > 0u) {
        p->active_main_in_ch = p->profile->bus_configs[0].main_in_channels;
        p->active_main_out_ch = p->profile->bus_configs[0].main_out_channels;
    } else {
        p->active_main_in_ch = (p->profile->in_bus_count > 0u) ? p->profile->in_buses[0].channel_count : 0u;
        p->active_main_out_ch = (p->profile->out_bus_count > 0u) ? p->profile->out_buses[0].channel_count : 0u;
    }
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

#if defined(_WIN32)
static int g_clap_win_pin_anchor = 0;
#endif

bool CLAP_ABI blood_clap_entry_init(const char *plugin_path) {
#if defined(_WIN32)
    /* Pin the DLL so host FreeLibrary() during plugin scanning cannot unmap
     * Blood runtime TLS/FLS destructors before process exit. */
    {
        HMODULE self_mod = NULL;
        GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            (LPCSTR)&g_clap_win_pin_anchor,
            &self_mod
        );
    }
#endif
    blood_shim_lock();
    if (plugin_path) blood_cstr_copy(g_plugin_path, sizeof(g_plugin_path), plugin_path);
    ensure_descriptors();
    if (g_init_count == 0) {
        int32_t rc = blood_dsp_v1_module_init();
        if (SHIM_TRAP_CODE() != 0 || rc != BLOOD_OK) {
            blood_shim_unlock();
            return false;
        }
    }
    ++g_init_count;
    blood_shim_unlock();
    return true;
}

void CLAP_ABI blood_clap_entry_deinit(void) {
    blood_shim_lock();
    if (g_init_count > 0 && --g_init_count == 0) {
        blood_dsp_v1_module_deinit();
    }
    blood_shim_unlock();
}

const void *CLAP_ABI blood_clap_entry_get_factory(const char *factory_id) {
    if (!factory_id) return NULL;
    ensure_descriptors();
    if (SHIM_STRCMP(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0) return &kFactory;
    if (SHIM_STRCMP(factory_id, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0
        || SHIM_STRCMP(factory_id, CLAP_PRESET_DISCOVERY_FACTORY_ID_COMPAT) == 0) {
        return suite_has_presets() ? &kPresetDiscoveryFactory : NULL;
    }
    if (SHIM_STRCMP(factory_id, kClapFactoryInfoVst3Id) == 0) return &g_vst3_factory;
    if (SHIM_STRCMP(factory_id, kClapFactoryInfoAuv2Id) == 0) return &g_auv2_factory;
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
