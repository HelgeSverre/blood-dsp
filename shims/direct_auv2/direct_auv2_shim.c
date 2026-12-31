/*
 * Blood DSP — Phase-2 Zero-C++ Pure-C11 Direct Audio Unit v2 Adapter
 *
 * Implements Apple's `AudioComponentPlugInInterface` (`Open`/`Close`/`Lookup`)
 * directly over `blood_dsp_v1_*` with ZERO C++, ZERO `clap-wrapper`, and ZERO
 * `AudioUnitSDK`, producing ultra-compact `.component` binaries for:
 *   - `aufx` audio effects (e.g. Gain, Reverberb, SpectralAfterimage)
 *   - `aumu` instruments / synthesizers (e.g. Bloody, Awakth)
 *   - `aumf` MIDI-controlled effects & `aumi` MIDI processors
 *
 * Features native MIDI 1.0 (`kMusicDeviceMIDIEventSelect`), SysEx
 * (`kMusicDeviceSysExSelect`), and MIDI 2.0 UMP (`kMusicDeviceMIDIEventListSelect`)
 * lock-free dispatch, host transport forwarding, full parameter string/value
 * conversion, `ClassInfo` preset validation, and full `auval -strict` compliance.
 */

#ifdef __APPLE__

#include <AudioToolbox/AudioToolbox.h>
#include <AudioUnit/AudioUnit.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <dispatch/dispatch.h>

#include "blood_dsp_v1.h"
#include "blood_event_order.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"
#include "blood_main_timer.h"
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
#include <dlfcn.h>
#include "direct_auv2_ui_bridge.h"
extern void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle);
#endif

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DAU_MAX_FRAMES         4096u
#define DAU_MAX_EVENTS         2048u
#define DAU_SYSEX_CAP          16384u
#define DAU_IN_SYSEX_SLOTS     256u
#define DAU_IN_SYSEX_SLOT_MASK (DAU_IN_SYSEX_SLOTS - 1u)
#define DAU_IN_SYSEX_SLOT_MAX  1024u
/* One block of MIDI output as a MIDIPacketList: every event slot as a short message, plus the
 * whole SysEx arena, plus a packet header per event. */
#define DAU_MIDI_OUT_BYTES     (sizeof(UInt32) + DAU_MAX_EVENTS * (sizeof(MIDIPacket) - 256u + 4u + 4u) + DAU_SYSEX_CAP)
#define DAU_RING_CAP           1024u
#define DAU_RING_MASK          (DAU_RING_CAP - 1u)
#define DAU_GUI_MIDI_CAP       64u
#define DAU_GUI_MIDI_MASK      (DAU_GUI_MIDI_CAP - 1u)
#define DAU_MAX_PROP_LISTENERS 32u

enum {
    DAU_TR_HAS_TEMPO          = 1u << 0,
    DAU_TR_HAS_BEATS_TIMELINE = 1u << 1,
    DAU_TR_IS_PLAYING         = 1u << 4,
    DAU_TR_IS_LOOP_ACTIVE     = 1u << 6,
};

typedef struct DauPropListener {
    bool                          used;
    AudioUnitPropertyID           id;
    AudioUnitPropertyListenerProc proc;
    void                         *user_data;
} DauPropListener;

typedef struct DauMemStream {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    uint32_t pos;
} DauMemStream;

static int64_t dau_stream_read(void *ctx, uint8_t *buf, uint64_t cap) {
    DauMemStream *m = (DauMemStream *)ctx;
    if (!m || !buf || m->pos >= m->len) return 0;
    uint32_t avail = m->len - m->pos;
    uint32_t n = (cap < (uint64_t)avail) ? (uint32_t)cap : avail;
    memcpy(buf, m->data + m->pos, n);
    m->pos += n;
    return (int64_t)n;
}

static int64_t dau_stream_write(void *ctx, const uint8_t *buf, uint64_t len) {
    DauMemStream *m = (DauMemStream *)ctx;
    if (!m || !buf || m->len + len > (uint64_t)m->cap) return -1;
    memcpy(m->data + m->len, buf, (size_t)len);
    m->len += (uint32_t)len;
    return (int64_t)len;
}

static OSType dau_fourcc(const char *s, OSType fallback) {
    if (!s || !s[0] || !s[1] || !s[2] || !s[3]) return fallback;
    return ((OSType)(uint8_t)s[0] << 24) |
           ((OSType)(uint8_t)s[1] << 16) |
           ((OSType)(uint8_t)s[2] << 8)  |
           ((OSType)(uint8_t)s[3]);
}

struct DirectAu2Instance;

/*
 * Main-thread watch for latency and tail changes. It is its own allocation because a host may close
 * the Audio Unit from another thread while the timer is firing: `owner` is cleared under `mu`, and
 * the watch itself is freed later on the main queue.
 */
typedef struct DauWatch {
    pthread_mutex_t            mu; /* recursive: a property listener may close the unit */
    struct DirectAu2Instance  *owner;
    BloodMainTimer             timer;
} DauWatch;

#define DAU_WATCH_POLL_MS 125u

typedef struct DirectAu2Instance {
    AudioComponentPlugInInterface iface;
    AudioComponentInstance        comp_inst;
    AudioComponentDescription     comp_desc;
    uint32_t                      plugin_index;
    const BloodPluginProfile     *profile;
    BloodInstanceHandlesV1        handles;
    pthread_mutex_t               shared_mutex;

    bool                          initialized;
    bool                          is_music_device;
    bool                          is_midi_device;
    SInt32                        midi_protocol;
    double                        sample_rate;
    uint32_t                      max_frames;
    uint32_t                      in_channels;
    uint32_t                      out_channels;
    uint32_t                      offline_render;
    uint32_t                      bypass;
    double                        last_sample_time;
    OSStatus                      last_render_err;
    AUPreset                      present_preset;
    DauPropListener               prop_listeners[DAU_MAX_PROP_LISTENERS];

    AudioStreamBasicDescription   in_fmt;
    AudioStreamBasicDescription   out_fmt;
    AudioUnitConnection           in_conn;
    AURenderCallbackStruct        in_cb;
    HostCallbackInfo              host_cb;

    float                        *in_bufs[BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    float                        *out_bufs[BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodEventV1                  in_events[DAU_MAX_EVENTS];
    BloodEventV1                  out_events[DAU_MAX_EVENTS];
    uint8_t                       out_sysex[DAU_SYSEX_CAP];
    /* Where the host wants this unit's MIDI output (kAudioUnitProperty_MIDIOutputCallback).
     * Synchronized by `midi_cb_mu` among writers and a lock-free seqlock (`midi_cb_gen`: even =
     * stable, odd = update in progress) for the RT render thread. */
    pthread_mutex_t               midi_cb_mu;
    atomic_uint                   midi_cb_gen;
    AUMIDIOutputCallbackStruct    midi_out_cb;
    _Alignas(8) uint8_t           midi_out_pkts[DAU_MIDI_OUT_BYTES];
    uint8_t                       in_sysex_slots[DAU_IN_SYSEX_SLOTS][DAU_IN_SYSEX_SLOT_MAX];
    atomic_uint                   in_sysex_w;
    atomic_uint                   in_sysex_r;
    /* A SysEx message arriving as UMP SysEx7 packets, six bytes at a time, until its end packet. */
    uint8_t                       sx_acc[DAU_IN_SYSEX_SLOT_MAX];
    uint32_t                      sx_acc_len;
    bool                          sx_acc_open;

    BloodEventV1                  midi_ring[DAU_RING_CAP];
    atomic_uint                   midi_w;
    atomic_uint                   midi_r;
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
    /* Dedicated SPSC queue for UI keyboard/button MIDI so host MIDI and UI never share a producer. */
    uint32_t                      gui_midi_ring[DAU_GUI_MIDI_CAP];
    atomic_uint                   gui_midi_w;
    atomic_uint                   gui_midi_r;
#endif
    /* Host automation has an independent producer; `param_clear_*` lets dau_reset advance the
     * consumer cursor safely on the audio thread without racing `param_r`. */
    BloodEventV1                  param_ring[DAU_RING_CAP];
    atomic_uint                   param_w;
    atomic_uint                   param_r;
    atomic_uint                   param_clear_to;
    atomic_int                    param_clear_pending;
    atomic_int                    fault_latched;

    DauWatch                     *watch;
    atomic_uint                   host_latency; /* samples the host last read or was told about */
    atomic_uint                   host_tail;
} DirectAu2Instance;

static void dau_init_asbd(AudioStreamBasicDescription *d, double sr, UInt32 ch) {
    memset(d, 0, sizeof(*d));
    d->mSampleRate       = sr;
    d->mFormatID         = kAudioFormatLinearPCM;
    d->mFormatFlags      = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
    d->mFramesPerPacket  = 1u;
    d->mChannelsPerFrame = ch > 0u ? ch : 2u;
    d->mBitsPerChannel   = 32u;
    d->mBytesPerPacket   = sizeof(Float32);
    d->mBytesPerFrame    = sizeof(Float32);
}

static const BloodParamMeta *dau_find_param(const BloodPluginProfile *pr, uint32_t id) {
    if (!pr || !pr->params || pr->param_count == 0u) return NULL;
    if (id < pr->param_count && pr->params[id].id == id) return &pr->params[id];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == id) return &pr->params[i];
    }
    return NULL;
}

static void dau_notify_prop(DirectAu2Instance *au, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem) {
    for (uint32_t i = 0u; i < DAU_MAX_PROP_LISTENERS; ++i) {
        if (au->prop_listeners[i].used && au->prop_listeners[i].id == id && au->prop_listeners[i].proc) {
            au->prop_listeners[i].proc(au->prop_listeners[i].user_data, (AudioUnit)au->comp_inst, id, scope, elem);
        }
    }
}

/*
 * Main thread, about 8 times a second. An Audio Unit host learns about a new latency or tail from a
 * property-changed notification and then reads the property again. The getters take the shared
 * handle, so the comparison is done here and never in the render call.
 */
static void dau_watch_fire(void *user) {
    DauWatch *w = (DauWatch *)user;
    if (!w) return;
    pthread_mutex_lock(&w->mu);
    DirectAu2Instance *au = w->owner;
    if (au && au->handles.shared_handle && atomic_load_explicit(&au->fault_latched, memory_order_acquire) == 0) {
        pthread_mutex_lock(&au->shared_mutex);
        uint32_t lat = blood_dsp_v1_latency_samples(au->handles.shared_handle);
        uint32_t tail = blood_dsp_v1_tail_samples(au->handles.shared_handle);
        pthread_mutex_unlock(&au->shared_mutex);
        bool lat_changed = atomic_exchange_explicit(&au->host_latency, lat, memory_order_acq_rel) != lat;
        bool tail_changed = atomic_exchange_explicit(&au->host_tail, tail, memory_order_acq_rel) != tail;
        if (lat_changed) dau_notify_prop(au, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0u);
        /* A listener may have closed the unit: look again before touching it. */
        if (tail_changed && w->owner == au) {
            dau_notify_prop(au, kAudioUnitProperty_TailTime, kAudioUnitScope_Global, 0u);
        }
    }
    pthread_mutex_unlock(&w->mu);
}

static void dau_watch_free_main(void *ctx) {
    DauWatch *w = (DauWatch *)ctx;
    blood_main_timer_stop(&w->timer);
    pthread_mutex_destroy(&w->mu);
    free(w);
}

static void dau_watch_start(DirectAu2Instance *au) {
    if (au->watch) return;
    DauWatch *w = (DauWatch *)calloc(1, sizeof(DauWatch));
    if (!w) return;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&w->mu, &attr);
    pthread_mutexattr_destroy(&attr);
    w->owner = au;
    if (!blood_main_timer_start(&w->timer, DAU_WATCH_POLL_MS, dau_watch_fire, w)) {
        pthread_mutex_destroy(&w->mu);
        free(w);
        return;
    }
    au->watch = w;
}

static void dau_watch_stop(DirectAu2Instance *au) {
    DauWatch *w = au->watch;
    if (!w) return;
    au->watch = NULL;
    pthread_mutex_lock(&w->mu);
    w->owner = NULL; /* a firing in progress has finished; later ones do nothing */
    pthread_mutex_unlock(&w->mu);
    dispatch_async_f(dispatch_get_main_queue(), w, dau_watch_free_main);
}

static void dau_set_midi_out_cb(DirectAu2Instance *au, const AUMIDIOutputCallbackStruct *cb) {
    pthread_mutex_lock(&au->midi_cb_mu);
    uint32_t g = atomic_load_explicit(&au->midi_cb_gen, memory_order_relaxed);
    atomic_store_explicit(&au->midi_cb_gen, g + 1u, memory_order_release);
    atomic_thread_fence(memory_order_seq_cst);
    if (cb) {
        au->midi_out_cb = *cb;
    } else {
        memset(&au->midi_out_cb, 0, sizeof(au->midi_out_cb));
    }
    atomic_store_explicit(&au->midi_cb_gen, g + 2u, memory_order_release);
    pthread_mutex_unlock(&au->midi_cb_mu);
}

static AUMIDIOutputCallbackStruct dau_get_midi_out_cb_locked(DirectAu2Instance *au) {
    pthread_mutex_lock(&au->midi_cb_mu);
    AUMIDIOutputCallbackStruct cb = au->midi_out_cb;
    pthread_mutex_unlock(&au->midi_cb_mu);
    return cb;
}

static bool dau_try_read_midi_out_cb_rt(DirectAu2Instance *au, AUMIDIOutputCallbackStruct *out) {
    for (int tries = 0; tries < 4; ++tries) {
        uint32_t g1 = atomic_load_explicit(&au->midi_cb_gen, memory_order_acquire);
        if ((g1 & 1u) != 0u) continue;
        AUMIDIOutputCallbackStruct copy;
        memcpy(&copy, &au->midi_out_cb, sizeof(copy));
        atomic_thread_fence(memory_order_acquire);
        uint32_t g2 = atomic_load_explicit(&au->midi_cb_gen, memory_order_acquire);
        if (g1 == g2) {
            *out = copy;
            return copy.midiOutputCallback != NULL;
        }
    }
    return false;
}

static void dau_push_ring_event(DirectAu2Instance *au, const BloodEventV1 *ev) {
    uint32_t w = atomic_load_explicit(&au->midi_w, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&au->midi_r, memory_order_acquire);
    if ((w - r) < DAU_RING_CAP) {
        au->midi_ring[w & DAU_RING_MASK] = *ev;
        atomic_store_explicit(&au->midi_w, w + 1u, memory_order_release);
    }
}

#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
void *BloodDirectAuv2Factory(const AudioComponentDescription *inDesc);

static void dau_ui_midi_push(void *ctx, uint8_t status, uint8_t d1, uint8_t d2) {
    DirectAu2Instance *au = (DirectAu2Instance *)ctx;
    if (!au) return;
    uint32_t w = atomic_load_explicit(&au->gui_midi_w, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&au->gui_midi_r, memory_order_acquire);
    if ((w - r) < DAU_GUI_MIDI_CAP) {
        au->gui_midi_ring[w & DAU_GUI_MIDI_MASK] =
            (uint32_t)status | ((uint32_t)d1 << 8u) | ((uint32_t)d2 << 16u);
        atomic_store_explicit(&au->gui_midi_w, w + 1u, memory_order_release);
    }
}

static CFURLRef dau_copy_bundle_url(void) {
    Dl_info dli;
    memset(&dli, 0, sizeof(dli));
    if (dladdr((const void *)BloodDirectAuv2Factory, &dli) != 0 && dli.dli_fname) {
        const char *marker = strstr(dli.dli_fname, "/Contents/MacOS/");
        if (marker && marker > dli.dli_fname) {
            size_t len = (size_t)(marker - dli.dli_fname);
            CFURLRef url = CFURLCreateFromFileSystemRepresentation(
                kCFAllocatorDefault,
                (const UInt8 *)dli.dli_fname,
                (CFIndex)len,
                true
            );
            if (url) return url;
        }
    }
    char bid[256];
    snprintf(bid, sizeof(bid), "%s.direct", kBloodPlugins[0].id ? kBloodPlugins[0].id : "com.blooddsp.plugin");
    CFStringRef cfBid = CFStringCreateWithCString(kCFAllocatorDefault, bid, kCFStringEncodingUTF8);
    if (cfBid) {
        CFBundleRef bundle = CFBundleGetBundleWithIdentifier(cfBid);
        CFRelease(cfBid);
        if (bundle) return CFBundleCopyBundleURL(bundle);
    }
    return NULL;
}
#endif

/* --- Core AudioUnit Selector Methods --- */
static OSStatus dau_initialize(void *self) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BLOOD_RT_THREAD_ENTER();
    if (au->initialized) return noErr;
    for (uint32_t c = 0u; c < au->in_channels && c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
        free(au->in_bufs[c]);
        au->in_bufs[c] = (float *)calloc(au->max_frames, sizeof(float));
        if (!au->in_bufs[c]) return kAudioUnitErr_FailedInitialization;
    }
    for (uint32_t c = 0u; c < au->out_channels && c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
        free(au->out_bufs[c]);
        au->out_bufs[c] = (float *)calloc(au->max_frames, sizeof(float));
        if (!au->out_bufs[c]) return kAudioUnitErr_FailedInitialization;
    }
    BloodChannelPairConfigV1 layout = { au->in_channels, au->out_channels };
    pthread_mutex_lock(&au->shared_mutex);
    int32_t rc = blood_dsp_v1_activate(&au->handles, au->sample_rate, 1u, au->max_frames, &layout);
    pthread_mutex_unlock(&au->shared_mutex);
    if (rc != BLOOD_OK) return kAudioUnitErr_FailedInitialization;
    au->initialized = true;
    au->last_sample_time = -1e12;
    return noErr;
}

static OSStatus dau_uninitialize(void *self) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!au->initialized) return noErr;
    au->initialized = false;
    pthread_mutex_lock(&au->shared_mutex);
    blood_dsp_v1_deactivate(&au->handles);
    pthread_mutex_unlock(&au->shared_mutex);
    atomic_store_explicit(&au->param_clear_pending, 0, memory_order_release);
    atomic_store_explicit(&au->param_r, atomic_load_explicit(&au->param_w, memory_order_acquire), memory_order_release);
    atomic_store_explicit(&au->midi_r, atomic_load_explicit(&au->midi_w, memory_order_acquire), memory_order_release);
    atomic_store_explicit(&au->in_sysex_r, atomic_load_explicit(&au->in_sysex_w, memory_order_acquire), memory_order_release);
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
    atomic_store_explicit(&au->gui_midi_r, atomic_load_explicit(&au->gui_midi_w, memory_order_acquire), memory_order_release);
#endif
    au->sx_acc_open = false;
    au->sx_acc_len = 0u;
    return noErr;
}

static OSStatus dau_reset(void *self, AudioUnitScope scope, AudioUnitElement elem) {
    (void)scope; (void)elem;
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BLOOD_RT_THREAD_ENTER();
    au->sx_acc_open = false;
    au->sx_acc_len = 0u;
    if (!au->initialized) {
        atomic_store_explicit(&au->param_clear_pending, 0, memory_order_release);
        atomic_store_explicit(&au->param_r, atomic_load_explicit(&au->param_w, memory_order_acquire), memory_order_release);
        atomic_store_explicit(&au->midi_r, atomic_load_explicit(&au->midi_w, memory_order_acquire), memory_order_release);
        atomic_store_explicit(&au->in_sysex_r, atomic_load_explicit(&au->in_sysex_w, memory_order_acquire), memory_order_release);
    } else {
        uint32_t pw = atomic_load_explicit(&au->param_w, memory_order_acquire);
        atomic_store_explicit(&au->param_clear_to, pw, memory_order_release);
        atomic_store_explicit(&au->param_clear_pending, 1, memory_order_release);
    }
    if (atomic_load_explicit(&au->fault_latched, memory_order_acquire) == 0 && au->handles.audio_handle) {
        blood_dsp_v1_reset(au->handles.audio_handle);
    }
    return noErr;
}

static OSStatus dau_get_prop_info(
    void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem,
    UInt32 *outSize, Boolean *outWritable
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    UInt32 sz = 0u;
    Boolean wr = false;
    switch (id) {
        case kAudioUnitProperty_StreamFormat:
            if (scope != kAudioUnitScope_Input && scope != kAudioUnitScope_Output) return kAudioUnitErr_InvalidScope;
            if (scope == kAudioUnitScope_Input && (au->in_channels == 0u || elem != 0u)) return kAudioUnitErr_InvalidElement;
            if (scope == kAudioUnitScope_Output && (au->out_channels == 0u || elem != 0u)) return kAudioUnitErr_InvalidElement;
            sz = sizeof(AudioStreamBasicDescription); wr = true; break;
        case kAudioUnitProperty_ElementCount:
            sz = sizeof(UInt32); wr = false; break;
        case kAudioUnitProperty_MaximumFramesPerSlice:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(UInt32); wr = true; break;
        case kAudioUnitProperty_ParameterList:
            if (scope != kAudioUnitScope_Global) { sz = 0u; wr = false; break; }
            sz = au->profile->param_count * sizeof(AudioUnitParameterID); wr = false; break;
        case kAudioUnitProperty_ParameterInfo:
            if (scope != kAudioUnitScope_Global || !dau_find_param(au->profile, elem)) return kAudioUnitErr_InvalidParameter;
            sz = sizeof(AudioUnitParameterInfo); wr = false; break;
        case kAudioUnitProperty_ParameterStringFromValue:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AudioUnitParameterStringFromValue); wr = false; break;
        case kAudioUnitProperty_ParameterValueFromString:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AudioUnitParameterValueFromString); wr = false; break;
        case kAudioUnitProperty_Latency:
        case kAudioUnitProperty_TailTime:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(Float64); wr = false; break;
        case kAudioUnitProperty_ClassInfo:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(CFPropertyListRef); wr = true; break;
        case kAudioUnitProperty_PresentPreset:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AUPreset); wr = true; break;
        case kAudioUnitProperty_OfflineRender:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(UInt32); wr = true; break;
        case kAudioUnitProperty_BypassEffect:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (au->is_music_device) return kAudioUnitErr_InvalidProperty;
            sz = sizeof(UInt32); wr = true; break;
        case kAudioUnitProperty_LastRenderError:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(OSStatus); wr = false; break;
        case kAudioUnitProperty_SupportedNumChannels:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AUChannelInfo); wr = false; break;
        case kAudioUnitProperty_MakeConnection:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
            sz = sizeof(AudioUnitConnection); wr = true; break;
        case kAudioUnitProperty_SetRenderCallback:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
            sz = sizeof(AURenderCallbackStruct); wr = true; break;
        case kAudioUnitProperty_HostCallbacks:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(HostCallbackInfo); wr = true; break;
        case kMusicDeviceProperty_InstrumentCount:
            if (!au->is_music_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(UInt32); wr = false; break;
        case kMusicDeviceProperty_SupportsStartStopNote:
            if (!au->is_music_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(UInt32); wr = false; break;
        case kAudioUnitProperty_AudioUnitMIDIProtocol:
            if (!au->is_midi_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(SInt32); wr = false; break;
        case kAudioUnitProperty_HostMIDIProtocol:
            if (!au->is_midi_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(SInt32); wr = true; break;
        case kAudioUnitProperty_MIDIOutputCallbackInfo:
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(CFArrayRef); wr = false; break;
        case kAudioUnitProperty_MIDIOutputCallback:
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AUMIDIOutputCallbackStruct); wr = true; break;
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
        case kAudioUnitProperty_CocoaUI:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (elem != 0u) return kAudioUnitErr_InvalidElement;
            sz = sizeof(AudioUnitCocoaViewInfo); wr = false; break;
        case kBloodDirectAuUiBridgeProp:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (elem != 0u) return kAudioUnitErr_InvalidElement;
            sz = sizeof(BloodDirectAuUiBridge); wr = false; break;
#endif
        default:
            return kAudioUnitErr_InvalidProperty;
    }
    if (outSize) *outSize = sz;
    if (outWritable) *outWritable = wr;
    return noErr;
}

static OSStatus dau_get_prop(
    void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem,
    void *outData, UInt32 *ioSize
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!outData || !ioSize) return kAudio_ParamError;
    switch (id) {
        case kAudioUnitProperty_StreamFormat:
            if (*ioSize < sizeof(AudioStreamBasicDescription)) return kAudioUnitErr_InvalidPropertyValue;
            if (scope == kAudioUnitScope_Input) {
                if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                *(AudioStreamBasicDescription *)outData = au->in_fmt;
            } else if (scope == kAudioUnitScope_Output) {
                if (au->out_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                *(AudioStreamBasicDescription *)outData = au->out_fmt;
            } else return kAudioUnitErr_InvalidScope;
            *ioSize = sizeof(AudioStreamBasicDescription);
            return noErr;
        case kAudioUnitProperty_ElementCount: {
            if (*ioSize < sizeof(UInt32)) return kAudioUnitErr_InvalidPropertyValue;
            UInt32 cnt = 0u;
            if (scope == kAudioUnitScope_Global) cnt = 1u;
            else if (scope == kAudioUnitScope_Input) cnt = au->in_channels > 0u ? 1u : 0u;
            else if (scope == kAudioUnitScope_Output) cnt = au->out_channels > 0u ? 1u : 0u;
            *(UInt32 *)outData = cnt;
            *ioSize = sizeof(UInt32);
            return noErr;
        }
        case kAudioUnitProperty_MaximumFramesPerSlice:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(UInt32 *)outData = au->max_frames;
            *ioSize = sizeof(UInt32);
            return noErr;
        case kAudioUnitProperty_ParameterList: {
            if (scope != kAudioUnitScope_Global) { *ioSize = 0u; return noErr; }
            UInt32 n = au->profile->param_count;
            UInt32 cap = *ioSize / sizeof(AudioUnitParameterID);
            if (n > cap) n = cap;
            AudioUnitParameterID *arr = (AudioUnitParameterID *)outData;
            for (UInt32 i = 0u; i < n; ++i) arr[i] = au->profile->params[i].id;
            *ioSize = n * sizeof(AudioUnitParameterID);
            return noErr;
        }
        case kAudioUnitProperty_ParameterInfo: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            const BloodParamMeta *pm = dau_find_param(au->profile, elem);
            if (!pm) return kAudioUnitErr_InvalidParameter;
            AudioUnitParameterInfo *pi = (AudioUnitParameterInfo *)outData;
            memset(pi, 0, sizeof(*pi));
            snprintf(pi->name, sizeof(pi->name), "%s", pm->name ? pm->name : "Param");
            pi->cfNameString = CFStringCreateWithCString(kCFAllocatorDefault, pi->name, kCFStringEncodingUTF8);
            pi->unit         = pm->is_stepped ? kAudioUnitParameterUnit_Indexed : kAudioUnitParameterUnit_Generic;
            pi->minValue     = (AudioUnitParameterValue)pm->min_val;
            pi->maxValue     = (AudioUnitParameterValue)pm->max_val;
            pi->defaultValue = (AudioUnitParameterValue)pm->def_val;
            pi->flags        = kAudioUnitParameterFlag_IsReadable
                             | kAudioUnitParameterFlag_IsWritable
                             | kAudioUnitParameterFlag_HasCFNameString
                             | kAudioUnitParameterFlag_CFNameRelease;
            *ioSize = sizeof(AudioUnitParameterInfo);
            return noErr;
        }
        case kAudioUnitProperty_ParameterStringFromValue: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (*ioSize < sizeof(AudioUnitParameterStringFromValue)) return kAudioUnitErr_InvalidPropertyValue;
            AudioUnitParameterStringFromValue *sv = (AudioUnitParameterStringFromValue *)outData;
            if (!dau_find_param(au->profile, sv->inParamID)) return kAudioUnitErr_InvalidParameter;
            double v = 0.0;
            if (sv->inValue) v = (double)(*sv->inValue);
            else {
                pthread_mutex_lock(&au->shared_mutex);
                blood_dsp_v1_param_get(au->handles.shared_handle, sv->inParamID, &v);
                pthread_mutex_unlock(&au->shared_mutex);
            }
            uint8_t buf[64];
            memset(buf, 0, sizeof(buf));
            pthread_mutex_lock(&au->shared_mutex);
            int32_t rc = blood_dsp_v1_param_format(au->handles.shared_handle, sv->inParamID, v, buf, sizeof(buf) - 1u);
            pthread_mutex_unlock(&au->shared_mutex);
            if (rc != BLOOD_OK || buf[0] == '\0') snprintf((char *)buf, sizeof(buf), "%.2f", v);
            sv->outString = CFStringCreateWithCString(kCFAllocatorDefault, (const char *)buf, kCFStringEncodingUTF8);
            *ioSize = sizeof(AudioUnitParameterStringFromValue);
            return noErr;
        }
        case kAudioUnitProperty_ParameterValueFromString: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (*ioSize < sizeof(AudioUnitParameterValueFromString)) return kAudioUnitErr_InvalidPropertyValue;
            AudioUnitParameterValueFromString *vs = (AudioUnitParameterValueFromString *)outData;
            const BloodParamMeta *pm = dau_find_param(au->profile, vs->inParamID);
            if (!pm || !vs->inString) return kAudioUnitErr_InvalidParameter;
            char txt[128];
            if (!CFStringGetCString(vs->inString, txt, (CFIndex)sizeof(txt), kCFStringEncodingUTF8)) {
                return kAudioUnitErr_InvalidPropertyValue;
            }
            double plain = 0.0;
            pthread_mutex_lock(&au->shared_mutex);
            int32_t rc = blood_dsp_v1_param_parse(au->handles.shared_handle, vs->inParamID, txt, &plain);
            pthread_mutex_unlock(&au->shared_mutex);
            if (rc != BLOOD_OK) {
                char *endp = NULL;
                plain = strtod(txt, &endp);
                if (endp == txt) return kAudioUnitErr_InvalidPropertyValue;
            }
            if (plain < pm->min_val) plain = pm->min_val;
            if (plain > pm->max_val) plain = pm->max_val;
            vs->outValue = (AudioUnitParameterValue)plain;
            *ioSize = sizeof(AudioUnitParameterValueFromString);
            return noErr;
        }
        case kAudioUnitProperty_Latency: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            pthread_mutex_lock(&au->shared_mutex);
            uint32_t lat = blood_dsp_v1_latency_samples(au->handles.shared_handle);
            pthread_mutex_unlock(&au->shared_mutex);
            atomic_store_explicit(&au->host_latency, lat, memory_order_release);
            *(Float64 *)outData = (au->sample_rate > 0.0) ? ((double)lat / au->sample_rate) : 0.0;
            *ioSize = sizeof(Float64);
            return noErr;
        }
        case kAudioUnitProperty_TailTime: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            pthread_mutex_lock(&au->shared_mutex);
            uint32_t tl = blood_dsp_v1_tail_samples(au->handles.shared_handle);
            pthread_mutex_unlock(&au->shared_mutex);
            atomic_store_explicit(&au->host_tail, tl, memory_order_release);
            *(Float64 *)outData = (au->sample_rate > 0.0) ? ((double)tl / au->sample_rate) : 0.0;
            *ioSize = sizeof(Float64);
            return noErr;
        }
        case kAudioUnitProperty_OfflineRender:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(UInt32 *)outData = au->offline_render;
            *ioSize = sizeof(UInt32);
            return noErr;
        case kAudioUnitProperty_BypassEffect:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (au->is_music_device) return kAudioUnitErr_InvalidProperty;
            *(UInt32 *)outData = au->bypass;
            *ioSize = sizeof(UInt32);
            return noErr;
        case kAudioUnitProperty_PresentPreset: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            AUPreset *pr = (AUPreset *)outData;
            pr->presetNumber = au->present_preset.presetNumber;
            pr->presetName = au->present_preset.presetName
                ? (CFStringRef)CFRetain(au->present_preset.presetName)
                : CFSTR("Default");
            *ioSize = sizeof(AUPreset);
            return noErr;
        }
        case kAudioUnitProperty_LastRenderError:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(OSStatus *)outData = au->last_render_err;
            *ioSize = sizeof(OSStatus);
            return noErr;
        case kAudioUnitProperty_SupportedNumChannels: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            AUChannelInfo *ci = (AUChannelInfo *)outData;
            ci->inChannels  = (SInt16)au->in_channels;
            ci->outChannels = (SInt16)au->out_channels;
            *ioSize = sizeof(AUChannelInfo);
            return noErr;
        }
        case kMusicDeviceProperty_InstrumentCount:
            if (!au->is_music_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(UInt32 *)outData = 0u;
            *ioSize = sizeof(UInt32);
            return noErr;
        case kMusicDeviceProperty_SupportsStartStopNote:
            if (!au->is_music_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(UInt32 *)outData = 0u;
            *ioSize = sizeof(UInt32);
            return noErr;
        case kAudioUnitProperty_AudioUnitMIDIProtocol:
            if (!au->is_midi_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            *(SInt32 *)outData = au->midi_protocol;
            *ioSize = sizeof(SInt32);
            return noErr;
        case kAudioUnitProperty_MIDIOutputCallbackInfo: {
            /* The names of the MIDI outputs; the host releases the array. */
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (*ioSize < sizeof(CFArrayRef)) return kAudioUnitErr_InvalidPropertyValue;
            CFStringRef name = CFSTR("MIDI Out");
            *(CFArrayRef *)outData = CFArrayCreate(kCFAllocatorDefault, (const void **)&name, 1, &kCFTypeArrayCallBacks);
            *ioSize = sizeof(CFArrayRef);
            return noErr;
        }
        case kAudioUnitProperty_MIDIOutputCallback:
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (*ioSize < sizeof(AUMIDIOutputCallbackStruct)) return kAudioUnitErr_InvalidPropertyValue;
            *(AUMIDIOutputCallbackStruct *)outData = dau_get_midi_out_cb_locked(au);
            *ioSize = sizeof(AUMIDIOutputCallbackStruct);
            return noErr;
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
        case kAudioUnitProperty_CocoaUI: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (elem != 0u) return kAudioUnitErr_InvalidElement;
            if (*ioSize < sizeof(AudioUnitCocoaViewInfo)) return kAudioUnitErr_InvalidPropertyValue;
            CFURLRef bundleUrl = dau_copy_bundle_url();
            CFStringRef clsName = CFStringCreateWithCString(
                kCFAllocatorDefault, BLOOD_DAU_FACTORY_CLS_NAME, kCFStringEncodingUTF8
            );
            if (!bundleUrl || !clsName) {
                if (bundleUrl) CFRelease(bundleUrl);
                if (clsName) CFRelease(clsName);
                return kAudioUnitErr_InvalidPropertyValue;
            }
            AudioUnitCocoaViewInfo *info = (AudioUnitCocoaViewInfo *)outData;
            info->mCocoaAUViewBundleLocation = bundleUrl;
            info->mCocoaAUViewClass[0] = clsName;
            *ioSize = sizeof(AudioUnitCocoaViewInfo);
            return noErr;
        }
        case kBloodDirectAuUiBridgeProp: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (elem != 0u) return kAudioUnitErr_InvalidElement;
            if (*ioSize < sizeof(BloodDirectAuUiBridge)) return kAudioUnitErr_InvalidPropertyValue;
            if (!au->handles.shared_handle) return kAudioUnitErr_Uninitialized;
            BloodDirectAuUiBridge *br = (BloodDirectAuUiBridge *)outData;
            br->shared_handle = au->handles.shared_handle;
            br->shared_mutex  = &au->shared_mutex;
            br->plugin_index  = au->plugin_index;
            br->profile       = au->profile;
            br->midi_push_fn  = dau_ui_midi_push;
            br->midi_push_ctx = au;
            *ioSize = sizeof(BloodDirectAuUiBridge);
            return noErr;
        }
#endif
        case kAudioUnitProperty_ClassInfo: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            CFMutableDictionaryRef dict = CFDictionaryCreateMutable(
                kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
            );
            int32_t ver  = 0;
            int32_t ty   = (int32_t)au->comp_desc.componentType;
            int32_t subt = (int32_t)au->comp_desc.componentSubType;
            int32_t manu = (int32_t)au->comp_desc.componentManufacturer;
            CFNumberRef nVer  = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &ver);
            CFNumberRef nTy   = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &ty);
            CFNumberRef nSubt = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &subt);
            CFNumberRef nManu = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &manu);
            CFDictionarySetValue(dict, CFSTR(kAUPresetVersionKey), nVer);
            CFDictionarySetValue(dict, CFSTR(kAUPresetTypeKey), nTy);
            CFDictionarySetValue(dict, CFSTR(kAUPresetSubtypeKey), nSubt);
            CFDictionarySetValue(dict, CFSTR(kAUPresetManufacturerKey), nManu);
            CFDictionarySetValue(
                dict, CFSTR(kAUPresetNameKey),
                au->present_preset.presetName ? au->present_preset.presetName : CFSTR("Default")
            );
            CFRelease(nVer); CFRelease(nTy); CFRelease(nSubt); CFRelease(nManu);

            const uint32_t cap = 256u * 1024u;
            uint8_t *buf = (uint8_t *)malloc(cap);
            if (buf) {
                DauMemStream ms = { buf, 0u, cap, 0u };
                BloodStreamV1 st = { &ms, NULL, dau_stream_write };
                pthread_mutex_lock(&au->shared_mutex);
                int32_t rc = blood_dsp_v1_state_save(au->handles.shared_handle, &st, 0u);
                pthread_mutex_unlock(&au->shared_mutex);
                if (rc == BLOOD_OK && ms.len > 0u) {
                    CFDataRef blob = CFDataCreate(kCFAllocatorDefault, buf, (CFIndex)ms.len);
                    CFDictionarySetValue(dict, CFSTR("blood-dsp-state"), blob);
                    CFRelease(blob);
                }
                free(buf);
            }
            *(CFPropertyListRef *)outData = dict;
            *ioSize = sizeof(CFPropertyListRef);
            return noErr;
        }
        default:
            return kAudioUnitErr_InvalidProperty;
    }
}

static bool dau_dict_check_fourcc(CFDictionaryRef dict, CFStringRef key, OSType expected) {
    CFTypeRef v = CFDictionaryGetValue(dict, key);
    if (!v) return true;
    if (CFGetTypeID(v) != CFNumberGetTypeID()) return false;
    int32_t got = 0;
    if (!CFNumberGetValue((CFNumberRef)v, kCFNumberSInt32Type, &got)) return false;
    return (OSType)got == expected;
}

static OSStatus dau_set_prop(
    void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem,
    const void *inData, UInt32 inSize
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!inData) {
        if (id == kAudioUnitProperty_MIDIOutputCallback && inSize == 0u) {
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            dau_set_midi_out_cb(au, NULL);
            return noErr;
        }
        return kAudio_ParamError;
    }
    switch (id) {
        case kAudioUnitProperty_StreamFormat: {
            if (inSize < sizeof(AudioStreamBasicDescription)) return kAudioUnitErr_InvalidPropertyValue;
            if (au->initialized) return kAudioUnitErr_Initialized;
            const AudioStreamBasicDescription *f = (const AudioStreamBasicDescription *)inData;
            if (f->mFormatID != kAudioFormatLinearPCM || f->mBitsPerChannel != 32u ||
                (f->mFormatFlags & kAudioFormatFlagIsFloat) == 0u ||
                f->mFramesPerPacket != 1u || f->mSampleRate <= 0.0) {
                return kAudioUnitErr_FormatNotSupported;
            }
            if (f->mChannelsPerFrame > 1u && (f->mFormatFlags & kAudioFormatFlagIsNonInterleaved) == 0u) {
                return kAudioUnitErr_FormatNotSupported;
            }
            au->sample_rate = f->mSampleRate;
            if (scope == kAudioUnitScope_Input) {
                if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                if (f->mChannelsPerFrame != au->in_channels) return kAudioUnitErr_FormatNotSupported;
                au->in_fmt = *f;
            } else if (scope == kAudioUnitScope_Output) {
                if (au->out_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                if (f->mChannelsPerFrame != au->out_channels) return kAudioUnitErr_FormatNotSupported;
                au->out_fmt = *f;
            } else return kAudioUnitErr_InvalidScope;
            return noErr;
        }
        case kAudioUnitProperty_MaximumFramesPerSlice:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(UInt32)) return kAudioUnitErr_InvalidPropertyValue;
            if (au->initialized) return kAudioUnitErr_Initialized;
            au->max_frames = *(const UInt32 *)inData;
            if (au->max_frames == 0u || au->max_frames > DAU_MAX_FRAMES) au->max_frames = DAU_MAX_FRAMES;
            dau_notify_prop(au, id, scope, elem);
            return noErr;
        case kAudioUnitProperty_OfflineRender:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(UInt32)) return kAudioUnitErr_InvalidPropertyValue;
            au->offline_render = *(const UInt32 *)inData;
            blood_dsp_v1_set_render_mode(&au->handles, au->offline_render ? BLOOD_RENDER_OFFLINE : BLOOD_RENDER_REALTIME);
            return noErr;
        case kAudioUnitProperty_BypassEffect:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (au->is_music_device) return kAudioUnitErr_InvalidProperty;
            if (inSize < sizeof(UInt32)) return kAudioUnitErr_InvalidPropertyValue;
            au->bypass = *(const UInt32 *)inData;
            return noErr;
        case kAudioUnitProperty_MIDIOutputCallback:
            if (!au->profile->has_note_out) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(AUMIDIOutputCallbackStruct)) return kAudioUnitErr_InvalidPropertyValue;
            dau_set_midi_out_cb(au, (const AUMIDIOutputCallbackStruct *)inData);
            return noErr;
        case kAudioUnitProperty_HostMIDIProtocol: {
            if (!au->is_midi_device) return kAudioUnitErr_InvalidProperty;
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (au->initialized) return kAudioUnitErr_Initialized;
            if (inSize < sizeof(SInt32)) return kAudioUnitErr_InvalidPropertyValue;
            SInt32 proto = *(const SInt32 *)inData;
            if (proto == kMIDIProtocol_1_0 || proto == kMIDIProtocol_2_0) {
                au->midi_protocol = proto;
                return noErr;
            }
            return kAudioUnitErr_InvalidPropertyValue;
        }
        case kAudioUnitProperty_PresentPreset: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(AUPreset)) return kAudioUnitErr_InvalidPropertyValue;
            const AUPreset *pr = (const AUPreset *)inData;
            if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
            au->present_preset.presetNumber = pr->presetNumber;
            au->present_preset.presetName = pr->presetName ? (CFStringRef)CFRetain(pr->presetName) : NULL;
            dau_notify_prop(au, id, scope, elem);
            return noErr;
        }
        case kAudioUnitProperty_MakeConnection:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
            if (inSize < sizeof(AudioUnitConnection)) return kAudioUnitErr_InvalidPropertyValue;
            au->in_conn = *(const AudioUnitConnection *)inData;
            memset(&au->in_cb, 0, sizeof(au->in_cb));
            return noErr;
        case kAudioUnitProperty_SetRenderCallback:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            if (au->in_channels == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
            if (inSize < sizeof(AURenderCallbackStruct)) return kAudioUnitErr_InvalidPropertyValue;
            au->in_cb = *(const AURenderCallbackStruct *)inData;
            memset(&au->in_conn, 0, sizeof(au->in_conn));
            return noErr;
        case kAudioUnitProperty_HostCallbacks:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(HostCallbackInfo)) return kAudioUnitErr_InvalidPropertyValue;
            au->host_cb = *(const HostCallbackInfo *)inData;
            return noErr;
        case kAudioUnitProperty_ClassInfo: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(CFPropertyListRef)) return kAudioUnitErr_InvalidPropertyValue;
            CFPropertyListRef plist = *(const CFPropertyListRef *)inData;
            if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) return kAudioUnitErr_InvalidPropertyValue;
            CFDictionaryRef dict = (CFDictionaryRef)plist;
            if (!dau_dict_check_fourcc(dict, CFSTR(kAUPresetTypeKey), au->comp_desc.componentType) ||
                !dau_dict_check_fourcc(dict, CFSTR(kAUPresetSubtypeKey), au->comp_desc.componentSubType) ||
                !dau_dict_check_fourcc(dict, CFSTR(kAUPresetManufacturerKey), au->comp_desc.componentManufacturer)) {
                return kAudioUnitErr_InvalidPropertyValue;
            }
            CFStringRef pname = (CFStringRef)CFDictionaryGetValue(dict, CFSTR(kAUPresetNameKey));
            if (pname && CFGetTypeID(pname) == CFStringGetTypeID()) {
                if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
                au->present_preset.presetName = (CFStringRef)CFRetain(pname);
            }
            CFDataRef blob = (CFDataRef)CFDictionaryGetValue(dict, CFSTR("blood-dsp-state"));
            if (blob && CFGetTypeID(blob) == CFDataGetTypeID()) {
                DauMemStream ms = {
                    (uint8_t *)CFDataGetBytePtr(blob),
                    (uint32_t)CFDataGetLength(blob),
                    (uint32_t)CFDataGetLength(blob),
                    0u
                };
                BloodStreamV1 st = { &ms, dau_stream_read, NULL };
                pthread_mutex_lock(&au->shared_mutex);
                blood_dsp_v1_state_load(&au->handles, &st, 0u);
                pthread_mutex_unlock(&au->shared_mutex);
            }
            dau_notify_prop(au, id, scope, elem);
            return noErr;
        }
        default:
            return kAudioUnitErr_InvalidProperty;
    }
}

static OSStatus dau_get_param(
    void *self, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement elem, AudioUnitParameterValue *outVal
) {
    (void)elem;
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (scope != kAudioUnitScope_Global || !outVal || !dau_find_param(au->profile, id)) return kAudioUnitErr_InvalidParameter;
    double v = 0.0;
    pthread_mutex_lock(&au->shared_mutex);
    int32_t rc = blood_dsp_v1_param_get(au->handles.shared_handle, id, &v);
    pthread_mutex_unlock(&au->shared_mutex);
    if (rc != BLOOD_OK) return kAudioUnitErr_InvalidParameter;
    *outVal = (AudioUnitParameterValue)v;
    return noErr;
}

static OSStatus dau_sched_params(void *self, const AudioUnitParameterEvent *events, UInt32 count) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!events && count > 0u) return kAudio_ParamError;
    uint32_t w = atomic_load_explicit(&au->param_w, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&au->param_r, memory_order_acquire);
    if (count > DAU_RING_CAP - (w - r)) return kAudioUnitErr_TooManyFramesToProcess;
    for (UInt32 i = 0; i < count; ++i) {
        const AudioUnitParameterEvent *point = &events[i];
        if (point->scope != kAudioUnitScope_Global || !dau_find_param(au->profile, point->parameter))
            return kAudioUnitErr_InvalidParameter;
        /* The adapter does not advertise kAudioUnitParameterFlag_CanRamp. */
        if (point->eventType != kParameterEvent_Immediate) return kAudio_ParamError;
        au->param_ring[w++ & DAU_RING_MASK] = (BloodEventV1){
            .kind = BLOOD_EVT_PARAM_VALUE,
            .target_id = point->parameter,
            .note_id = -1,
            .sample_offset = point->eventValues.immediate.bufferOffset,
            .value = point->eventValues.immediate.value,
        };
    }
    atomic_store_explicit(&au->param_w, w, memory_order_release);
    return noErr;
}

static OSStatus dau_set_param(
    void *self, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement elem,
    AudioUnitParameterValue val, UInt32 offset
) {
    if (offset) {
        AudioUnitParameterEvent point = {.scope = scope, .element = elem, .parameter = id,
                                         .eventType = kParameterEvent_Immediate};
        point.eventValues.immediate.bufferOffset = offset;
        point.eventValues.immediate.value = val;
        return dau_sched_params(self, &point, 1);
    }
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (scope != kAudioUnitScope_Global || !dau_find_param(au->profile, id)) return kAudioUnitErr_InvalidParameter;
    pthread_mutex_lock(&au->shared_mutex);
    int32_t rc = blood_dsp_v1_param_set(au->handles.shared_handle, id, (double)val);
    pthread_mutex_unlock(&au->shared_mutex);
    return (rc == BLOOD_OK) ? noErr : kAudioUnitErr_InvalidParameter;
}

static OSStatus dau_midi_event(void *self, UInt32 status, UInt32 d1, UInt32 d2, UInt32 offset) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BloodEventV1 ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = BLOOD_EVT_MIDI1;
    ev.sample_offset = offset & kMusicDeviceSampleFrameMask_SampleOffset;
    ev.note_id = -1;
    ev.channel = (int16_t)(status & 0x0Fu);
    ev.midi_bytes[0] = (uint8_t)(status & 0xFFu);
    ev.midi_bytes[1] = (uint8_t)(d1 & 0x7Fu);
    ev.midi_bytes[2] = (uint8_t)(d2 & 0x7Fu);
    dau_push_ring_event(au, &ev);
    return noErr;
}

static void dau_push_sysex(DirectAu2Instance *au, const UInt8 *inData, UInt32 inLength, UInt32 offset) {
    uint32_t mw = atomic_load_explicit(&au->midi_w, memory_order_relaxed);
    uint32_t mr = atomic_load_explicit(&au->midi_r, memory_order_acquire);
    if ((mw - mr) >= DAU_RING_CAP) return;
    uint32_t sw = atomic_load_explicit(&au->in_sysex_w, memory_order_relaxed);
    uint32_t sr = atomic_load_explicit(&au->in_sysex_r, memory_order_acquire);
    if ((sw - sr) >= DAU_IN_SYSEX_SLOTS) return;
    uint32_t slot = sw & DAU_IN_SYSEX_SLOT_MASK;
    uint32_t copy_len = (inLength > DAU_IN_SYSEX_SLOT_MAX) ? DAU_IN_SYSEX_SLOT_MAX : inLength;
    memcpy(au->in_sysex_slots[slot], inData, copy_len);
    atomic_store_explicit(&au->in_sysex_w, sw + 1u, memory_order_release);
    BloodEventV1 ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = BLOOD_EVT_MIDI_SYSEX;
    ev.sample_offset = offset;
    ev.note_id = -1;
    ev.sysex_ptr = au->in_sysex_slots[slot];
    ev.sysex_size = copy_len;
    au->midi_ring[mw & DAU_RING_MASK] = ev;
    atomic_store_explicit(&au->midi_w, mw + 1u, memory_order_release);
}

static OSStatus dau_midi_sysex(void *self, const UInt8 *inData, UInt32 inLength) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!inData && inLength > 0u) return kAudio_ParamError;
    if (inLength == 0u) return noErr;
    dau_push_sysex(au, inData, inLength, 0u);
    return noErr;
}

static void dau_push_midi1(DirectAu2Instance *au, UInt32 offset, uint32_t status, uint32_t d1, uint32_t d2) {
    BloodEventV1 ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = BLOOD_EVT_MIDI1;
    ev.sample_offset = offset;
    ev.note_id = -1;
    ev.channel = (int16_t)(status & 0x0Fu);
    ev.midi_bytes[0] = (uint8_t)(status & 0xFFu);
    ev.midi_bytes[1] = (uint8_t)(d1 & 0x7Fu);
    ev.midi_bytes[2] = (uint8_t)(d2 & 0x7Fu);
    dau_push_ring_event(au, &ev);
}

/*
 * A MIDI 2.0 channel voice message other than a note, as the MIDI 1.0 messages it stands for
 * (the downscaling of the MIDI 2.0 translation rules: the top bits of each value). Returns false
 * for a message MIDI 1.0 has no form of (per-note controllers and the like).
 */
static bool dau_midi2_to_midi1(DirectAu2Instance *au, UInt32 offset, uint32_t w0, uint32_t w1) {
    uint32_t st_hi = (w0 >> 16) & 0xF0u;
    uint32_t ch = (w0 >> 16) & 0x0Fu;
    uint32_t idx = (w0 >> 8) & 0x7Fu;
    switch (st_hi) {
        case 0xA0u: dau_push_midi1(au, offset, 0xA0u | ch, idx, w1 >> 25); return true;
        case 0xB0u: dau_push_midi1(au, offset, 0xB0u | ch, idx, w1 >> 25); return true;
        case 0xC0u:
            if (w0 & 1u) { /* bank valid */
                dau_push_midi1(au, offset, 0xB0u | ch, 0u, (w1 >> 8) & 0x7Fu);
                dau_push_midi1(au, offset, 0xB0u | ch, 32u, w1 & 0x7Fu);
            }
            dau_push_midi1(au, offset, 0xC0u | ch, (w1 >> 24) & 0x7Fu, 0u);
            return true;
        case 0xD0u: dau_push_midi1(au, offset, 0xD0u | ch, w1 >> 25, 0u); return true;
        case 0xE0u: {
            uint32_t v14 = w1 >> 18;
            dau_push_midi1(au, offset, 0xE0u | ch, v14 & 0x7Fu, v14 >> 7);
            return true;
        }
        case 0x20u: case 0x30u: { /* registered / assignable controller: one RPN or NRPN reading */
            uint32_t v14 = w1 >> 18;
            bool rpn = st_hi == 0x20u;
            dau_push_midi1(au, offset, 0xB0u | ch, rpn ? 101u : 99u, idx);
            dau_push_midi1(au, offset, 0xB0u | ch, rpn ? 100u : 98u, w0 & 0x7Fu);
            dau_push_midi1(au, offset, 0xB0u | ch, 6u, v14 >> 7);
            dau_push_midi1(au, offset, 0xB0u | ch, 38u, v14 & 0x7Fu);
            return true;
        }
        default: return false;
    }
}

/* One UMP SysEx7 packet (the same in both protocols): up to six bytes of a message. */
static void dau_sysex7_packet(DirectAu2Instance *au, UInt32 offset, uint32_t w0, uint32_t w1) {
    uint32_t form = (w0 >> 20) & 0x0Fu; /* 0 complete, 1 start, 2 continue, 3 end */
    if (form > 3u) return;
    uint32_t n = (w0 >> 16) & 0x0Fu;
    if (n > 6u) n = 6u;
    const uint8_t b[6] = {
        (uint8_t)((w0 >> 8) & 0x7Fu), (uint8_t)(w0 & 0x7Fu), (uint8_t)((w1 >> 24) & 0x7Fu),
        (uint8_t)((w1 >> 16) & 0x7Fu), (uint8_t)((w1 >> 8) & 0x7Fu), (uint8_t)(w1 & 0x7Fu)
    };
    if (form == 0u || form == 1u) {
        au->sx_acc[0] = 0xF0u;
        au->sx_acc_len = 1u;
        au->sx_acc_open = true;
    }
    if (!au->sx_acc_open) return;
    /* A message longer than a slot keeps its first bytes; the rest is dropped, as on the other path. */
    for (uint32_t i = 0u; i < n && au->sx_acc_len < DAU_IN_SYSEX_SLOT_MAX - 1u; ++i) au->sx_acc[au->sx_acc_len++] = b[i];
    if (form == 0u || form == 3u) {
        au->sx_acc[au->sx_acc_len++] = 0xF7u;
        dau_push_sysex(au, au->sx_acc, au->sx_acc_len, offset);
        au->sx_acc_open = false;
        au->sx_acc_len = 0u;
    }
}

/* Words of the Universal MIDI Packet whose first word has this message type. */
static uint32_t dau_ump_words(uint32_t mt) {
    static const uint8_t n[16] = { 1u, 1u, 1u, 2u, 2u, 4u, 1u, 1u, 2u, 2u, 2u, 3u, 3u, 4u, 4u, 4u };
    return n[mt & 0x0Fu];
}

static OSStatus dau_midi_event_list(void *self, UInt32 offset, const struct MIDIEventList *evtlist) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!evtlist) return kAudio_ParamError;
    UInt32 sample_off = offset & kMusicDeviceSampleFrameMask_SampleOffset;
    const MIDIEventPacket *pkt = &evtlist->packet[0];
    for (UInt32 i = 0u; i < evtlist->numPackets; ++i) {
        /* One packet holds one or more messages back to back. */
        uint32_t at = 0u;
        while (at < pkt->wordCount) {
            uint32_t w0 = pkt->words[at];
            uint32_t mt = (w0 >> 28) & 0x0Fu;
            uint32_t wc = dau_ump_words(mt);
            if (wc > pkt->wordCount - at) break;
            const UInt32 *words = &pkt->words[at];
            at += wc;
            BloodEventV1 ev;
            memset(&ev, 0, sizeof(ev));
            ev.sample_offset = sample_off;
            ev.note_id = -1;

            if (mt == 0x2u) {
                /* UMP MIDI 1.0 Channel Voice -> lossless BLOOD_EVT_MIDI1 (universal across all Blood synths) */
                dau_push_midi1(au, sample_off, (w0 >> 16) & 0xFFu, (w0 >> 8) & 0x7Fu, w0 & 0x7Fu);
            } else if (mt == 0x4u) {
                /* UMP MIDI 2.0 Channel Voice: notes keep their 16-bit velocity; what MIDI 1.0 can
                 * say goes on as MIDI 1.0; the rest is passed as raw UMP. */
                uint8_t st_hi = (uint8_t)((w0 >> 16) & 0xF0u);
                int16_t ch    = (int16_t)((w0 >> 16) & 0x0Fu);
                int16_t key   = (int16_t)((w0 >> 8) & 0x7Fu);
                uint32_t w1   = words[1];
                if (st_hi == 0x90u) {
                    double vel = (double)((w1 >> 16) & 0xFFFFu) / 65535.0;
                    if (vel <= 0.0) vel = 1.0 / 65535.0;
                    ev.kind = BLOOD_EVT_NOTE_ON;
                    ev.channel = ch;
                    ev.key = key;
                    ev.value = vel;
                    dau_push_ring_event(au, &ev);
                } else if (st_hi == 0x80u) {
                    ev.kind = BLOOD_EVT_NOTE_OFF;
                    ev.channel = ch;
                    ev.key = key;
                    ev.value = (double)((w1 >> 16) & 0xFFFFu) / 65535.0;
                    dau_push_ring_event(au, &ev);
                } else if (!dau_midi2_to_midi1(au, sample_off, w0, w1)) {
                    ev.kind = BLOOD_EVT_MIDI2_UMP;
                    ev.ump_word_count = (uint16_t)wc;
                    for (uint32_t w = 0u; w < wc; ++w) ev.ump_words[w] = words[w];
                    dau_push_ring_event(au, &ev);
                }
            } else if (mt == 0x1u) {
                /* System common and real time (clock, start, stop, song position ...). */
                dau_push_midi1(au, sample_off, (w0 >> 16) & 0xFFu, (w0 >> 8) & 0x7Fu, w0 & 0x7Fu);
            } else if (mt == 0x3u) {
                dau_sysex7_packet(au, sample_off, w0, words[1]);
            } else if (mt != 0x0u) {
                ev.kind = BLOOD_EVT_MIDI2_UMP;
                ev.ump_word_count = (uint16_t)wc;
                for (uint32_t w = 0u; w < wc; ++w) ev.ump_words[w] = words[w];
                dau_push_ring_event(au, &ev);
            }
        }
        pkt = MIDIEventPacketNext(pkt);
    }
    return noErr;
}

/* Bytes of a MIDI 1.0 message with this status byte (0 for a status that is not one message). */
static uint32_t dau_midi1_len(uint8_t st) {
    if (st < 0x80u) return 0u;
    if (st < 0xF0u) return ((st & 0xF0u) == 0xC0u || (st & 0xF0u) == 0xD0u) ? 2u : 3u;
    switch (st) {
        case 0xF1u: case 0xF3u: return 2u;
        case 0xF2u: return 3u;
        case 0xF0u: case 0xF7u: return 0u;
        default: return 1u;
    }
}

/*
 * Hands the block's output events to the host's MIDI output callback as one MIDIPacketList. The
 * time stamp of each packet is its sample offset in the block, as the callback expects. The list
 * is built by hand in a buffer sized for the worst case, so nothing here allocates or needs
 * CoreMIDI at link time. Notes go out as MIDI 1.0 note messages.
 */
static void dau_send_midi_out(DirectAu2Instance *au, const AudioTimeStamp *ts, uint32_t count) {
    AUMIDIOutputCallbackStruct cb;
    if (count == 0u || !dau_try_read_midi_out_cb_rt(au, &cb)) return;
    MIDIPacketList *list = (MIDIPacketList *)(void *)au->midi_out_pkts;
    const uint8_t *end = au->midi_out_pkts + sizeof(au->midi_out_pkts);
    list->numPackets = 0u;
    MIDIPacket *pk = &list->packet[0];
    for (uint32_t i = 0u; i < count; ++i) {
        const BloodEventV1 *e = &au->out_events[i];
        uint8_t msg[3] = { 0u, 0u, 0u };
        const uint8_t *src = msg;
        uint32_t len = 0u;
        if (e->kind == BLOOD_EVT_NOTE_ON || e->kind == BLOOD_EVT_NOTE_OFF) {
            if (e->key < 0 || e->key > 127) continue;
            long vel = lround(e->value * 127.0);
            if (vel > 127) vel = 127;
            if (e->kind == BLOOD_EVT_NOTE_ON && vel < 1) vel = 1; /* velocity 0 would read as a note off */
            if (vel < 0) vel = 0;
            msg[0] = (uint8_t)((e->kind == BLOOD_EVT_NOTE_ON ? 0x90u : 0x80u) | ((uint32_t)(e->channel < 0 ? 0 : e->channel) & 0x0Fu));
            msg[1] = (uint8_t)e->key;
            msg[2] = (uint8_t)vel;
            len = 3u;
        } else if (e->kind == BLOOD_EVT_MIDI1) {
            msg[0] = e->midi_bytes[0];
            msg[1] = e->midi_bytes[1];
            msg[2] = e->midi_bytes[2];
            len = dau_midi1_len(msg[0]);
        } else if (e->kind == BLOOD_EVT_MIDI_SYSEX && e->sysex_ptr && e->sysex_size > 0u && e->sysex_size <= 65535u) {
            src = e->sysex_ptr;
            len = e->sysex_size;
        }
        if (len == 0u) continue;
        if ((const uint8_t *)pk->data + len > end) break;
        pk->timeStamp = (MIDITimeStamp)e->sample_offset;
        pk->length = (UInt16)len;
        memcpy(pk->data, src, len);
        list->numPackets++;
        pk = MIDIPacketNext(pk);
        if ((const uint8_t *)pk->data > end) break;
    }
    if (list->numPackets > 0u) {
        (void)cb.midiOutputCallback(cb.userData, ts, 0u, list);
    }
}

static OSStatus dau_render(
    void *self, AudioUnitRenderActionFlags *ioActionFlags, const AudioTimeStamp *inTimeStamp,
    UInt32 inBusNumber, UInt32 inNumberFrames, AudioBufferList *ioData
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!au->initialized) return kAudioUnitErr_Uninitialized;
    if (inBusNumber != 0u || !ioData || inNumberFrames > au->max_frames) return kAudioUnitErr_TooManyFramesToProcess;
    if (inNumberFrames == 0u) return noErr;
    BLOOD_RT_THREAD_ENTER();

    /* 1. Pull input audio if this is an effect */
    uint32_t in_bus_n = 0u;
    if (au->in_channels > 0u) {
        struct { UInt32 n; AudioBuffer b[BLOOD_SHIM_MAX_CHANNELS_PER_BUS]; } inAbl;
        inAbl.n = au->in_channels;
        for (UInt32 c = 0u; c < au->in_channels; ++c) {
            inAbl.b[c].mNumberChannels = 1u;
            inAbl.b[c].mDataByteSize = inNumberFrames * sizeof(float);
            inAbl.b[c].mData = au->in_bufs[c];
        }
        OSStatus pullErr = noErr;
        AudioUnitRenderActionFlags pf = 0u;
        if (au->in_cb.inputProc) {
            pullErr = au->in_cb.inputProc(au->in_cb.inputProcRefCon, &pf, inTimeStamp, 0u, inNumberFrames, (AudioBufferList *)&inAbl);
        } else if (au->in_conn.sourceAudioUnit) {
            pullErr = AudioUnitRender(au->in_conn.sourceAudioUnit, &pf, inTimeStamp, au->in_conn.sourceOutputNumber, inNumberFrames, (AudioBufferList *)&inAbl);
        } else {
            for (UInt32 c = 0u; c < au->in_channels; ++c) memset(au->in_bufs[c], 0, inNumberFrames * sizeof(float));
        }
        if (pullErr != noErr) {
            au->last_render_err = pullErr;
            return pullErr;
        }
        in_bus_n = 1u;
        if (au->bypass) {
            for (UInt32 c = 0u; c < ioData->mNumberBuffers && c < au->in_channels; ++c) {
                if (!ioData->mBuffers[c].mData) ioData->mBuffers[c].mData = au->in_bufs[c];
                else memcpy(ioData->mBuffers[c].mData, au->in_bufs[c], inNumberFrames * sizeof(float));
                ioData->mBuffers[c].mDataByteSize = inNumberFrames * sizeof(float);
            }
            return noErr;
        }
    }

    /* 2. Drain lock-free MIDI 1.0 / SysEx / MIDI 2.0 UMP, parameter, and UI MIDI rings */
    uint32_t ev_cnt = 0u;
    uint32_t sx_drained = 0u;
    uint32_t r = atomic_load_explicit(&au->midi_r, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&au->midi_w, memory_order_acquire);
    while (r != w && ev_cnt < DAU_MAX_EVENTS) {
        BloodEventV1 ev = au->midi_ring[r & DAU_RING_MASK];
        if (ev.kind == BLOOD_EVT_MIDI_SYSEX) sx_drained++;
        au->in_events[ev_cnt++] = ev;
        ++r;
    }
    if (ev_cnt > 0u) atomic_store_explicit(&au->midi_r, r, memory_order_release);
    r = atomic_load_explicit(&au->param_r, memory_order_relaxed);
    w = atomic_load_explicit(&au->param_w, memory_order_acquire);
    if (atomic_exchange_explicit(&au->param_clear_pending, 0, memory_order_acq_rel) != 0) {
        uint32_t target = atomic_load_explicit(&au->param_clear_to, memory_order_acquire);
        if ((int32_t)(target - r) > 0 && (int32_t)(w - target) >= 0) r = target;
    }
    while (r != w && ev_cnt < DAU_MAX_EVENTS) {
        au->in_events[ev_cnt++] = au->param_ring[r++ & DAU_RING_MASK];
    }
    atomic_store_explicit(&au->param_r, r, memory_order_release);
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
    r = atomic_load_explicit(&au->gui_midi_r, memory_order_relaxed);
    w = atomic_load_explicit(&au->gui_midi_w, memory_order_acquire);
    while (r != w && ev_cnt < DAU_MAX_EVENTS) {
        uint32_t packed = au->gui_midi_ring[r & DAU_GUI_MIDI_MASK];
        ++r;
        BloodEventV1 *ev = &au->in_events[ev_cnt++];
        memset(ev, 0, sizeof(*ev));
        ev->kind = BLOOD_EVT_MIDI1;
        ev->sample_offset = 0u;
        ev->note_id = -1;
        ev->channel = (int16_t)(packed & 0x0Fu);
        ev->midi_bytes[0] = (uint8_t)(packed & 0xFFu);
        ev->midi_bytes[1] = (uint8_t)((packed >> 8u) & 0x7Fu);
        ev->midi_bytes[2] = (uint8_t)((packed >> 16u) & 0x7Fu);
    }
    atomic_store_explicit(&au->gui_midi_r, r, memory_order_release);
#endif
    blood_order_events(au->in_events, au->out_events, ev_cnt);

    /* 3. Optional host transport query */
    BloodTransportV1 tr;
    const BloodTransportV1 *tr_ptr = NULL;
    if (au->host_cb.beatAndTempoProc || au->host_cb.transportStateProc) {
        memset(&tr, 0, sizeof(tr));
        Float64 beat = 0.0, tempo = 120.0;
        if (au->host_cb.beatAndTempoProc &&
            au->host_cb.beatAndTempoProc(au->host_cb.hostUserData, &beat, &tempo) == noErr) {
            if (tempo > 0.0) {
                tr.flags |= DAU_TR_HAS_TEMPO;
                tr.tempo_bpm = tempo;
            }
            tr.flags |= DAU_TR_HAS_BEATS_TIMELINE;
            tr.song_pos_beats = beat;
        }
        Boolean playing = false, changed = false, cycling = false;
        Float64 sample_in_tl = 0.0, cyc_start = 0.0, cyc_end = 0.0;
        if (au->host_cb.transportStateProc &&
            au->host_cb.transportStateProc(au->host_cb.hostUserData, &playing, &changed, &sample_in_tl, &cycling, &cyc_start, &cyc_end) == noErr) {
            if (playing) tr.flags |= DAU_TR_IS_PLAYING;
            if (cycling) {
                tr.flags |= DAU_TR_IS_LOOP_ACTIVE;
                tr.loop_start_beats = cyc_start;
                tr.loop_end_beats = cyc_end;
            }
        }
        tr_ptr = &tr;
    }

    BloodInF32ChanV1 in_chs[BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    BloodOutF32ChanV1 out_chs[BLOOD_SHIM_MAX_CHANNELS_PER_BUS];
    for (uint32_t c = 0u; c < au->in_channels && c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
        in_chs[c].ptr = au->in_bufs[c];
    }
    for (uint32_t c = 0u; c < au->out_channels && c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
        out_chs[c].ptr = au->out_bufs[c];
    }
    BloodAudioBusPtrsV1 in_bus  = { in_chs, NULL, NULL, NULL, au->in_channels, 32u, 0u, 0u, 0u };
    BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, au->out_channels, 32u, 0u, 0u, 0u };
    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

    BloodProcessV1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.steady_time = (inTimeStamp && (inTimeStamp->mFlags & kAudioTimeStampSampleTimeValid)) ? (int64_t)inTimeStamp->mSampleTime : -1;
    bp.frames_count = inNumberFrames;
    bp.process_flags = au->offline_render ? BLOOD_PROCESS_OFFLINE : 0u;
    bp.transport = tr_ptr;
    bp.audio_input_count = in_bus_n;
    bp.audio_output_count = au->out_channels > 0u ? 1u : 0u;
    bp.audio_inputs = in_bus_n ? &in_bus : NULL;
    bp.audio_outputs = au->out_channels > 0u ? &out_bus : NULL;
    bp.in_events = ev_cnt ? au->in_events : NULL;
    bp.in_event_count = ev_cnt;
    bp.out_event_cap = DAU_MAX_EVENTS;
    bp.out_events = au->out_events;
    bp.out_event_count = &out_ev;
    bp.out_sysex_arena = au->out_sysex;
    bp.out_sysex_cap = DAU_SYSEX_CAP;
    bp.out_sysex_used = &out_sx;
    bp.out_dropped_events = &out_drop;

    BloodFtzGuard ftz = blood_ftz_enter();
    int32_t rc = blood_dsp_v1_process(au->handles.audio_handle, &bp);
    blood_ftz_leave(ftz);
    if (sx_drained > 0u) {
        uint32_t sr = atomic_load_explicit(&au->in_sysex_r, memory_order_relaxed);
        atomic_store_explicit(&au->in_sysex_r, sr + sx_drained, memory_order_release);
    }
    if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) {
        atomic_store_explicit(&au->fault_latched, 1, memory_order_release);
        blood_dsp_v1_unstrand_after_trap(au->handles.audio_handle);
        for (UInt32 c = 0u; c < ioData->mNumberBuffers; ++c) {
            if (ioData->mBuffers[c].mData) memset(ioData->mBuffers[c].mData, 0, inNumberFrames * sizeof(float));
        }
        return noErr;
    }

    for (UInt32 c = 0u; c < ioData->mNumberBuffers && c < au->out_channels; ++c) {
        if (!ioData->mBuffers[c].mData) ioData->mBuffers[c].mData = au->out_bufs[c];
        else memcpy(ioData->mBuffers[c].mData, au->out_bufs[c], inNumberFrames * sizeof(float));
        ioData->mBuffers[c].mDataByteSize = inNumberFrames * sizeof(float);
    }
    if (ioActionFlags) *ioActionFlags &= ~kAudioUnitRenderAction_OutputIsSilence;
    uint32_t n_emit = (out_ev > DAU_MAX_EVENTS) ? DAU_MAX_EVENTS : out_ev;
    dau_send_midi_out(au, inTimeStamp, n_emit);
    return noErr;
}

static OSStatus dau_add_prop_listener(void *s, AudioUnitPropertyID id, AudioUnitPropertyListenerProc p, void *ud) {
    DirectAu2Instance *au = (DirectAu2Instance *)s;
    if (!au || !p) return kAudio_ParamError;
    for (uint32_t i = 0u; i < DAU_MAX_PROP_LISTENERS; ++i) {
        if (!au->prop_listeners[i].used) {
            au->prop_listeners[i].used = true;
            au->prop_listeners[i].id = id;
            au->prop_listeners[i].proc = p;
            au->prop_listeners[i].user_data = ud;
            return noErr;
        }
    }
    return noErr;
}
static OSStatus dau_rem_prop_listener(void *s, AudioUnitPropertyID id, AudioUnitPropertyListenerProc p, void *ud) {
    DirectAu2Instance *au = (DirectAu2Instance *)s;
    if (!au) return kAudio_ParamError;
    for (uint32_t i = 0u; i < DAU_MAX_PROP_LISTENERS; ++i) {
        if (au->prop_listeners[i].used && au->prop_listeners[i].id == id &&
            au->prop_listeners[i].proc == p && au->prop_listeners[i].user_data == ud) {
            au->prop_listeners[i].used = false;
        }
    }
    return noErr;
}
static OSStatus dau_add_render_notify(void *s, AURenderCallback cb, void *ud) {
    (void)s; (void)cb; (void)ud; return noErr;
}
static OSStatus dau_rem_render_notify(void *s, AURenderCallback cb, void *ud) {
    (void)s; (void)cb; (void)ud; return noErr;
}

static AudioComponentMethod dau_lookup_common(SInt16 selector) {
    switch (selector) {
        case kAudioUnitInitializeSelect:                        return (AudioComponentMethod)dau_initialize;
        case kAudioUnitUninitializeSelect:                      return (AudioComponentMethod)dau_uninitialize;
        case kAudioUnitGetPropertyInfoSelect:                   return (AudioComponentMethod)dau_get_prop_info;
        case kAudioUnitGetPropertySelect:                       return (AudioComponentMethod)dau_get_prop;
        case kAudioUnitSetPropertySelect:                       return (AudioComponentMethod)dau_set_prop;
        case kAudioUnitAddPropertyListenerSelect:               return (AudioComponentMethod)dau_add_prop_listener;
        case kAudioUnitRemovePropertyListenerWithUserDataSelect:return (AudioComponentMethod)dau_rem_prop_listener;
        case kAudioUnitAddRenderNotifySelect:                   return (AudioComponentMethod)dau_add_render_notify;
        case kAudioUnitRemoveRenderNotifySelect:                return (AudioComponentMethod)dau_rem_render_notify;
        case kAudioUnitGetParameterSelect:                      return (AudioComponentMethod)dau_get_param;
        case kAudioUnitSetParameterSelect:                      return (AudioComponentMethod)dau_set_param;
        case kAudioUnitScheduleParametersSelect:                return (AudioComponentMethod)dau_sched_params;
        case kAudioUnitRenderSelect:                            return (AudioComponentMethod)dau_render;
        case kAudioUnitResetSelect:                             return (AudioComponentMethod)dau_reset;
        default:                                                return NULL;
    }
}

static AudioComponentMethod dau_lookup_fx(SInt16 selector) {
    return dau_lookup_common(selector);
}

static AudioComponentMethod dau_lookup_midi(SInt16 selector) {
    switch (selector) {
        case kMusicDeviceMIDIEventSelect:     return (AudioComponentMethod)dau_midi_event;
        case kMusicDeviceMIDIEventListSelect: return (AudioComponentMethod)dau_midi_event_list;
        case kMusicDeviceSysExSelect:         return (AudioComponentMethod)dau_midi_sysex;
        default:                              return dau_lookup_common(selector);
    }
}

static OSStatus dau_open(void *self, AudioComponentInstance inst) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BLOOD_RT_THREAD_ENTER();
    au->comp_inst = inst;
    if (blood_dsp_v1_module_init() != BLOOD_OK) return kAudioUnitErr_FailedInitialization;
    if (blood_dsp_v1_create(au->plugin_index, &au->handles) != BLOOD_OK) return kAudioUnitErr_FailedInitialization;
    dau_watch_start(au);
    return noErr;
}

static OSStatus dau_close(void *self) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    dau_watch_stop(au);
    dau_uninitialize(au);
    pthread_mutex_lock(&au->shared_mutex);
    if (au->handles.shared_handle || au->handles.audio_handle) {
#ifdef BLOOD_DIRECT_AUV2_HAS_GUI
        if (au->handles.shared_handle != 0u) {
            blood_clap_gui_mac_drop_frame_cache(au->handles.shared_handle);
        }
#endif
        blood_dsp_v1_destroy(&au->handles);
        au->handles.shared_handle = 0;
        au->handles.audio_handle = 0;
    }
    pthread_mutex_unlock(&au->shared_mutex);
    pthread_mutex_destroy(&au->shared_mutex);
    pthread_mutex_destroy(&au->midi_cb_mu);
    for (uint32_t c = 0u; c < BLOOD_SHIM_MAX_CHANNELS_PER_BUS; ++c) {
        free(au->in_bufs[c]);
        free(au->out_bufs[c]);
    }
    if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
    blood_dsp_v1_module_deinit();
    free(au);
    return noErr;
}

__attribute__((visibility("default")))
void *BloodDirectAuv2Factory(const AudioComponentDescription *inDesc) {
    uint32_t pidx = 0u;
    if (inDesc && BLOOD_PLUGIN_PROFILE_COUNT > 1u) {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
            if (dau_fourcc(kBloodPlugins[i].auv2_subt, 0u) == inDesc->componentSubType) {
                pidx = i;
                break;
            }
        }
    }

    DirectAu2Instance *au = (DirectAu2Instance *)calloc(1, sizeof(DirectAu2Instance));
    if (!au) return NULL;
    au->plugin_index = pidx;
    au->profile      = &kBloodPlugins[pidx];

    if (inDesc) {
        au->comp_desc = *inDesc;
    } else {
        au->comp_desc.componentType         = dau_fourcc(au->profile->auv2_type, kAudioUnitType_Effect);
        au->comp_desc.componentSubType      = dau_fourcc(au->profile->auv2_subt, 0x476E4472u);
        au->comp_desc.componentManufacturer = dau_fourcc(au->profile->auv2_manufacturer, 0x426C4473u);
    }

    OSType ctype = au->comp_desc.componentType;
    au->is_music_device = (ctype == kAudioUnitType_MusicDevice);
    au->is_midi_device  = (ctype == kAudioUnitType_MusicDevice ||
                           ctype == kAudioUnitType_MusicEffect ||
                           ctype == kAudioUnitType_MIDIProcessor);
    au->midi_protocol   = kMIDIProtocol_2_0;
    /* A note effect sends MIDI 1.0 on (its output is a MIDIPacketList), so it asks for MIDI 1.0
     * in: the bytes then arrive as they were sent. Under the 2.0 protocol the system rewrites
     * them on the way in (controller pairs become one RPN message, values are rescaled). */
    if (au->profile->in_bus_count == 0u && au->profile->out_bus_count == 0u
        && au->profile->has_note_in && au->profile->has_note_out) {
        au->midi_protocol = kMIDIProtocol_1_0;
    }
    /* For tests: BLOOD_AU_MIDI_PROTOCOL=1 or 2 overrides the choice (read once, here, off the audio thread). */
    const char *forced_proto = getenv("BLOOD_AU_MIDI_PROTOCOL");
    if (forced_proto && forced_proto[0] == '1') au->midi_protocol = kMIDIProtocol_1_0;
    if (forced_proto && forced_proto[0] == '2') au->midi_protocol = kMIDIProtocol_2_0;

    au->iface.Open   = dau_open;
    au->iface.Close  = dau_close;
    au->iface.Lookup = au->is_midi_device ? dau_lookup_midi : dau_lookup_fx;

    au->present_preset.presetNumber = -1;
    au->sample_rate  = 48000.0;
    au->max_frames   = 1024u;
    au->in_channels  = (au->profile->in_bus_count > 0u) ? au->profile->in_buses[0].channel_count : 0u;
    au->out_channels = (au->profile->out_bus_count > 0u) ? au->profile->out_buses[0].channel_count : 0u;
    if (au->in_channels > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) au->in_channels = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
    if (au->out_channels > BLOOD_SHIM_MAX_CHANNELS_PER_BUS) au->out_channels = BLOOD_SHIM_MAX_CHANNELS_PER_BUS;
    if (au->in_channels > 0u) dau_init_asbd(&au->in_fmt, au->sample_rate, au->in_channels);
    if (au->out_channels > 0u) dau_init_asbd(&au->out_fmt, au->sample_rate, au->out_channels);
    pthread_mutex_init(&au->shared_mutex, NULL);
    pthread_mutex_init(&au->midi_cb_mu, NULL);
    return &au->iface;
}

#endif /* __APPLE__ */
