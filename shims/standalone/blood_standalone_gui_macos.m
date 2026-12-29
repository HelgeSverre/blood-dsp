/*
 * Blood DSP — Plugin-Agnostic macOS Cocoa Standalone Host (Tier-1 CPU GUI + Live Audio/MIDI)
 *
 * Links against ANY Blood DSP plugin `staticlib` exporting `blood_dsp_v1_*` +
 * `blood_dsp_v1_gui_{size,render_bgra,pointer,pop_midi}`.
 *
 * Performance architecture:
 *   - Coalesced 60 Hz redraw timer (`NSRunLoopCommonModes`) — pointer drags NEVER
 *     block the main thread with synchronous full-frame renders.
 *   - Incremental dirty-tile transfer: `blood_dsp_v1_gui_render_bgra` returns
 *     `0` when 0 tiles changed (host skips CoreGraphics blit completely!) or `> 0`
 *     after updating only dirty 32x32 tiles in the persistent BGRA framebuffer.
 *
 * Audio & MIDI (`-DBLOOD_STANDALONE_AUDIO`):
 *   - Real-time CoreAudio stereo output via `miniaudio` (48 kHz / 256 frames)
 *     joined to `kAudioDevicePropertyIOThreadOSWorkgroup` + `BloodFtzGuard`.
 *   - Wait-free RT MIDI ring fed by:
 *       1. Clickable Blood GUI Piano Keybed (`blood_dsp_v1_gui_pop_midi`)
 *       2. macOS QWERTY musical keyboard (`A-K` / `W-P`, `Z`/`X` octave, `Space` panic)
 *       3. All connected CoreMIDI hardware/virtual controllers (`MIDIInputPortCreateWithProtocol`)
 *
 * Pass `--snapshot <path.png>` to render a headless PNG and exit cleanly.
 * Pass `--bench` to measure full-frame and incremental drag-frame CPU render latency.
 */

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "blood_dsp_v1.h"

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
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef BLOOD_STANDALONE_TITLE
#define BLOOD_STANDALONE_TITLE "Blood DSP Standalone"
#endif

#ifndef BLOOD_STANDALONE_IS_SYNTH
#define BLOOD_STANDALONE_IS_SYNTH 1
#endif

extern int32_t blood_dsp_v1_gui_size(uint64_t shared_handle, uint32_t *out_w, uint32_t *out_h);
extern int32_t blood_dsp_v1_gui_render_bgra(
    uint64_t shared_handle,
    uint32_t *dst_bgra,
    uint32_t phys_w,
    uint32_t phys_h,
    float scale
);
extern int32_t blood_dsp_v1_gui_pointer(
    uint64_t shared_handle,
    uint32_t kind,
    float x,
    float y,
    float delta,
    uint32_t modifiers
);
extern int32_t blood_dsp_v1_gui_pop_midi(
    uint64_t shared_handle,
    uint8_t *out_status,
    uint8_t *out_d1,
    uint8_t *out_d2
);

enum {
    BLOOD_PTR_DOWN   = 0u,
    BLOOD_PTR_DRAG   = 1u,
    BLOOD_PTR_UP     = 2u,
    BLOOD_PTR_MOVE   = 3u,
    BLOOD_PTR_SCROLL = 4u,
};

/* ========================================================================= */
/* Live CoreAudio + CoreMIDI Wait-Free Ring (compiled when audio enabled)    */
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

    /* MPSC -> RT wait-free MIDI ring (producers lock `prod_lock`; RT consumer is wait-free) */
    os_unfair_lock         prod_lock;
    atomic_uint            ring_head;
    atomic_uint            ring_tail;
    MidiMsg3               ring[MIDI_RING_CAP];

    float                  out_l[AUDIO_MAX_CHUNK];
    float                  out_r[AUDIO_MAX_CHUNK];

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

        BloodOutF32ChanV1 out_chs[2] = { { eng->out_l }, { eng->out_r } };
        BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = -1;
        bp.frames_count = chunk;
        bp.audio_input_count = 0u;
        bp.audio_output_count = 1u;
        bp.audio_outputs = &out_bus;
        if (done == 0u && ev_cnt > 0u) {
            bp.in_events = in_evs;
            bp.in_event_count = ev_cnt;
        }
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

        for (ma_uint32 i = 0u; i < chunk; ++i) {
            out[(done + i) * 2u + 0u] = eng->out_l[i];
            out[(done + i) * 2u + 1u] = eng->out_r[i];
        }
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

    /* Connect all CoreMIDI 1.0 input sources automatically */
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
                        if (mt == 0x2u) { /* MIDI 1.0 Channel Voice */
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
/* Zero-Lag 60 fps Cocoa View (Dirty-Tile Incremental + QWERTY Piano)        */
/* ========================================================================= */

@interface BloodGuiView : NSView {
    uint64_t       _sharedHandle;
    uint32_t       _logicalW;
    uint32_t       _logicalH;
    uint32_t       _physW;
    uint32_t       _physH;
    float          _scale;
    uint32_t      *_pixels;
    size_t         _pixelsCap;
    CGColorSpaceRef _colorSpace;
    BOOL           _hasRenderedOnce;
#ifdef BLOOD_STANDALONE_AUDIO
    StandaloneAudioEngine *_audio;
    int            _octaveBase;
    uint8_t        _heldNoteForKey[256];
#endif
}
- (instancetype)initWithFrame:(NSRect)frame
                 sharedHandle:(uint64_t)sharedHandle
                     logicalW:(uint32_t)w
                     logicalH:(uint32_t)h
#ifdef BLOOD_STANDALONE_AUDIO
                  audioEngine:(StandaloneAudioEngine *)audio
#endif
;
- (void)tickFrame;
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
{
    self = [super initWithFrame:frame];
    if (self) {
        _sharedHandle = sharedHandle;
        _logicalW = w;
        _logicalH = h;
        _scale = 1.0f;
        _pixels = NULL;
        _pixelsCap = 0;
        _colorSpace = CGColorSpaceCreateDeviceRGB();
        _hasRenderedOnce = NO;
#ifdef BLOOD_STANDALONE_AUDIO
        _audio = audio;
        _octaveBase = 60; /* C4 */
        memset(_heldNoteForKey, 0xFF, sizeof(_heldNoteForKey));
#endif
    }
    return self;
}

- (void)dealloc {
    if (_pixels) free(_pixels);
    if (_colorSpace) CGColorSpaceRelease(_colorSpace);
}

- (BOOL)isFlipped { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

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

- (void)drainGuiMidi {
#ifdef BLOOD_STANDALONE_AUDIO
    if (!_audio) return;
    uint8_t st = 0, d1 = 0, d2 = 0;
    while (blood_dsp_v1_gui_pop_midi(_sharedHandle, &st, &d1, &d2) > 0) {
        midi_ring_push(_audio, st, d1, d2);
    }
#endif
}

- (void)tickFrame {
    /* Render at 1.0x logical pixels for rock-solid <1 ms Tier-1 CPU interactivity */
    [self ensureBufferForScale:1.0f];
    if (!_pixels || _physW == 0 || _physH == 0) return;
    int32_t dirty = blood_dsp_v1_gui_render_bgra(_sharedHandle, _pixels, _physW, _physH, _scale);
    if (dirty > 0 || !_hasRenderedOnce) {
        _hasRenderedOnce = YES;
        [self setNeedsDisplay:YES];
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_hasRenderedOnce || !_pixels || _physW == 0 || _physH == 0) {
        [self tickFrame];
        if (!_pixels) return;
    }
    CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
    if (!ctx) return;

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

/* Pointer events update state & push MIDI immediately; 60 Hz timer coalesces rendering! */
- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DOWN, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DRAG, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
}

- (void)mouseUp:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_UP, (float)p.x, (float)p.y, 0.0f, [self modsFromEvent:event]);
    [self drainGuiMidi];
}

- (void)scrollWheel:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    float dy = (float)event.scrollingDeltaY;
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_SCROLL, (float)p.x, (float)p.y, dy, [self modsFromEvent:event]);
    [self drainGuiMidi];
}

#ifdef BLOOD_STANDALONE_AUDIO

/* macOS hardware keyCode -> semitone offset from `_octaveBase` (Ableton/DAW layout) */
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

- (void)releaseAllQwertyNotes {
    if (!_audio) return;
    for (int k = 0; k < 256; ++k) {
        if (_heldNoteForKey[k] < 128u) {
            midi_ring_push(_audio, 0x80u, _heldNoteForKey[k], 0u);
            _heldNoteForKey[k] = 0xFFu;
        }
    }
}

- (void)keyDown:(NSEvent *)event {
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        [super keyDown:event];
        return;
    }
    if (event.isARepeat) return;
    unsigned short kc = event.keyCode;
    if (kc == 6) { /* Z: octave down */
        [self releaseAllQwertyNotes];
        if (_octaveBase >= 36) _octaveBase -= 12;
        return;
    }
    if (kc == 7) { /* X: octave up */
        [self releaseAllQwertyNotes];
        if (_octaveBase <= 72) _octaveBase += 12;
        return;
    }
    if (kc == 49) { /* Space: panic / all notes off */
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
}

- (void)keyUp:(NSEvent *)event {
    unsigned short kc = event.keyCode;
    if (kc < 256u && _heldNoteForKey[kc] < 128u && _audio) {
        midi_ring_push(_audio, 0x80u, _heldNoteForKey[kc], 0u);
        _heldNoteForKey[kc] = 0xFFu;
    }
}

#else
- (void)releaseAllQwertyNotes {}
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
    ];
    _window.contentView = _view;
    [_window makeFirstResponder:_view];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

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

static double mach_ms_since(uint64_t t0) {
    static mach_timebase_info_data_t tb = { 0, 0 };
    if (tb.denom == 0) mach_timebase_info(&tb);
    uint64_t dt = mach_absolute_time() - t0;
    return (double)dt * (double)tb.numer / (double)tb.denom / 1e6;
}

static int run_gui_bench(uint64_t shared_handle, uint32_t w, uint32_t h) {
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!px) return 1;
    uint64_t t0 = mach_absolute_time();
    int32_t d0 = blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
    double ms_full = mach_ms_since(t0);

    uint64_t t1 = mach_absolute_time();
    int32_t d1 = blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
    double ms_idle = mach_ms_since(t1);

    /* Simulate a knob press + 10 drag frames near the top-left knob area */
    blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, 60.0f, 180.0f, 0.0f, 0u);
    double drag_sum = 0.0;
    int32_t drag_tiles = 0;
    for (int i = 0; i < 10; ++i) {
        blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DRAG, 60.0f, 180.0f - (float)(i * 4), 0.0f, 0u);
        uint64_t td = mach_absolute_time();
        drag_tiles = blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
        drag_sum += mach_ms_since(td);
    }
    blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP, 60.0f, 140.0f, 0.0f, 0u);
    free(px);
    fprintf(stderr,
            "[BENCH] %ux%u | full=%.2f ms (%d tiles) | idle=%.2f ms (%d tiles) | avg_drag=%.2f ms (%d tiles)\n",
            w, h, ms_full, d0, ms_idle, d1, drag_sum / 10.0, drag_tiles);
    return 0;
}

static int write_png_snapshot(const char *path, uint64_t shared_handle, uint32_t w, uint32_t h) {
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!px) return 1;
    if (blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f) < 0) {
        free(px);
        return 1;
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
}

int main(int argc, const char **argv) {
    @autoreleasepool {
        BLOOD_RT_THREAD_ENTER();
        if (blood_dsp_v1_module_init() != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
            return 1;
        }
        BloodInstanceHandlesV1 handles = { 0, 0 };
        if (blood_dsp_v1_create(0u, &handles) != BLOOD_OK) {
            fprintf(stderr, "ERROR: blood_dsp_v1_create(0) failed\n");
            return 1;
        }
        BloodChannelPairConfigV1 layout = { 0u, 2u };
        blood_dsp_v1_activate(&handles, 48000.0, 1u, 2048u, &layout);

        uint32_t w = 1200u, h = 744u;
        blood_dsp_v1_gui_size(handles.shared_handle, &w, &h);

        for (int i = 1; i < argc; ++i) {
            if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
                int rc = write_png_snapshot(argv[i + 1], handles.shared_handle, w, h);
                blood_dsp_v1_deactivate(&handles);
                blood_dsp_v1_destroy(&handles);
                blood_dsp_v1_module_deinit();
                return rc;
            }
            if (strcmp(argv[i], "--bench") == 0) {
                int rc = run_gui_bench(handles.shared_handle, w, h);
                blood_dsp_v1_deactivate(&handles);
                blood_dsp_v1_destroy(&handles);
                blood_dsp_v1_module_deinit();
                return rc;
            }
        }

        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        BloodAppDelegate *del = [[BloodAppDelegate alloc] initWithHandles:handles w:w h:h];
        [NSApp setDelegate:del];
        [NSApp run];
    }
    return 0;
}
