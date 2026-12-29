/*
 * Blood DSP — Plugin-Agnostic macOS Cocoa Standalone Host
 *
 * Supports TWO rendering tiers via compile flag:
 *   1. Tier-2 Native Retina 2D Vector Canvas (`-DBLOOD_UI_CANVAS=1`):
 *      Blood emits a compact `BloodDrawCmdV1` + `BloodPathSegV1` vector stream,
 *      executed at native 2x Retina sharpness via CoreGraphics + CoreText
 *      (`shims/ui_native/blood_ui_macos.m`) with embedded SIL OFL TrueType fonts,
 *      hover tracking (`NSTrackingArea`), right-click, double-click & dynamic cursors.
 *   2. Tier-1 CPU Dirty-Tile Software Rasterizer (default):
 *      Blits Blood's incremental 32x32 dirty-tile BGRA8888 framebuffer.
 *
 * Audio & MIDI (`-DBLOOD_STANDALONE_AUDIO=1`):
 *   - Real-time CoreAudio stereo output via `miniaudio` (48 kHz / 256 frames)
 *     joined to `kAudioDevicePropertyIOThreadOSWorkgroup` + `BloodFtzGuard`.
 *   - Wait-free RT MIDI ring fed by:
 *       1. Clickable Blood GUI Piano Keybed (`blood_dsp_v1_gui_pop_midi`)
 *       2. macOS QWERTY musical keyboard (`A-K` / `W-P`, `Z`/`X` octave, `Space` panic)
 *       3. All connected CoreMIDI hardware/virtual controllers (`MIDIInputPortCreateWithProtocol`)
 *
 * CLI flags:
 *   --snapshot <path.png>      Render headless PNG (1x or 2x with --scale 2) and exit
 *   --scale <f>                Snapshot scale factor (default 2.0 for Retina)
 *   --click <x> <y>            Simulate a left-click in sequence (repeatable, up to 16 clicks!)
 *   --key <name>               Simulate a key press in sequence (enter/escape/backspace/up/down/left/right/tab/space/chars)
 *   --bench                    Measure UI build & Retina render frame latency
 */

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "blood_dsp_v1.h"

#ifdef BLOOD_UI_CANVAS
#import "blood_ui_macos.h"
#else
#include "blood_dsp_ui_v1.h"
extern int32_t blood_dsp_v1_gui_render_bgra(
    uint64_t shared_handle,
    uint32_t *dst_bgra,
    uint32_t phys_w,
    uint32_t phys_h,
    float scale
);
#endif

#ifdef BLOOD_STANDALONE_HW_MIDI
#import "blood_midi_hw_macos.h"

typedef struct MemStreamBuf {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    uint32_t pos;
} MemStreamBuf;

static int64_t mem_stream_read(void *ctx, uint8_t *buf, uint64_t cap) {
    MemStreamBuf *m = (MemStreamBuf *)ctx;
    if (!m || !buf || m->pos >= m->len) return 0;
    uint32_t avail = m->len - m->pos;
    uint32_t n = (cap < (uint64_t)avail) ? (uint32_t)cap : avail;
    memcpy(buf, m->data + m->pos, n);
    m->pos += n;
    return (int64_t)n;
}

static int64_t mem_stream_write(void *ctx, const uint8_t *buf, uint64_t len) {
    MemStreamBuf *m = (MemStreamBuf *)ctx;
    if (!m || !buf) return -1;
    if (m->len + len > (uint64_t)m->cap) return -1;
    memcpy(m->data + m->len, buf, (size_t)len);
    m->len += (uint32_t)len;
    return (int64_t)len;
}

static void standalone_load_persisted_state(BloodInstanceHandlesV1 *handles, const char *slug) {
    const uint32_t cap = 512u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return;
    uint32_t n = 0u;
    if (blood_macos_load_app_state(slug, buf, cap, &n) > 0 && n > 0u) {
        MemStreamBuf ms = { .data = buf, .len = n, .cap = cap, .pos = 0u };
        BloodStreamV1 st = { .ctx = &ms, .read_fn = mem_stream_read, .write_fn = NULL };
        if (blood_dsp_v1_state_load(handles, &st, 0u) == BLOOD_OK) {
            fprintf(stderr, "[OK] Restored persisted library state (%u B)\n", n);
        }
    }
    free(buf);
}

static void standalone_save_persisted_state(uint64_t shared_handle, const char *slug) {
    const uint32_t cap = 512u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return;
    MemStreamBuf ms = { .data = buf, .len = 0u, .cap = cap, .pos = 0u };
    BloodStreamV1 st = { .ctx = &ms, .read_fn = NULL, .write_fn = mem_stream_write };
    if (blood_dsp_v1_state_save(shared_handle, &st, 0u) == BLOOD_OK && ms.len > 0u) {
        blood_macos_save_app_state(slug, ms.data, ms.len);
    }
    free(buf);
}
#endif

#ifdef BLOOD_STANDALONE_AUDIO
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"
#include "blood_rt_guard.h"
#include <CoreAudio/CoreAudio.h>
#import <CoreMIDI/CoreMIDI.h>
#include <os/lock.h>
#include <os/workgroup.h>
#endif

#include <mach/mach_time.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static double mach_ms_since(uint64_t t0) {
    static mach_timebase_info_data_t tb = { 0, 0 };
    if (tb.denom == 0) mach_timebase_info(&tb);
    uint64_t dt = mach_absolute_time() - t0;
    return (double)dt * (double)tb.numer / (double)tb.denom / 1e6;
}

#ifndef BLOOD_STANDALONE_TITLE
#define BLOOD_STANDALONE_TITLE "Blood DSP Standalone"
#endif
#ifndef BLOOD_STANDALONE_PLUGIN_INDEX
#define BLOOD_STANDALONE_PLUGIN_INDEX 0u
#endif
#ifndef BLOOD_STANDALONE_AUDIO_IN
#define BLOOD_STANDALONE_AUDIO_IN 0u
#endif
#ifndef BLOOD_STANDALONE_AUDIO_OUT
#define BLOOD_STANDALONE_AUDIO_OUT 2u
#endif

#define CANVAS_MAX_CMDS 16384u
#define CANVAS_MAX_SEGS 65536u
#define CANVAS_MAX_TEXT 65536u

/* ========================================================================= */
/* Live CoreAudio + CoreMIDI Wait-Free Ring                                  */
/* ========================================================================= */

#ifdef BLOOD_STANDALONE_AUDIO

#define MIDI_RING_CAP 256u
#define MIDI_RING_MASK (MIDI_RING_CAP - 1u)
#define AUDIO_MAX_CHUNK 2048u

typedef struct MidiMsg3 {
    uint8_t status;
    uint8_t d1;
    uint8_t d2;
    uint8_t pad;
} MidiMsg3;

typedef struct StandaloneAudioEngine {
    BloodInstanceHandlesV1 handles;
    double                 sample_rate;
    atomic_int             fault_latched;

    os_unfair_lock         prod_lock;
    atomic_uint            ring_head;
    atomic_uint            ring_tail;
    MidiMsg3               ring[MIDI_RING_CAP];

    float                  in_l[AUDIO_MAX_CHUNK];
    float                  in_r[AUDIO_MAX_CHUNK];
    float                  sc_l[AUDIO_MAX_CHUNK];
    float                  sc_r[AUDIO_MAX_CHUNK];
    float                  out_l[AUDIO_MAX_CHUNK];
    float                  out_r[AUDIO_MAX_CHUNK];
    double                 song_beats;
    double                 preview_phase;
    float                  preview_env;
    double                 preview_freq;
    uint32_t               preview_step;
    uint32_t               preview_cnt;

    ma_device              device;
    bool                   audio_started;
    void                  *workgroup;
    bool                   wg_joined;
    os_workgroup_join_token_s wg_token;

    MIDIClientRef          midi_client;
    MIDIPortRef            midi_in_port;
    bool                   midi_ready;
} StandaloneAudioEngine;

static void midi_ring_push(StandaloneAudioEngine *eng, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!eng) return;
    os_unfair_lock_lock(&eng->prod_lock);
    unsigned int head = atomic_load_explicit(&eng->ring_head, memory_order_relaxed);
    unsigned int next = (head + 1u) & MIDI_RING_MASK;
    unsigned int tail = atomic_load_explicit(&eng->ring_tail, memory_order_acquire);
    if (next != tail) {
        eng->ring[head].status = status;
        eng->ring[head].d1 = d1;
        eng->ring[head].d2 = d2;
        eng->ring[head].pad = 0u;
        atomic_store_explicit(&eng->ring_head, next, memory_order_release);
    }
    os_unfair_lock_unlock(&eng->prod_lock);
}

static void *query_default_output_workgroup(void) {
    AudioObjectPropertyAddress dev_addr = {
        kAudioHardwarePropertyDefaultOutputDevice,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioDeviceID dev_id = kAudioObjectUnknown;
    UInt32 sz = sizeof(dev_id);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &dev_addr, 0, NULL, &sz, &dev_id) != noErr
        || dev_id == kAudioObjectUnknown) {
        return NULL;
    }
    AudioObjectPropertyAddress wg_addr = {
        kAudioDevicePropertyIOThreadOSWorkgroup,
        kAudioObjectPropertyScopeOutput,
        kAudioObjectPropertyElementMain
    };
    void *wg = NULL;
    sz = sizeof(wg);
    if (AudioObjectGetPropertyData(dev_id, &wg_addr, 0, NULL, &sz, &wg) != noErr) {
        return NULL;
    }
    return wg;
}

static void standalone_audio_cb(ma_device *dev, void *pOutput, const void *pInput, ma_uint32 frameCount) {
    (void)pInput;
    StandaloneAudioEngine *eng = (StandaloneAudioEngine *)dev->pUserData;
    float *out = (float *)pOutput;
    if (!eng || !out) return;

    if (eng->workgroup && !eng->wg_joined) {
        if (os_workgroup_join((__bridge os_workgroup_t)eng->workgroup, &eng->wg_token) == 0) {
            eng->wg_joined = true;
        }
    }

    if (atomic_load_explicit(&eng->fault_latched, memory_order_acquire) != 0) {
        memset(out, 0, (size_t)frameCount * 2u * sizeof(float));
        return;
    }

    BloodEventV1 in_evs[64];
    uint32_t ev_cnt = 0u;
    unsigned int tail = atomic_load_explicit(&eng->ring_tail, memory_order_relaxed);
    unsigned int head = atomic_load_explicit(&eng->ring_head, memory_order_acquire);
    while (tail != head && ev_cnt < 64u) {
        MidiMsg3 m = eng->ring[tail];
        tail = (tail + 1u) & MIDI_RING_MASK;
        memset(&in_evs[ev_cnt], 0, sizeof(BloodEventV1));
        in_evs[ev_cnt].kind = BLOOD_EVT_MIDI1;
        in_evs[ev_cnt].sample_offset = 0u;
        in_evs[ev_cnt].note_id = -1;
        in_evs[ev_cnt].channel = (int16_t)(m.status & 0x0Fu);
        in_evs[ev_cnt].midi_bytes[0] = m.status;
        in_evs[ev_cnt].midi_bytes[1] = m.d1;
        in_evs[ev_cnt].midi_bytes[2] = m.d2;
        ev_cnt++;
    }
    if (ev_cnt > 0u) {
        atomic_store_explicit(&eng->ring_tail, tail, memory_order_release);
    }

    BloodFtzGuard ftz = blood_ftz_enter();
    ma_uint32 done = 0u;
    while (done < frameCount) {
        ma_uint32 chunk = frameCount - done;
        if (chunk > AUDIO_MAX_CHUNK) chunk = AUDIO_MAX_CHUNK;

        /* Optional stereo test pluck generator when hosting an audio effect (BLOOD_STANDALONE_AUDIO_IN > 0) */
        if (BLOOD_STANDALONE_AUDIO_IN > 0u) {
            static const double kNotes[8] = { 220.0, 261.6256, 329.6276, 391.9954, 440.0, 329.6276, 293.6648, 246.9417 };
            for (ma_uint32 i = 0u; i < chunk; ++i) {
                if ((eng->preview_cnt % 18000u) == 0u) {
                    eng->preview_freq = kNotes[eng->preview_step & 7u];
                    eng->preview_step++;
                    eng->preview_env = 0.42f;
                }
                eng->preview_cnt++;
                eng->preview_phase += eng->preview_freq / eng->sample_rate;
                if (eng->preview_phase >= 1.0) eng->preview_phase -= 1.0;
                float saw = (float)(2.0 * eng->preview_phase - 1.0);
                float sub = (eng->preview_phase < 0.5) ? 0.5f : -0.5f;
                float s = (0.65f * saw + 0.35f * sub) * eng->preview_env;
                eng->in_l[i] = s;
                eng->in_r[i] = s * 0.92f;
                eng->sc_l[i] = s;
                eng->sc_r[i] = s;
                eng->preview_env *= 0.99972f;
            }
        }

        BloodInF32ChanV1 in_chs0[2] = { { eng->in_l }, { eng->in_r } };
        BloodInF32ChanV1 in_chs1[2] = { { eng->sc_l }, { eng->sc_r } };
        BloodAudioBusPtrsV1 in_buses[2] = {
            { in_chs0, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
            { in_chs1, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
        };
        BloodOutF32ChanV1 out_chs[2] = { { eng->out_l }, { eng->out_r } };
        BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        BloodEventV1 out_evs[64];
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;
        uint32_t in_bus_cnt = (BLOOD_STANDALONE_AUDIO_IN >= 4u) ? 2u : ((BLOOD_STANDALONE_AUDIO_IN > 0u) ? 1u : 0u);
        uint32_t out_bus_cnt = (BLOOD_STANDALONE_AUDIO_OUT > 0u) ? 1u : 0u;

        BloodTransportV1 tr;
        memset(&tr, 0, sizeof(tr));
        tr.flags = (1u << 0) | (1u << 1) | (1u << 4);
        tr.tempo_bpm = 120.0;
        tr.song_pos_beats = eng->song_beats;
        tr.tsig_num = 4u;
        tr.tsig_denom = 4u;

        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = -1;
        bp.frames_count = chunk;
        bp.transport = &tr;
        bp.audio_input_count = in_bus_cnt;
        bp.audio_output_count = out_bus_cnt;
        bp.audio_inputs = (in_bus_cnt > 0u) ? in_buses : NULL;
        bp.audio_outputs = (out_bus_cnt > 0u) ? &out_bus : NULL;
        if (done == 0u && ev_cnt > 0u) {
            bp.in_events = in_evs;
            bp.in_event_count = ev_cnt;
        }
        bp.out_event_cap = 64u;
        bp.out_events = out_evs;
        bp.out_event_count = &out_ev;
        bp.out_sysex_used = &out_sx;
        bp.out_dropped_events = &out_drop;

        int32_t rc = blood_dsp_v1_process(eng->handles.audio_handle, &bp);
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
            atomic_store_explicit(&eng->fault_latched, 1, memory_order_release);
            blood_dsp_v1_unstrand_after_trap(eng->handles.audio_handle);
            memset(out + done * 2u, 0, (size_t)(frameCount - done) * 2u * sizeof(float));
            break;
        }

        if (out_bus_cnt == 0u) {
            /* Lightweight preview tone for 0->0 MIDI-only plugins (e.g. PathogenArp) */
            for (uint32_t e = 0u; e < out_ev && e < 64u; ++e) {
                if (out_evs[e].kind == BLOOD_EVT_NOTE_ON ||
                    (out_evs[e].kind == BLOOD_EVT_MIDI1 && (out_evs[e].midi_bytes[0] & 0xF0u) == 0x90u && out_evs[e].midi_bytes[2] > 0u)) {
                    int key = (out_evs[e].kind == BLOOD_EVT_NOTE_ON) ? (int)out_evs[e].key : (int)out_evs[e].midi_bytes[1];
                    eng->preview_freq = 440.0 * pow(2.0, ((double)key - 69.0) / 12.0);
                    eng->preview_env = 0.28f;
                }
            }
            for (ma_uint32 i = 0u; i < chunk; ++i) {
                eng->preview_phase += eng->preview_freq / eng->sample_rate;
                if (eng->preview_phase >= 1.0) eng->preview_phase -= 1.0;
                float s = (float)sin(eng->preview_phase * 6.283185307179586) * eng->preview_env;
                eng->out_l[i] = s;
                eng->out_r[i] = s;
                eng->preview_env *= 0.9994f;
            }
        }

        for (ma_uint32 i = 0u; i < chunk; ++i) {
            out[(done + i) * 2u + 0u] = eng->out_l[i];
            out[(done + i) * 2u + 1u] = eng->out_r[i];
        }
        eng->song_beats += ((double)chunk / eng->sample_rate) * (120.0 / 60.0);
        done += chunk;
    }
    blood_ftz_leave(ftz);
}

static bool audio_engine_start(StandaloneAudioEngine *eng, BloodInstanceHandlesV1 handles) {
    memset(eng, 0, sizeof(*eng));
    eng->handles = handles;
    eng->sample_rate = 48000.0;
    eng->prod_lock = OS_UNFAIR_LOCK_INIT;
    eng->workgroup = query_default_output_workgroup();

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format    = ma_format_f32;
    cfg.playback.channels  = 2u;
    cfg.sampleRate         = 48000u;
    cfg.periodSizeInFrames = 256u;
    cfg.dataCallback       = standalone_audio_cb;
    cfg.pUserData          = eng;

    if (ma_device_init(NULL, &cfg, &eng->device) != MA_SUCCESS) {
        fprintf(stderr, "[WARN] CoreAudio playback init failed; continuing without live audio\n");
        return false;
    }
    if (ma_device_start(&eng->device) != MA_SUCCESS) {
        fprintf(stderr, "[WARN] CoreAudio playback start failed; continuing without live audio\n");
        ma_device_uninit(&eng->device);
        return false;
    }
    eng->audio_started = true;

    if (MIDIClientCreate(CFSTR("BloodDSPStandalone"), NULL, NULL, &eng->midi_client) == noErr) {
        StandaloneAudioEngine *eng_ptr = eng;
        OSStatus st = MIDIInputPortCreateWithProtocol(
            eng->midi_client,
            CFSTR("BloodDSPIn"),
            kMIDIProtocol_1_0,
            &eng->midi_in_port,
            ^(const MIDIEventList *evtlist, void *srcConnRefCon) {
                (void)srcConnRefCon;
                if (!evtlist) return;
                const MIDIEventPacket *pkt = &evtlist->packet[0];
                for (UInt32 p = 0; p < evtlist->numPackets; ++p) {
                    for (UInt32 w = 0; w < pkt->wordCount; ++w) {
                        uint32_t word = pkt->words[w];
                        uint32_t mt = (word >> 28u) & 0x0Fu;
                        if (mt == 0x2u) {
                            uint8_t status = (uint8_t)((word >> 16u) & 0xFFu);
                            uint8_t d1     = (uint8_t)((word >> 8u)  & 0x7Fu);
                            uint8_t d2     = (uint8_t)(word & 0x7Fu);
                            midi_ring_push(eng_ptr, status, d1, d2);
                        }
                    }
                    pkt = MIDIEventPacketNext(pkt);
                }
            }
        );
        if (st == noErr) {
            eng->midi_ready = true;
            ItemCount nsrc = MIDIGetNumberOfSources();
            for (ItemCount i = 0; i < nsrc; ++i) {
                MIDIEndpointRef src = MIDIGetSource(i);
                if (src) MIDIPortConnectSource(eng->midi_in_port, src, NULL);
            }
            fprintf(stderr, "[OK] CoreAudio 48kHz/256 + CoreMIDI ready (%lu MIDI sources connected)\n",
                    (unsigned long)nsrc);
        }
    }
    return true;
}

static void audio_engine_stop(StandaloneAudioEngine *eng) {
    if (!eng) return;
    if (eng->midi_ready) {
        MIDIPortDispose(eng->midi_in_port);
        MIDIClientDispose(eng->midi_client);
        eng->midi_ready = false;
    }
    if (eng->audio_started) {
        ma_device_uninit(&eng->device);
        eng->audio_started = false;
    }
    if (eng->workgroup && eng->wg_joined) {
        os_workgroup_leave((__bridge os_workgroup_t)eng->workgroup, &eng->wg_token);
        eng->wg_joined = false;
    }
    if (eng->workgroup) {
        CFRelease(eng->workgroup);
        eng->workgroup = NULL;
    }
}

#endif /* BLOOD_STANDALONE_AUDIO */

/* ========================================================================= */
/* Native Retina NSView (Canvas2D CoreGraphics/CoreText OR Tier-1 CPU)       */
/* ========================================================================= */

@interface BloodGuiView : NSView {
    uint64_t       _sharedHandle;
    uint32_t       _logicalW;
    uint32_t       _logicalH;
    BOOL           _hasRenderedOnce;
    NSTrackingArea *_trackingArea;
    uint32_t       _lastCursor;
#ifdef BLOOD_UI_CANVAS
    BloodMacCanvasCtx     *_canvasCtx;
    BloodMacRetinaSurface *_surface;
    BloodDrawCmdV1        *_cmds;
    BloodPathSegV1        *_segs;
    uint8_t               *_text;
    uint32_t               _cmdsLen;
    uint32_t               _segsLen;
    uint32_t               _textLen;
#else
    uint32_t       _physW;
    uint32_t       _physH;
    float          _scale;
    uint32_t      *_pixels;
    size_t         _pixelsCap;
    CGColorSpaceRef _colorSpace;
#endif
#ifdef BLOOD_STANDALONE_AUDIO
    StandaloneAudioEngine *_audio;
    int            _octaveBase;
    uint8_t        _heldNoteForKey[256];
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    BloodMidiHwMac *_hwMidi;
    uint64_t        _lastTickMach;
    BOOL            _inFileDialog;
#endif
}
- (instancetype)initWithFrame:(NSRect)frame
                 sharedHandle:(uint64_t)sharedHandle
                     logicalW:(uint32_t)w
                     logicalH:(uint32_t)h
#ifdef BLOOD_STANDALONE_AUDIO
                  audioEngine:(StandaloneAudioEngine *)audio
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
                       hwMidi:(BloodMidiHwMac *)hwMidi
#endif
;
- (void)tickFrame;
- (void)syncHwMidiPorts;
- (void)releaseAllQwertyNotes;
@end

@implementation BloodGuiView

- (instancetype)initWithFrame:(NSRect)frame
                 sharedHandle:(uint64_t)sharedHandle
                     logicalW:(uint32_t)w
                     logicalH:(uint32_t)h
#ifdef BLOOD_STANDALONE_AUDIO
                  audioEngine:(StandaloneAudioEngine *)audio
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
                       hwMidi:(BloodMidiHwMac *)hwMidi
#endif
{
    self = [super initWithFrame:frame];
    if (self) {
        _sharedHandle = sharedHandle;
        _logicalW = w;
        _logicalH = h;
        _hasRenderedOnce = NO;
        _lastCursor = BLOOD_CURSOR_ARROW;
#ifdef BLOOD_UI_CANVAS
        _canvasCtx = blood_mac_canvas_create();
        _surface = blood_mac_surface_create(w, h, 2.0f);
        _cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
        _segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
        _text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
        _cmdsLen = 0u;
        _segsLen = 0u;
        _textLen = 0u;
#else
        _scale = 1.0f;
        _pixels = NULL;
        _pixelsCap = 0;
        _colorSpace = CGColorSpaceCreateDeviceRGB();
#endif
#ifdef BLOOD_STANDALONE_AUDIO
        _audio = audio;
        _octaveBase = 48; /* C3 matches real Awakth 3-octave keybed C3..B5 */
        memset(_heldNoteForKey, 0xFF, sizeof(_heldNoteForKey));
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
        _hwMidi = hwMidi;
        _lastTickMach = 0u;
        _inFileDialog = NO;
#endif
        NSTrackingAreaOptions opts = NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect;
        _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:opts owner:self userInfo:nil];
        [self addTrackingArea:_trackingArea];
    }
    return self;
}

- (void)dealloc {
#ifdef BLOOD_UI_CANVAS
    if (_surface) blood_mac_surface_destroy(_surface);
    if (_canvasCtx) blood_mac_canvas_destroy(_canvasCtx);
    if (_cmds) free(_cmds);
    if (_segs) free(_segs);
    if (_text) free(_text);
#else
    if (_pixels) free(_pixels);
    if (_colorSpace) CGColorSpaceRelease(_colorSpace);
#endif
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)syncHwMidiPorts {
#ifdef BLOOD_STANDALONE_HW_MIDI
    if (!_hwMidi) return;
    blood_midi_hw_mac_refresh_ports(_hwMidi);
    uint8_t name_buf[4096];
    uint32_t names_len = 0u;
    uint32_t count = blood_midi_hw_mac_copy_port_names_nul(_hwMidi, name_buf, sizeof(name_buf), &names_len);
    blood_dsp_v1_hw_sync_ports(_sharedHandle, count, name_buf, names_len);
#endif
}

- (void)drainGuiMidi {
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
#ifdef BLOOD_STANDALONE_HW_MIDI
    uint32_t sel_port = 0u;
    bool has_hw_port = (_hwMidi != NULL
        && blood_dsp_v1_hw_get_selected_port(_sharedHandle, &sel_port) > 0
        && blood_midi_hw_mac_port_is_valid_hw(_hwMidi, sel_port));
#endif
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(_sharedHandle, &st, &d1, &d2) > 0) {
#ifdef BLOOD_STANDALONE_AUDIO
        if (_audio) midi_ring_push(_audio, st, d1, d2);
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
        if (has_hw_port) {
            blood_midi_hw_mac_send_midi(_hwMidi, sel_port, st, d1, d2);
        }
#endif
    }
#endif
}

#ifdef BLOOD_STANDALONE_HW_MIDI
- (void)tickHwMidi {
    if (_hwMidi && blood_midi_hw_mac_ports_dirty(_hwMidi)) {
        [self syncHwMidiPorts];
    }
    if (_hwMidi) {
        uint8_t rx_buf[BLOOD_MIDI_HW_MAC_MAX_SYSEX];
        uint32_t rx_len = 0u;
        while (blood_midi_hw_mac_pop_rx_sysex(_hwMidi, rx_buf, sizeof(rx_buf), &rx_len) > 0) {
            if (rx_len > 0u) {
                blood_dsp_v1_hw_push_rx_sysex(_sharedHandle, rx_buf, rx_len);
            }
        }
    }

    uint64_t now = mach_absolute_time();
    uint32_t dt_ms = 16u;
    if (_lastTickMach != 0u) {
        double elapsed = mach_ms_since(_lastTickMach);
        if (elapsed < 1.0) elapsed = 1.0;
        if (elapsed > 100.0) elapsed = 100.0;
        dt_ms = (uint32_t)(elapsed + 0.5);
    }
    _lastTickMach = now;
    blood_dsp_v1_hw_tick(_sharedHandle, dt_ms);

    [self drainGuiMidi];

    if (_hwMidi) {
        uint32_t sel_port = 0u;
        bool has_hw_port = (blood_dsp_v1_hw_get_selected_port(_sharedHandle, &sel_port) > 0
            && blood_midi_hw_mac_port_is_valid_hw(_hwMidi, sel_port));
        uint8_t tx_buf[BLOOD_MIDI_HW_MAC_MAX_SYSEX];
        uint32_t tx_len = 0u;
        while (blood_dsp_v1_hw_pop_tx_sysex(_sharedHandle, tx_buf, sizeof(tx_buf), &tx_len) > 0) {
            if (has_hw_port && tx_len > 0u) {
                blood_midi_hw_mac_send_sysex(_hwMidi, sel_port, tx_buf, tx_len);
            }
        }
    }

    if (!_inFileDialog) {
        uint32_t action_kind = BLOOD_FILE_ACTION_NONE;
        if (blood_dsp_v1_hw_pop_file_action(_sharedHandle, &action_kind) > 0
            && action_kind != BLOOD_FILE_ACTION_NONE) {
            _inFileDialog = YES;
            if (action_kind == BLOOD_FILE_ACTION_IMPORT_SYX) {
                uint8_t syx_buf[65536];
                uint32_t syx_len = 0u;
                if (blood_macos_open_syx_file(syx_buf, sizeof(syx_buf), &syx_len) > 0 && syx_len > 0u) {
                    if (blood_dsp_v1_hw_apply_imported_syx(_sharedHandle, syx_buf, syx_len) > 0) {
                        standalone_save_persisted_state(_sharedHandle, "jt4000_library");
                    }
                }
            } else if (action_kind == BLOOD_FILE_ACTION_EXPORT_SYX
                       || action_kind == BLOOD_FILE_ACTION_BACKUP_BANK) {
                uint8_t syx_buf[65536];
                uint32_t syx_len = 0u;
                if (blood_dsp_v1_hw_build_export_syx(_sharedHandle, action_kind, syx_buf, sizeof(syx_buf), &syx_len) > 0
                    && syx_len > 0u) {
                    const char *def_name = (action_kind == BLOOD_FILE_ACTION_BACKUP_BANK)
                        ? "jt4000_bank32.syx"
                        : "jt4000_patch.syx";
                    blood_macos_save_syx_file(def_name, syx_buf, syx_len);
                }
            }
            _inFileDialog = NO;
        }
    }
}
#endif

- (void)applyCursor:(uint32_t)cur {
    if (cur == _lastCursor) return;
    _lastCursor = cur;
    switch (cur) {
        case BLOOD_CURSOR_HAND:       [[NSCursor pointingHandCursor] set]; break;
        case BLOOD_CURSOR_UP_DOWN:    [[NSCursor resizeUpDownCursor] set]; break;
        case BLOOD_CURSOR_LEFT_RIGHT: [[NSCursor resizeLeftRightCursor] set]; break;
        case BLOOD_CURSOR_CROSSHAIR:  [[NSCursor crosshairCursor] set]; break;
        default:                      [[NSCursor arrowCursor] set]; break;
    }
}

#ifndef BLOOD_UI_CANVAS
- (void)ensureBufferForScale:(float)scale {
    if (scale < 1.0f) scale = 1.0f;
    if (scale > 2.0f) scale = 2.0f;
    uint32_t pw = (uint32_t)((float)_logicalW * scale + 0.5f);
    uint32_t ph = (uint32_t)((float)_logicalH * scale + 0.5f);
    size_t need = (size_t)pw * (size_t)ph;
    if (need > _pixelsCap) {
        uint32_t *next = (uint32_t *)realloc(_pixels, need * sizeof(uint32_t));
        if (!next) return;
        _pixels = next;
        _pixelsCap = need;
    }
    _physW = pw;
    _physH = ph;
    _scale = scale;
}
#endif

- (void)renderFrame {
#ifdef BLOOD_UI_CANVAS
    uint32_t clen = 0u, slen = 0u, tlen = 0u, cur = BLOOD_CURSOR_ARROW;
    int32_t changed = blood_dsp_v1_gui_build_canvas(
        _sharedHandle,
        _cmds, CANVAS_MAX_CMDS, &clen,
        _segs, CANVAS_MAX_SEGS, &slen,
        _text, CANVAS_MAX_TEXT, &tlen,
        &cur
    );
    [self applyCursor:cur];
    if (changed > 0 || !_hasRenderedOnce) {
        if (changed > 0) {
            _cmdsLen = clen;
            _segsLen = slen;
            _textLen = tlen;
        }
        _hasRenderedOnce = YES;
        if (_surface && _canvasCtx && _cmds && _cmdsLen > 0u) {
            float area = blood_mac_surface_update(_surface, _canvasCtx, _cmds, _cmdsLen, _segs, _segsLen, _text, _textLen);
            if (area > 0.0f) {
                [self setNeedsDisplay:YES];
            }
        }
    }
#else
    [self ensureBufferForScale:1.0f];
    if (!_pixels || _physW == 0 || _physH == 0) return;
    int32_t dirty = blood_dsp_v1_gui_render_bgra(_sharedHandle, _pixels, _physW, _physH, _scale);
    if (dirty > 0 || !_hasRenderedOnce) {
        _hasRenderedOnce = YES;
        [self setNeedsDisplay:YES];
    }
#endif
}

- (void)tickFrame {
#ifdef BLOOD_STANDALONE_HW_MIDI
    [self tickHwMidi];
#endif
    [self renderFrame];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_hasRenderedOnce) [self tickFrame];
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;

#ifdef BLOOD_UI_CANVAS
    if (!_surface) return;
    CGImageRef img = blood_mac_surface_create_image(_surface);
    if (img) {
        CGContextSaveGState(ctx);
        CGContextTranslateCTM(ctx, 0.0, self.bounds.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        CGContextDrawImage(ctx, self.bounds, img);
        CGContextRestoreGState(ctx);
        CGImageRelease(img);
    }
    return;
#else
    if (!_pixels || _physW == 0 || _physH == 0) return;
    CGDataProviderRef prov = CGDataProviderCreateWithData(
        NULL, _pixels, (size_t)_physW * (size_t)_physH * 4u, NULL
    );
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef img = CGImageCreate(
        _physW, _physH, 8, 32, (size_t)_physW * 4u,
        _colorSpace, bmi, prov, NULL, false, kCGRenderingIntentDefault
    );
    if (img) {
        CGContextSaveGState(ctx);
        CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
        CGContextTranslateCTM(ctx, 0.0, self.bounds.size.height);
        CGContextScaleCTM(ctx, 1.0, -1.0);
        CGContextDrawImage(ctx, self.bounds, img);
        CGContextRestoreGState(ctx);
        CGImageRelease(img);
    }
    CGDataProviderRelease(prov);
#endif
}

- (uint32_t)modsFromEvent:(NSEvent *)ev {
    uint32_t m = 0u;
    if (ev.modifierFlags & NSEventModifierFlagShift)   m |= 1u << 0;
    if (ev.modifierFlags & NSEventModifierFlagOption)  m |= 1u << 1;
    if (ev.modifierFlags & NSEventModifierFlagCommand) m |= 1u << 2;
    return m;
}

- (NSPoint)logicalPoint:(NSEvent *)ev {
    return [self convertPoint:ev.locationInWindow fromView:nil];
}

- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSPoint p = [self logicalPoint:event];
    /* Only clickCount == 2 is a double-click (for knob/fader reset); 3+ rapid taps are normal presses. */
    uint32_t kind = (event.clickCount == 2) ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
    blood_dsp_v1_gui_pointer(_sharedHandle, kind, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)rightMouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_RIGHT_DOWN, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)mouseMoved:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_MOVE, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DRAG, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)mouseUp:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_UP, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)scrollWheel:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    float dy = (float)event.scrollingDeltaY;
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_SCROLL, (float)p.x, (float)p.y, dy, [self modsFromEvent:event]);
    [self drainGuiMidi];
    [self renderFrame];
}

#ifdef BLOOD_STANDALONE_AUDIO

static int semitone_for_keycode(unsigned short kc) {
    switch (kc) {
        case 0:  return 0;  /* A -> C  */
        case 13: return 1;  /* W -> C# */
        case 1:  return 2;  /* S -> D  */
        case 14: return 3;  /* E -> D# */
        case 2:  return 4;  /* D -> E  */
        case 3:  return 5;  /* F -> F  */
        case 17: return 6;  /* T -> F# */
        case 5:  return 7;  /* G -> G  */
        case 16: return 8;  /* Y -> G# */
        case 4:  return 9;  /* H -> A  */
        case 32: return 10; /* U -> A# */
        case 38: return 11; /* J -> B  */
        case 40: return 12; /* K -> C+1 */
        case 31: return 13; /* O -> C#+1 */
        case 37: return 14; /* L -> D+1 */
        case 35: return 15; /* P -> D#+1 */
        case 41: return 16; /* ; -> E+1 */
        case 39: return 17; /* ' -> F+1 */
        default: return -1;
    }
}
#endif

- (void)releaseAllQwertyNotes {
#ifdef BLOOD_STANDALONE_AUDIO
    if (!_audio) return;
    for (int k = 0; k < 256; ++k) {
        if (_heldNoteForKey[k] < 128u) {
            midi_ring_push(_audio, 0x80u, _heldNoteForKey[k], 0u);
            _heldNoteForKey[k] = 0xFFu;
        }
    }
#endif
}

#if defined(BLOOD_UI_KEY_INPUT) || defined(BLOOD_STANDALONE_AUDIO)
- (void)keyDown:(NSEvent *)event {
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        [super keyDown:event];
        return;
    }
#ifdef BLOOD_UI_KEY_INPUT
    {
        bool has_key = true;
        uint32_t kind = BLOOD_KEY_CHAR;
        uint32_t cp = 0u;
        unsigned short kc = event.keyCode;
        switch (kc) {
            case 51:  /* Backspace */
            case 117: /* Forward Delete */
                kind = BLOOD_KEY_BACKSPACE; break;
            case 36:  /* Return */
            case 76:  /* Keypad Enter */
                kind = BLOOD_KEY_ENTER; break;
            case 53:  /* Escape */
                kind = BLOOD_KEY_ESCAPE; break;
            case 126: /* Up Arrow */
                kind = BLOOD_KEY_UP; break;
            case 125: /* Down Arrow */
                kind = BLOOD_KEY_DOWN; break;
            case 123: /* Left Arrow */
                kind = BLOOD_KEY_LEFT; break;
            case 124: /* Right Arrow */
                kind = BLOOD_KEY_RIGHT; break;
            case 48:  /* Tab */
                kind = BLOOD_KEY_TAB; break;
            default: {
                NSString *chars = event.characters;
                if (chars && chars.length > 0) {
                    unichar ch = [chars characterAtIndex:0];
                    if (ch >= 32 && ch <= 126) {
                        kind = BLOOD_KEY_CHAR;
                        cp = (uint32_t)ch;
                    } else {
                        has_key = false;
                    }
                } else {
                    has_key = false;
                }
                break;
            }
        }
        if (has_key) {
            int32_t consumed = blood_dsp_v1_gui_key(_sharedHandle, kind, cp, [self modsFromEvent:event]);
            if (consumed > 0) {
                [self drainGuiMidi];
                [self renderFrame];
                return;
            }
        }
    }
#endif
#ifdef BLOOD_STANDALONE_AUDIO
    if (event.isARepeat) return;
    unsigned short kc = event.keyCode;
    if (kc == 6) {
        [self releaseAllQwertyNotes];
        if (_octaveBase >= 36) _octaveBase -= 12;
        return;
    }
    if (kc == 7) {
        [self releaseAllQwertyNotes];
        if (_octaveBase <= 72) _octaveBase += 12;
        return;
    }
    if (kc == 49) {
        [self releaseAllQwertyNotes];
        for (uint8_t n = 0; n < 128u; ++n) midi_ring_push(_audio, 0x80u, n, 0u);
        return;
    }
    int semi = semitone_for_keycode(kc);
    if (semi >= 0 && kc < 256u && _audio) {
        int note = _octaveBase + semi;
        if (note >= 0 && note < 128 && _heldNoteForKey[kc] == 0xFFu) {
            _heldNoteForKey[kc] = (uint8_t)note;
            midi_ring_push(_audio, 0x90u, (uint8_t)note, 110u);
        }
    }
#endif
}
#endif

#ifdef BLOOD_STANDALONE_AUDIO
- (void)keyUp:(NSEvent *)event {
    unsigned short kc = event.keyCode;
    if (kc < 256u && _heldNoteForKey[kc] < 128u && _audio) {
        midi_ring_push(_audio, 0x80u, _heldNoteForKey[kc], 0u);
        _heldNoteForKey[kc] = 0xFFu;
    }
}
#endif

@end

@interface BloodAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate> {
    NSWindow     *_window;
    BloodGuiView *_view;
    NSTimer      *_timer;
    BloodInstanceHandlesV1 _handles;
    uint32_t _w;
    uint32_t _h;
#ifdef BLOOD_STANDALONE_AUDIO
    StandaloneAudioEngine *_audio;
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    BloodMidiHwMac *_hwMidi;
#endif
}
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h;
@end

@implementation BloodAppDelegate

- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h {
    self = [super init];
    if (self) {
        _handles = handles;
        _w = w;
        _h = h;
#ifdef BLOOD_STANDALONE_AUDIO
        _audio = (StandaloneAudioEngine *)calloc(1, sizeof(StandaloneAudioEngine));
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
        _hwMidi = NULL;
#endif
    }
    return self;
}

- (void)setupMenus {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    [appItem setSubmenu:appMenu];
    [NSApp setMainMenu:bar];
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    [self setupMenus];
#ifdef BLOOD_STANDALONE_AUDIO
    if (_audio) audio_engine_start(_audio, _handles);
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    standalone_load_persisted_state(&_handles, "jt4000_library");
    _hwMidi = blood_midi_hw_mac_create(BLOOD_STANDALONE_TITLE);
#endif
    NSRect rect = NSMakeRect(0, 0, _w, _h);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    _window = [[NSWindow alloc] initWithContentRect:rect
                                          styleMask:style
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @BLOOD_STANDALONE_TITLE;
    _window.delegate = self;
    [_window center];

    _view = [[BloodGuiView alloc] initWithFrame:rect
                                   sharedHandle:_handles.shared_handle
                                       logicalW:_w
                                       logicalH:_h
#ifdef BLOOD_STANDALONE_AUDIO
                                    audioEngine:_audio
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
                                         hwMidi:_hwMidi
#endif
    ];
    _window.contentView = _view;
    [_window makeFirstResponder:_view];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    [_view syncHwMidiPorts];
    [_view tickFrame];
    _timer = [NSTimer timerWithTimeInterval:(1.0 / 60.0)
                                     target:_view
                                   selector:@selector(tickFrame)
                                   userInfo:nil
                                    repeats:YES];
    [[NSRunLoop mainRunLoop] addTimer:_timer forMode:NSRunLoopCommonModes];
}

- (void)windowDidResignKey:(NSNotification *)note {
    (void)note;
    [_view releaseAllQwertyNotes];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)sender {
    (void)sender;
    return YES;
}

- (void)applicationWillTerminate:(NSNotification *)note {
    (void)note;
    if (_timer) { [_timer invalidate]; _timer = nil; }
#ifdef BLOOD_STANDALONE_HW_MIDI
    standalone_save_persisted_state(_handles.shared_handle, "jt4000_library");
    if (_hwMidi) {
        blood_midi_hw_mac_destroy(_hwMidi);
        _hwMidi = NULL;
    }
#endif
#ifdef BLOOD_STANDALONE_AUDIO
    if (_audio) {
        audio_engine_stop(_audio);
        free(_audio);
        _audio = NULL;
    }
#endif
    blood_dsp_v1_deactivate(&_handles);
    blood_dsp_v1_destroy(&_handles);
    blood_dsp_v1_module_deinit();
}

@end

#define CLI_MAX_ACTIONS 32

typedef enum CliActionKind {
    CLI_ACT_CLICK = 0,
    CLI_ACT_KEY   = 1,
} CliActionKind;

typedef struct CliAction {
    CliActionKind kind;
    float         x;
    float         y;
    const char   *key_name;
} CliAction;

static void replay_cli_action(uint64_t shared_handle, const CliAction *act) {
    if (!act) return;
    if (act->kind == CLI_ACT_CLICK) {
        blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_MOVE, act->x, act->y, 0.0f, 0u);
        blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, act->x, act->y, 0.0f, 0u);
        blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP,   act->x, act->y, 0.0f, 0u);
    } else if (act->kind == CLI_ACT_KEY) {
#ifdef BLOOD_UI_KEY_INPUT
        const char *name = act->key_name;
        if (!name || !name[0]) return;
        if (strcasecmp(name, "enter") == 0 || strcasecmp(name, "return") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_ENTER, 0u, 0u);
        } else if (strcasecmp(name, "escape") == 0 || strcasecmp(name, "esc") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_ESCAPE, 0u, 0u);
        } else if (strcasecmp(name, "backspace") == 0 || strcasecmp(name, "bs") == 0 || strcasecmp(name, "delete") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_BACKSPACE, 0u, 0u);
        } else if (strcasecmp(name, "up") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_UP, 0u, 0u);
        } else if (strcasecmp(name, "down") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_DOWN, 0u, 0u);
        } else if (strcasecmp(name, "left") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_LEFT, 0u, 0u);
        } else if (strcasecmp(name, "right") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_RIGHT, 0u, 0u);
        } else if (strcasecmp(name, "tab") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_TAB, 0u, 0u);
        } else if (strcasecmp(name, "space") == 0) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_CHAR, (uint32_t)' ', 0u);
        } else {
            for (const unsigned char *p = (const unsigned char *)name; *p; ++p) {
                if (*p >= 32u && *p <= 126u) {
                    blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_CHAR, (uint32_t)*p, 0u);
                }
            }
        }
#else
        (void)shared_handle;
#endif
    }
}

static int run_gui_bench(uint64_t shared_handle, uint32_t w, uint32_t h) {
#ifdef BLOOD_UI_CANVAS
    BloodMacCanvasCtx *r = blood_mac_canvas_create();
    BloodDrawCmdV1 *cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
    BloodPathSegV1 *segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
    uint8_t *text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
    uint32_t clen = 0, slen = 0, tlen = 0, cur = 0;
    uint32_t ic = 0, is_ = 0, it = 0;

    uint64_t t0 = mach_absolute_time();
    blood_dsp_v1_gui_build_canvas(shared_handle, cmds, CANVAS_MAX_CMDS, &clen, segs, CANVAS_MAX_SEGS, &slen, text, CANVAS_MAX_TEXT, &tlen, &cur);
    double ms_build = mach_ms_since(t0);

    uint64_t t_idle = mach_absolute_time();
    int32_t changed_idle = blood_dsp_v1_gui_build_canvas(shared_handle, cmds, CANVAS_MAX_CMDS, &ic, segs, CANVAS_MAX_SEGS, &is_, text, CANVAS_MAX_TEXT, &it, &cur);
    double ms_idle = mach_ms_since(t_idle);

    /* Measure full 2x Retina draw + incremental 2x Retina knob-drag dirty-rect update! */
    BloodMacRetinaSurface *surf = blood_mac_surface_create(w, h, 2.0f);
    uint64_t t_full = mach_absolute_time();
    blood_mac_surface_update(surf, r, cmds, clen, segs, slen, text, tlen);
    double ms_full2x = mach_ms_since(t_full);

    /* Simulate dragging A1 DETUNE knob (303, 113) across 10 frames! */
    blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, 303.0f, 113.0f, 0.0f, 0u);
    double drag_ms = 0.0;
    float dirty_area = 0.0f;
    for (int i = 0; i < 10; ++i) {
        blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DRAG, 303.0f, 113.0f - (float)(i * 4 + 4), 0.0f, 0u);
        uint64_t td = mach_absolute_time();
        uint32_t dc = 0, ds = 0, dt = 0, dcur = 0;
        if (blood_dsp_v1_gui_build_canvas(shared_handle, cmds, CANVAS_MAX_CMDS, &dc, segs, CANVAS_MAX_SEGS, &ds, text, CANVAS_MAX_TEXT, &dt, &dcur) > 0) {
            dirty_area = blood_mac_surface_update(surf, r, cmds, dc, segs, ds, text, dt);
        }
        drag_ms += mach_ms_since(td);
    }
    blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP, 303.0f, 70.0f, 0.0f, 0u);

    blood_mac_surface_destroy(surf);
    blood_mac_canvas_destroy(r);
    free(cmds); free(segs); free(text);
    fprintf(stderr,
            "[BENCH Canvas2D 2x Retina] %ux%u | build=%.2f ms (%u cmds, %u segs) | idle=%.3f ms (changed=%d) | full2x=%.2f ms | avg_drag2x=%.2f ms (dirty=%.0f px^2)\n",
            w * 2u, h * 2u, ms_build, clen, slen, ms_idle, changed_idle, ms_full2x, drag_ms / 10.0, dirty_area);
    return 0;
#else
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!px) return 1;
    uint64_t t0 = mach_absolute_time();
    int32_t d0 = blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
    double ms_full = mach_ms_since(t0);
    uint64_t t1 = mach_absolute_time();
    int32_t d1 = blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
    double ms_idle = mach_ms_since(t1);
    free(px);
    fprintf(stderr, "[BENCH CPU] %ux%u | full=%.2f ms (%d tiles) | idle=%.2f ms (%d tiles)\n",
            w, h, ms_full, d0, ms_idle, d1);
    return 0;
#endif
}

static int write_png_snapshot(
    const char      *path,
    uint64_t         shared_handle,
    uint32_t         w,
    uint32_t         h,
    float            scale,
    const CliAction *actions,
    int              action_count
) {
#ifdef BLOOD_UI_CANVAS
    BloodMacCanvasCtx *r = blood_mac_canvas_create();
    BloodDrawCmdV1 *cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
    BloodPathSegV1 *segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
    uint8_t *text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
    uint32_t clen = 0, slen = 0, tlen = 0, cur = 0;

    /* Initial build populates hit-test rects before any sequential --click / --key actions! */
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        shared_handle, cmds, CANVAS_MAX_CMDS, &clen, segs, CANVAS_MAX_SEGS, &slen, text, CANVAS_MAX_TEXT, &tlen, &cur
    );
    for (int i = 0; i < action_count && rc >= 0; ++i) {
        replay_cli_action(shared_handle, &actions[i]);
        uint32_t tc = 0, ts = 0, tt = 0;
        rc = blood_dsp_v1_gui_build_canvas(
            shared_handle, cmds, CANVAS_MAX_CMDS, &tc, segs, CANVAS_MAX_SEGS, &ts, text, CANVAS_MAX_TEXT, &tt, &cur
        );
        if (rc > 0) {
            clen = tc;
            slen = ts;
            tlen = tt;
        }
    }

    int out = 1;
    if (rc >= 0 && clen > 0u) {
        out = blood_mac_canvas_write_png(r, path, w, h, scale, cmds, clen, segs, slen, text, tlen);
    }
    blood_mac_canvas_destroy(r);
    free(cmds); free(segs); free(text);
    return out;
#else
    (void)scale;
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!px) return 1;
    if (blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f) < 0) {
        free(px);
        return 1;
    }
    for (int i = 0; i < action_count; ++i) {
        replay_cli_action(shared_handle, &actions[i]);
        if (blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f) < 0) {
            free(px);
            return 1;
        }
    }
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGDataProviderRef prov = CGDataProviderCreateWithData(NULL, px, (size_t)w * (size_t)h * 4u, NULL);
    CGBitmapInfo bmi = (CGBitmapInfo)(kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGImageRef img = CGImageCreate(w, h, 8, 32, (size_t)w * 4u, cs, bmi, prov, NULL, false, kCGRenderingIntentDefault);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:img];
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    BOOL ok = [png writeToFile:[NSString stringWithUTF8String:path] atomically:YES];
    CGImageRelease(img);
    CGDataProviderRelease(prov);
    CGColorSpaceRelease(cs);
    free(px);
    if (!ok) return 1;
    fprintf(stderr, "[OK] Wrote standalone GUI snapshot -> %s (%ux%u)\n", path, w, h);
    return 0;
#endif
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        BLOOD_RT_THREAD_ENTER();
        if (blood_dsp_v1_module_init() != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
            return 1;
        }
        BloodInstanceHandlesV1 handles = { 0, 0 };
        if (blood_dsp_v1_create(BLOOD_STANDALONE_PLUGIN_INDEX, &handles) != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_create(%u) failed\n", (unsigned)BLOOD_STANDALONE_PLUGIN_INDEX);
            return 1;
        }
        BloodChannelPairConfigV1 layout = { BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_AUDIO_OUT };
        blood_dsp_v1_activate(&handles, 48000.0, 1u, 2048u, &layout);

        uint32_t w = 1200u, h = 744u;
        blood_dsp_v1_gui_size(handles.shared_handle, &w, &h);

        float snap_scale = 2.0f;
        const char *snap_path = NULL;
        bool do_bench = false;
        CliAction actions[CLI_MAX_ACTIONS];
        int action_count = 0;

        for (int i = 1; i < argc; ++i) {
            if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
                snap_scale = strtof(argv[++i], NULL);
            } else if (strcmp(argv[i], "--click") == 0 && i + 2 < argc) {
                float cx = strtof(argv[++i], NULL);
                float cy = strtof(argv[++i], NULL);
                if (action_count < CLI_MAX_ACTIONS) {
                    actions[action_count].kind = CLI_ACT_CLICK;
                    actions[action_count].x = cx;
                    actions[action_count].y = cy;
                    actions[action_count].key_name = NULL;
                    action_count++;
                }
            } else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
                const char *kn = argv[++i];
                if (action_count < CLI_MAX_ACTIONS) {
                    actions[action_count].kind = CLI_ACT_KEY;
                    actions[action_count].x = 0.0f;
                    actions[action_count].y = 0.0f;
                    actions[action_count].key_name = kn;
                    action_count++;
                }
            } else if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
                snap_path = argv[++i];
            } else if (strcmp(argv[i], "--bench") == 0) {
                do_bench = true;
            }
        }

        if (do_bench) {
            for (int i = 0; i < action_count; ++i) {
                replay_cli_action(handles.shared_handle, &actions[i]);
            }
            int rc = run_gui_bench(handles.shared_handle, w, h);
            blood_dsp_v1_deactivate(&handles);
            blood_dsp_v1_destroy(&handles);
            blood_dsp_v1_module_deinit();
            return rc;
        }
        if (snap_path) {
            int rc = write_png_snapshot(snap_path, handles.shared_handle, w, h, snap_scale, actions, action_count);
            blood_dsp_v1_deactivate(&handles);
            blood_dsp_v1_destroy(&handles);
            blood_dsp_v1_module_deinit();
            return rc;
        }

        for (int i = 0; i < action_count; ++i) {
            replay_cli_action(handles.shared_handle, &actions[i]);
        }

        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        BloodAppDelegate *del = [[BloodAppDelegate alloc] initWithHandles:handles w:w h:h];
        [NSApp setDelegate:del];
        [NSApp run];
    }
    return 0;
}
