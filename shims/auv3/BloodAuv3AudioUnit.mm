#import "BloodAuv3AudioUnit.h"
#import <TargetConditionals.h>
#import <AVFoundation/AVFoundation.h>
#if TARGET_OS_IPHONE
#import <CoreAudioKit/CoreAudioKit.h>
#endif
#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"
#include "blood_rt_guard.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#define AUV3_MAX_EVENTS   512u
#define AUV3_MAX_FRAMES   4096u
#define AUV3_SYSEX_CAP    16384u
#define AUV3_GUI_MIDI_CAP 64u

typedef struct Auv3MemStream {
    uint8_t *buf;
    uint32_t len;
    uint32_t cap;
    uint32_t pos;
} Auv3MemStream;

static int64_t auv3_stream_read(void *ctx, uint8_t *dst, uint64_t cap) {
    Auv3MemStream *m = (Auv3MemStream *)ctx;
    if (!m || !dst || m->pos >= m->len) return 0;
    uint32_t avail = m->len - m->pos;
    uint32_t n = (cap < (uint64_t)avail) ? (uint32_t)cap : avail;
    memcpy(dst, m->buf + m->pos, n);
    m->pos += n;
    return (int64_t)n;
}

static int64_t auv3_stream_write(void *ctx, const uint8_t *src, uint64_t len) {
    Auv3MemStream *m = (Auv3MemStream *)ctx;
    if (!m || !src || m->len + len > (uint64_t)m->cap) return -1;
    memcpy(m->buf + m->len, src, (size_t)len);
    m->len += (uint32_t)len;
    return (int64_t)len;
}

typedef struct Auv3GuiMidiQueue {
    uint32_t    packed[AUV3_GUI_MIDI_CAP]; /* status | (d1 << 8) | (d2 << 16) */
    atomic_uint write_idx;
    atomic_uint read_idx;
} Auv3GuiMidiQueue;

typedef struct Auv3DspState {
    BloodInstanceHandlesV1 handles;
    uint32_t               in_ch;
    uint32_t               out_ch;
    uint32_t               max_frames;
    atomic_int             fault_latched;
    Auv3GuiMidiQueue       gui_midi;
    float                 *in_bufs[8];
    float                 *out_bufs[8];
    BloodEventV1           in_events[AUV3_MAX_EVENTS];
    BloodEventV1           out_events[AUV3_MAX_EVENTS];
    uint8_t                out_sysex[AUV3_SYSEX_CAP];
    AudioBufferList       *pull_abl;
} Auv3DspState;

@interface BloodAuv3AudioUnit () {
    Auv3DspState         _dsp;
    pthread_mutex_t      _sharedMutex;
    AUAudioUnitBusArray *_inputBusArray;
    AUAudioUnitBusArray *_outputBusArray;
    AUParameterTree     *_parameterTree;
    /* Main-queue timer that turns a run-time change of latency or tail into the key-value
     * notification AUv3 hosts observe on `latency` and `tailTime`. */
    dispatch_source_t    _latencyWatch;
    uint32_t             _knownLatency;
    uint32_t             _knownTail;
}
@end

@implementation BloodAuv3AudioUnit

- (instancetype)initWithComponentDescription:(AudioComponentDescription)componentDescription
                                     options:(AudioComponentInstantiationOptions)options
                                       error:(NSError **)outError {
    self = [super initWithComponentDescription:componentDescription options:options error:outError];
    if (!self) return nil;

    BLOOD_RT_THREAD_ENTER();
    pthread_mutex_init(&_sharedMutex, NULL);
    memset(&_dsp, 0, sizeof(_dsp));

    if (blood_dsp_v1_module_init() != BLOOD_OK) {
        if (outError) {
            *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:kAudioUnitErr_FailedInitialization userInfo:nil];
        }
        return nil;
    }

    if (blood_dsp_v1_create(0u, &_dsp.handles) != BLOOD_OK) {
        if (outError) {
            *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:kAudioUnitErr_FailedInitialization userInfo:nil];
        }
        return nil;
    }

    const BloodPluginProfile *prof = &kBloodPlugins[0];
    AVAudioFormat *stereoFmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000.0 channels:2];

    NSMutableArray<AUAudioUnitBus *> *inBuses = [NSMutableArray array];
    for (uint32_t b = 0u; b < prof->in_bus_count; ++b) {
        AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000.0
                                                                            channels:prof->in_buses[b].channel_count];
        AUAudioUnitBus *bus = [[AUAudioUnitBus alloc] initWithFormat:fmt ?: stereoFmt error:outError];
        if (!bus) return nil;
        [inBuses addObject:bus];
        _dsp.in_ch += prof->in_buses[b].channel_count;
    }

    NSMutableArray<AUAudioUnitBus *> *outBuses = [NSMutableArray array];
    for (uint32_t b = 0u; b < prof->out_bus_count; ++b) {
        AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000.0
                                                                            channels:prof->out_buses[b].channel_count];
        AUAudioUnitBus *bus = [[AUAudioUnitBus alloc] initWithFormat:fmt ?: stereoFmt error:outError];
        if (!bus) return nil;
        [outBuses addObject:bus];
        _dsp.out_ch += prof->out_buses[b].channel_count;
    }

    _inputBusArray  = [[AUAudioUnitBusArray alloc] initWithAudioUnit:self busType:AUAudioUnitBusTypeInput busses:inBuses];
    _outputBusArray = [[AUAudioUnitBusArray alloc] initWithAudioUnit:self busType:AUAudioUnitBusTypeOutput busses:outBuses];

    NSMutableArray<AUParameter *> *params = [NSMutableArray arrayWithCapacity:prof->param_count];
    for (uint32_t i = 0u; i < prof->param_count; ++i) {
        const BloodParamMeta *pm = &prof->params[i];
        NSString *ident = [NSString stringWithUTF8String:pm->symbol ?: pm->name ?: "param"];
        NSString *name  = [NSString stringWithUTF8String:pm->name ?: "Param"];
        AudioUnitParameterOptions pflags = kAudioUnitParameterFlag_IsReadable | kAudioUnitParameterFlag_IsWritable;
        AUParameter *p = [AUParameterTree createParameterWithIdentifier:ident
                                                                   name:name
                                                                address:(AUParameterAddress)pm->id
                                                                    min:(AUValue)pm->min_val
                                                                    max:(AUValue)pm->max_val
                                                                   unit:kAudioUnitParameterUnit_Generic
                                                               unitName:nil
                                                                  flags:pflags
                                                           valueStrings:nil
                                                    dependentParameters:nil];
        p.value = (AUValue)pm->def_val;
        [params addObject:p];
    }
    _parameterTree = [AUParameterTree createTreeWithChildren:params];

    __weak BloodAuv3AudioUnit *weakSelf = self;
    _parameterTree.implementorValueObserver = ^(AUParameter *param, AUValue value) {
        BloodAuv3AudioUnit *strongSelf = weakSelf;
        if (!strongSelf) return;
        [strongSelf lockBloodShared];
        blood_dsp_v1_param_set(strongSelf->_dsp.handles.shared_handle, (uint32_t)param.address, (double)value);
        [strongSelf unlockBloodShared];
    };
    _parameterTree.implementorValueProvider = ^AUValue(AUParameter *param) {
        BloodAuv3AudioUnit *strongSelf = weakSelf;
        if (!strongSelf) return 0.0f;
        double v = 0.0;
        [strongSelf lockBloodShared];
        blood_dsp_v1_param_get(strongSelf->_dsp.handles.shared_handle, (uint32_t)param.address, &v);
        [strongSelf unlockBloodShared];
        return (AUValue)v;
    };
    _parameterTree.implementorStringFromValueCallback = ^NSString *(AUParameter *param, const AUValue *valuePtr) {
        BloodAuv3AudioUnit *strongSelf = weakSelf;
        AUValue val = valuePtr ? *valuePtr : (strongSelf ? ({ double tmp = 0.0; [strongSelf lockBloodShared]; blood_dsp_v1_param_get(strongSelf->_dsp.handles.shared_handle, (uint32_t)param.address, &tmp); [strongSelf unlockBloodShared]; (AUValue)tmp; }) : 0.0f);
        if (!strongSelf) return [NSString stringWithFormat:@"%.2f", val];
        uint8_t buf[64];
        memset(buf, 0, sizeof(buf));
        [strongSelf lockBloodShared];
        int32_t rc = blood_dsp_v1_param_format(strongSelf->_dsp.handles.shared_handle, (uint32_t)param.address, (double)val, buf, sizeof(buf));
        [strongSelf unlockBloodShared];
        if (rc == BLOOD_OK && buf[0] != '\0') return [NSString stringWithUTF8String:(const char *)buf] ?: @"";
        return [NSString stringWithFormat:@"%.2f", val];
    };

    self.maximumFramesToRender = AUV3_MAX_FRAMES;
    return self;
}

- (void)dealloc {
    [self deallocateRenderResources];
    [self lockBloodShared];
    if (_dsp.handles.shared_handle != 0 || _dsp.handles.audio_handle != 0) {
        blood_dsp_v1_destroy(&_dsp.handles);
        _dsp.handles.shared_handle = 0;
        _dsp.handles.audio_handle = 0;
    }
    [self unlockBloodShared];
    pthread_mutex_destroy(&_sharedMutex);
    blood_dsp_v1_module_deinit();
}

- (uint64_t)bloodSharedHandle { return _dsp.handles.shared_handle; }
- (void)lockBloodShared       { BLOOD_RT_THREAD_ENTER(); pthread_mutex_lock(&_sharedMutex); }
- (void)unlockBloodShared     { pthread_mutex_unlock(&_sharedMutex); }

- (void)enqueueGuiMidiStatus:(uint8_t)status data1:(uint8_t)d1 data2:(uint8_t)d2 {
    uint32_t w = atomic_load_explicit(&_dsp.gui_midi.write_idx, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&_dsp.gui_midi.read_idx, memory_order_acquire);
    if ((w - r) >= AUV3_GUI_MIDI_CAP) return;
    _dsp.gui_midi.packed[w & (AUV3_GUI_MIDI_CAP - 1u)] =
        (uint32_t)status | ((uint32_t)d1 << 8u) | ((uint32_t)d2 << 16u);
    atomic_store_explicit(&_dsp.gui_midi.write_idx, w + 1u, memory_order_release);
}

#if TARGET_OS_IPHONE
- (NSIndexSet *)supportedViewConfigurations:(NSArray<AUAudioUnitViewConfiguration *> *)availableViewConfigurations {
    return [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, availableViewConfigurations.count)];
}

- (void)selectViewConfiguration:(AUAudioUnitViewConfiguration *)viewConfiguration {
    (void)viewConfiguration;
}
#endif

- (AUAudioUnitBusArray *)inputBusses  { return _inputBusArray; }
- (AUAudioUnitBusArray *)outputBusses { return _outputBusArray; }
- (AUParameterTree *)parameterTree    { return _parameterTree; }

- (NSTimeInterval)latency {
    [self lockBloodShared];
    uint32_t lat = blood_dsp_v1_latency_samples(_dsp.handles.shared_handle);
    [self unlockBloodShared];
    double sr = (_outputBusArray.count > 0) ? _outputBusArray[0].format.sampleRate : 48000.0;
    return (sr > 0.0) ? ((double)lat / sr) : 0.0;
}

- (NSTimeInterval)tailTime {
    [self lockBloodShared];
    uint32_t tl = blood_dsp_v1_tail_samples(_dsp.handles.shared_handle);
    [self unlockBloodShared];
    double sr = (_outputBusArray.count > 0) ? _outputBusArray[0].format.sampleRate : 48000.0;
    return (sr > 0.0) ? ((double)tl / sr) : 0.0;
}

- (BOOL)allocateRenderResourcesAndReturnError:(NSError **)outError {
    if (![super allocateRenderResourcesAndReturnError:outError]) return NO;
    double sr = (_outputBusArray.count > 0) ? _outputBusArray[0].format.sampleRate : 48000.0;
    uint32_t maxF = (uint32_t)self.maximumFramesToRender;
    if (maxF == 0u || maxF > AUV3_MAX_FRAMES) maxF = AUV3_MAX_FRAMES;
    _dsp.max_frames = maxF;

    for (uint32_t c = 0u; c < 8u; ++c) {
        free(_dsp.in_bufs[c]);  _dsp.in_bufs[c]  = (float *)calloc(maxF, sizeof(float));
        free(_dsp.out_bufs[c]); _dsp.out_bufs[c] = (float *)calloc(maxF, sizeof(float));
    }

    BloodChannelPairConfigV1 layout = { _dsp.in_ch, _dsp.out_ch };
    [self lockBloodShared];
    int32_t rc = blood_dsp_v1_activate(&_dsp.handles, sr, 1u, maxF, &layout);
    [self unlockBloodShared];
    if (rc != BLOOD_OK) {
        if (outError) {
            *outError = [NSError errorWithDomain:NSOSStatusErrorDomain code:kAudioUnitErr_FailedInitialization userInfo:nil];
        }
        return NO;
    }
    [self startLatencyWatch];
    return YES;
}

/* The getters take the shared handle, so the comparison runs on the main queue, never in the
 * render block. */
- (void)startLatencyWatch {
    if (_latencyWatch) return;
    [self lockBloodShared];
    _knownLatency = blood_dsp_v1_latency_samples(_dsp.handles.shared_handle);
    _knownTail = blood_dsp_v1_tail_samples(_dsp.handles.shared_handle);
    [self unlockBloodShared];
    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    if (!timer) return;
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 125 * NSEC_PER_MSEC),
                              125 * NSEC_PER_MSEC, 60 * NSEC_PER_MSEC);
    __weak BloodAuv3AudioUnit *weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        BloodAuv3AudioUnit *me = weakSelf;
        if (me) [me checkLatencyAndTail];
    });
    _latencyWatch = timer;
    dispatch_resume(timer);
}

- (void)checkLatencyAndTail {
    if (_dsp.handles.shared_handle == 0) return;
    [self lockBloodShared];
    uint32_t lat = blood_dsp_v1_latency_samples(_dsp.handles.shared_handle);
    uint32_t tail = blood_dsp_v1_tail_samples(_dsp.handles.shared_handle);
    [self unlockBloodShared];
    if (lat != _knownLatency) {
        [self willChangeValueForKey:@"latency"];
        _knownLatency = lat;
        [self didChangeValueForKey:@"latency"];
    }
    if (tail != _knownTail) {
        [self willChangeValueForKey:@"tailTime"];
        _knownTail = tail;
        [self didChangeValueForKey:@"tailTime"];
    }
}

- (void)deallocateRenderResources {
    if (_latencyWatch) {
        dispatch_source_cancel(_latencyWatch);
        _latencyWatch = nil;
    }
    [self lockBloodShared];
    blood_dsp_v1_deactivate(&_dsp.handles);
    [self unlockBloodShared];
    for (uint32_t c = 0u; c < 8u; ++c) {
        free(_dsp.in_bufs[c]);  _dsp.in_bufs[c]  = NULL;
        free(_dsp.out_bufs[c]); _dsp.out_bufs[c] = NULL;
    }
    [super deallocateRenderResources];
}

- (void)reset {
    [super reset];
    if (atomic_load_explicit(&_dsp.fault_latched, memory_order_acquire) == 0) {
        blood_dsp_v1_reset(_dsp.handles.audio_handle);
    }
}

- (NSDictionary<NSString *, id> *)fullState {
    NSMutableDictionary<NSString *, id> *dict = [[super fullState] mutableCopy] ?: [NSMutableDictionary dictionary];
    const uint32_t cap = 512u * 1024u;
    uint8_t *raw = (uint8_t *)malloc(cap);
    if (raw) {
        Auv3MemStream ms = { raw, 0u, cap, 0u };
        BloodStreamV1 st = { &ms, NULL, auv3_stream_write };
        [self lockBloodShared];
        int32_t rc = blood_dsp_v1_state_save(_dsp.handles.shared_handle, &st, 0u);
        [self unlockBloodShared];
        if (rc == BLOOD_OK && ms.len > 0u) {
            dict[@"blood_dsp_state"] = [NSData dataWithBytes:raw length:ms.len];
        }
        free(raw);
    }
    return dict;
}

- (void)setFullState:(NSDictionary<NSString *, id> *)fullState {
    [super setFullState:fullState];
    NSData *blob = fullState[@"blood_dsp_state"];
    if ([blob isKindOfClass:[NSData class]] && blob.length > 0u) {
        Auv3MemStream ms = { (uint8_t *)blob.bytes, (uint32_t)blob.length, (uint32_t)blob.length, 0u };
        BloodStreamV1 st = { &ms, auv3_stream_read, NULL };
        [self lockBloodShared];
        blood_dsp_v1_state_load(&_dsp.handles, &st, 0u);
        [self unlockBloodShared];
    }
}

- (AUInternalRenderBlock)internalRenderBlock {
    Auv3DspState *dsp = &_dsp;
    return ^AUAudioUnitStatus(
        AudioUnitRenderActionFlags *actionFlags,
        const AudioTimeStamp *timestamp,
        AUAudioFrameCount frameCount,
        NSInteger outputBusNumber,
        AudioBufferList *outputData,
        const AURenderEvent *realtimeEventListHead,
        AURenderPullInputBlock pullInputBlock
    ) {
        (void)outputBusNumber;
        if (!outputData || frameCount == 0u || frameCount > dsp->max_frames) {
            return kAudioUnitErr_TooManyFramesToProcess;
        }
        if (atomic_load_explicit(&dsp->fault_latched, memory_order_acquire) != 0) {
            for (UInt32 b = 0u; b < outputData->mNumberBuffers; ++b) {
                memset(outputData->mBuffers[b].mData, 0, outputData->mBuffers[b].mDataByteSize);
            }
            return noErr;
        }

        /* 1. Pull input bus 0 if present */
        uint32_t inBusCount = 0u;
        if (dsp->in_ch > 0u && pullInputBlock) {
            AudioUnitRenderActionFlags pullFlags = 0u;
            UInt32 ch = (dsp->in_ch > 2u) ? 2u : dsp->in_ch;
            struct { UInt32 n; AudioBuffer b[2]; } inAbl;
            inAbl.n = ch;
            for (UInt32 c = 0u; c < ch; ++c) {
                inAbl.b[c].mNumberChannels = 1u;
                inAbl.b[c].mDataByteSize = frameCount * sizeof(float);
                inAbl.b[c].mData = dsp->in_bufs[c];
            }
            if (pullInputBlock(&pullFlags, timestamp, frameCount, 0, (AudioBufferList *)&inAbl) == noErr) {
                inBusCount = 1u;
            }
        }

        /* 2. Decode AUv3 realtime events (Parameter + MIDI 1.0 + MIDI 2.0 UMP!) */
        uint32_t evCnt = 0u;
        AUEventSampleTime baseTime = (AUEventSampleTime)timestamp->mSampleTime;
        for (const AURenderEvent *ev = realtimeEventListHead; ev != NULL && evCnt < AUV3_MAX_EVENTS; ev = ev->head.next) {
            int64_t rel = ev->head.eventSampleTime - baseTime;
            uint32_t off = (rel < 0) ? 0u : ((rel >= (int64_t)frameCount) ? (frameCount - 1u) : (uint32_t)rel);
            BloodEventV1 *be = &dsp->in_events[evCnt];
            memset(be, 0, sizeof(*be));
            be->sample_offset = off;
            be->note_id = -1;

            if (ev->head.eventType == AURenderEventParameter || ev->head.eventType == AURenderEventParameterRamp) {
                be->kind = BLOOD_EVT_PARAM_VALUE;
                be->target_id = (uint32_t)ev->parameter.parameterAddress;
                be->value = (double)ev->parameter.value;
                evCnt++;
            } else if (ev->head.eventType == AURenderEventMIDI) {
                be->kind = BLOOD_EVT_MIDI1;
                be->channel = (int16_t)(ev->MIDI.data[0] & 0x0Fu);
                be->midi_bytes[0] = ev->MIDI.data[0];
                be->midi_bytes[1] = ev->MIDI.data[1];
                be->midi_bytes[2] = ev->MIDI.data[2];
                evCnt++;
            } else if (ev->head.eventType == AURenderEventMIDIEventList) {
                const MIDIEventList *list = &ev->MIDIEventsList.eventList;
                const MIDIEventPacket *pkt = &list->packet[0];
                for (UInt32 pi = 0u; pi < list->numPackets && evCnt < AUV3_MAX_EVENTS; ++pi) {
                    if (pkt->wordCount > 0u) {
                        BloodEventV1 *ue = &dsp->in_events[evCnt++];
                        memset(ue, 0, sizeof(*ue));
                        ue->kind = BLOOD_EVT_MIDI2_UMP;
                        ue->sample_offset = off;
                        ue->note_id = -1;
                        uint32_t wc = (pkt->wordCount > 4u) ? 4u : pkt->wordCount;
                        ue->ump_word_count = (uint16_t)wc;
                        for (uint32_t w = 0u; w < wc; ++w) ue->ump_words[w] = pkt->words[w];
                    }
                    pkt = MIDIEventPacketNext(pkt);
                }
            }
        }

        /* 2b. Drain lock-free GUI -> Audio MIDI events (e.g. touch keybed audition) */
        {
            uint32_t r = atomic_load_explicit(&dsp->gui_midi.read_idx, memory_order_relaxed);
            uint32_t w = atomic_load_explicit(&dsp->gui_midi.write_idx, memory_order_acquire);
            while (r != w && evCnt < AUV3_MAX_EVENTS) {
                uint32_t pkt = dsp->gui_midi.packed[r & (AUV3_GUI_MIDI_CAP - 1u)];
                BloodEventV1 *be = &dsp->in_events[evCnt++];
                memset(be, 0, sizeof(*be));
                be->kind          = BLOOD_EVT_MIDI1;
                be->sample_offset = 0u;
                be->note_id       = -1;
                be->channel       = (int16_t)(pkt & 0x0Fu);
                be->midi_bytes[0] = (uint8_t)(pkt & 0xFFu);
                be->midi_bytes[1] = (uint8_t)((pkt >> 8u) & 0xFFu);
                be->midi_bytes[2] = (uint8_t)((pkt >> 16u) & 0xFFu);
                r++;
            }
            atomic_store_explicit(&dsp->gui_midi.read_idx, r, memory_order_release);
        }

        /* 3. Invoke Blood DSP under hardware FTZ/DAZ guard */
        BloodInF32ChanV1 inChs[2] = { { dsp->in_bufs[0] }, { dsp->in_bufs[1] } };
        BloodAudioBusPtrsV1 inBus = { inChs, NULL, NULL, NULL, (dsp->in_ch >= 2u ? 2u : 1u), 32u, 0u, 0u, 0u };
        BloodOutF32ChanV1 outChs[2] = { { dsp->out_bufs[0] }, { dsp->out_bufs[1] } };
        BloodAudioBusPtrsV1 outBus = { NULL, outChs, NULL, NULL, (dsp->out_ch >= 2u ? 2u : 1u), 32u, 0u, 0u, 0u };
        uint32_t outEvCnt = 0u, outSxUsed = 0u, outDropped = 0u;

        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = (int64_t)timestamp->mSampleTime;
        bp.frames_count = frameCount;
        bp.audio_input_count = inBusCount;
        bp.audio_output_count = (dsp->out_ch > 0u) ? 1u : 0u;
        bp.audio_inputs = inBusCount ? &inBus : NULL;
        bp.audio_outputs = (dsp->out_ch > 0u) ? &outBus : NULL;
        bp.in_events = evCnt ? dsp->in_events : NULL;
        bp.in_event_count = evCnt;
        bp.out_event_cap = AUV3_MAX_EVENTS;
        bp.out_events = dsp->out_events;
        bp.out_event_count = &outEvCnt;
        bp.out_sysex_arena = dsp->out_sysex;
        bp.out_sysex_cap = AUV3_SYSEX_CAP;
        bp.out_sysex_used = &outSxUsed;
        bp.out_dropped_events = &outDropped;

        BloodFtzGuard ftz = blood_ftz_enter();
        int32_t rc = blood_dsp_v1_process(dsp->handles.audio_handle, &bp);
        blood_ftz_leave(ftz);

        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
            atomic_store_explicit(&dsp->fault_latched, 1, memory_order_release);
            blood_dsp_v1_unstrand_after_trap(dsp->handles.audio_handle);
            for (UInt32 b = 0u; b < outputData->mNumberBuffers; ++b) {
                memset(outputData->mBuffers[b].mData, 0, outputData->mBuffers[b].mDataByteSize);
            }
            return noErr;
        }

        for (UInt32 b = 0u; b < outputData->mNumberBuffers && b < 2u; ++b) {
            if (outputData->mBuffers[b].mData) {
                memcpy(outputData->mBuffers[b].mData, dsp->out_bufs[b], frameCount * sizeof(float));
            }
        }
        (void)actionFlags;
        return noErr;
    };
}

@end
