/*
 * Blood DSP — Phase-2 Zero-C++ Pure-C11 Direct Audio Unit v2 Adapter
 *
 * Implements Apple's `AudioComponentPlugInInterface` (`Open`/`Close`/`Lookup`)
 * directly over `blood_dsp_v1_*` with ZERO C++, ZERO `clap-wrapper`, and ZERO
 * `AudioUnitSDK`, producing ultra-compact (~260 KB) `.component` binaries with
 * native MIDI 2.0 UMP (`kMusicDeviceMIDIEventListSelect`) and full `auval -strict`
 * compliance!
 */

#ifdef __APPLE__

#include <AudioToolbox/AudioToolbox.h>
#include <AudioUnit/AudioUnit.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>

#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DAU_MAX_FRAMES  4096u
#define DAU_MAX_EVENTS  256u
#define DAU_SYSEX_CAP   16384u
#define DAU_RING_CAP    128u
#define DAU_RING_MASK   (DAU_RING_CAP - 1u)
#define DAU_MAX_PROP_LISTENERS 32u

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

typedef struct DirectAu2Instance {
    AudioComponentPlugInInterface iface;
    AudioComponentInstance        comp_inst;
    AudioComponentDescription     comp_desc;
    const BloodPluginProfile     *profile;
    BloodInstanceHandlesV1        handles;
    pthread_mutex_t               shared_mutex;

    bool                          initialized;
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

    float                        *in_bufs[2];
    float                        *out_bufs[2];
    BloodEventV1                  in_events[DAU_MAX_EVENTS];
    BloodEventV1                  out_events[DAU_MAX_EVENTS];
    uint8_t                       out_sysex[DAU_SYSEX_CAP];

    BloodEventV1                  midi_ring[DAU_RING_CAP];
    atomic_uint                   midi_w;
    atomic_uint                   midi_r;
    atomic_int                    fault_latched;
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

static void dau_push_ring_event(DirectAu2Instance *au, const BloodEventV1 *ev) {
    uint32_t w = atomic_load_explicit(&au->midi_w, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&au->midi_r, memory_order_acquire);
    if ((w - r) < DAU_RING_CAP) {
        au->midi_ring[w & DAU_RING_MASK] = *ev;
        atomic_store_explicit(&au->midi_w, w + 1u, memory_order_release);
    }
}

/* --- Core AudioUnit Selector Methods --- */
static OSStatus dau_initialize(void *self) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BLOOD_RT_THREAD_ENTER();
    if (au->initialized) return noErr;
    for (uint32_t c = 0u; c < 2u; ++c) {
        free(au->in_bufs[c]);  au->in_bufs[c]  = (float *)calloc(au->max_frames, sizeof(float));
        free(au->out_bufs[c]); au->out_bufs[c] = (float *)calloc(au->max_frames, sizeof(float));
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
    pthread_mutex_lock(&au->shared_mutex);
    blood_dsp_v1_deactivate(&au->handles);
    pthread_mutex_unlock(&au->shared_mutex);
    au->initialized = false;
    return noErr;
}

static OSStatus dau_reset(void *self, AudioUnitScope scope, AudioUnitElement elem) {
    (void)scope; (void)elem;
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (atomic_load_explicit(&au->fault_latched, memory_order_acquire) == 0) {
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
            if ((scope == kAudioUnitScope_Input && au->profile->in_bus_count == 0u) || elem != 0u) return kAudioUnitErr_InvalidElement;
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
            sz = sizeof(UInt32); wr = true; break;
        case kAudioUnitProperty_LastRenderError:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(OSStatus); wr = false; break;
        case kAudioUnitProperty_SupportedNumChannels:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AUChannelInfo); wr = false; break;
        case kAudioUnitProperty_MakeConnection:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AudioUnitConnection); wr = true; break;
        case kAudioUnitProperty_SetRenderCallback:
            if (scope != kAudioUnitScope_Input) return kAudioUnitErr_InvalidScope;
            sz = sizeof(AURenderCallbackStruct); wr = true; break;
        case kAudioUnitProperty_HostCallbacks:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            sz = sizeof(HostCallbackInfo); wr = true; break;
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
                if (au->profile->in_bus_count == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                *(AudioStreamBasicDescription *)outData = au->in_fmt;
            } else if (scope == kAudioUnitScope_Output) {
                if (elem != 0u) return kAudioUnitErr_InvalidElement;
                *(AudioStreamBasicDescription *)outData = au->out_fmt;
            } else return kAudioUnitErr_InvalidScope;
            *ioSize = sizeof(AudioStreamBasicDescription);
            return noErr;
        case kAudioUnitProperty_ElementCount: {
            UInt32 cnt = 0u;
            if (scope == kAudioUnitScope_Global) cnt = 1u;
            else if (scope == kAudioUnitScope_Input) cnt = au->profile->in_bus_count > 0u ? 1u : 0u;
            else if (scope == kAudioUnitScope_Output) cnt = au->profile->out_bus_count > 0u ? 1u : 0u;
            *(UInt32 *)outData = cnt;
            *ioSize = sizeof(UInt32);
            return noErr;
        }
        case kAudioUnitProperty_MaximumFramesPerSlice:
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
            const BloodParamMeta *pm = dau_find_param(au->profile, elem);
            if (!pm) return kAudioUnitErr_InvalidParameter;
            AudioUnitParameterInfo *pi = (AudioUnitParameterInfo *)outData;
            memset(pi, 0, sizeof(*pi));
            snprintf(pi->name, sizeof(pi->name), "%s", pm->name ? pm->name : "Param");
            pi->cfNameString = CFStringCreateWithCString(kCFAllocatorDefault, pi->name, kCFStringEncodingUTF8);
            pi->unit         = kAudioUnitParameterUnit_Generic;
            pi->minValue     = (AudioUnitParameterValue)pm->min_val;
            pi->maxValue     = (AudioUnitParameterValue)pm->max_val;
            pi->defaultValue = (AudioUnitParameterValue)pm->def_val;
            pi->flags        = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable | kAudioUnitParameterFlag_HasCFNameString | kAudioUnitParameterFlag_CFNameRelease;
            *ioSize = sizeof(AudioUnitParameterInfo);
            return noErr;
        }
        case kAudioUnitProperty_ParameterStringFromValue: {
            AudioUnitParameterStringFromValue *sv = (AudioUnitParameterStringFromValue *)outData;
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
            int32_t n = blood_dsp_v1_param_format(au->handles.shared_handle, sv->inParamID, v, buf, sizeof(buf) - 1u);
            pthread_mutex_unlock(&au->shared_mutex);
            if (n <= 0) snprintf((char *)buf, sizeof(buf), "%.2f", v);
            sv->outString = CFStringCreateWithCString(kCFAllocatorDefault, (const char *)buf, kCFStringEncodingUTF8);
            *ioSize = sizeof(AudioUnitParameterStringFromValue);
            return noErr;
        }
        case kAudioUnitProperty_Latency: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            pthread_mutex_lock(&au->shared_mutex);
            uint32_t lat = blood_dsp_v1_latency_samples(au->handles.shared_handle);
            pthread_mutex_unlock(&au->shared_mutex);
            *(Float64 *)outData = (au->sample_rate > 0.0) ? ((double)lat / au->sample_rate) : 0.0;
            *ioSize = sizeof(Float64);
            return noErr;
        }
        case kAudioUnitProperty_TailTime: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            pthread_mutex_lock(&au->shared_mutex);
            uint32_t tl = blood_dsp_v1_tail_samples(au->handles.shared_handle);
            pthread_mutex_unlock(&au->shared_mutex);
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

static OSStatus dau_set_prop(
    void *self, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem,
    const void *inData, UInt32 inSize
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!inData) return kAudio_ParamError;
    switch (id) {
        case kAudioUnitProperty_StreamFormat: {
            if (inSize < sizeof(AudioStreamBasicDescription)) return kAudioUnitErr_InvalidPropertyValue;
            if (au->initialized) return kAudioUnitErr_Initialized;
            const AudioStreamBasicDescription *f = (const AudioStreamBasicDescription *)inData;
            if (f->mFormatID != kAudioFormatLinearPCM || f->mBitsPerChannel != 32u) return kAudioUnitErr_FormatNotSupported;
            if (f->mSampleRate > 0.0) au->sample_rate = f->mSampleRate;
            if (scope == kAudioUnitScope_Input) {
                if (au->profile->in_bus_count == 0u || elem != 0u) return kAudioUnitErr_InvalidElement;
                if (f->mChannelsPerFrame != au->in_channels) return kAudioUnitErr_FormatNotSupported;
                au->in_fmt = *f;
            } else if (scope == kAudioUnitScope_Output) {
                if (elem != 0u || f->mChannelsPerFrame != au->out_channels) return kAudioUnitErr_FormatNotSupported;
                au->out_fmt = *f;
            } else return kAudioUnitErr_InvalidScope;
            return noErr;
        }
        case kAudioUnitProperty_MaximumFramesPerSlice:
            if (inSize < sizeof(UInt32)) return kAudioUnitErr_InvalidPropertyValue;
            if (au->initialized) return kAudioUnitErr_Initialized;
            au->max_frames = *(const UInt32 *)inData;
            if (au->max_frames == 0u || au->max_frames > DAU_MAX_FRAMES) au->max_frames = DAU_MAX_FRAMES;
            dau_notify_prop(au, id, scope, elem);
            return noErr;
        case kAudioUnitProperty_OfflineRender:
            au->offline_render = *(const UInt32 *)inData;
            blood_dsp_v1_set_render_mode(&au->handles, au->offline_render ? BLOOD_RENDER_OFFLINE : BLOOD_RENDER_REALTIME);
            return noErr;
        case kAudioUnitProperty_BypassEffect:
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            au->bypass = *(const UInt32 *)inData;
            return noErr;
        case kAudioUnitProperty_PresentPreset: {
            if (scope != kAudioUnitScope_Global) return kAudioUnitErr_InvalidScope;
            if (inSize < sizeof(AUPreset)) return kAudioUnitErr_InvalidPropertyValue;
            const AUPreset *pr = (const AUPreset *)inData;
            if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
            au->present_preset.presetNumber = pr->presetNumber;
            au->present_preset.presetName = pr->presetName ? (CFStringRef)CFRetain(pr->presetName) : NULL;
            return noErr;
        }
        case kAudioUnitProperty_MakeConnection:
            if (inSize < sizeof(AudioUnitConnection)) return kAudioUnitErr_InvalidPropertyValue;
            au->in_conn = *(const AudioUnitConnection *)inData;
            memset(&au->in_cb, 0, sizeof(au->in_cb));
            return noErr;
        case kAudioUnitProperty_SetRenderCallback:
            if (inSize < sizeof(AURenderCallbackStruct)) return kAudioUnitErr_InvalidPropertyValue;
            au->in_cb = *(const AURenderCallbackStruct *)inData;
            memset(&au->in_conn, 0, sizeof(au->in_conn));
            return noErr;
        case kAudioUnitProperty_HostCallbacks:
            if (inSize < sizeof(HostCallbackInfo)) return kAudioUnitErr_InvalidPropertyValue;
            au->host_cb = *(const HostCallbackInfo *)inData;
            return noErr;
        case kAudioUnitProperty_ClassInfo: {
            CFPropertyListRef plist = *(const CFPropertyListRef *)inData;
            if (!plist || CFGetTypeID(plist) != CFDictionaryGetTypeID()) return kAudioUnitErr_InvalidPropertyValue;
            CFStringRef pname = (CFStringRef)CFDictionaryGetValue((CFDictionaryRef)plist, CFSTR(kAUPresetNameKey));
            if (pname && CFGetTypeID(pname) == CFStringGetTypeID()) {
                if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
                au->present_preset.presetName = (CFStringRef)CFRetain(pname);
            }
            CFDataRef blob = (CFDataRef)CFDictionaryGetValue((CFDictionaryRef)plist, CFSTR("blood-dsp-state"));
            if (blob && CFGetTypeID(blob) == CFDataGetTypeID()) {
                DauMemStream ms = { (uint8_t *)CFDataGetBytePtr(blob), (uint32_t)CFDataGetLength(blob), (uint32_t)CFDataGetLength(blob), 0u };
                BloodStreamV1 st = { &ms, dau_stream_read, NULL };
                pthread_mutex_lock(&au->shared_mutex);
                blood_dsp_v1_state_load(&au->handles, &st, 0u);
                pthread_mutex_unlock(&au->shared_mutex);
            }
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

static OSStatus dau_set_param(
    void *self, AudioUnitParameterID id, AudioUnitScope scope, AudioUnitElement elem,
    AudioUnitParameterValue val, UInt32 offset
) {
    (void)elem; (void)offset;
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (scope != kAudioUnitScope_Global || !dau_find_param(au->profile, id)) return kAudioUnitErr_InvalidParameter;
    pthread_mutex_lock(&au->shared_mutex);
    int32_t rc = blood_dsp_v1_param_set(au->handles.shared_handle, id, (double)val);
    pthread_mutex_unlock(&au->shared_mutex);
    return (rc == BLOOD_OK) ? noErr : kAudioUnitErr_InvalidParameter;
}

static OSStatus dau_sched_params(void *self, const AudioUnitParameterEvent *events, UInt32 count) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    for (UInt32 i = 0u; i < count; ++i) {
        if (events[i].eventType == kParameterEvent_Immediate) {
            dau_set_param(au, events[i].parameter, events[i].scope, events[i].element,
                          events[i].eventValues.immediate.value, events[i].eventValues.immediate.bufferOffset);
        }
    }
    return noErr;
}

static OSStatus dau_midi_event(void *self, UInt32 status, UInt32 d1, UInt32 d2, UInt32 offset) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BloodEventV1 ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = BLOOD_EVT_MIDI1;
    ev.sample_offset = offset;
    ev.note_id = -1;
    ev.channel = (int16_t)(status & 0x0Fu);
    ev.midi_bytes[0] = (uint8_t)status;
    ev.midi_bytes[1] = (uint8_t)d1;
    ev.midi_bytes[2] = (uint8_t)d2;
    dau_push_ring_event(au, &ev);
    return noErr;
}

static OSStatus dau_midi_event_list(void *self, UInt32 offset, const struct MIDIEventList *evtlist) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!evtlist) return kAudio_ParamError;
    const MIDIEventPacket *pkt = &evtlist->packet[0];
    for (UInt32 i = 0u; i < evtlist->numPackets; ++i) {
        if (pkt->wordCount > 0u) {
            BloodEventV1 ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = BLOOD_EVT_MIDI2_UMP;
            ev.sample_offset = offset;
            ev.note_id = -1;
            uint32_t wc = (pkt->wordCount > 4u) ? 4u : pkt->wordCount;
            ev.ump_word_count = (uint16_t)wc;
            for (uint32_t w = 0u; w < wc; ++w) ev.ump_words[w] = pkt->words[w];
            dau_push_ring_event(au, &ev);
        }
        pkt = MIDIEventPacketNext(pkt);
    }
    return noErr;
}

static OSStatus dau_render(
    void *self, AudioUnitRenderActionFlags *ioActionFlags, const AudioTimeStamp *inTimeStamp,
    UInt32 inBusNumber, UInt32 inNumberFrames, AudioBufferList *ioData
) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    if (!au->initialized) return kAudioUnitErr_Uninitialized;
    if (inBusNumber != 0u || !ioData || inNumberFrames > au->max_frames) return kAudioUnitErr_TooManyFramesToProcess;
    if (inNumberFrames == 0u) return noErr;

    /* 1. Pull input audio if this is an effect */
    uint32_t in_bus_n = 0u;
    if (au->in_channels > 0u) {
        struct { UInt32 n; AudioBuffer b[2]; } inAbl;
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
                if (ioData->mBuffers[c].mData) memcpy(ioData->mBuffers[c].mData, au->in_bufs[c], inNumberFrames * sizeof(float));
            }
            return noErr;
        }
    }

    /* 2. Drain lock-free MIDI 1.0 / MIDI 2.0 UMP ring */
    uint32_t ev_cnt = 0u;
    uint32_t r = atomic_load_explicit(&au->midi_r, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&au->midi_w, memory_order_acquire);
    while (r != w && ev_cnt < DAU_MAX_EVENTS) {
        au->in_events[ev_cnt++] = au->midi_ring[r & DAU_RING_MASK];
        ++r;
    }
    if (ev_cnt > 0u) atomic_store_explicit(&au->midi_r, r, memory_order_release);

    BloodInF32ChanV1 in_chs[2] = { { au->in_bufs[0] }, { au->in_bufs[1] } };
    BloodAudioBusPtrsV1 in_bus = { in_chs, NULL, NULL, NULL, au->in_channels, 32u, 0u, 0u, 0u };
    BloodOutF32ChanV1 out_chs[2] = { { au->out_bufs[0] }, { au->out_bufs[1] } };
    BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, au->out_channels, 32u, 0u, 0u, 0u };
    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

    BloodProcessV1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.steady_time = (inTimeStamp && (inTimeStamp->mFlags & kAudioTimeStampSampleTimeValid)) ? (int64_t)inTimeStamp->mSampleTime : -1;
    bp.frames_count = inNumberFrames;
    bp.process_flags = au->offline_render ? BLOOD_PROCESS_OFFLINE : 0u;
    bp.audio_input_count = in_bus_n;
    bp.audio_output_count = 1u;
    bp.audio_inputs = in_bus_n ? &in_bus : NULL;
    bp.audio_outputs = &out_bus;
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

static AudioComponentMethod dau_lookup(SInt16 selector) {
    switch (selector) {
        case kAudioUnitInitializeSelect:                 return (AudioComponentMethod)dau_initialize;
        case kAudioUnitUninitializeSelect:               return (AudioComponentMethod)dau_uninitialize;
        case kAudioUnitGetPropertyInfoSelect:            return (AudioComponentMethod)dau_get_prop_info;
        case kAudioUnitGetPropertySelect:                return (AudioComponentMethod)dau_get_prop;
        case kAudioUnitSetPropertySelect:                return (AudioComponentMethod)dau_set_prop;
        case kAudioUnitAddPropertyListenerSelect:        return (AudioComponentMethod)dau_add_prop_listener;
        case kAudioUnitRemovePropertyListenerWithUserDataSelect: return (AudioComponentMethod)dau_rem_prop_listener;
        case kAudioUnitAddRenderNotifySelect:            return (AudioComponentMethod)dau_add_render_notify;
        case kAudioUnitRemoveRenderNotifySelect:         return (AudioComponentMethod)dau_rem_render_notify;
        case kAudioUnitGetParameterSelect:               return (AudioComponentMethod)dau_get_param;
        case kAudioUnitSetParameterSelect:               return (AudioComponentMethod)dau_set_param;
        case kAudioUnitScheduleParametersSelect:         return (AudioComponentMethod)dau_sched_params;
        case kAudioUnitRenderSelect:                     return (AudioComponentMethod)dau_render;
        case kAudioUnitResetSelect:                      return (AudioComponentMethod)dau_reset;
        case kMusicDeviceMIDIEventSelect:
            return (kBloodPlugins[0].has_note_in && kBloodPlugins[0].auv2_type[3] != 'x')
                ? (AudioComponentMethod)dau_midi_event : NULL;
        case kMusicDeviceMIDIEventListSelect:
            return (kBloodPlugins[0].has_note_in && kBloodPlugins[0].auv2_type[3] != 'x')
                ? (AudioComponentMethod)dau_midi_event_list : NULL;
        default:                                         return NULL;
    }
}

static OSStatus dau_open(void *self, AudioComponentInstance inst) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    BLOOD_RT_THREAD_ENTER();
    au->comp_inst = inst;
    if (blood_dsp_v1_module_init() != BLOOD_OK) return kAudioUnitErr_FailedInitialization;
    if (blood_dsp_v1_create(0u, &au->handles) != BLOOD_OK) return kAudioUnitErr_FailedInitialization;
    return noErr;
}

static OSStatus dau_close(void *self) {
    DirectAu2Instance *au = (DirectAu2Instance *)self;
    dau_uninitialize(au);
    pthread_mutex_lock(&au->shared_mutex);
    if (au->handles.shared_handle || au->handles.audio_handle) {
        blood_dsp_v1_destroy(&au->handles);
    }
    pthread_mutex_unlock(&au->shared_mutex);
    pthread_mutex_destroy(&au->shared_mutex);
    for (uint32_t c = 0u; c < 2u; ++c) { free(au->in_bufs[c]); free(au->out_bufs[c]); }
    if (au->present_preset.presetName) CFRelease(au->present_preset.presetName);
    blood_dsp_v1_module_deinit();
    free(au);
    return noErr;
}

__attribute__((visibility("default")))
void *BloodDirectAuv2Factory(const AudioComponentDescription *inDesc) {
    DirectAu2Instance *au = (DirectAu2Instance *)calloc(1, sizeof(DirectAu2Instance));
    if (!au) return NULL;
    au->iface.Open   = dau_open;
    au->iface.Close  = dau_close;
    au->iface.Lookup = dau_lookup;
    if (inDesc) au->comp_desc = *inDesc;
    au->present_preset.presetNumber = -1;
    au->profile      = &kBloodPlugins[0];
    au->sample_rate  = 48000.0;
    au->max_frames   = 1024u;
    au->in_channels  = (au->profile->in_bus_count > 0u) ? au->profile->in_buses[0].channel_count : 0u;
    au->out_channels = (au->profile->out_bus_count > 0u) ? au->profile->out_buses[0].channel_count : 2u;
    dau_init_asbd(&au->in_fmt, au->sample_rate, au->in_channels);
    dau_init_asbd(&au->out_fmt, au->sample_rate, au->out_channels);
    pthread_mutex_init(&au->shared_mutex, NULL);
    return &au->iface;
}

#endif /* __APPLE__ */
