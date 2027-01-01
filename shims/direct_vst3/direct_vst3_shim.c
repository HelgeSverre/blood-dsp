/*
 * Blood DSP — Phase-2 Direct Pure-C11 VST3 3.8.1+ Adapter (`GetPluginFactory`)
 *
 * Complete single-component COM implementation (`IPluginFactory3` + `IComponent` +
 * `IAudioProcessor` + `IProcessContextRequirements` + `IEditController` +
 * `IPlugView` + `IBStream` + `IParameterChanges` + `IEventList` + MIDI 2.0
 * `IMidiMapping2`) compiled directly over `blood_dsp_v1_*` with ZERO C++ and
 * ZERO `clap-wrapper`.
 *
 * Supports:
 *   - 1..16 plugin classes per bundle (multi-plugin suites such as PathogenSuite)
 *   - Up to `BLOOD_SHIM_MAX_BUSES` (16) audio input/output buses and 8 ch/bus
 *     (0->0 MIDI-only, 0->2 synth, 2->2 FX, 4->2 sidechain, 0->12 multi-out, ...)
 *   - Sample-accurate incoming & outgoing Note / MIDI CC / SysEx event forwarding
 *   - Host transport / tempo forwarding via `IProcessContextRequirements`
 *   - Lock-guarded shared state & trap-safe RT processing
 */

#if defined(_WIN32)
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
#else
#include <pthread.h>
#include <stdatomic.h>
#endif

#include "blood_vst3_c_abi.h"
#include "blood_dsp_v1.h"
#include "blood_event_order.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"
#include "blood_main_timer.h"

#if defined(BLOOD_DIRECT_VST3_HAS_GUI) && (defined(__APPLE__) || defined(_WIN32) || defined(__linux__))
#define BLOOD_DIRECT_VST3_GUI_ENABLED 1
#if defined(__APPLE__)
#include "blood_clap_gui_macos.h"
typedef BloodClapGuiMac BloodVst3GuiHandle;
#define BLOOD_VST3_PLATFORM_TYPE "NSView"
#elif defined(_WIN32)
#include "blood_clap_gui_win32.h"
typedef BloodClapGuiWin BloodVst3GuiHandle;
#define BLOOD_VST3_PLATFORM_TYPE "HWND"
#elif defined(__linux__)
#include "blood_clap_gui_linux.h"
typedef BloodClapGuiLinux BloodVst3GuiHandle;
#define BLOOD_VST3_PLATFORM_TYPE "X11EmbedWindowID"
#endif
#else
#define BLOOD_DIRECT_VST3_GUI_ENABLED 0
#endif

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
typedef volatile LONG   blood_vst3_u32_t;
static inline uint32_t vst3_load_u32(blood_vst3_u32_t *p) {
    return (uint32_t)InterlockedCompareExchange(p, 0, 0);
}
static inline void vst3_store_u32(blood_vst3_u32_t *p, uint32_t v) {
    InterlockedExchange(p, (LONG)v);
}
#if BLOOD_DIRECT_VST3_GUI_ENABLED
typedef volatile LONG64 blood_vst3_u64_t;
static inline uint64_t vst3_load_u64(blood_vst3_u64_t *p) {
    return (uint64_t)InterlockedCompareExchange64(p, 0, 0);
}
static inline void vst3_store_u64(blood_vst3_u64_t *p, uint64_t v) {
    InterlockedExchange64(p, (LONG64)v);
}
#endif
#else
typedef atomic_uint      blood_vst3_u32_t;
static inline uint32_t vst3_load_u32(blood_vst3_u32_t *p) {
    return atomic_load_explicit(p, memory_order_acquire);
}
static inline void vst3_store_u32(blood_vst3_u32_t *p, uint32_t v) {
    atomic_store_explicit(p, v, memory_order_release);
}
#if BLOOD_DIRECT_VST3_GUI_ENABLED
typedef _Atomic uint64_t blood_vst3_u64_t;
static inline uint64_t vst3_load_u64(blood_vst3_u64_t *p) {
    return atomic_load_explicit(p, memory_order_acquire);
}
static inline void vst3_store_u64(blood_vst3_u64_t *p, uint64_t v) {
    atomic_store_explicit(p, v, memory_order_release);
}
#endif
#endif

static inline uint32_t vst3_f32_to_bits(float v) {
    uint32_t b = 0u;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static inline float vst3_bits_to_f32(uint32_t b) {
    float v = 0.0f;
    memcpy(&v, &b, sizeof(v));
    return v;
}

static inline double vst3_clamp01(double norm) {
    if (!(norm > 0.0)) return 0.0;
    if (norm > 1.0) return 1.0;
    return norm;
}

#if BLOOD_DIRECT_VST3_GUI_ENABLED
#if defined(__APPLE__)
extern void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle);
#elif defined(_WIN32)
extern void blood_clap_gui_win_drop_frame_cache(uint64_t shared_handle);
#elif defined(__linux__)
extern void blood_clap_gui_linux_drop_frame_cache(uint64_t shared_handle);
#endif
#endif

#ifndef BLOOD_VST3_EMAIL
#define BLOOD_VST3_EMAIL ""
#endif

#define VST3_MAX_EVENTS   512u
#define VST3_SYSEX_CAP    16384u
#define VST3_GUI_RING_CAP 64u
#define VST3_GUI_RING_MSK (VST3_GUI_RING_CAP - 1u)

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

static const blood_tuid kFUnknownIID                = BLOOD_UID(0x00000000u, 0x00000000u, 0xC0000000u, 0x00000046u);
static const blood_tuid kIPluginFactoryIID          = BLOOD_UID(0x7A4D811Cu, 0x52114A1Fu, 0xAED9D2EEu, 0x0B43BF9Fu);
static const blood_tuid kIPluginFactory2IID         = BLOOD_UID(0x0007B650u, 0xF24B4C0Bu, 0xA464EDB9u, 0xF00B2ABBu);
static const blood_tuid kIPluginFactory3IID         = BLOOD_UID(0x4555A2ABu, 0xC1234E57u, 0x9B122910u, 0x36878931u);
static const blood_tuid kIComponentIID              = BLOOD_UID(0xE831FF31u, 0xF2D54301u, 0x928EBBEEu, 0x25697802u);
static const blood_tuid kIAudioProcessorIID         = BLOOD_UID(0x42043F99u, 0xB7DA453Cu, 0xA569E79Du, 0x9AAEC33Du);
static const blood_tuid kIProcessContextReqIID      = BLOOD_UID(0x2A654303u, 0xEF764E3Du, 0x95B5FE83u, 0x730EF6D0u);
static const blood_tuid kIEditControllerIID         = BLOOD_UID(0xDCD7BBE3u, 0x7742448Du, 0xA874AACCu, 0x979C759Eu);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
static const blood_tuid kIPlugViewIID               = BLOOD_UID(0x5BC32507u, 0xD06049EAu, 0xA6151B52u, 0x2B755B29u);
#endif
static const blood_tuid kIComponentHandler2IID      = BLOOD_UID(0xF040B4B3u, 0xA36045ECu, 0xABCDC045u, 0xB4D5A2CCu);

/* Vst::IComponentHandler2: only setDirty is called. */
typedef struct BloodIComponentHandler2Vtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *setDirty)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *requestOpenEditor)(void *self, const char *name);
    blood_tresult (BLOOD_VST3_API *startGroupEdit)(void *self);
    blood_tresult (BLOOD_VST3_API *finishGroupEdit)(void *self);
} BloodIComponentHandler2Vtbl;
typedef struct BloodIComponentHandler2 { const BloodIComponentHandler2Vtbl *vtbl; } BloodIComponentHandler2;
#if defined(__linux__)
/* Steinberg::Linux::IRunLoop / ITimerHandler (pluginterfaces/gui/iplugview.h): the only main-thread
 * timer a VST3 plugin has on Linux. */
static const blood_tuid kIRunLoopIID                = BLOOD_UID(0x18C35366u, 0x97764F1Au, 0x9C5B8385u, 0x7A871389u);
static const blood_tuid kITimerHandlerIID           = BLOOD_UID(0x10BDD94Fu, 0x41424774u, 0x821FAD8Fu, 0xECA72CA9u);

typedef struct BloodIRunLoopVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *registerEventHandler)(void *self, void *handler, int fd);
    blood_tresult (BLOOD_VST3_API *unregisterEventHandler)(void *self, void *handler);
    blood_tresult (BLOOD_VST3_API *registerTimer)(void *self, void *handler, uint64_t milliseconds);
    blood_tresult (BLOOD_VST3_API *unregisterTimer)(void *self, void *handler);
} BloodIRunLoopVtbl;

typedef struct BloodIRunLoop {
    const BloodIRunLoopVtbl *vtbl;
} BloodIRunLoop;

typedef struct BloodITimerHandlerVtbl {
    BloodFUnknownVtbl base;
    void (BLOOD_VST3_API *onTimer)(void *self);
} BloodITimerHandlerVtbl;

struct BloodDirectVst3;
typedef struct BloodVst3TimerHandler {
    const BloodITimerHandlerVtbl *vtbl;
    struct BloodDirectVst3       *owner;
} BloodVst3TimerHandler;
#endif

#define BLOOD_VST3_RESTART_LATENCY_CHANGED (1 << 3) /* Vst::RestartFlags::kLatencyChanged */
#define BLOOD_VST3_LATENCY_POLL_MS         125u

static const blood_tuid kIMidiMapping2IID           = BLOOD_UID(0x6DE14B88u, 0x03F94F09u, 0xA2552F0Fu, 0x9326593Eu);
static const blood_tuid kIMidiMappingIID            = BLOOD_UID(0xDF0FF9F7u, 0x49B74669u, 0xB63AB732u, 0x7ADBF5E5u);

/*
 * MIDI controllers in. VST3 hands a plugin no raw MIDI: controllers, channel pressure, pitch
 * bend and program changes reach it only as changes of parameters the plugin maps them to
 * (`IMidiMapping`). A note effect (no audio buses, note in and note out: a MIDI processor or
 * monitor) gets one such parameter per channel and controller. They are not automatable and
 * carry no plugin state; `proc_process` turns their changes back into MIDI messages at the same
 * sample offsets. Plugins with audio buses are left alone: an instrument does not grow 2096
 * parameters. MIDI clock, start, stop and song position have no VST3 form at all.
 */
#define VST3_CC_PER_CHANNEL 131u        /* 0..127, 128 channel pressure, 129 pitch bend, 130 program change */
#define VST3_CC_PARAM_COUNT (16u * VST3_CC_PER_CHANNEL)
#define VST3_CC_PARAM_BASE  0x4D430000u /* "MC": far from any plugin parameter id, below 2^31 */

/* Program change is the one channel message VST3 gives no controller number a host must honour:
 * the format's own route is a program selector parameter (`kIsProgramChange`) on a unit, with the
 * unit found by bus and channel (`IUnitInfo::getUnitByBus`). A note effect therefore describes one
 * unit per MIDI channel, each with the 128-entry program list, and flags that channel's program
 * parameter. Hosts that follow `IMidiMapping` controller 130 reach the same parameter. */
static const blood_tuid kIUnitInfoIID = BLOOD_UID(0x3D4BD6B5u, 0x913A4FD2u, 0xA886E768u, 0xA5EB92C1u);
#define VST3_PROGRAM_LIST_ID 1
#define VST3_PARAM_IS_PROGRAM_CHANGE (1 << 15)

typedef struct BloodUnitInfo {
    int32_t      id;
    int32_t      parentUnitId;
    blood_char16 name[128];
    int32_t      programListId;
} BloodUnitInfo;

typedef struct BloodProgramListInfo {
    int32_t      id;
    blood_char16 name[128];
    int32_t      programCount;
} BloodProgramListInfo;

typedef struct BloodIUnitInfoVtbl {
    BloodFUnknownVtbl base;
    int32_t       (BLOOD_VST3_API *getUnitCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getUnitInfo)(void *self, int32_t unitIndex, BloodUnitInfo *info);
    int32_t       (BLOOD_VST3_API *getProgramListCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getProgramListInfo)(void *self, int32_t listIndex, BloodProgramListInfo *info);
    blood_tresult (BLOOD_VST3_API *getProgramName)(void *self, int32_t listId, int32_t programIndex, blood_char16 *name);
    blood_tresult (BLOOD_VST3_API *getProgramInfo)(void *self, int32_t listId, int32_t programIndex, const char *attributeId, blood_char16 *value);
    blood_tresult (BLOOD_VST3_API *hasProgramPitchNames)(void *self, int32_t listId, int32_t programIndex);
    blood_tresult (BLOOD_VST3_API *getProgramPitchName)(void *self, int32_t listId, int32_t programIndex, int16_t midiPitch, blood_char16 *name);
    int32_t       (BLOOD_VST3_API *getSelectedUnit)(void *self);
    blood_tresult (BLOOD_VST3_API *selectUnit)(void *self, int32_t unitId);
    blood_tresult (BLOOD_VST3_API *getUnitByBus)(void *self, int32_t type, int32_t dir, int32_t busIndex, int32_t channel, int32_t *unitId);
    blood_tresult (BLOOD_VST3_API *setUnitProgramData)(void *self, int32_t listOrUnitId, int32_t programIndex, void *data);
} BloodIUnitInfoVtbl;

typedef struct BloodIMidiMappingVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *getMidiControllerAssignment)(
        void *self, int32_t busIndex, int16_t channel, int16_t midiControllerNumber, uint32_t *id
    );
} BloodIMidiMappingVtbl;

/* CLAP-compatible BloodTransportV1 flags used by Blood DSP entry packages */
enum {
    BLOOD_TR_HAS_TEMPO          = 1u << 0,
    BLOOD_TR_HAS_BEATS_TIMELINE = 1u << 1,
    BLOOD_TR_HAS_SECONDS        = 1u << 2,
    BLOOD_TR_HAS_TIME_SIG       = 1u << 3,
    BLOOD_TR_IS_PLAYING         = 1u << 4,
    BLOOD_TR_IS_RECORDING       = 1u << 5,
    BLOOD_TR_IS_LOOP_ACTIVE     = 1u << 6,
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

static uint32_t vst3_popcount64(uint64_t x) {
    uint32_t n = 0u;
    while (x != 0ull) {
        x &= (x - 1ull);
        ++n;
    }
    return n;
}

static uint64_t vst3_default_arrangement(uint32_t ch) {
    switch (ch) {
        case 0u: return 0ull;
        case 1u: return (1ull << 19); /* kSpeakerM (Mono) */
        case 2u: return 0x0003ull;    /* kStereo: L | R */
        case 3u: return 0x0007ull;    /* k30Cine: L | R | C */
        case 4u: return 0x0033ull;    /* k40Music: L | R | Ls | Rs */
        case 5u: return 0x0037ull;    /* k50: L | R | C | Ls | Rs */
        case 6u: return 0x003Full;    /* k51: L | R | C | Lfe | Ls | Rs */
        case 7u: return 0x0637ull;    /* k70Music: L | R | C | Ls | Rs | Sl | Sr */
        case 8u: return 0x063Full;    /* k71Music: L | R | C | Lfe | Ls | Rs | Sl | Sr */
        default: {
            uint64_t mask = 0ull;
            uint32_t cnt = (ch > 64u) ? 64u : ch;
            for (uint32_t i = 0u; i < cnt; ++i) mask |= (1ull << i);
            return mask;
        }
    }
}

static int32_t vst3_find_param_index(const BloodPluginProfile *pr, uint32_t id) {
    if (!pr || !pr->params || pr->param_count == 0u) return -1;
    if (id < pr->param_count && pr->params[id].id == id) return (int32_t)id;
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == id) return (int32_t)i;
    }
    return -1;
}

static const BloodParamMeta *vst3_find_param(const BloodPluginProfile *pr, uint32_t id) {
    int32_t idx = vst3_find_param_index(pr, id);
    return (idx >= 0) ? &pr->params[idx] : NULL;
}

static double vst3_norm_to_plain(const BloodParamMeta *m, double norm) {
    if (!m) return norm;
    norm = vst3_clamp01(norm);
    return m->min_val + norm * (m->max_val - m->min_val);
}

static double vst3_plain_to_norm(const BloodParamMeta *m, double plain) {
    if (!m) return plain;
    double span = m->max_val - m->min_val;
    double n = (span > 1e-12) ? ((plain - m->min_val) / span) : 0.0;
    return vst3_clamp01(n);
}

#if BLOOD_DIRECT_VST3_GUI_ENABLED
static inline uint64_t vst3_f64_to_bits(double v) {
    uint64_t b = 0u;
    memcpy(&b, &v, sizeof(b));
    return b;
}

static inline double vst3_bits_to_f64(uint64_t b) {
    double v = 0.0;
    memcpy(&v, &b, sizeof(v));
    return v;
}

static inline double vst3_param_tol(const BloodParamMeta *meta) {
    double span = fabs(meta->max_val - meta->min_val);
    return meta->is_stepped ? 0.01 : (span > 1.0 ? span * 1.0e-5 : 1.0e-5);
}
#endif

typedef struct BloodDirectVst3 {
    const void                                 *comp_vtbl;
    const void                                 *proc_vtbl;
    const BloodIProcessContextRequirementsVtbl *ctxreq_vtbl;
    const void                                 *ctrl_vtbl;
    const BloodIMidiMapping2Vtbl               *midi2_vtbl;
    const BloodIMidiMappingVtbl                *midi1_vtbl;
    const BloodIUnitInfoVtbl                   *unit_vtbl;
    /* Last value of each MIDI controller parameter (see VST3_CC_PARAM_COUNT), stored atomically as
     * IEEE-754 float32 bits, or NULL. */
    blood_vst3_u32_t                           *cc_norm;
    uint32_t                                    ref_count;
    uint32_t                                    plugin_index;
    const BloodPluginProfile                   *profile;
    BloodInstanceHandlesV1                      handles;
    double                                      sample_rate;
    uint32_t                                    max_block;
    int32_t                                     process_mode;
    bool                                        initialized;
    bool                                        active;
    BloodIComponentHandler                     *comp_handler;
    /* Latency the host last heard about (through getLatencySamples or a restart request), and the
     * main-thread timer that compares it with what the plugin reports now. */
    uint32_t                                    host_latency;
    /* State serial (`blood_dsp_v1_state_serial`), main thread only. The first value read, and
     * the first after a state load, is the baseline and tells the host nothing. */
    uint32_t                                    seen_state_serial;
    bool                                        state_serial_known;
    bool                                        latency_watch_on;
#if defined(__linux__)
    BloodIRunLoop                              *run_loop;
    BloodVst3TimerHandler                       timer_handler;
#else
    BloodMainTimer                              latency_timer;
#endif

    uint64_t                                    in_arr[BLOOD_SHIM_MAX_BUSES];
    uint64_t                                    out_arr[BLOOD_SHIM_MAX_BUSES];
    bool                                        in_bus_active[BLOOD_SHIM_MAX_BUSES];
    bool                                        out_bus_active[BLOOD_SHIM_MAX_BUSES];
    bool                                        event_in_active;
    bool                                        event_out_active;

    BloodInF32ChanV1                            in_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodOutF32ChanV1                           out_chs[BLOOD_SHIM_MAX_BUSES][BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodAudioBusPtrsV1                         in_buses[BLOOD_SHIM_MAX_BUSES];
    BloodAudioBusPtrsV1                         out_buses[BLOOD_SHIM_MAX_BUSES];
    BloodEventV1                                in_events[VST3_MAX_EVENTS];
    BloodEventV1                                out_events[VST3_MAX_EVENTS];
    uint8_t                                     out_sysex[VST3_SYSEX_CAP];
#if defined(_WIN32)
    CRITICAL_SECTION                            shared_cs;
#else
    pthread_mutex_t                             shared_mutex;
#endif
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    uint32_t                                    gui_midi_ring[VST3_GUI_RING_CAP];
    blood_vst3_u32_t                            gui_midi_w;
    blood_vst3_u32_t                            gui_midi_r;
    uint32_t                                   *gui_param_ids;
    blood_vst3_u32_t                           *gui_param_gesturing;
    blood_vst3_u32_t                           *gui_param_echo_armed;
    blood_vst3_u32_t                           *gui_param_ctrl_echo_armed;
    blood_vst3_u32_t                           *gui_param_host_active;
    blood_vst3_u64_t                           *gui_param_last_ui_bits;
    blood_vst3_u64_t                           *gui_param_host_val_bits;
#endif
} BloodDirectVst3;

static BloodDirectVst3 *from_proc(void *p)   { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, proc_vtbl)); }
static BloodDirectVst3 *from_ctxreq(void *p) { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, ctxreq_vtbl)); }
static BloodDirectVst3 *from_ctrl(void *p)   { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, ctrl_vtbl)); }
static BloodDirectVst3 *from_midi2(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, midi2_vtbl)); }
static BloodDirectVst3 *from_midi1(void *p)  { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, midi1_vtbl)); }
static BloodDirectVst3 *from_unit(void *p)   { return (BloodDirectVst3 *)((uint8_t *)p - offsetof(BloodDirectVst3, unit_vtbl)); }

static bool vst3_midi_cc_in(const BloodPluginProfile *pr) {
    return pr->in_bus_count == 0u && pr->out_bus_count == 0u && pr->has_note_in && pr->has_note_out;
}

/* True when `id` is one of the MIDI controller parameters; gives its channel and controller. */
static bool vst3_cc_param(const BloodDirectVst3 *d, uint32_t id, uint32_t *ch, uint32_t *ctl) {
    if (!d->cc_norm || id < VST3_CC_PARAM_BASE || id >= VST3_CC_PARAM_BASE + VST3_CC_PARAM_COUNT) return false;
    uint32_t k = id - VST3_CC_PARAM_BASE;
    if (ch) *ch = k / VST3_CC_PER_CHANNEL;
    if (ctl) *ctl = k % VST3_CC_PER_CHANNEL;
    return true;
}

/* The MIDI message a controller parameter change stands for. */
static void vst3_cc_to_midi(uint32_t ch, uint32_t ctl, double norm, uint8_t out[3]) {
    norm = vst3_clamp01(norm);
    uint32_t v7 = (uint32_t)llround(norm * 127.0);
    if (ctl < 128u) {
        out[0] = (uint8_t)(0xB0u | ch); out[1] = (uint8_t)ctl; out[2] = (uint8_t)v7;
    } else if (ctl == 128u) {
        out[0] = (uint8_t)(0xD0u | ch); out[1] = (uint8_t)v7; out[2] = 0u;
    } else if (ctl == 129u) {
        uint32_t v14 = (uint32_t)llround(norm * 16383.0);
        out[0] = (uint8_t)(0xE0u | ch); out[1] = (uint8_t)(v14 & 0x7Fu); out[2] = (uint8_t)((v14 >> 7) & 0x7Fu);
    } else {
        out[0] = (uint8_t)(0xC0u | ch); out[1] = (uint8_t)v7; out[2] = 0u;
    }
}

static inline void vst3_lock(BloodDirectVst3 *d) {
    BLOOD_RT_THREAD_ENTER();
#if defined(_WIN32)
    if (d) EnterCriticalSection(&d->shared_cs);
#else
    if (d) pthread_mutex_lock(&d->shared_mutex);
#endif
}

static inline void vst3_unlock(BloodDirectVst3 *d) {
#if defined(_WIN32)
    if (d) LeaveCriticalSection(&d->shared_cs);
#else
    if (d) pthread_mutex_unlock(&d->shared_mutex);
#endif
}

static void vst3_set_handler_ref(BloodDirectVst3 *d, BloodIComponentHandler *h) {
    if (!d || d->comp_handler == h) return;
    if (h && h->vtbl && h->vtbl->base.addRef) {
        h->vtbl->base.addRef(h);
    }
    BloodIComponentHandler *old = d->comp_handler;
    d->comp_handler = h;
    if (old && old->vtbl && old->vtbl->base.release) {
        old->vtbl->base.release(old);
    }
}

/*
 * Main thread, about 8 times a second: tells the host when the plugin's latency is no longer the
 * value the host has. The getter takes the shared handle, so this never runs on the audio thread.
 * VST3 has no flag for the tail: hosts call getTailSamples, which asks the plugin every time.
 */
/* Main thread: tells the host the state has unsaved changes when the plugin's state serial moved. */
static void vst3_check_state_dirty_main(BloodDirectVst3 *d) {
    if (!d->handles.shared_handle) return;
    vst3_lock(d);
    uint32_t serial = blood_dsp_v1_state_serial(d->handles.shared_handle);
    vst3_unlock(d);
    if (serial == BLOOD_STATE_SERIAL_UNKNOWN) return;
    if (!d->state_serial_known) {
        d->state_serial_known = true;
        d->seen_state_serial = serial;
        return;
    }
    if (serial == d->seen_state_serial) return;
    d->seen_state_serial = serial;
    BloodIComponentHandler *h = d->comp_handler;
    void *h2v = NULL;
    if (!h || !h->vtbl || !h->vtbl->base.queryInterface
        || h->vtbl->base.queryInterface(h, kIComponentHandler2IID, &h2v) != BLOOD_K_OK || !h2v) return;
    BloodIComponentHandler2 *h2 = (BloodIComponentHandler2 *)h2v;
    if (h2->vtbl && h2->vtbl->setDirty) h2->vtbl->setDirty(h2, 1u);
    if (h2->vtbl && h2->vtbl->base.release) h2->vtbl->base.release(h2);
}

static void vst3_check_latency_main(void *user) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)user;
    if (!d || !d->initialized) return;
    vst3_check_state_dirty_main(d);
    BloodIComponentHandler *h = d->comp_handler;
    if (!h || !h->vtbl || !h->vtbl->restartComponent) return;
    vst3_lock(d);
    uint32_t lat = d->handles.shared_handle
        ? blood_dsp_v1_latency_samples(d->handles.shared_handle) : d->host_latency;
    vst3_unlock(d);
    if (lat == d->host_latency) return;
    d->host_latency = lat;
    h->vtbl->restartComponent(h, BLOOD_VST3_RESTART_LATENCY_CHANGED);
}

#if defined(__linux__)
static blood_tresult BLOOD_VST3_API th_qi(void *s, const blood_tuid iid, void **obj) {
    if (!obj) return BLOOD_K_INVALID_ARG;
    if (tuid_eq(iid, kFUnknownIID) || tuid_eq(iid, kITimerHandlerIID)) {
        *obj = s;
        return BLOOD_K_OK;
    }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}
/* Lives inside the plugin instance, which unregisters it before it goes away. */
static uint32_t BLOOD_VST3_API th_ar(void *s) { (void)s; return 2u; }
static uint32_t BLOOD_VST3_API th_rl(void *s) { (void)s; return 1u; }
static void BLOOD_VST3_API th_on_timer(void *s) {
    BloodVst3TimerHandler *t = (BloodVst3TimerHandler *)s;
    if (t) vst3_check_latency_main(t->owner);
}
static const BloodITimerHandlerVtbl kTimerHandlerVtbl = { { th_qi, th_ar, th_rl }, th_on_timer };

/* `unknown` is the host context of initialize() or the IPlugFrame of the editor. */
static void vst3_latency_watch_start_linux(BloodDirectVst3 *d, void *unknown) {
    if (!d || d->latency_watch_on || !unknown) return;
    const BloodFUnknownVtbl *uv = *(const BloodFUnknownVtbl *const *)unknown;
    void *rl = NULL;
    if (!uv || !uv->queryInterface || uv->queryInterface(unknown, kIRunLoopIID, &rl) != BLOOD_K_OK || !rl) return;
    BloodIRunLoop *loop = (BloodIRunLoop *)rl;
    d->timer_handler.vtbl = &kTimerHandlerVtbl;
    d->timer_handler.owner = d;
    if (loop->vtbl && loop->vtbl->registerTimer
        && loop->vtbl->registerTimer(loop, &d->timer_handler, (uint64_t)BLOOD_VST3_LATENCY_POLL_MS) == BLOOD_K_OK) {
        d->run_loop = loop;
        d->latency_watch_on = true;
    } else if (loop->vtbl && loop->vtbl->base.release) {
        loop->vtbl->base.release(loop);
    }
}
#endif

static void vst3_latency_watch_start(BloodDirectVst3 *d, void *host_context) {
    if (!d || d->latency_watch_on) return;
#if defined(__linux__)
    vst3_latency_watch_start_linux(d, host_context);
#else
    (void)host_context;
    d->latency_watch_on = blood_main_timer_start(
        &d->latency_timer, BLOOD_VST3_LATENCY_POLL_MS, vst3_check_latency_main, d
    );
#endif
}

static void vst3_latency_watch_stop(BloodDirectVst3 *d) {
    if (!d || !d->latency_watch_on) return;
    d->latency_watch_on = false;
#if defined(__linux__)
    BloodIRunLoop *loop = d->run_loop;
    d->run_loop = NULL;
    if (loop && loop->vtbl) {
        if (loop->vtbl->unregisterTimer) loop->vtbl->unregisterTimer(loop, &d->timer_handler);
        if (loop->vtbl->base.release) loop->vtbl->base.release(loop);
    }
#else
    blood_main_timer_stop(&d->latency_timer);
#endif
}

static uint32_t BLOOD_VST3_API inst_add_ref(BloodDirectVst3 *d) { return ++d->ref_count; }

static uint32_t BLOOD_VST3_API inst_release(BloodDirectVst3 *d) {
    if (d->ref_count > 1u) return --d->ref_count;
    vst3_latency_watch_stop(d);
    vst3_set_handler_ref(d, NULL);
    vst3_lock(d);
    if (d->active) {
        blood_dsp_v1_deactivate(&d->handles);
        d->active = false;
    }
    if (d->handles.shared_handle != 0 || d->handles.audio_handle != 0) {
#if BLOOD_DIRECT_VST3_GUI_ENABLED
#if defined(__APPLE__)
        if (d->handles.shared_handle != 0) blood_clap_gui_mac_drop_frame_cache(d->handles.shared_handle);
#elif defined(_WIN32)
        if (d->handles.shared_handle != 0) blood_clap_gui_win_drop_frame_cache(d->handles.shared_handle);
#elif defined(__linux__)
        if (d->handles.shared_handle != 0) blood_clap_gui_linux_drop_frame_cache(d->handles.shared_handle);
#endif
#endif
        blood_dsp_v1_destroy(&d->handles);
        d->handles.shared_handle = 0;
        d->handles.audio_handle = 0;
    }
    vst3_unlock(d);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    free(d->gui_param_ids);
    free((void *)d->gui_param_gesturing);
    free((void *)d->gui_param_echo_armed);
    free((void *)d->gui_param_ctrl_echo_armed);
    free((void *)d->gui_param_host_active);
    free((void *)d->gui_param_last_ui_bits);
    free((void *)d->gui_param_host_val_bits);
#endif
    free((void *)d->cc_norm);
#if defined(_WIN32)
    DeleteCriticalSection(&d->shared_cs);
#else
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
    if (tuid_eq(iid, kIProcessContextReqIID)) {
        *obj = &d->ctxreq_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (tuid_eq(iid, kIEditControllerIID)) {
        *obj = &d->ctrl_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (tuid_eq(iid, kIMidiMapping2IID)) {
        *obj = &d->midi2_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (d->cc_norm && tuid_eq(iid, kIMidiMappingIID)) {
        *obj = &d->midi1_vtbl; inst_add_ref(d); return BLOOD_K_OK;
    }
    if (d->cc_norm && tuid_eq(iid, kIUnitInfoIID)) {
        *obj = &d->unit_vtbl; inst_add_ref(d); return BLOOD_K_OK;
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

/* --- Optional cross-platform IPlugView (macOS NSView / Windows HWND / Linux X11) --- */
#if BLOOD_DIRECT_VST3_GUI_ENABLED
static void vst3_clear_gui_echo_guards(BloodDirectVst3 *d) {
    if (!d || !d->profile) return;
    for (uint32_t i = 0u; i < d->profile->param_count; ++i) {
        if (d->gui_param_echo_armed) {
            vst3_store_u32(&d->gui_param_echo_armed[i], 0u);
        }
        if (d->gui_param_ctrl_echo_armed) {
            vst3_store_u32(&d->gui_param_ctrl_echo_armed[i], 0u);
        }
    }
}

static bool vst3_should_filter_host_param_echo(BloodDirectVst3 *d, uint32_t u, double plain, bool is_ctrl_path) {
    if (!d || !d->profile || u >= d->profile->param_count) return false;
    if (!d->gui_param_gesturing || !d->gui_param_last_ui_bits) return false;

    /* While user is actively dragging this parameter in UI, suppress stale host echoes. */
    if (vst3_load_u32(&d->gui_param_gesturing[u]) != 0u) {
        return true;
    }

    blood_vst3_u32_t *armed = is_ctrl_path ? d->gui_param_ctrl_echo_armed : d->gui_param_echo_armed;
    if (armed && vst3_load_u32(&armed[u]) != 0u) {
        double last_ui = vst3_bits_to_f64(vst3_load_u64(&d->gui_param_last_ui_bits[u]));
        vst3_store_u32(&armed[u], 0u);
        if (fabs(plain - last_ui) <= vst3_param_tol(&d->profile->params[u])) {
            return true;
        }
    }
    return false;
}

static void vst3_mark_host_params_active(
    BloodDirectVst3 *d,
    const BloodEventV1 *events,
    uint32_t count,
    bool active
) {
    if (!d || !events || count == 0u || !d->gui_param_host_active || !d->gui_param_host_val_bits) return;
    for (uint32_t i = 0u; i < count; ++i) {
        if (events[i].kind != BLOOD_EVT_PARAM_VALUE) continue;
        int32_t idx = vst3_find_param_index(d->profile, events[i].target_id);
        if (idx < 0 || (uint32_t)idx >= d->profile->param_count) continue;
        uint32_t u = (uint32_t)idx;
        if (active) {
            vst3_store_u64(&d->gui_param_host_val_bits[u], vst3_f64_to_bits(events[i].value));
            vst3_store_u32(&d->gui_param_host_active[u], 1u);
        } else {
            vst3_store_u32(&d->gui_param_host_active[u], 0u);
        }
    }
}

static void vst3_gui_midi_cb(void *user_data, uint8_t status, uint8_t d1, uint8_t d2) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)user_data;
    if (!d) return;
    uint32_t w = vst3_load_u32(&d->gui_midi_w);
    uint32_t r = vst3_load_u32(&d->gui_midi_r);
    if ((w - r) < VST3_GUI_RING_CAP) {
        d->gui_midi_ring[w & VST3_GUI_RING_MSK] =
            (uint32_t)status | ((uint32_t)d1 << 8) | ((uint32_t)d2 << 16);
        vst3_store_u32(&d->gui_midi_w, w + 1u);
    }
}

static void vst3_gui_param_cb(void *user_data, uint32_t kind, uint32_t param_id, double value) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)user_data;
    if (!d || !d->profile || !d->gui_param_gesturing || !d->gui_param_echo_armed
        || !d->gui_param_ctrl_echo_armed || !d->gui_param_last_ui_bits) {
        return;
    }
    int32_t idx = vst3_find_param_index(d->profile, param_id);
    if (idx < 0 || (uint32_t)idx >= d->profile->param_count) return;
    uint32_t u = (uint32_t)idx;
    const BloodParamMeta *pm = &d->profile->params[u];
    BloodIComponentHandler *h = d->comp_handler;

    if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN) {
        if (vst3_load_u32(&d->gui_param_gesturing[u]) != 0u) return;
        if (d->gui_param_host_active && d->gui_param_host_val_bits
            && vst3_load_u32(&d->gui_param_host_active[u]) != 0u) {
            double hv = vst3_bits_to_f64(vst3_load_u64(&d->gui_param_host_val_bits[u]));
            if (isfinite(value) && fabs(value - hv) <= vst3_param_tol(pm)) return;
        }
        vst3_store_u32(&d->gui_param_gesturing[u], 1u);
        if (h && h->vtbl && h->vtbl->beginEdit) {
            h->vtbl->beginEdit(h, param_id);
        }
    } else if (kind == BLOOD_CLAP_GUI_PARAM_VALUE) {
        if (vst3_load_u32(&d->gui_param_gesturing[u]) == 0u) return;
        if (!isfinite(value)) return;
        double plain = value;
        if (plain < pm->min_val) plain = pm->min_val;
        if (plain > pm->max_val) plain = pm->max_val;
        vst3_store_u64(&d->gui_param_last_ui_bits[u], vst3_f64_to_bits(plain));
        vst3_store_u32(&d->gui_param_echo_armed[u], 1u);
        vst3_store_u32(&d->gui_param_ctrl_echo_armed[u], 1u);
        if (h && h->vtbl && h->vtbl->performEdit) {
            h->vtbl->performEdit(h, param_id, vst3_plain_to_norm(pm, plain));
        }
    } else if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_END) {
        if (vst3_load_u32(&d->gui_param_gesturing[u]) == 0u) return;
        vst3_store_u32(&d->gui_param_gesturing[u], 0u);
        if (h && h->vtbl && h->vtbl->endEdit) {
            h->vtbl->endEdit(h, param_id);
        }
    }
}

static BloodVst3GuiHandle *vst3_platform_gui_create(BloodDirectVst3 *d) {
#if defined(__APPLE__)
    return blood_clap_gui_mac_create_ex(
        d->handles.shared_handle, &d->shared_mutex, d->profile->name,
        vst3_gui_midi_cb, d,
        d->gui_param_ids, d->gui_param_ids ? d->profile->param_count : 0u,
        vst3_gui_param_cb, d
    );
#elif defined(_WIN32)
    return blood_clap_gui_win_create_ex(
        d->handles.shared_handle, &d->shared_cs, d->profile->name,
        vst3_gui_midi_cb, d,
        d->gui_param_ids, d->gui_param_ids ? d->profile->param_count : 0u,
        vst3_gui_param_cb, d
    );
#elif defined(__linux__)
    return blood_clap_gui_linux_create_ex(
        d->handles.shared_handle, &d->shared_mutex, d->profile->name,
        vst3_gui_midi_cb, d,
        d->gui_param_ids, d->gui_param_ids ? d->profile->param_count : 0u,
        vst3_gui_param_cb, d
    );
#endif
}

static void vst3_platform_gui_destroy(BloodVst3GuiHandle *gui) {
#if defined(__APPLE__)
    blood_clap_gui_mac_destroy(gui);
#elif defined(_WIN32)
    blood_clap_gui_win_destroy(gui);
#elif defined(__linux__)
    blood_clap_gui_linux_destroy(gui);
#endif
}

static bool vst3_platform_gui_set_parent(BloodVst3GuiHandle *gui, void *parent) {
#if defined(__APPLE__)
    return blood_clap_gui_mac_set_parent(gui, parent);
#elif defined(_WIN32)
    return blood_clap_gui_win_set_parent(gui, parent);
#elif defined(__linux__)
    return blood_clap_gui_linux_set_parent(gui, (unsigned long)(uintptr_t)parent);
#endif
}

static void vst3_platform_gui_hide(BloodVst3GuiHandle *gui) {
#if defined(__APPLE__)
    blood_clap_gui_mac_hide(gui);
#elif defined(_WIN32)
    blood_clap_gui_win_hide(gui);
#elif defined(__linux__)
    blood_clap_gui_linux_hide(gui);
#endif
}

static bool vst3_platform_gui_get_size(BloodVst3GuiHandle *gui, uint32_t *w, uint32_t *h) {
#if defined(__APPLE__)
    return blood_clap_gui_mac_get_size(gui, w, h);
#elif defined(_WIN32)
    return blood_clap_gui_win_get_size(gui, w, h);
#elif defined(__linux__)
    return blood_clap_gui_linux_get_size(gui, w, h);
#endif
}

static bool vst3_platform_gui_get_logical_size(BloodVst3GuiHandle *gui, uint32_t *w, uint32_t *h) {
#if defined(__APPLE__)
    return blood_clap_gui_mac_get_logical_size(gui, w, h);
#elif defined(_WIN32)
    return blood_clap_gui_win_get_logical_size(gui, w, h);
#elif defined(__linux__)
    return blood_clap_gui_linux_get_logical_size(gui, w, h);
#endif
}

static bool vst3_platform_gui_set_size(BloodVst3GuiHandle *gui, uint32_t w, uint32_t h) {
#if defined(__APPLE__)
    return blood_clap_gui_mac_set_size(gui, w, h);
#elif defined(_WIN32)
    return blood_clap_gui_win_set_size(gui, w, h);
#elif defined(__linux__)
    return blood_clap_gui_linux_set_size(gui, w, h);
#endif
}

typedef struct BloodDirectPlugView {
    const BloodIPlugViewVtbl *vtbl;
    uint32_t                  ref_count;
    BloodDirectVst3          *owner;
    BloodVst3GuiHandle       *gui;
    void                     *frame;
    uint32_t                  logical_w;
    uint32_t                  logical_h;
    uint32_t                  cur_w;
    uint32_t                  cur_h;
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
    if (v->gui) { vst3_platform_gui_destroy(v->gui); v->gui = NULL; }
    if (v->owner) { inst_release(v->owner); v->owner = NULL; }
    free(v);
    return 0u;
}
static blood_tresult BLOOD_VST3_API pv_supported(void *s, const char *type) {
    (void)s;
    return (type && strcmp(type, BLOOD_VST3_PLATFORM_TYPE) == 0) ? BLOOD_K_OK : BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API pv_attached(void *s, void *parent, const char *type) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!parent || !type || strcmp(type, BLOOD_VST3_PLATFORM_TYPE) != 0 || !v->gui) return BLOOD_K_INVALID_ARG;
    return vst3_platform_gui_set_parent(v->gui, parent) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}
static blood_tresult BLOOD_VST3_API pv_removed(void *s) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (v->gui) vst3_platform_gui_hide(v->gui);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_wheel(void *s, float d) { (void)s; (void)d; return BLOOD_K_FALSE; }
static blood_tresult BLOOD_VST3_API pv_key(void *s, blood_char16 k, int16_t kc, int16_t m) { (void)s; (void)k; (void)kc; (void)m; return BLOOD_K_FALSE; }
static blood_tresult BLOOD_VST3_API pv_get_size(void *s, BloodViewRect *r) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!v || !r || !v->gui) return BLOOD_K_INVALID_ARG;
    uint32_t w = v->cur_w, h = v->cur_h;
    if (!vst3_platform_gui_get_size(v->gui, &w, &h) || w == 0u || h == 0u) return BLOOD_K_INTERNAL_ERR;
    v->cur_w = w;
    v->cur_h = h;
    r->left = 0; r->top = 0; r->right = (int32_t)w; r->bottom = (int32_t)h;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_on_size(void *s, BloodViewRect *newSize) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!v || !v->gui || !newSize) return BLOOD_K_INVALID_ARG;
    int32_t w = newSize->right - newSize->left;
    int32_t h = newSize->bottom - newSize->top;
    if (w <= 0 || h <= 0) return BLOOD_K_INVALID_ARG;
    if (!vst3_platform_gui_set_size(v->gui, (uint32_t)w, (uint32_t)h)) {
        return BLOOD_K_INTERNAL_ERR;
    }
    v->cur_w = (uint32_t)w;
    v->cur_h = (uint32_t)h;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_focus(void *s, uint8_t st) { (void)s; (void)st; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API pv_frame(void *s, void *f) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (v) v->frame = f;
#if defined(__linux__)
    /* Hosts that offer no run loop through the host context offer it on the plug frame. */
    if (v && f) vst3_latency_watch_start(v->owner, f);
#endif
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API pv_can_resize(void *s) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    return (v && v->gui) ? BLOOD_K_TRUE : BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API pv_check(void *s, BloodViewRect *rect) {
    BloodDirectPlugView *v = (BloodDirectPlugView *)s;
    if (!v || !v->gui || !rect) return BLOOD_K_INVALID_ARG;
    uint32_t lw = v->logical_w, lh = v->logical_h;
    if (lw == 0u || lh == 0u) {
        if (!vst3_platform_gui_get_logical_size(v->gui, &lw, &lh) || lw == 0u || lh == 0u) {
            return BLOOD_K_INTERNAL_ERR;
        }
        v->logical_w = lw;
        v->logical_h = lh;
    }

    int32_t raw_w = rect->right - rect->left;
    int32_t raw_h = rect->bottom - rect->top;
    if (raw_w <= 0 && raw_h <= 0) {
        rect->right  = rect->left + (int32_t)lw;
        rect->bottom = rect->top  + (int32_t)lh;
        return BLOOD_K_OK;
    }

    uint32_t min_w = (uint32_t)((double)lw * 0.6 + 0.5);
    uint32_t max_w = (uint32_t)((double)lw * 1.6 + 0.5);
    if (min_w < 1u) min_w = 1u;
    if (max_w < min_w) max_w = min_w;

    /* Preserve exact quantized aspect-locked rects verbatim (strict idempotency). */
    if (raw_w > 0 && raw_h > 0 && (uint32_t)raw_w >= min_w && (uint32_t)raw_w <= max_w) {
        uint32_t exp_h = (uint32_t)((double)(uint32_t)raw_w * (double)lh / (double)lw + 0.5);
        if (exp_h < 1u) exp_h = 1u;
        if ((uint32_t)raw_h == exp_h) {
            return BLOOD_K_OK;
        }
    }

    uint32_t cw = (v->cur_w > 0u) ? v->cur_w : lw;
    uint32_t ch = (v->cur_h > 0u) ? v->cur_h : lh;
    (void)vst3_platform_gui_get_size(v->gui, &cw, &ch);

    double scale = 1.0;
    if (raw_w <= 0) {
        scale = (double)raw_h / (double)lh;
    } else if (raw_h <= 0) {
        scale = (double)raw_w / (double)lw;
    } else {
        double sx = (double)raw_w / (double)lw;
        double sy = (double)raw_h / (double)lh;
        double dx = fabs((double)raw_w - (double)cw) / (double)lw;
        double dy = fabs((double)raw_h - (double)ch) / (double)lh;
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

    uint32_t nw = (uint32_t)((double)lw * scale + 0.5);
    if (nw < min_w) nw = min_w;
    if (nw > max_w) nw = max_w;
    uint32_t nh = (uint32_t)((double)nw * (double)lh / (double)lw + 0.5);
    if (nh < 1u) nh = 1u;

    rect->right  = rect->left + (int32_t)nw;
    rect->bottom = rect->top  + (int32_t)nh;
    return BLOOD_K_OK;
}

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
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    vst3_latency_watch_start(d, ctx); /* initialize() is called on the UI thread */
    vst3_lock(d);
    if (d->initialized) { vst3_unlock(d); return BLOOD_K_OK; }
    if (blood_dsp_v1_create(d->plugin_index, &d->handles) != BLOOD_OK) {
        vst3_unlock(d);
        return BLOOD_K_INTERNAL_ERR;
    }
    d->initialized = true;
    vst3_unlock(d);
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API comp_term(void *s) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    vst3_latency_watch_stop(d);
    vst3_set_handler_ref(d, NULL);
    vst3_lock(d);
    if (d->active) { blood_dsp_v1_deactivate(&d->handles); d->active = false; }
    if (d->handles.shared_handle || d->handles.audio_handle) {
#if BLOOD_DIRECT_VST3_GUI_ENABLED
#if defined(__APPLE__)
        if (d->handles.shared_handle != 0) blood_clap_gui_mac_drop_frame_cache(d->handles.shared_handle);
#elif defined(_WIN32)
        if (d->handles.shared_handle != 0) blood_clap_gui_win_drop_frame_cache(d->handles.shared_handle);
#elif defined(__linux__)
        if (d->handles.shared_handle != 0) blood_clap_gui_linux_drop_frame_cache(d->handles.shared_handle);
#endif
#endif
        blood_dsp_v1_destroy(&d->handles);
        d->handles.shared_handle = 0;
        d->handles.audio_handle = 0;
    }
    d->initialized = false;
    vst3_unlock(d);
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API comp_get_ctrl_cid(void *s, blood_tuid cid) {
    (void)s;
    if (cid) memset(cid, 0, 16);
    return BLOOD_K_NOT_IMPL;
}

static blood_tresult BLOOD_VST3_API comp_set_io_mode(void *s, int32_t mode) { (void)s; (void)mode; return BLOOD_K_OK; }

/* A note effect has no audio buses. VST3 has no such plugin kind, and Ableton Live refuses a VST3
 * without an audio output, so one stereo output is declared and kept silent, and the class is
 * listed as an instrument. The core never sees that bus. */
static bool vst3_silent_out(const BloodPluginProfile *pr) {
    return pr->in_bus_count == 0u && pr->out_bus_count == 0u && pr->has_note_out;
}

static const char *vst3_sub_categories(const BloodPluginProfile *pr) {
    if (vst3_silent_out(pr)) return "Instrument";
    return pr->vst3_features ? pr->vst3_features : "Fx";
}

static int32_t BLOOD_VST3_API comp_get_bus_count(void *s, int32_t type, int32_t dir) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (type == 0 && vst3_silent_out(d->profile)) return (dir == 0) ? 0 : 1;
    if (type == 0) {
        uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
        if (cnt > BLOOD_SHIM_MAX_BUSES) cnt = BLOOD_SHIM_MAX_BUSES;
        return (int32_t)cnt;
    }
    if (type == 1) return (dir == 0) ? (d->profile->has_note_in ? 1 : 0) : (d->profile->has_note_out ? 1 : 0);
    return 0;
}

static blood_tresult BLOOD_VST3_API comp_get_bus_info(void *s, int32_t type, int32_t dir, int32_t idx, BloodBusInfo *info) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!info || idx < 0 || (dir != 0 && dir != 1)) return BLOOD_K_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    info->mediaType = type;
    info->direction = dir;
    if (type == 0 && vst3_silent_out(d->profile)) {
        if (dir != 1 || idx != 0) return BLOOD_K_INVALID_ARG;
        info->channelCount = 2;
        info->busType = 0;
        info->flags = 1u;
        ascii_to_utf16(info->name, 128, "Output");
        return BLOOD_K_OK;
    }
    if (type == 0) {
        const BloodAudioBusMeta *buses = (dir == 0) ? d->profile->in_buses : d->profile->out_buses;
        uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
        if (cnt > BLOOD_SHIM_MAX_BUSES) cnt = BLOOD_SHIM_MAX_BUSES;
        if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
        uint64_t arr = (dir == 0) ? d->in_arr[idx] : d->out_arr[idx];
        uint32_t ch = vst3_popcount64(arr);
        info->channelCount = (int32_t)(ch > 0u ? ch : buses[idx].channel_count);
        info->busType = buses[idx].is_main ? 0 : 1;
        info->flags = buses[idx].is_main ? 1u : (buses[idx].is_optional ? 0u : 1u);
        ascii_to_utf16(info->name, 128, buses[idx].name ? buses[idx].name : "Audio");
        return BLOOD_K_OK;
    }
    if (type == 1 && idx == 0) {
        bool has = (dir == 0) ? d->profile->has_note_in : d->profile->has_note_out;
        if (!has) return BLOOD_K_INVALID_ARG;
        info->channelCount = 16;
        info->busType = 0;
        info->flags = 1u;
        ascii_to_utf16(info->name, 128, dir == 0 ? "Event In" : "Event Out");
        return BLOOD_K_OK;
    }
    return BLOOD_K_INVALID_ARG;
}

static blood_tresult BLOOD_VST3_API comp_get_routing(void *s, void *a, void *b) { (void)s; (void)a; (void)b; return BLOOD_K_NOT_IMPL; }

static blood_tresult BLOOD_VST3_API comp_activate_bus(void *s, int32_t type, int32_t dir, int32_t idx, uint8_t state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (idx < 0 || (dir != 0 && dir != 1)) return BLOOD_K_INVALID_ARG;
    if (type == 0 && vst3_silent_out(d->profile)) {
        return (dir == 1 && idx == 0) ? BLOOD_K_OK : BLOOD_K_INVALID_ARG;
    }
    if (type == 0) {
        uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
        if (cnt > BLOOD_SHIM_MAX_BUSES) cnt = BLOOD_SHIM_MAX_BUSES;
        if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
        if (dir == 0) d->in_bus_active[idx] = (state != 0u);
        else          d->out_bus_active[idx] = (state != 0u);
        return BLOOD_K_OK;
    }
    if (type == 1 && idx == 0) {
        bool has = (dir == 0) ? d->profile->has_note_in : d->profile->has_note_out;
        if (!has) return BLOOD_K_INVALID_ARG;
        if (dir == 0) d->event_in_active = (state != 0u);
        else          d->event_out_active = (state != 0u);
        return BLOOD_K_OK;
    }
    return BLOOD_K_INVALID_ARG;
}

static blood_tresult BLOOD_VST3_API comp_set_active(void *s, uint8_t state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    vst3_lock(d);
    if (!d->handles.audio_handle || !d->handles.shared_handle) {
        vst3_unlock(d);
        return BLOOD_K_INTERNAL_ERR;
    }
    if (state && !d->active) {
        uint32_t in_ch = 0u;
        uint32_t out_ch = 0u;
        if (d->profile->in_bus_count > 0u) {
            uint32_t c = vst3_popcount64(d->in_arr[0]);
            in_ch = c > 0u ? c : d->profile->in_buses[0].channel_count;
        }
        if (d->profile->out_bus_count > 0u) {
            uint32_t c = vst3_popcount64(d->out_arr[0]);
            out_ch = c > 0u ? c : d->profile->out_buses[0].channel_count;
        }
        BloodChannelPairConfigV1 layout = { in_ch, out_ch };
        double sr = d->sample_rate > 0.0 ? d->sample_rate : 48000.0;
        uint32_t mb = d->max_block > 0u ? d->max_block : 1024u;
        if (blood_dsp_v1_activate(&d->handles, sr, 1u, mb, &layout) != BLOOD_OK) {
            vst3_unlock(d);
            return BLOOD_K_INTERNAL_ERR;
        }
        blood_dsp_v1_set_render_mode(&d->handles, d->process_mode == 2 ? BLOOD_RENDER_OFFLINE : BLOOD_RENDER_REALTIME);
        d->active = true;
    } else if (!state && d->active) {
        blood_dsp_v1_deactivate(&d->handles);
        d->active = false;
    }
    vst3_unlock(d);
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API comp_set_state(void *s, void *state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!state) return BLOOD_K_INVALID_ARG;
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    vst3_clear_gui_echo_guards(d);
#endif
    vst3_lock(d);
    if (!d->handles.shared_handle) { vst3_unlock(d); return BLOOD_K_INVALID_ARG; }
    BloodStreamV1 bs = { state, vst3_ibstream_read, NULL };
    int32_t rc = blood_dsp_v1_state_load(&d->handles, &bs, 0u);
    d->state_serial_known = false; /* a loaded state is the new baseline, not an unsaved change */
    vst3_unlock(d);
    return (rc == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_FALSE;
}

static blood_tresult BLOOD_VST3_API comp_get_state(void *s, void *state) {
    BloodDirectVst3 *d = (BloodDirectVst3 *)s;
    if (!state) return BLOOD_K_INVALID_ARG;
    vst3_lock(d);
    if (!d->handles.shared_handle) { vst3_unlock(d); return BLOOD_K_INVALID_ARG; }
    BloodStreamV1 bs = { state, NULL, vst3_ibstream_write };
    int32_t rc = blood_dsp_v1_state_save(d->handles.shared_handle, &bs, 0u);
    vst3_unlock(d);
    return (rc == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}

static const BloodIComponentVtbl kCompVtbl = {
    { comp_qi, comp_ar, comp_rl },
    comp_init, comp_term, comp_get_ctrl_cid, comp_set_io_mode,
    comp_get_bus_count, comp_get_bus_info, comp_get_routing,
    comp_activate_bus, comp_set_active, comp_set_state, comp_get_state
};

/* --- IProcessContextRequirements vtable --- */
static blood_tresult BLOOD_VST3_API ctxreq_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_ctxreq(s), iid, o); }
static uint32_t      BLOOD_VST3_API ctxreq_ar(void *s) { return inst_add_ref(from_ctxreq(s)); }
static uint32_t      BLOOD_VST3_API ctxreq_rl(void *s) { return inst_release(from_ctxreq(s)); }
static uint32_t      BLOOD_VST3_API ctxreq_get(void *s) {
    (void)s;
    /* kNeedContinousTimeSamples | kNeedProjectTimeMusic | kNeedBarPositionMusic |
     * kNeedCycleMusic | kNeedTempo | kNeedTimeSignature | kNeedTransportState */
    return (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4) | (1u << 6) | (1u << 7) | (1u << 10);
}

static const BloodIProcessContextRequirementsVtbl kCtxReqVtbl = {
    { ctxreq_qi, ctxreq_ar, ctxreq_rl },
    ctxreq_get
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

static bool vst3_bus_ch_allowed(
    const BloodPluginProfile *pr, bool is_in, uint32_t idx, uint32_t req_ch, uint32_t other_main_ch
) {
    const BloodAudioBusMeta *bus = is_in ? &pr->in_buses[idx] : &pr->out_buses[idx];
    if (req_ch == 0u) return bus->is_optional;
    if (req_ch > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) return false;
    if (req_ch == bus->channel_count) return true;
    if (idx == 0u && bus->is_main && pr->bus_config_count > 0u && pr->bus_configs) {
        for (uint32_t ci = 0u; ci < pr->bus_config_count; ++ci) {
            uint32_t cfg_in = pr->bus_configs[ci].main_in_channels;
            uint32_t cfg_out = pr->bus_configs[ci].main_out_channels;
            if (is_in && cfg_in == req_ch && (pr->out_bus_count == 0u || cfg_out == other_main_ch)) return true;
            if (!is_in && cfg_out == req_ch && (pr->in_bus_count == 0u || cfg_in == other_main_ch)) return true;
        }
    }
    return false;
}

static blood_tresult BLOOD_VST3_API proc_set_arr(void *s, uint64_t *in, int32_t ni, uint64_t *out, int32_t no) {
    BloodDirectVst3 *d = from_proc(s);
    const BloodPluginProfile *pr = d->profile;
    if (ni < 0 || no < 0) return BLOOD_K_INVALID_ARG;
    if (vst3_silent_out(pr)) {
        if (ni != 0 || no != 1 || !out) return BLOOD_K_FALSE;
        return (out[0] == 3u) ? BLOOD_K_OK : BLOOD_K_FALSE; /* stereo only */
    }
    uint32_t exp_in  = pr->in_bus_count > BLOOD_SHIM_MAX_BUSES ? BLOOD_SHIM_MAX_BUSES : pr->in_bus_count;
    uint32_t exp_out = pr->out_bus_count > BLOOD_SHIM_MAX_BUSES ? BLOOD_SHIM_MAX_BUSES : pr->out_bus_count;
    if ((uint32_t)ni != exp_in || (uint32_t)no != exp_out) return BLOOD_K_FALSE;
    if (ni > 0 && !in) return BLOOD_K_INVALID_ARG;
    if (no > 0 && !out) return BLOOD_K_INVALID_ARG;

    /* 0->0 MIDI-only processors (e.g. PathogenArp) accept empty arrangements cleanly */
    if (ni == 0 && no == 0) return BLOOD_K_OK;

    uint32_t main_in_ch  = (ni > 0) ? vst3_popcount64(in[0]) : 0u;
    uint32_t main_out_ch = (no > 0) ? vst3_popcount64(out[0]) : 0u;

    for (uint32_t i = 0u; i < exp_in; ++i) {
        uint32_t ch = vst3_popcount64(in[i]);
        if (!vst3_bus_ch_allowed(pr, true, i, ch, main_out_ch)) return BLOOD_K_FALSE;
    }
    for (uint32_t j = 0u; j < exp_out; ++j) {
        uint32_t ch = vst3_popcount64(out[j]);
        if (!vst3_bus_ch_allowed(pr, false, j, ch, main_in_ch)) return BLOOD_K_FALSE;
    }

    for (uint32_t i = 0u; i < exp_in; ++i) {
        d->in_arr[i] = in[i];
    }
    for (uint32_t j = 0u; j < exp_out; ++j) {
        d->out_arr[j] = out[j];
    }
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API proc_get_arr(void *s, int32_t dir, int32_t idx, uint64_t *arr) {
    BloodDirectVst3 *d = from_proc(s);
    if (!arr || idx < 0 || (dir != 0 && dir != 1)) return BLOOD_K_INVALID_ARG;
    if (vst3_silent_out(d->profile)) {
        if (dir != 1 || idx != 0) return BLOOD_K_INVALID_ARG;
        *arr = 3u; /* stereo */
        return BLOOD_K_OK;
    }
    uint32_t cnt = (dir == 0) ? d->profile->in_bus_count : d->profile->out_bus_count;
    if (cnt > BLOOD_SHIM_MAX_BUSES) cnt = BLOOD_SHIM_MAX_BUSES;
    if ((uint32_t)idx >= cnt) return BLOOD_K_INVALID_ARG;
    *arr = (dir == 0) ? d->in_arr[idx] : d->out_arr[idx];
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API proc_can_sz(void *s, int32_t sz) { (void)s; return (sz == 0) ? BLOOD_K_OK : BLOOD_K_FALSE; }

static uint32_t BLOOD_VST3_API proc_lat(void *s) {
    BloodDirectVst3 *d = from_proc(s);
    vst3_lock(d);
    uint32_t v = d->handles.shared_handle ? blood_dsp_v1_latency_samples(d->handles.shared_handle) : 0u;
    d->host_latency = v; /* what the host knows from now on */
    vst3_unlock(d);
    return v;
}

static uint32_t BLOOD_VST3_API proc_tail(void *s) {
    BloodDirectVst3 *d = from_proc(s);
    vst3_lock(d);
    uint32_t v = d->handles.shared_handle ? blood_dsp_v1_tail_samples(d->handles.shared_handle) : 0u;
    vst3_unlock(d);
    return v;
}

static blood_tresult BLOOD_VST3_API proc_setup(void *s, BloodProcessSetup *setup) {
    BloodDirectVst3 *d = from_proc(s);
    if (!setup) return BLOOD_K_INVALID_ARG;
    if (setup->symbolicSampleSize != 0) return BLOOD_K_FALSE;
    d->sample_rate  = setup->sampleRate;
    d->max_block    = (setup->maxSamplesPerBlock > 0) ? (uint32_t)setup->maxSamplesPerBlock : 1024u;
    d->process_mode = setup->processMode;
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API proc_set_proc(void *s, uint8_t st) {
    BloodDirectVst3 *d = from_proc(s);
    BLOOD_RT_THREAD_ENTER();
    if (!st && d->handles.audio_handle) blood_dsp_v1_reset(d->handles.audio_handle);
    return BLOOD_K_OK;
}

static void vst3_convert_transport(const BloodProcessContext *ctx, BloodTransportV1 *tr) {
    memset(tr, 0, sizeof(*tr));
    if (!ctx) return;
    uint32_t st = ctx->state;
    if (st & (1u << 1))  tr->flags |= BLOOD_TR_IS_PLAYING;
    if (st & (1u << 2))  tr->flags |= BLOOD_TR_IS_LOOP_ACTIVE;
    if (st & (1u << 3))  tr->flags |= BLOOD_TR_IS_RECORDING;
    if (st & (1u << 10)) { tr->flags |= BLOOD_TR_HAS_TEMPO; tr->tempo_bpm = ctx->tempo; }
    if (st & (1u << 9))  { tr->flags |= BLOOD_TR_HAS_BEATS_TIMELINE; tr->song_pos_beats = ctx->projectTimeMusic; }
    if (st & (1u << 11)) { tr->bar_start_beats = ctx->barPositionMusic; }
    if (st & (1u << 12)) { tr->loop_start_beats = ctx->cycleStartMusic; tr->loop_end_beats = ctx->cycleEndMusic; }
    if (st & (1u << 13)) {
        tr->flags |= BLOOD_TR_HAS_TIME_SIG;
        tr->tsig_num   = (ctx->timeSigNumerator > 0) ? (uint16_t)ctx->timeSigNumerator : 4u;
        tr->tsig_denom = (ctx->timeSigDenominator > 0) ? (uint16_t)ctx->timeSigDenominator : 4u;
    }
    if (ctx->sampleRate > 0.0) {
        tr->flags |= BLOOD_TR_HAS_SECONDS;
        tr->song_pos_seconds = (double)ctx->projectTimeSamples / ctx->sampleRate;
    }
}

static void vst3_emit_out_events(BloodIEventList *out, const BloodEventV1 *events, uint32_t count) {
    if (!out || !out->vtbl || !out->vtbl->addEvent || !events || count == 0u) return;
    for (uint32_t i = 0u; i < count; ++i) {
        const BloodEventV1 *e = &events[i];
        BloodVst3Event ve;
        memset(&ve, 0, sizeof(ve));
        ve.busIndex = 0;
        ve.sampleOffset = (int32_t)e->sample_offset;

        if (e->kind == BLOOD_EVT_NOTE_ON) {
            ve.type = BLOOD_VST3_EVT_NOTE_ON;
            ve.noteOn.channel  = (e->channel >= 0) ? e->channel : 0;
            ve.noteOn.pitch    = (e->key >= 0) ? e->key : 60;
            ve.noteOn.tuning   = 0.0f;
            ve.noteOn.velocity = (float)e->value;
            ve.noteOn.length   = 0;
            ve.noteOn.noteId   = e->note_id;
            out->vtbl->addEvent(out, &ve);
        } else if (e->kind == BLOOD_EVT_NOTE_OFF || e->kind == BLOOD_EVT_NOTE_END) {
            ve.type = BLOOD_VST3_EVT_NOTE_OFF;
            ve.noteOff.channel  = (e->channel >= 0) ? e->channel : 0;
            ve.noteOff.pitch    = (e->key >= 0) ? e->key : 60;
            ve.noteOff.velocity = (float)e->value;
            ve.noteOff.noteId   = e->note_id;
            ve.noteOff.tuning   = 0.0f;
            out->vtbl->addEvent(out, &ve);
        } else if (e->kind == BLOOD_EVT_MIDI_SYSEX && e->sysex_ptr && e->sysex_size > 0u) {
            ve.type = BLOOD_VST3_EVT_DATA;
            ve.data.type  = 0u; /* kMidiSysEx */
            ve.data.size  = e->sysex_size;
            ve.data.bytes = e->sysex_ptr;
            out->vtbl->addEvent(out, &ve);
        } else if (e->kind == BLOOD_EVT_MIDI1) {
            uint8_t st = e->midi_bytes[0];
            uint8_t hi = (uint8_t)(st & 0xF0u);
            int8_t  ch = (int8_t)(st & 0x0Fu);
            uint8_t d1 = (uint8_t)(e->midi_bytes[1] & 0x7Fu);
            uint8_t d2 = (uint8_t)(e->midi_bytes[2] & 0x7Fu);
            if (hi == 0x90u && d2 > 0u) {
                ve.type = BLOOD_VST3_EVT_NOTE_ON;
                ve.noteOn.channel  = ch;
                ve.noteOn.pitch    = d1;
                ve.noteOn.velocity = (float)d2 / 127.0f;
                ve.noteOn.noteId   = -1;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0x80u || (hi == 0x90u && d2 == 0u)) {
                ve.type = BLOOD_VST3_EVT_NOTE_OFF;
                ve.noteOff.channel  = ch;
                ve.noteOff.pitch    = d1;
                ve.noteOff.velocity = (float)d2 / 127.0f;
                ve.noteOff.noteId   = -1;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0xA0u) {
                ve.type = BLOOD_VST3_EVT_POLY_PRESSURE;
                ve.polyPressure.channel  = ch;
                ve.polyPressure.pitch    = d1;
                ve.polyPressure.pressure = (float)d2 / 127.0f;
                ve.polyPressure.noteId   = -1;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0xB0u) {
                ve.type = BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT;
                ve.midiCCOut.controlNumber = d1;
                ve.midiCCOut.channel       = ch;
                ve.midiCCOut.value         = (int8_t)d2;
                ve.midiCCOut.value2        = 0;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0xC0u) {
                ve.type = BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT;
                ve.midiCCOut.controlNumber = 130u; /* kCtrlProgramChange */
                ve.midiCCOut.channel       = ch;
                ve.midiCCOut.value         = (int8_t)d1;
                ve.midiCCOut.value2        = 0;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0xD0u) {
                ve.type = BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT;
                ve.midiCCOut.controlNumber = 128u; /* kAfterTouch */
                ve.midiCCOut.channel       = ch;
                ve.midiCCOut.value         = (int8_t)d1;
                ve.midiCCOut.value2        = 0;
                out->vtbl->addEvent(out, &ve);
            } else if (hi == 0xE0u) {
                ve.type = BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT;
                ve.midiCCOut.controlNumber = 129u; /* kPitchBend */
                ve.midiCCOut.channel       = ch;
                ve.midiCCOut.value         = (int8_t)d1;
                ve.midiCCOut.value2        = (int8_t)d2;
                out->vtbl->addEvent(out, &ve);
            }
        }
    }
}

/* Each VST3 parameter queue is independently time-ordered. */

static blood_tresult BLOOD_VST3_API proc_process(void *s, BloodProcessData *data) {
    BloodDirectVst3 *d = from_proc(s);
    if (!data || !d->handles.audio_handle) return BLOOD_K_OK;
    if (data->symbolicSampleSize != 0) return BLOOD_K_INVALID_ARG;
    BLOOD_RT_THREAD_ENTER();

    uint32_t ev_count = 0u;
    if (data->inputParameterChanges && data->inputParameterChanges->vtbl) {
        int32_t pcnt = data->inputParameterChanges->vtbl->getParameterCount(data->inputParameterChanges);
        for (int32_t i = 0; i < pcnt && ev_count < VST3_MAX_EVENTS; ++i) {
            BloodIParamValueQueue *q = data->inputParameterChanges->vtbl->getParameterData(data->inputParameterChanges, i);
            if (!q || !q->vtbl) continue;
            uint32_t pid = q->vtbl->getParameterId(q);
            int32_t pidx = vst3_find_param_index(d->profile, pid);
            uint32_t cc_ch = 0u, cc_ctl = 0u;
            if (pidx < 0 && vst3_cc_param(d, pid, &cc_ch, &cc_ctl)) {
                /* A MIDI controller the host mapped to its parameter: every point is one message. */
                int32_t cpts = q->vtbl->getPointCount(q);
                for (int32_t pi = 0; pi < cpts && ev_count < VST3_MAX_EVENTS; ++pi) {
                    int32_t off = 0;
                    double norm = 0.0;
                    if (q->vtbl->getPoint(q, pi, &off, &norm) != BLOOD_K_OK) continue;
                    norm = vst3_clamp01(norm);
                    BloodEventV1 *ev = &d->in_events[ev_count++];
                    memset(ev, 0, sizeof(*ev));
                    ev->kind = BLOOD_EVT_MIDI1;
                    ev->sample_offset = (off > 0) ? (uint32_t)off : 0u;
                    ev->note_id = -1;
                    ev->channel = (int16_t)cc_ch;
                    ev->key = -1;
                    vst3_cc_to_midi(cc_ch, cc_ctl, norm, ev->midi_bytes);
                    vst3_store_u32(&d->cc_norm[pid - VST3_CC_PARAM_BASE], vst3_f32_to_bits((float)norm));
                }
                continue;
            }
            if (pidx < 0) continue;
            const BloodParamMeta *pm = &d->profile->params[pidx];
            int32_t pts = q->vtbl->getPointCount(q);
            for (int32_t pi = 0; pi < pts && ev_count < VST3_MAX_EVENTS; ++pi) {
                int32_t off = 0;
                double norm = 0.0;
                if (q->vtbl->getPoint(q, pi, &off, &norm) == BLOOD_K_OK) {
                    double plain = vst3_norm_to_plain(pm, norm);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
                    if (vst3_should_filter_host_param_echo(d, (uint32_t)pidx, plain, false)) continue;
#endif
                    BloodEventV1 *ev = &d->in_events[ev_count++];
                    memset(ev, 0, sizeof(*ev));
                    ev->kind = BLOOD_EVT_PARAM_VALUE;
                    ev->sample_offset = (off > 0) ? (uint32_t)off : 0u;
                    ev->target_id = pid;
                    ev->note_id = -1;
                    ev->value = plain;
                }
            }
        }
    }

    if (data->inputEvents && data->inputEvents->vtbl) {
        int32_t ecnt = data->inputEvents->vtbl->getEventCount(data->inputEvents);
        for (int32_t i = 0; i < ecnt && ev_count < VST3_MAX_EVENTS; ++i) {
            BloodVst3Event ve;
            memset(&ve, 0, sizeof(ve));
            if (data->inputEvents->vtbl->getEvent(data->inputEvents, i, &ve) != BLOOD_K_OK) continue;
            BloodEventV1 *ev = &d->in_events[ev_count];
            memset(ev, 0, sizeof(*ev));
            ev->sample_offset = (ve.sampleOffset > 0) ? (uint32_t)ve.sampleOffset : 0u;
            ev->note_id = -1;
            if (ve.type == BLOOD_VST3_EVT_NOTE_ON) {
                ev->kind = BLOOD_EVT_NOTE_ON;
                ev->channel = ve.noteOn.channel;
                ev->key = ve.noteOn.pitch;
                ev->note_id = ve.noteOn.noteId;
                ev->value = (double)ve.noteOn.velocity;
                ev_count++;
            } else if (ve.type == BLOOD_VST3_EVT_NOTE_OFF) {
                ev->kind = BLOOD_EVT_NOTE_OFF;
                ev->channel = ve.noteOff.channel;
                ev->key = ve.noteOff.pitch;
                ev->note_id = ve.noteOff.noteId;
                ev->value = (double)ve.noteOff.velocity;
                ev_count++;
            } else if (ve.type == BLOOD_VST3_EVT_DATA && ve.data.type == 0u && ve.data.bytes && ve.data.size > 0u) {
                ev->kind = BLOOD_EVT_MIDI_SYSEX;
                ev->sysex_ptr = ve.data.bytes;
                ev->sysex_size = ve.data.size;
                ev_count++;
            } else if (ve.type == BLOOD_VST3_EVT_POLY_PRESSURE) {
                int32_t p7 = (int32_t)llround(vst3_clamp01((double)ve.polyPressure.pressure) * 127.0);
                ev->kind = BLOOD_EVT_MIDI1;
                ev->channel = ve.polyPressure.channel;
                ev->midi_bytes[0] = (uint8_t)(0xA0u | (uint8_t)(ve.polyPressure.channel & 0x0F));
                ev->midi_bytes[1] = (uint8_t)(ve.polyPressure.pitch & 0x7F);
                ev->midi_bytes[2] = (uint8_t)p7;
                ev_count++;
            }
        }
    }

#if BLOOD_DIRECT_VST3_GUI_ENABLED
    {
        uint32_t r = vst3_load_u32(&d->gui_midi_r);
        uint32_t w = vst3_load_u32(&d->gui_midi_w);
        while (r != w && ev_count < VST3_MAX_EVENTS) {
            uint32_t packed = d->gui_midi_ring[r & VST3_GUI_RING_MSK];
            ++r;
            BloodEventV1 *ev = &d->in_events[ev_count++];
            memset(ev, 0, sizeof(*ev));
            ev->kind = BLOOD_EVT_MIDI1;
            ev->note_id = -1;
            ev->channel = (int16_t)(packed & 0x0Fu);
            ev->midi_bytes[0] = (uint8_t)(packed & 0xFFu);
            ev->midi_bytes[1] = (uint8_t)((packed >> 8) & 0x7Fu);
            ev->midi_bytes[2] = (uint8_t)((packed >> 16) & 0x7Fu);
        }
        vst3_store_u32(&d->gui_midi_r, r);
    }
#endif

    blood_order_events(d->in_events, d->out_events, ev_count);
    if (data->numSamples <= 0) {
        if (ev_count > 0u) {
#if BLOOD_DIRECT_VST3_GUI_ENABLED
            vst3_mark_host_params_active(d, d->in_events, ev_count, true);
#endif
            blood_dsp_v1_flush(&d->handles, d->active ? 1u : 0u, d->in_events, ev_count);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
            vst3_mark_host_params_active(d, d->in_events, ev_count, false);
#endif
        }
        return BLOOD_K_OK;
    }

    uint32_t nib = 0u;
    if (data->inputs && data->numInputs > 0) {
        nib = (uint32_t)data->numInputs;
        if (nib > BLOOD_SHIM_MAX_BUSES) nib = BLOOD_SHIM_MAX_BUSES;
        for (uint32_t b = 0u; b < nib; ++b) {
            memset(&d->in_buses[b], 0, sizeof(d->in_buses[b]));
            uint32_t nc = (data->inputs[b].numChannels > 0) ? (uint32_t)data->inputs[b].numChannels : 0u;
            if (nc > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) nc = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
            if (nc > 0u && data->inputs[b].channelBuffers32) {
                for (uint32_t c = 0u; c < nc; ++c) {
                    d->in_chs[b][c].ptr = data->inputs[b].channelBuffers32[c];
                }
                d->in_buses[b].in_f32 = d->in_chs[b];
                d->in_buses[b].channel_count = nc;
            } else {
                d->in_buses[b].in_f32 = NULL;
                d->in_buses[b].channel_count = 0u;
            }
            d->in_buses[b].sample_bits = 32u;
            d->in_buses[b].constant_mask = data->inputs[b].silenceFlags;
        }
    }

    uint32_t nob = 0u;
    if (vst3_silent_out(d->profile)) {
        for (int32_t b = 0; data->outputs && b < data->numOutputs; ++b) {
            int32_t nc = data->outputs[b].numChannels;
            for (int32_t c = 0; c < nc && data->outputs[b].channelBuffers32; ++c) {
                if (data->outputs[b].channelBuffers32[c]) {
                    memset(data->outputs[b].channelBuffers32[c], 0, (size_t)data->numSamples * sizeof(float));
                }
            }
            data->outputs[b].silenceFlags = (nc >= 64) ? ~0ull : ((1ull << (nc > 0 ? nc : 0)) - 1ull);
        }
    } else if (data->outputs && data->numOutputs > 0) {
        nob = (uint32_t)data->numOutputs;
        if (nob > BLOOD_SHIM_MAX_BUSES) nob = BLOOD_SHIM_MAX_BUSES;
        for (uint32_t b = 0u; b < nob; ++b) {
            memset(&d->out_buses[b], 0, sizeof(d->out_buses[b]));
            uint32_t nc = (data->outputs[b].numChannels > 0) ? (uint32_t)data->outputs[b].numChannels : 0u;
            if (nc > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) nc = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
            if (nc > 0u && data->outputs[b].channelBuffers32) {
                for (uint32_t c = 0u; c < nc; ++c) {
                    d->out_chs[b][c].ptr = data->outputs[b].channelBuffers32[c];
                }
                d->out_buses[b].out_f32 = d->out_chs[b];
                d->out_buses[b].channel_count = nc;
            } else {
                d->out_buses[b].out_f32 = NULL;
                d->out_buses[b].channel_count = 0u;
            }
            d->out_buses[b].sample_bits = 32u;
        }
    }

    BloodTransportV1 tr;
    const BloodTransportV1 *tr_ptr = NULL;
    if (data->processContext) {
        vst3_convert_transport(data->processContext, &tr);
        tr_ptr = &tr;
    }

    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;
    BloodProcessV1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.steady_time = (data->processContext) ? data->processContext->continousTimeSamples : -1;
    bp.frames_count = (uint32_t)data->numSamples;
    bp.process_flags = (data->processMode == 2) ? BLOOD_PROCESS_OFFLINE : 0u;
    bp.transport = tr_ptr;
    bp.audio_input_count = nib;
    bp.audio_output_count = nob;
    bp.audio_inputs = nib > 0u ? d->in_buses : NULL;
    bp.audio_outputs = nob > 0u ? d->out_buses : NULL;
    bp.in_events = ev_count > 0u ? d->in_events : NULL;
    bp.in_event_count = ev_count;
    bp.out_event_cap = VST3_MAX_EVENTS;
    bp.out_events = d->out_events;
    bp.out_event_count = &out_ev;
    bp.out_sysex_arena = d->out_sysex;
    bp.out_sysex_cap = VST3_SYSEX_CAP;
    bp.out_sysex_used = &out_sx;
    bp.out_dropped_events = &out_drop;

    BloodFtzGuard ftz = blood_ftz_enter();
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    vst3_mark_host_params_active(d, d->in_events, ev_count, true);
#endif
    int32_t rc = blood_dsp_v1_process(d->handles.audio_handle, &bp);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    vst3_mark_host_params_active(d, d->in_events, ev_count, false);
#endif
    blood_ftz_leave(ftz);
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) {
        blood_dsp_v1_unstrand_after_trap(d->handles.audio_handle);
        return BLOOD_K_INTERNAL_ERR;
    }

    if (out_ev > 0u && data->outputEvents) {
        uint32_t n_emit = (out_ev > VST3_MAX_EVENTS) ? VST3_MAX_EVENTS : out_ev;
        vst3_emit_out_events(data->outputEvents, d->out_events, n_emit);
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
static blood_tresult BLOOD_VST3_API ctrl_term(void *s) {
    vst3_set_handler_ref(from_ctrl(s), NULL);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API ctrl_set_comp_state(void *s, void *st) { return comp_set_state(from_ctrl(s), st); }
static blood_tresult BLOOD_VST3_API ctrl_set_state(void *s, void *st) { (void)s; (void)st; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API ctrl_get_state(void *s, void *st) { (void)s; (void)st; return BLOOD_K_OK; }
static int32_t       BLOOD_VST3_API ctrl_pcount(void *s) {
    BloodDirectVst3 *d = from_ctrl(s);
    return (int32_t)(d->profile->param_count + (d->cc_norm ? VST3_CC_PARAM_COUNT : 0u));
}

static blood_tresult BLOOD_VST3_API ctrl_pinfo(void *s, int32_t idx, BloodParameterInfo *info) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (!info || idx < 0) return BLOOD_K_INVALID_ARG;
    if (d->cc_norm && (uint32_t)idx >= d->profile->param_count
        && (uint32_t)idx < d->profile->param_count + VST3_CC_PARAM_COUNT) {
        /* A MIDI controller parameter: the host writes it, nobody automates it. */
        uint32_t k = (uint32_t)idx - d->profile->param_count;
        uint32_t ctl = k % VST3_CC_PER_CHANNEL;
        char name[48];
        snprintf(name, sizeof(name), "MIDI Ch %u %s %u", (unsigned)(k / VST3_CC_PER_CHANNEL + 1u),
                 ctl < 128u ? "CC" : (ctl == 128u ? "Pressure" : (ctl == 129u ? "Bend" : "Program")), (unsigned)ctl);
        memset(info, 0, sizeof(*info));
        info->id = VST3_CC_PARAM_BASE + k;
        ascii_to_utf16(info->title, 128, name);
        ascii_to_utf16(info->shortTitle, 128, name);
        info->stepCount = (ctl == 129u) ? 16383 : 127;
        info->defaultNormalizedValue = (ctl == 129u) ? 0.5 : 0.0;
        if (ctl == 130u) {
            /* The program selector of this channel's unit. */
            info->unitId = (int32_t)(k / VST3_CC_PER_CHANNEL) + 1;
            info->flags = VST3_PARAM_IS_PROGRAM_CHANGE;
        }
        return BLOOD_K_OK;
    }
    if ((uint32_t)idx >= d->profile->param_count) return BLOOD_K_INVALID_ARG;
    const BloodParamMeta *m = &d->profile->params[idx];
    memset(info, 0, sizeof(*info));
    info->id = m->id;
    ascii_to_utf16(info->title, 128, m->name);
    ascii_to_utf16(info->shortTitle, 128, m->symbol ? m->symbol : m->name);
    double span = m->max_val - m->min_val;
    if (m->is_stepped) {
        int32_t sc = (int32_t)llround(span);
        info->stepCount = (sc > 0) ? sc : 1;
    } else {
        info->stepCount = 0;
    }
    info->defaultNormalizedValue = (span > 1e-12) ? ((m->def_val - m->min_val) / span) : 0.0;
    info->flags = m->is_automatable ? 1 : 0;
    return BLOOD_K_OK;
}

static double BLOOD_VST3_API ctrl_n2p(void *s, uint32_t id, double norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    uint32_t cc_ctl = 0u;
    if (vst3_cc_param(d, id, NULL, &cc_ctl)) {
        double max_v = (cc_ctl == 129u) ? 16383.0 : 127.0;
        return (double)llround(vst3_clamp01(norm) * max_v);
    }
    return vst3_norm_to_plain(vst3_find_param(d->profile, id), norm);
}

static double BLOOD_VST3_API ctrl_p2n(void *s, uint32_t id, double plain) {
    BloodDirectVst3 *d = from_ctrl(s);
    uint32_t cc_ctl = 0u;
    if (vst3_cc_param(d, id, NULL, &cc_ctl)) {
        double max_v = (cc_ctl == 129u) ? 16383.0 : 127.0;
        return vst3_clamp01(plain / max_v);
    }
    return vst3_plain_to_norm(vst3_find_param(d->profile, id), plain);
}

static blood_tresult BLOOD_VST3_API ctrl_v2s(void *s, uint32_t id, double norm, blood_char16 *out) {
    BloodDirectVst3 *d = from_ctrl(s);
    uint32_t cc_ctl = 0u;
    if (out && vst3_cc_param(d, id, NULL, &cc_ctl)) {
        char tmp[16];
        double max_v = (cc_ctl == 129u) ? 16383.0 : 127.0;
        snprintf(tmp, sizeof(tmp), "%ld", (long)llround(vst3_clamp01(norm) * max_v));
        ascii_to_utf16(out, 128, tmp);
        return BLOOD_K_OK;
    }
    if (!out || !vst3_find_param(d->profile, id)) return BLOOD_K_INVALID_ARG;
    double plain = ctrl_n2p(s, id, norm);
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    int32_t ok = 0;
    vst3_lock(d);
    if (d->handles.shared_handle) {
        ok = (blood_dsp_v1_param_format(d->handles.shared_handle, id, plain, buf, sizeof(buf) - 1u) == BLOOD_OK);
    }
    vst3_unlock(d);
    if (ok && buf[0] != '\0') {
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
    uint32_t cc_ctl = 0u;
    if (in && out_norm && vst3_cc_param(d, id, NULL, &cc_ctl)) {
        char asc[64];
        size_t i = 0;
        while (i + 1 < sizeof(asc) && in[i]) {
            if (in[i] > 0x7Fu) return BLOOD_K_FALSE;
            asc[i] = (char)in[i];
            ++i;
        }
        asc[i] = '\0';
        char *endp = NULL;
        double plain = strtod(asc, &endp);
        if (endp == asc || !isfinite(plain)) return BLOOD_K_FALSE;
        while (*endp == ' ' || *endp == '\t') ++endp;
        if (*endp != '\0') return BLOOD_K_FALSE;
        double max_v = (cc_ctl == 129u) ? 16383.0 : 127.0;
        *out_norm = vst3_clamp01(plain / max_v);
        return BLOOD_K_OK;
    }
    if (!in || !out_norm || !vst3_find_param(d->profile, id)) return BLOOD_K_INVALID_ARG;
    char asc[64];
    size_t i = 0;
    while (i + 1 < sizeof(asc) && in[i]) { asc[i] = (char)(in[i] & 0x7Fu); ++i; }
    asc[i] = '\0';
    double plain = 0.0;
    int32_t ok = 0;
    vst3_lock(d);
    if (d->handles.shared_handle) {
        ok = (blood_dsp_v1_param_parse(d->handles.shared_handle, id, asc, &plain) == BLOOD_OK);
    }
    vst3_unlock(d);
    if (!ok) {
        char *endp = NULL;
        plain = strtod(asc, &endp);
        if (endp == asc) return BLOOD_K_FALSE;
    }
    *out_norm = ctrl_p2n(s, id, plain);
    return BLOOD_K_OK;
}

static double BLOOD_VST3_API ctrl_get_norm(void *s, uint32_t id) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (vst3_cc_param(d, id, NULL, NULL)) {
        return (double)vst3_bits_to_f32(vst3_load_u32(&d->cc_norm[id - VST3_CC_PARAM_BASE]));
    }
    double plain = 0.0;
    vst3_lock(d);
    if (d->handles.shared_handle) blood_dsp_v1_param_get(d->handles.shared_handle, id, &plain);
    vst3_unlock(d);
    return ctrl_p2n(s, id, plain);
}

static blood_tresult BLOOD_VST3_API ctrl_set_norm(void *s, uint32_t id, double norm) {
    BloodDirectVst3 *d = from_ctrl(s);
    if (vst3_cc_param(d, id, NULL, NULL)) {
        /* The value is only remembered: MIDI is made from the processor's parameter changes. */
        double clamped = vst3_clamp01(norm);
        vst3_store_u32(&d->cc_norm[id - VST3_CC_PARAM_BASE], vst3_f32_to_bits((float)clamped));
        return BLOOD_K_OK;
    }
    int32_t idx = vst3_find_param_index(d->profile, id);
    if (idx < 0) return BLOOD_K_INVALID_ARG;
    double plain = vst3_norm_to_plain(&d->profile->params[idx], norm);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    uint32_t u = (uint32_t)idx;
    if (vst3_should_filter_host_param_echo(d, u, plain, true)) {
        return BLOOD_K_OK;
    }
    if (d->gui_param_host_active && d->gui_param_host_val_bits) {
        vst3_store_u64(&d->gui_param_host_val_bits[u], vst3_f64_to_bits(plain));
        vst3_store_u32(&d->gui_param_host_active[u], 1u);
    }
#endif
    vst3_lock(d);
    if (!d->handles.shared_handle) {
        vst3_unlock(d);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
        if (d->gui_param_host_active) {
            vst3_store_u32(&d->gui_param_host_active[u], 0u);
        }
#endif
        return BLOOD_K_OK;
    }
    int32_t rc = blood_dsp_v1_param_set(d->handles.shared_handle, id, plain);
    vst3_unlock(d);
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    if (d->gui_param_host_active) {
        vst3_store_u32(&d->gui_param_host_active[u], 0u);
    }
#endif
    return (rc == BLOOD_OK) ? BLOOD_K_OK : BLOOD_K_INTERNAL_ERR;
}

static blood_tresult BLOOD_VST3_API ctrl_set_handler(void *s, void *handler) {
    vst3_set_handler_ref(from_ctrl(s), (BloodIComponentHandler *)handler);
    return BLOOD_K_OK;
}

static void *BLOOD_VST3_API ctrl_create_view(void *s, const char *name) {
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    BloodDirectVst3 *d = from_ctrl(s);
    if (!name || strcmp(name, "editor") != 0 || !d->handles.shared_handle) return NULL;
    BloodVst3GuiHandle *gui = vst3_platform_gui_create(d);
    if (!gui) return NULL;
    BloodDirectPlugView *v = (BloodDirectPlugView *)calloc(1, sizeof(BloodDirectPlugView));
    if (!v) { vst3_platform_gui_destroy(gui); return NULL; }
    v->vtbl = &kPlugViewVtbl;
    v->ref_count = 1u;
    v->owner = d;
    inst_add_ref(d);
    v->gui = gui;
    (void)vst3_platform_gui_get_logical_size(gui, &v->logical_w, &v->logical_h);
    if (!vst3_platform_gui_get_size(gui, &v->cur_w, &v->cur_h) || v->cur_w == 0u || v->cur_h == 0u) {
        v->cur_w = v->logical_w;
        v->cur_h = v->logical_h;
    }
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

/* --- MIDI 2.0 `IMidiMapping2` vtable (VST 3.8.0+ exact ABI) --- */
static blood_tresult BLOOD_VST3_API m2_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_midi2(s), iid, o); }
static uint32_t      BLOOD_VST3_API m2_ar(void *s) { return inst_add_ref(from_midi2(s)); }
static uint32_t      BLOOD_VST3_API m2_rl(void *s) { return inst_release(from_midi2(s)); }

static uint32_t BLOOD_VST3_API m2_num_midi2(void *s, int32_t direction) {
    BloodDirectVst3 *d = from_midi2(s);
    if (direction != 0 || !d->profile->has_note_in) return 0u;
    return (d->profile->param_count > 128u) ? 128u : d->profile->param_count;
}

static blood_tresult BLOOD_VST3_API m2_get_midi2(void *s, int32_t direction, const BloodMidi2AssignmentList *list) {
    BloodDirectVst3 *d = from_midi2(s);
    if (!list) return BLOOD_K_INVALID_ARG;
    if (direction != 0 || !d->profile->has_note_in || list->count == 0u) return BLOOD_K_OK;
    if (!list->map) return BLOOD_K_INVALID_ARG;
    uint32_t avail = (d->profile->param_count > 128u) ? 128u : d->profile->param_count;
    uint32_t n = (list->count < avail) ? list->count : avail;
    for (uint32_t i = 0u; i < n; ++i) {
        list->map[i].pId = d->profile->params[i].id;
        list->map[i].busIndex = 0;
        list->map[i].channel = 0u;
        list->map[i].controller.byte1 = 0x00u; /* Assignable Controller, Bank 0 */
        list->map[i].controller.byte2 = (uint8_t)(i & 0x7Fu);
    }
    return BLOOD_K_OK;
}

static uint32_t BLOOD_VST3_API m2_num_midi1(void *s, int32_t direction) {
    (void)s; (void)direction;
    return 0u;
}

static blood_tresult BLOOD_VST3_API m2_get_midi1(void *s, int32_t direction, const BloodMidi1AssignmentList *list) {
    (void)s; (void)direction;
    if (!list) return BLOOD_K_INVALID_ARG;
    return BLOOD_K_OK;
}

/* --- `IMidiMapping`: which parameter a MIDI controller writes --- */
static blood_tresult BLOOD_VST3_API m1_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_midi1(s), iid, o); }
static uint32_t      BLOOD_VST3_API m1_ar(void *s) { return inst_add_ref(from_midi1(s)); }
static uint32_t      BLOOD_VST3_API m1_rl(void *s) { return inst_release(from_midi1(s)); }

static blood_tresult BLOOD_VST3_API m1_assignment(void *s, int32_t bus, int16_t channel, int16_t ctl, uint32_t *id) {
    BloodDirectVst3 *d = from_midi1(s);
    if (!id || !d->cc_norm || bus != 0 || channel < 0 || channel > 15 || ctl < 0 || (uint32_t)ctl >= VST3_CC_PER_CHANNEL) {
        return BLOOD_K_FALSE;
    }
    *id = VST3_CC_PARAM_BASE + (uint32_t)channel * VST3_CC_PER_CHANNEL + (uint32_t)ctl;
    return BLOOD_K_OK;
}

static const BloodIMidiMappingVtbl kMidi1Vtbl = {
    { m1_qi, m1_ar, m1_rl },
    m1_assignment
};

/* --- `IUnitInfo`: one unit per MIDI channel, so a host can send that channel's program change --- */
static blood_tresult BLOOD_VST3_API un_qi(void *s, const blood_tuid iid, void **o) { return inst_qi(from_unit(s), iid, o); }
static uint32_t      BLOOD_VST3_API un_ar(void *s) { return inst_add_ref(from_unit(s)); }
static uint32_t      BLOOD_VST3_API un_rl(void *s) { return inst_release(from_unit(s)); }

static int32_t BLOOD_VST3_API un_unit_count(void *s) { (void)s; return 17; } /* the root and 16 channels */
static blood_tresult BLOOD_VST3_API un_unit_info(void *s, int32_t idx, BloodUnitInfo *info) {
    BloodDirectVst3 *d = from_unit(s);
    if (!info || idx < 0 || idx > 16) return BLOOD_K_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    info->id = idx;
    if (idx == 0) {
        info->parentUnitId = -1;  /* kNoParentUnitId */
        info->programListId = -1; /* kNoProgramListId */
        ascii_to_utf16(info->name, 128, d->profile->name ? d->profile->name : "Root");
    } else {
        char name[24];
        snprintf(name, sizeof(name), "MIDI Channel %d", (int)idx);
        info->parentUnitId = 0;
        info->programListId = VST3_PROGRAM_LIST_ID;
        ascii_to_utf16(info->name, 128, name);
    }
    return BLOOD_K_OK;
}
static int32_t BLOOD_VST3_API un_list_count(void *s) { (void)s; return 1; }
static blood_tresult BLOOD_VST3_API un_list_info(void *s, int32_t idx, BloodProgramListInfo *info) {
    (void)s;
    if (!info || idx != 0) return BLOOD_K_INVALID_ARG;
    memset(info, 0, sizeof(*info));
    info->id = VST3_PROGRAM_LIST_ID;
    info->programCount = 128;
    ascii_to_utf16(info->name, 128, "MIDI Programs");
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API un_program_name(void *s, int32_t list, int32_t program, blood_char16 *name) {
    (void)s;
    if (!name || list != VST3_PROGRAM_LIST_ID || program < 0 || program > 127) return BLOOD_K_INVALID_ARG;
    char text[16];
    snprintf(text, sizeof(text), "Program %d", (int)program + 1);
    ascii_to_utf16(name, 128, text);
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API un_program_info(void *s, int32_t list, int32_t program, const char *attr, blood_char16 *value) {
    (void)s; (void)list; (void)program; (void)attr; (void)value;
    return BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API un_has_pitch_names(void *s, int32_t list, int32_t program) {
    (void)s; (void)list; (void)program;
    return BLOOD_K_FALSE;
}
static blood_tresult BLOOD_VST3_API un_pitch_name(void *s, int32_t list, int32_t program, int16_t pitch, blood_char16 *name) {
    (void)s; (void)list; (void)program; (void)pitch; (void)name;
    return BLOOD_K_FALSE;
}
static int32_t BLOOD_VST3_API un_selected(void *s) { (void)s; return 0; }
static blood_tresult BLOOD_VST3_API un_select(void *s, int32_t unit) {
    (void)s;
    return (unit >= 0 && unit <= 16) ? BLOOD_K_OK : BLOOD_K_INVALID_ARG;
}
static blood_tresult BLOOD_VST3_API un_by_bus(void *s, int32_t type, int32_t dir, int32_t bus, int32_t channel, int32_t *unit) {
    (void)s;
    /* The event input (media type 1, direction 0), one unit per channel. */
    if (!unit || type != 1 || dir != 0 || bus != 0 || channel < 0 || channel > 15) return BLOOD_K_FALSE;
    *unit = channel + 1;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API un_set_program_data(void *s, int32_t id, int32_t program, void *data) {
    (void)s; (void)id; (void)program; (void)data;
    return BLOOD_K_NOT_IMPL;
}

static const BloodIUnitInfoVtbl kUnitVtbl = {
    { un_qi, un_ar, un_rl },
    un_unit_count, un_unit_info, un_list_count, un_list_info, un_program_name, un_program_info,
    un_has_pitch_names, un_pitch_name, un_selected, un_select, un_by_bus, un_set_program_data
};

static const BloodIMidiMapping2Vtbl kMidi2Vtbl = {
    { m2_qi, m2_ar, m2_rl },
    m2_num_midi2,
    m2_get_midi2,
    m2_num_midi1,
    m2_get_midi1
};

/* --- Singleton IPluginFactory3 --- */
typedef struct BloodDirectVst3Factory {
    const BloodIPluginFactoryVtbl *vtbl;
    uint32_t                       ref_count;
} BloodDirectVst3Factory;

static blood_tresult BLOOD_VST3_API fac_qi(void *s, const blood_tuid iid, void **obj) {
    if (!obj) return BLOOD_K_INVALID_ARG;
    if (tuid_eq(iid, kFUnknownIID) || tuid_eq(iid, kIPluginFactoryIID)
        || tuid_eq(iid, kIPluginFactory2IID) || tuid_eq(iid, kIPluginFactory3IID)) {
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
    snprintf(info->email, sizeof(info->email), "%s", BLOOD_VST3_EMAIL);
    info->flags = 16; /* PFactoryInfo::kUnicode */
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
    info->classFlags = 0u;
    snprintf(info->subCategories, sizeof(info->subCategories), "%s", vst3_sub_categories(pr));
    snprintf(info->vendor, sizeof(info->vendor), "%s", pr->vendor ? pr->vendor : "Blood DSP");
    snprintf(info->version, sizeof(info->version), "%s", pr->version ? pr->version : "0.1.0");
    snprintf(info->sdkVersion, sizeof(info->sdkVersion), "VST 3.8.1");
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API fac_cinfo_w(void *s, int32_t idx, BloodPClassInfoW *info) {
    (void)s;
    if (!info || idx < 0 || (uint32_t)idx >= BLOOD_PLUGIN_PROFILE_COUNT) return BLOOD_K_INVALID_ARG;
    const BloodPluginProfile *pr = &kBloodPlugins[idx];
    memset(info, 0, sizeof(*info));
    memcpy(info->cid, pr->vst3_cid, 16);
    info->cardinality = 0x7FFFFFFF;
    snprintf(info->category, sizeof(info->category), "Audio Module Class");
    ascii_to_utf16(info->name, 64, pr->name);
    info->classFlags = 0u;
    snprintf(info->subCategories, sizeof(info->subCategories), "%s", vst3_sub_categories(pr));
    ascii_to_utf16(info->vendor, 64, pr->vendor ? pr->vendor : "Blood DSP");
    ascii_to_utf16(info->version, 64, pr->version ? pr->version : "0.1.0");
    ascii_to_utf16(info->sdkVersion, 64, "VST 3.8.1");
    return BLOOD_K_OK;
}

static blood_tresult BLOOD_VST3_API fac_set_host_ctx(void *s, void *ctx) {
    (void)s; (void)ctx;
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
    d->ctxreq_vtbl  = &kCtxReqVtbl;
    d->ctrl_vtbl    = &kCtrlVtbl;
    d->midi2_vtbl   = &kMidi2Vtbl;
    d->midi1_vtbl   = &kMidi1Vtbl;
    d->unit_vtbl    = &kUnitVtbl;
    d->ref_count    = 1u;
    d->plugin_index = found;
    d->profile      = &kBloodPlugins[found];
    if (vst3_midi_cc_in(d->profile)) {
        d->cc_norm = (blood_vst3_u32_t *)calloc(VST3_CC_PARAM_COUNT, sizeof(blood_vst3_u32_t));
        if (d->cc_norm) {
            uint32_t zero_bits = vst3_f32_to_bits(0.0f);
            uint32_t half_bits = vst3_f32_to_bits(0.5f);
            for (uint32_t i = 0u; i < VST3_CC_PARAM_COUNT; ++i) {
                vst3_store_u32(&d->cc_norm[i], zero_bits);
            }
            for (uint32_t ch = 0u; ch < 16u; ++ch) {
                vst3_store_u32(&d->cc_norm[ch * VST3_CC_PER_CHANNEL + 129u], half_bits);
            }
        }
    }
    d->sample_rate  = 48000.0;
    d->max_block    = 1024u;

    uint32_t nib = d->profile->in_bus_count > BLOOD_SHIM_MAX_BUSES ? BLOOD_SHIM_MAX_BUSES : d->profile->in_bus_count;
    for (uint32_t i = 0u; i < nib; ++i) {
        d->in_arr[i] = vst3_default_arrangement(d->profile->in_buses[i].channel_count);
        d->in_bus_active[i] = d->profile->in_buses[i].is_main || !d->profile->in_buses[i].is_optional;
    }
    uint32_t nob = d->profile->out_bus_count > BLOOD_SHIM_MAX_BUSES ? BLOOD_SHIM_MAX_BUSES : d->profile->out_bus_count;
    for (uint32_t j = 0u; j < nob; ++j) {
        d->out_arr[j] = vst3_default_arrangement(d->profile->out_buses[j].channel_count);
        d->out_bus_active[j] = d->profile->out_buses[j].is_main || !d->profile->out_buses[j].is_optional;
    }
    d->event_in_active  = d->profile->has_note_in;
    d->event_out_active = d->profile->has_note_out;
#if defined(_WIN32)
    InitializeCriticalSection(&d->shared_cs);
#else
    pthread_mutex_init(&d->shared_mutex, NULL);
#endif
#if BLOOD_DIRECT_VST3_GUI_ENABLED
    if (d->profile->param_count > 0u) {
        uint32_t pc = d->profile->param_count;
        d->gui_param_ids             = (uint32_t *)calloc(pc, sizeof(uint32_t));
        d->gui_param_gesturing       = (blood_vst3_u32_t *)calloc(pc, sizeof(blood_vst3_u32_t));
        d->gui_param_echo_armed      = (blood_vst3_u32_t *)calloc(pc, sizeof(blood_vst3_u32_t));
        d->gui_param_ctrl_echo_armed = (blood_vst3_u32_t *)calloc(pc, sizeof(blood_vst3_u32_t));
        d->gui_param_host_active     = (blood_vst3_u32_t *)calloc(pc, sizeof(blood_vst3_u32_t));
        d->gui_param_last_ui_bits    = (blood_vst3_u64_t *)calloc(pc, sizeof(blood_vst3_u64_t));
        d->gui_param_host_val_bits   = (blood_vst3_u64_t *)calloc(pc, sizeof(blood_vst3_u64_t));
        if (!d->gui_param_ids || !d->gui_param_gesturing || !d->gui_param_echo_armed
            || !d->gui_param_ctrl_echo_armed || !d->gui_param_host_active
            || !d->gui_param_last_ui_bits || !d->gui_param_host_val_bits) {
            inst_release(d);
            return BLOOD_K_INTERNAL_ERR;
        }
        for (uint32_t i = 0u; i < pc; ++i) {
            d->gui_param_ids[i] = d->profile->params[i].id;
        }
    }
#endif
    blood_tresult r = inst_qi(d, (const uint8_t *)iid, obj);
    inst_release(d);
    return r;
}

static const BloodIPluginFactoryVtbl kFactoryVtbl = {
    { fac_qi, fac_ar, fac_rl },
    fac_info, fac_count, fac_cinfo, fac_create, fac_cinfo2, fac_cinfo_w, fac_set_host_ctx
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
#elif defined(__linux__)
BLOOD_VST3_EXPORT bool ModuleEntry(void *sharedLibraryHandle) { (void)sharedLibraryHandle; return blood_dsp_v1_module_init() == BLOOD_OK; }
BLOOD_VST3_EXPORT bool ModuleExit(void)                       { blood_dsp_v1_module_deinit(); return true; }
#elif defined(_WIN32)
static int g_vst3_win_pin_anchor = 0;
BLOOD_VST3_EXPORT bool InitDll(void) {
    /* Pin the DLL so host FreeLibrary() during plugin scanning cannot unmap
     * Blood runtime TLS/FLS destructors before process exit. */
    HMODULE self_mod = NULL;
    GetModuleHandleExA(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        (LPCSTR)&g_vst3_win_pin_anchor,
        &self_mod
    );
    return blood_dsp_v1_module_init() == BLOOD_OK;
}
BLOOD_VST3_EXPORT bool ExitDll(void) { blood_dsp_v1_module_deinit(); return true; }
#endif
