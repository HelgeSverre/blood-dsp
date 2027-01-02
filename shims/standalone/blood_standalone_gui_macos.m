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
 *   --click <x> <y> | <x,y>    Simulate a left-click in sequence (unlimited actions)
 *   --double <x> <y> | <x,y>   Simulate a double-click
 *   --drag <x0,y0,x1,y1>       Simulate pointer down -> 8 drag steps -> pointer up (or 4 space args)
 *   --scroll <x,y,dy>          Simulate scroll wheel delta at (x, y) (or 3 space args)
 *   --hover <x,y>              Simulate pointer move/hover at (x, y) (or 2 space args)
 *   --leave                    Simulate pointer leave (PTR_LEAVE = 7) at (-1, -1)
 *   --key <name>               Simulate a key press in sequence (enter/escape/backspace/up/down/left/right/tab/space/chars)
 *   --type <text>              Type literal ASCII/UTF-8 text as sequential GUI key events
 *   --note <midi,vel>          Queue MIDI note event (vel > 0: Note On, vel == 0: Note Off; or 2 space args)
 *   --midi "<hex bytes>"       Queue one raw MIDI message: "B0 4A 5B", "F8", or SysEx "F0 41 10 42 12 F7"
 *   --file <path>              Hand a file to the editor exactly as a drop or the open dialog would
 *                              (plugins with "file_types"; BLOOD_FILE_LOG=1 prints the result)
 *   --audio <ms>               Pump offline 48 kHz audio (128-sample blocks) with queued MIDI / FX test signal
 *   --bench                    Measure UI build & Retina render frame latency, at rest, dragging and with audio running
 */

#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#include "blood_dsp_v1.h"

#if defined(__has_include)
#if __has_include("blood_plugin_icon.h")
#include "blood_plugin_icon.h"
#define BLOOD_STANDALONE_HAS_EMBEDDED_ICON 1
#endif
#endif

#import "blood_ui_file_macos.h"
#import "blood_ui_input_macos.h"
#import "blood_ui_export_macos.h"

#ifdef BLOOD_UI_CANVAS
#import "blood_ui_macos.h"
#ifdef BLOOD_UI_METAL
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/QuartzCore.h>
#import "blood_ui_metal.h"
#endif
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
#include "blood_standalone_audio.h"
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
#ifndef BLOOD_STANDALONE_MAIN_IN_CH
#define BLOOD_STANDALONE_MAIN_IN_CH ((BLOOD_STANDALONE_AUDIO_IN >= 2u) ? 2u : BLOOD_STANDALONE_AUDIO_IN)
#endif
#ifndef BLOOD_STANDALONE_MAIN_OUT_CH
#define BLOOD_STANDALONE_MAIN_OUT_CH ((BLOOD_STANDALONE_AUDIO_OUT >= 2u) ? 2u : BLOOD_STANDALONE_AUDIO_OUT)
#endif

#define CANVAS_MAX_CMDS 16384u
#define CANVAS_MAX_SEGS 65536u
#define CANVAS_MAX_TEXT 65536u

#if defined(BLOOD_UI_CANVAS) && defined(BLOOD_UI_METAL)
static bool standalone_metal_env_disabled(void) {
    const char *env = getenv("BLOOD_UI_BACKEND");
    if (!env || env[0] == '\0') return false;
    return (strcasecmp(env, "cg") == 0 || strcasecmp(env, "coregraphics") == 0);
}
#endif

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
    BloodInstanceHandlesV1     handles;
    BloodStandaloneAudioConfig cfg;
    BloodStandaloneAudioStats  stats;
    double                     sample_rate;
    atomic_int                 fault_latched;
    atomic_bool                monitor_armed;
    atomic_bool                demo_tone_on;
    atomic_bool                device_stopped_flag;
    bool                       plugin_activated;

    os_unfair_lock             prod_lock;
    atomic_uint                ring_head;
    atomic_uint                ring_tail;
    MidiMsg3                   ring[MIDI_RING_CAP];

    float                      in_l[AUDIO_MAX_CHUNK];
    float                      in_r[AUDIO_MAX_CHUNK];
    float                      sc_l[AUDIO_MAX_CHUNK];
    float                      sc_r[AUDIO_MAX_CHUNK];
    float                      out_l[AUDIO_MAX_CHUNK];
    float                      out_r[AUDIO_MAX_CHUNK];
    double                     song_beats;
    double                     preview_phase;
    float                      preview_env;
    double                     preview_freq;
    uint32_t                   preview_step;
    uint32_t                   preview_cnt;

    ma_context                 ma_ctx;
    bool                       ma_ctx_ok;
    ma_device                  device;
    bool                       audio_started;
    void                      *workgroup;
    bool                       wg_joined;
    os_workgroup_join_token_s  wg_token;

    MIDIClientRef              midi_client;
    MIDIPortRef                midi_in_port;
    bool                       midi_ready;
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

static void standalone_audio_notify_cb(const ma_device_notification *n) {
    if (!n || !n->pDevice) return;
    StandaloneAudioEngine *eng = (StandaloneAudioEngine *)n->pDevice->pUserData;
    if (!eng) return;
    if (n->type == ma_device_notification_type_stopped
        || n->type == ma_device_notification_type_rerouted
        || n->type == ma_device_notification_type_interruption_began) {
        atomic_store_explicit(&eng->device_stopped_flag, true, memory_order_release);
        if (atomic_exchange_explicit(&eng->monitor_armed, false, memory_order_acq_rel)) {
            fprintf(stderr, "[WARN] CoreAudio device stopped/unplugged -> live monitoring disarmed for safety\n");
        }
    }
}

static void standalone_audio_cb(ma_device *dev, void *pOutput, const void *pInput, ma_uint32 frameCount) {
    StandaloneAudioEngine *eng = (StandaloneAudioEngine *)dev->pUserData;
    float *out = (float *)pOutput;
    const float *in = (const float *)pInput;
    if (!eng || !out) return;
    const uint32_t dev_out_ch = (dev->playback.channels > 0u) ? (uint32_t)dev->playback.channels : 2u;
    const uint32_t dev_in_ch = (uint32_t)dev->capture.channels;
    blood_sa_record_callback_frames(&eng->stats, (uint32_t)frameCount);

    if (eng->workgroup && !eng->wg_joined) {
        if (os_workgroup_join((__bridge os_workgroup_t)eng->workgroup, &eng->wg_token) == 0) {
            eng->wg_joined = true;
        }
    }

    if (atomic_load_explicit(&eng->fault_latched, memory_order_acquire) != 0) {
        memset(out, 0, (size_t)frameCount * (size_t)dev_out_ch * sizeof(float));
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

    const uint32_t main_in = eng->cfg.main_in_ch;
    const uint32_t main_out = eng->cfg.main_out_ch;
    const bool has_sc = (eng->cfg.total_in_ch > main_in);
    const uint32_t in_bus_cnt = (main_in == 0u) ? 0u : (has_sc ? 2u : 1u);
    const uint32_t out_bus_cnt = (main_out > 0u) ? 1u : 0u;
    const uint32_t out_bus_ch = (main_out == 1u) ? 1u : ((main_out >= 2u) ? 2u : 0u);
    const bool cap_armed = eng->stats.duplex_active && atomic_load_explicit(&eng->monitor_armed, memory_order_acquire);
    const bool want_demo = atomic_load_explicit(&eng->demo_tone_on, memory_order_acquire) && !eng->stats.duplex_active;

    BloodFtzGuard ftz = blood_ftz_enter();
    ma_uint32 done = 0u;
    while (done < frameCount) {
        ma_uint32 chunk = frameCount - done;
        if (chunk > AUDIO_MAX_CHUNK) chunk = AUDIO_MAX_CHUNK;

        uint32_t main_bus_ch = 0u;
        if (main_in > 0u && want_demo) {
            /* Explicit synthetic demo pluck when user opted into --demo-tone or Audio -> Demo Test Tone */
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
                eng->in_r[i] = (main_in >= 2u) ? (s * 0.92f) : 0.0f;
                eng->preview_env *= 0.99972f;
            }
            main_bus_ch = (main_in == 1u) ? 1u : 2u;
        } else {
            const float *in_chunk = (in && dev_in_ch > 0u) ? (in + (size_t)done * (size_t)dev_in_ch) : NULL;
            main_bus_ch = blood_sa_deinterleave_capture(
                in_chunk, (uint32_t)chunk, dev_in_ch, eng->cfg.in_channel_0, main_in,
                cap_armed, eng->in_l, eng->in_r
            );
        }
        if (has_sc) {
            memset(eng->sc_l, 0, (size_t)chunk * sizeof(float));
            memset(eng->sc_r, 0, (size_t)chunk * sizeof(float));
        }
        memset(eng->out_l, 0, (size_t)chunk * sizeof(float));
        memset(eng->out_r, 0, (size_t)chunk * sizeof(float));

        BloodInF32ChanV1 in_chs0[2] = { { eng->in_l }, { eng->in_r } };
        BloodInF32ChanV1 in_chs1[2] = { { eng->sc_l }, { eng->sc_r } };
        BloodAudioBusPtrsV1 in_buses[2] = {
            { (main_bus_ch > 0u) ? in_chs0 : NULL, NULL, NULL, NULL, main_bus_ch, 32u, 0u, 0u, 0u },
            { in_chs1, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
        };
        BloodOutF32ChanV1 out_chs[2] = { { eng->out_l }, { eng->out_r } };
        BloodAudioBusPtrsV1 out_bus = { NULL, (out_bus_ch > 0u) ? out_chs : NULL, NULL, NULL, out_bus_ch, 32u, 0u, 0u, 0u };
        BloodEventV1 out_evs[64];
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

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
            memset(out + (size_t)done * (size_t)dev_out_ch, 0, (size_t)(frameCount - done) * (size_t)dev_out_ch * sizeof(float));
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

        const float *r_src = (out_bus_ch == 1u) ? eng->out_l : eng->out_r;
        blood_sa_interleave_playback(eng->out_l, r_src, (uint32_t)chunk, dev_out_ch, eng->cfg.out_pair_0,
                                     out + (size_t)done * (size_t)dev_out_ch);
        eng->song_beats += ((double)chunk / eng->sample_rate) * (120.0 / 60.0);
        done += chunk;
    }
    blood_ftz_leave(ftz);
}

static bool audio_engine_open_device(StandaloneAudioEngine *eng) {
    if (!eng) return false;
    if (eng->audio_started) {
        ma_device_uninit(&eng->device);
        eng->audio_started = false;
        eng->wg_joined = false;
    }
    blood_sa_stats_reset(&eng->stats);
    atomic_store_explicit(&eng->device_stopped_flag, false, memory_order_release);

    if (eng->cfg.live_input && eng->cfg.main_in_ch == 0u) {
        fprintf(stderr, "[WARN] --live-input ignored: zero-input instrument/MIDI app stays playback-only\n");
        eng->cfg.live_input = false;
        eng->cfg.monitor_armed = false;
    }
    atomic_store_explicit(&eng->monitor_armed, eng->cfg.monitor_armed, memory_order_release);
    atomic_store_explicit(&eng->demo_tone_on, eng->cfg.demo_tone, memory_order_release);

    if (!eng->ma_ctx_ok) {
        eng->ma_ctx_ok = (ma_context_init(NULL, 0u, NULL, &eng->ma_ctx) == MA_SUCCESS);
    }

    ma_device_id in_id, out_id;
    bool has_in_id = false, has_out_id = false;
    uint32_t max_in_ch = 2u, max_out_ch = 2u;
    bool want_duplex = (eng->cfg.main_in_ch > 0u && eng->cfg.live_input);

    if (eng->ma_ctx_ok) {
        (void)blood_sa_resolve_device_ma(&eng->ma_ctx, false, eng->cfg.out_device_query, &out_id, &has_out_id,
                                         eng->stats.out_device_name, sizeof(eng->stats.out_device_name), &max_out_ch);
        if (want_duplex) {
            if (!blood_sa_resolve_device_ma(&eng->ma_ctx, true, eng->cfg.in_device_query, &in_id, &has_in_id,
                                            eng->stats.in_device_name, sizeof(eng->stats.in_device_name), &max_in_ch)) {
                fprintf(stderr, "[WARN] Capture device unavailable; keeping playback-only with silence (no test tone fallback)\n");
                want_duplex = false;
                eng->stats.capture_denied = true;
                eng->cfg.monitor_armed = false;
                atomic_store_explicit(&eng->monitor_armed, false, memory_order_release);
            }
        }
    }

    ma_device_config cfg = ma_device_config_init(want_duplex ? ma_device_type_duplex : ma_device_type_playback);
    cfg.playback.format    = ma_format_f32;
    uint32_t want_out_ch = (eng->cfg.out_pair_0 + 2u > 2u) ? (eng->cfg.out_pair_0 + 2u) : 2u;
    if (max_out_ch > 0u && want_out_ch > max_out_ch) want_out_ch = max_out_ch;
    cfg.playback.channels  = want_out_ch;
    if (has_out_id) cfg.playback.pDeviceID = &out_id;
    if (want_duplex) {
        cfg.capture.format = ma_format_f32;
        uint32_t want_in_ch = eng->cfg.in_channel_0 + 1u;
        if (eng->cfg.main_in_ch > want_in_ch) want_in_ch = eng->cfg.main_in_ch;
        if (max_in_ch > 0u && want_in_ch > max_in_ch) want_in_ch = max_in_ch;
        cfg.capture.channels = (want_in_ch > 0u) ? want_in_ch : 1u;
        if (has_in_id) cfg.capture.pDeviceID = &in_id;
    }
    cfg.sampleRate           = eng->cfg.req_sample_rate;
    cfg.periodSizeInFrames   = eng->cfg.req_period_frames;
    cfg.dataCallback         = standalone_audio_cb;
    cfg.notificationCallback = standalone_audio_notify_cb;
    cfg.pUserData            = eng;

    ma_result init_rc = ma_device_init(eng->ma_ctx_ok ? &eng->ma_ctx : NULL, &cfg, &eng->device);
    if (init_rc != MA_SUCCESS && want_duplex) {
        /* Permission denial or incompatible capture stream: never fall back to synthetic tone! */
        fprintf(stderr,
                "[WARN] CoreAudio duplex init failed (rc=%d) — check macOS Microphone permission "
                "(System Settings -> Privacy & Security -> Microphone) and device sample rate. "
                "Continuing playback-only with silence.\n", (int)init_rc);
        want_duplex = false;
        eng->stats.capture_denied = true;
        eng->cfg.monitor_armed = false;
        atomic_store_explicit(&eng->monitor_armed, false, memory_order_release);
        cfg = ma_device_config_init(ma_device_type_playback);
        cfg.playback.format    = ma_format_f32;
        cfg.playback.channels  = want_out_ch;
        if (has_out_id) cfg.playback.pDeviceID = &out_id;
        cfg.sampleRate           = eng->cfg.req_sample_rate;
        cfg.periodSizeInFrames   = eng->cfg.req_period_frames;
        cfg.dataCallback         = standalone_audio_cb;
        cfg.notificationCallback = standalone_audio_notify_cb;
        cfg.pUserData            = eng;
        init_rc = ma_device_init(eng->ma_ctx_ok ? &eng->ma_ctx : NULL, &cfg, &eng->device);
    }
    if (init_rc != MA_SUCCESS) {
        fprintf(stderr, "[WARN] CoreAudio init failed (rc=%d); continuing without live audio\n", (int)init_rc);
        return false;
    }

    eng->sample_rate = (eng->device.sampleRate > 0u) ? (double)eng->device.sampleRate : (double)eng->cfg.req_sample_rate;
    eng->stats.actual_sample_rate = eng->device.sampleRate;
    eng->stats.actual_playback_period = eng->device.playback.internalPeriodSizeInFrames;
    eng->stats.actual_capture_period = want_duplex ? eng->device.capture.internalPeriodSizeInFrames : 0u;
    eng->stats.actual_playback_ch = eng->device.playback.channels;
    eng->stats.actual_capture_ch = want_duplex ? eng->device.capture.channels : 0u;
    eng->stats.duplex_active = want_duplex;

    /* Reconfigure plugin off the callback thread with the actual negotiated sample rate & layout */
    if (eng->plugin_activated) {
        blood_dsp_v1_deactivate(&eng->handles);
        eng->plugin_activated = false;
    }
    BloodChannelPairConfigV1 layout = { eng->cfg.main_in_ch, eng->cfg.main_out_ch };
    if (blood_dsp_v1_activate(&eng->handles, eng->sample_rate, 1u, AUDIO_MAX_CHUNK, &layout) == BLOOD_OK) {
        eng->plugin_activated = true;
    }

    if (ma_device_start(&eng->device) != MA_SUCCESS) {
        fprintf(stderr, "[WARN] CoreAudio start failed; continuing without live audio\n");
        ma_device_uninit(&eng->device);
        return false;
    }
    eng->audio_started = true;
    blood_sa_log_negotiated_ma(&eng->cfg, &eng->stats);
    return true;
}

static bool audio_engine_start(StandaloneAudioEngine *eng, BloodInstanceHandlesV1 handles, const BloodStandaloneAudioConfig *cfg) {
    memset(eng, 0, sizeof(*eng));
    eng->handles = handles;
    eng->plugin_activated = true;
    if (cfg) {
        eng->cfg = *cfg;
    } else {
        blood_sa_config_init(&eng->cfg, BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_MAIN_OUT_CH);
    }
    eng->sample_rate = (double)eng->cfg.req_sample_rate;
    eng->prod_lock = OS_UNFAIR_LOCK_INIT;
    eng->workgroup = query_default_output_workgroup();

    bool ok = audio_engine_open_device(eng);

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
            fprintf(stderr, "[OK] CoreMIDI ready (%lu MIDI sources connected)\n",
                    (unsigned long)nsrc);
        }
    }
    return ok;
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
    if (eng->ma_ctx_ok) {
        ma_context_uninit(&eng->ma_ctx);
        eng->ma_ctx_ok = false;
    }
    uint32_t cb_cnt = BLOOD_SA_LOAD_RLX(eng->stats.callback_count);
    if (cb_cnt > 0u) {
        fprintf(stderr, "[OK] Observed CoreAudio callbacks=%u (frames min=%u max=%u last=%u)\n",
                (unsigned)cb_cnt,
                (unsigned)BLOOD_SA_LOAD_RLX(eng->stats.obs_min_frames),
                (unsigned)BLOOD_SA_LOAD_RLX(eng->stats.obs_max_frames),
                (unsigned)BLOOD_SA_LOAD_RLX(eng->stats.obs_last_frames));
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
#ifdef BLOOD_UI_METAL
    BloodUiMetal          *_metal;
    CAMetalLayer          *_metalLayer;
    BOOL                   _metalHasFrame;
    BOOL                   _metalPresentedOnce;
#endif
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
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
    int            _octaveBase;
    uint8_t        _heldNoteForKey[256];
#endif
#ifdef BLOOD_STANDALONE_AUDIO
    StandaloneAudioEngine *_audio;
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    BloodMidiHwMac *_hwMidi;
    uint64_t        _lastTickMach;
    BOOL            _inFileDialog;
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
    BOOL            _openPanelUp;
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
        _cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
        _segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
        _text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
        _cmdsLen = 0u;
        _segsLen = 0u;
        _textLen = 0u;
#ifdef BLOOD_UI_METAL
        _metal = NULL;
        _metalLayer = nil;
        _metalHasFrame = NO;
        _metalPresentedOnce = NO;
        if (!standalone_metal_env_disabled()) {
            _metal = blood_ui_metal_create(w, h, 2.0f);
        }
        if (_metal) {
            CGFloat sc = ([NSScreen mainScreen] && [NSScreen mainScreen].backingScaleFactor > 0.0)
                ? [NSScreen mainScreen].backingScaleFactor : 2.0;
            if (!isfinite(sc) || sc < 1.0) sc = 1.0;
            CAMetalLayer *ml = [CAMetalLayer layer];
            ml.pixelFormat = MTLPixelFormatBGRA8Unorm;
            ml.framebufferOnly = YES;
            ml.opaque = YES;
            ml.contentsScale = sc;
            ml.drawableSize = CGSizeMake(floor((CGFloat)w * sc + 0.5), floor((CGFloat)h * sc + 0.5));
            ml.frame = self.bounds;
            ml.needsDisplayOnBoundsChange = NO;
            ml.displaySyncEnabled = NO;
            /* AppKit layer-hosting order: setLayer: MUST precede setWantsLayer:YES! */
            [self setLayer:ml];
            [self setWantsLayer:YES];
            _metalLayer = ml;
            _canvasCtx = NULL;
            _surface = NULL;
        } else {
            _canvasCtx = blood_mac_canvas_create();
            _surface = blood_mac_surface_create(w, h, 2.0f);
        }
#else
        _canvasCtx = blood_mac_canvas_create();
        _surface = blood_mac_surface_create(w, h, 2.0f);
#endif
#else
        _scale = 1.0f;
        _pixels = NULL;
        _pixelsCap = 0;
        _colorSpace = CGColorSpaceCreateDeviceRGB();
#endif
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
        _octaveBase = 48; /* C3 */
        memset(_heldNoteForKey, 0xFF, sizeof(_heldNoteForKey));
#endif
#ifdef BLOOD_STANDALONE_AUDIO
        _audio = audio;
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
        _hwMidi = hwMidi;
        _lastTickMach = 0u;
        _inFileDialog = NO;
#endif
        NSTrackingAreaOptions opts = NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect;
        _trackingArea = [[NSTrackingArea alloc] initWithRect:self.bounds options:opts owner:self userInfo:nil];
        [self addTrackingArea:_trackingArea];
#ifdef BLOOD_PLUGIN_FILE_INPUT
        _openPanelUp = NO;
        blood_mac_file_register_drop(self);
#endif
    }
    return self;
}

#ifdef BLOOD_PLUGIN_FILE_INPUT
/* File input: a drop, or the open panel the editor asked for, both end in blood_ui_file_deliver_path. */
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return blood_mac_file_drag_operation(sender);
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    return blood_mac_file_drag_operation(sender);
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    BOOL ok = blood_mac_file_perform_drop(_sharedHandle, sender);
    [self renderFrame];
    return ok;
}

- (void)pollFileRequest {
    if (_openPanelUp) return;
    if (blood_ui_file_poll_request(_sharedHandle) != 1) return;
    _openPanelUp = YES;
    uint64_t shared = _sharedHandle;
    __weak BloodGuiView *weakSelf = self;
    blood_mac_file_open_panel(self.window, ^(const char *path) {
        if (path) blood_ui_file_deliver_path(shared, path, "dialog");
        BloodGuiView *me = weakSelf;
        if (me) me->_openPanelUp = NO;
    });
}
#endif

- (void)dealloc {
#ifdef BLOOD_UI_CANVAS
#ifdef BLOOD_UI_METAL
    if (_metalLayer) {
        [self setLayer:nil];
        _metalLayer = nil;
    }
    if (_metal) {
        blood_ui_metal_destroy(_metal);
        _metal = NULL;
    }
#endif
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

#if defined(BLOOD_UI_CANVAS) && defined(BLOOD_UI_METAL)
- (CGFloat)backingScaleSafe {
    CGFloat sc = 2.0;
    if (self.window && self.window.backingScaleFactor > 0.0) {
        sc = self.window.backingScaleFactor;
    } else if ([NSScreen mainScreen] && [NSScreen mainScreen].backingScaleFactor > 0.0) {
        sc = [NSScreen mainScreen].backingScaleFactor;
    }
    if (!isfinite(sc) || sc < 1.0) sc = 1.0;
    return sc;
}

- (void)presentMetalIfReady {
    if (!_metal || !_metalLayer || !_metalHasFrame || self.isHidden) return;
    NSRect b = self.bounds;
    if (!isfinite(b.size.width) || !isfinite(b.size.height) || b.size.width < 1.0 || b.size.height < 1.0) return;
    CGSize dsz = _metalLayer.drawableSize;
    if (!isfinite(dsz.width) || !isfinite(dsz.height) || dsz.width < 1.0 || dsz.height < 1.0) return;
    if (blood_ui_metal_present_layer(_metal, _metalLayer) == 0) {
        _metalPresentedOnce = YES;
    }
}

- (void)syncMetalLayerRepresent:(BOOL)represent force:(BOOL)force {
    if (!_metal || !_metalLayer) return;
    NSRect b = self.bounds;
    CGFloat w = (b.size.width > 0.0) ? b.size.width : 0.0;
    CGFloat h = (b.size.height > 0.0) ? b.size.height : 0.0;
    CGFloat sc = [self backingScaleSafe];
    BOOL hasValidSize = isfinite(w) && isfinite(h) && w >= 1.0 && h >= 1.0;
    CGSize dsz = hasValidSize
        ? CGSizeMake(floor(w * sc + 0.5), floor(h * sc + 0.5))
        : _metalLayer.drawableSize;

    BOOL frameChanged = !CGRectEqualToRect(_metalLayer.frame, b);
    BOOL scaleChanged = fabs((double)_metalLayer.contentsScale - (double)sc) > 1.0e-4;
    BOOL dszChanged = hasValidSize
        && (fabs((double)_metalLayer.drawableSize.width - (double)dsz.width) > 0.5
            || fabs((double)_metalLayer.drawableSize.height - (double)dsz.height) > 0.5);
    BOOL changed = frameChanged || scaleChanged || dszChanged;

    if (changed) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        _metalLayer.frame = b;
        _metalLayer.contentsScale = sc;
        if (dszChanged) {
            _metalLayer.drawableSize = dsz;
        }
        [CATransaction commit];
    }

    if (represent && hasValidSize && _metalHasFrame && (changed || force || !_metalPresentedOnce)) {
        [self presentMetalIfReady];
    }
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    if (_metal) {
        [self syncMetalLayerRepresent:YES force:NO];
    }
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    if (_metal && self.window != nil) {
        [self syncMetalLayerRepresent:YES force:YES];
    }
}

- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    if (_metal) {
        [self syncMetalLayerRepresent:YES force:YES];
    }
}
#endif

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
        uint32_t sel_port = 0u;
        if (blood_dsp_v1_hw_get_selected_port(_sharedHandle, &sel_port) > 0) {
            uint8_t st = 0u, d1 = 0u, d2 = 0u;
            while (blood_midi_hw_mac_pop_rx_midi(_hwMidi, sel_port, &st, &d1, &d2) > 0) {
                blood_dsp_v1_hw_push_rx_midi(_sharedHandle, st, d1, d2);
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
        if (_cmds && _cmdsLen > 0u) {
#ifdef BLOOD_UI_METAL
            if (_metal) {
                if (blood_ui_metal_render(_metal, _cmds, _cmdsLen, _segs, _segsLen, _text, _textLen) == 0) {
                    _metalHasFrame = YES;
                    [self syncMetalLayerRepresent:NO force:NO];
                    [self presentMetalIfReady];
                }
                return;
            }
#endif
            if (_surface && _canvasCtx) {
                float area = blood_mac_surface_update(_surface, _canvasCtx, _cmds, _cmdsLen, _segs, _segsLen, _text, _textLen);
                if (area > 0.0f) {
                    [self setNeedsDisplay:YES];
                }
            }
        }
    }
#ifdef BLOOD_UI_METAL
    else if (_metal && _metalHasFrame && !_metalPresentedOnce) {
        [self syncMetalLayerRepresent:YES force:YES];
    }
#endif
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

#ifdef BLOOD_PLUGIN_EXPORT
/* Editor export: clipboard text goes out at once, a file through a save sheet on this window. */
- (void)pollExport {
    BloodUiExport ex;
    if (blood_ui_export_poll(_sharedHandle, &ex) != 1) return;
    blood_mac_export_perform(&ex, self.window, nil);
}
#endif

- (void)tickFrame {
#ifdef BLOOD_STANDALONE_HW_MIDI
    [self tickHwMidi];
#endif
#ifdef BLOOD_PLUGIN_FILE_INPUT
    [self pollFileRequest];
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    [self pollExport];
#endif
    [self renderFrame];
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_hasRenderedOnce) [self tickFrame];
#if defined(BLOOD_UI_CANVAS) && defined(BLOOD_UI_METAL)
    if (_metal) {
        [self syncMetalLayerRepresent:YES force:YES];
        return;
    }
#endif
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

- (NSPoint)logicalPoint:(NSEvent *)ev {
    return [self convertPoint:ev.locationInWindow fromView:nil];
}

- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSPoint p = [self logicalPoint:event];
    /* Only clickCount == 2 is a double-click (for knob/fader reset); 3+ rapid taps are normal presses. */
    uint32_t kind = (event.clickCount == 2) ? BLOOD_PTR_DOUBLE_CLICK : BLOOD_PTR_DOWN;
    blood_dsp_v1_gui_pointer(_sharedHandle, kind, (float)p.x, (float)p.y, 0.0f, blood_ui_mods_from_event(event));
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)rightMouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_RIGHT_DOWN, (float)p.x, (float)p.y, 0.0f, blood_ui_mods_from_event(event));
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)mouseMoved:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_MOVE, (float)p.x, (float)p.y, 0.0f, blood_ui_mods_from_event(event));
}

- (void)mouseDragged:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_DRAG, (float)p.x, (float)p.y, 0.0f, blood_ui_mods_from_event(event));
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)mouseUp:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_UP, (float)p.x, (float)p.y, 0.0f, blood_ui_mods_from_event(event));
    [self drainGuiMidi];
    [self renderFrame];
}

- (void)scrollWheel:(NSEvent *)event {
    NSPoint p = [self logicalPoint:event];
    float dy = (float)event.scrollingDeltaY;
    blood_dsp_v1_gui_pointer(_sharedHandle, BLOOD_PTR_SCROLL, (float)p.x, (float)p.y, dy, blood_ui_mods_from_event(event));
    [self drainGuiMidi];
    [self renderFrame];
}

#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)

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

- (void)emitQwertyMidiStatus:(uint8_t)st d1:(uint8_t)d1 d2:(uint8_t)d2 {
#ifdef BLOOD_STANDALONE_AUDIO
    if (_audio) midi_ring_push(_audio, st, d1, d2);
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    if (_hwMidi) {
        uint32_t sel_port = 0u;
        if (blood_dsp_v1_hw_get_selected_port(_sharedHandle, &sel_port) > 0
            && blood_midi_hw_mac_port_is_valid_hw(_hwMidi, sel_port)) {
            blood_midi_hw_mac_send_midi(_hwMidi, sel_port, st, d1, d2);
        }
    }
#endif
}
#endif

- (void)releaseAllQwertyNotes {
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
    for (int k = 0; k < 256; ++k) {
        if (_heldNoteForKey[k] < 128u) {
            [self emitQwertyMidiStatus:0x80u d1:_heldNoteForKey[k] d2:0u];
            _heldNoteForKey[k] = 0xFFu;
        }
    }
#endif
}

#if defined(BLOOD_UI_KEY_INPUT) || defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
- (void)keyDown:(NSEvent *)event {
#ifdef BLOOD_UI_KEY_INPUT
    uint32_t kind = 0u;
    uint32_t cp = 0u;
    if (blood_ui_key_from_event(event, &kind, &cp)
        && blood_dsp_v1_gui_key(_sharedHandle, kind, cp, blood_ui_mods_from_event(event)) > 0) {
        [self drainGuiMidi];
        [self renderFrame];
        return;
    }
#endif
    if (event.modifierFlags & NSEventModifierFlagCommand) {
        [super keyDown:event];
        return;
    }
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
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
        for (uint8_t n = 0; n < 128u; ++n) [self emitQwertyMidiStatus:0x80u d1:n d2:0u];
        return;
    }
    int semi = semitone_for_keycode(kc);
    if (semi >= 0 && kc < 256u) {
        int note = _octaveBase + semi;
        if (note >= 0 && note < 128 && _heldNoteForKey[kc] == 0xFFu) {
            _heldNoteForKey[kc] = (uint8_t)note;
            [self emitQwertyMidiStatus:0x90u d1:(uint8_t)note d2:110u];
        }
    }
#endif
}
#endif

#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
- (void)keyUp:(NSEvent *)event {
    unsigned short kc = event.keyCode;
    if (kc < 256u && _heldNoteForKey[kc] < 128u) {
        [self emitQwertyMidiStatus:0x80u d1:_heldNoteForKey[kc] d2:0u];
        _heldNoteForKey[kc] = 0xFFu;
    }
}
#endif

@end

@interface BloodAppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate, NSMenuDelegate> {
    NSWindow     *_window;
    BloodGuiView *_view;
    NSTimer      *_timer;
    BloodInstanceHandlesV1 _handles;
    uint32_t _w;
    uint32_t _h;
#ifdef BLOOD_STANDALONE_AUDIO
    StandaloneAudioEngine *_audio;
    BloodStandaloneAudioConfig _audioCfg;
    NSMenu *_audioMenu;
#endif
#ifdef BLOOD_STANDALONE_HW_MIDI
    BloodMidiHwMac *_hwMidi;
#endif
}
#ifdef BLOOD_STANDALONE_AUDIO
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h audioCfg:(const BloodStandaloneAudioConfig *)cfg;
#else
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h;
#endif
@end

@implementation BloodAppDelegate

#ifdef BLOOD_STANDALONE_AUDIO
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h audioCfg:(const BloodStandaloneAudioConfig *)cfg {
    self = [super init];
    if (self) {
        _handles = handles;
        _w = w;
        _h = h;
        _audio = (StandaloneAudioEngine *)calloc(1, sizeof(StandaloneAudioEngine));
        if (cfg) {
            _audioCfg = *cfg;
        } else {
            blood_sa_config_init(&_audioCfg, BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_MAIN_OUT_CH);
        }
    }
    return self;
}
#else
- (instancetype)initWithHandles:(BloodInstanceHandlesV1)handles w:(uint32_t)w h:(uint32_t)h {
    self = [super init];
    if (self) {
        _handles = handles;
        _w = w;
        _h = h;
#ifdef BLOOD_STANDALONE_HW_MIDI
        _hwMidi = NULL;
#endif
    }
    return self;
}
#endif

#ifdef BLOOD_STANDALONE_AUDIO
- (void)rebuildAudioMenu {
    if (!_audioMenu || !_audio) return;
    [_audioMenu removeAllItems];

    uint32_t obs_min = BLOOD_SA_LOAD_RLX(_audio->stats.obs_min_frames);
    uint32_t obs_max = BLOOD_SA_LOAD_RLX(_audio->stats.obs_max_frames);
    bool mon = atomic_load_explicit(&_audio->monitor_armed, memory_order_acquire);
    NSString *statusTitle;
    if (_audio->audio_started) {
        NSString *obsStr = (obs_max > 0u) ? [NSString stringWithFormat:@"obs %u..%u", obs_min, obs_max] : @"idle";
        statusTitle = [NSString stringWithFormat:@"%u Hz · req %u / actual %u spl (%@)%@",
                       _audio->stats.actual_sample_rate,
                       _audio->cfg.req_period_frames,
                       _audio->stats.actual_playback_period,
                       obsStr,
                       _audio->stats.duplex_active ? (mon ? @" · MON ON" : @" · MON OFF") : @""];
    } else {
        statusTitle = @"Audio Stopped";
    }
    NSMenuItem *stItem = [[NSMenuItem alloc] initWithTitle:statusTitle action:nil keyEquivalent:@""];
    stItem.enabled = NO;
    [_audioMenu addItem:stItem];
    [_audioMenu addItem:[NSMenuItem separatorItem]];

    if (_audio->cfg.main_in_ch > 0u) {
        NSMenuItem *liveItem = [[NSMenuItem alloc] initWithTitle:@"Live Input (Duplex)"
                                                          action:@selector(toggleLiveInput:)
                                                   keyEquivalent:@"i"];
        liveItem.target = self;
        liveItem.state = _audio->cfg.live_input ? NSControlStateValueOn : NSControlStateValueOff;
        [_audioMenu addItem:liveItem];

        NSMenuItem *monItem = [[NSMenuItem alloc] initWithTitle:@"Monitor Input"
                                                         action:@selector(toggleMonitor:)
                                                  keyEquivalent:@"m"];
        monItem.target = self;
        monItem.enabled = _audio->stats.duplex_active;
        monItem.state = mon ? NSControlStateValueOn : NSControlStateValueOff;
        [_audioMenu addItem:monItem];

        NSMenuItem *demoItem = [[NSMenuItem alloc] initWithTitle:@"Demo Test Tone"
                                                          action:@selector(toggleDemoTone:)
                                                   keyEquivalent:@"t"];
        demoItem.target = self;
        demoItem.state = atomic_load_explicit(&_audio->demo_tone_on, memory_order_acquire)
            ? NSControlStateValueOn : NSControlStateValueOff;
        [_audioMenu addItem:demoItem];
        [_audioMenu addItem:[NSMenuItem separatorItem]];

        NSMenuItem *inDevParent = [[NSMenuItem alloc] initWithTitle:@"Input Device" action:nil keyEquivalent:@""];
        NSMenu *inDevMenu = [[NSMenu alloc] initWithTitle:@"Input Device"];
        NSMenuItem *defIn = [[NSMenuItem alloc] initWithTitle:@"System Default" action:@selector(pickInputDevice:) keyEquivalent:@""];
        defIn.target = self;
        defIn.representedObject = @"";
        defIn.state = (_audio->cfg.in_device_query[0] == '\0') ? NSControlStateValueOn : NSControlStateValueOff;
        [inDevMenu addItem:defIn];
        if (_audio->ma_ctx_ok) {
            ma_device_info *pb = NULL, *cap = NULL;
            ma_uint32 pb_cnt = 0u, cap_cnt = 0u;
            if (ma_context_get_devices(&_audio->ma_ctx, &pb, &pb_cnt, &cap, &cap_cnt) == MA_SUCCESS) {
                for (ma_uint32 i = 0u; i < cap_cnt; ++i) {
                    NSString *nm = [NSString stringWithUTF8String:cap[i].name];
                    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:nm action:@selector(pickInputDevice:) keyEquivalent:@""];
                    it.target = self;
                    it.representedObject = nm;
                    it.state = (strcmp(_audio->cfg.in_device_query, cap[i].name) == 0) ? NSControlStateValueOn : NSControlStateValueOff;
                    [inDevMenu addItem:it];
                }
            }
        }
        inDevParent.submenu = inDevMenu;
        [_audioMenu addItem:inDevParent];

        NSMenuItem *inChParent = [[NSMenuItem alloc] initWithTitle:@"Input Channel" action:nil keyEquivalent:@""];
        NSMenu *inChMenu = [[NSMenu alloc] initWithTitle:@"Input Channel"];
        for (uint32_t ch = 1u; ch <= 4u; ++ch) {
            NSString *lbl = [NSString stringWithFormat:@"Channel %u", ch];
            NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:lbl action:@selector(pickInputChannel:) keyEquivalent:@""];
            it.target = self;
            it.tag = (NSInteger)ch;
            it.state = (_audio->cfg.in_channel_0 + 1u == ch) ? NSControlStateValueOn : NSControlStateValueOff;
            [inChMenu addItem:it];
        }
        inChParent.submenu = inChMenu;
        [_audioMenu addItem:inChParent];
    }

    NSMenuItem *outDevParent = [[NSMenuItem alloc] initWithTitle:@"Output Device" action:nil keyEquivalent:@""];
    NSMenu *outDevMenu = [[NSMenu alloc] initWithTitle:@"Output Device"];
    NSMenuItem *defOut = [[NSMenuItem alloc] initWithTitle:@"System Default" action:@selector(pickOutputDevice:) keyEquivalent:@""];
    defOut.target = self;
    defOut.representedObject = @"";
    defOut.state = (_audio->cfg.out_device_query[0] == '\0') ? NSControlStateValueOn : NSControlStateValueOff;
    [outDevMenu addItem:defOut];
    if (_audio->ma_ctx_ok) {
        ma_device_info *pb = NULL, *cap = NULL;
        ma_uint32 pb_cnt = 0u, cap_cnt = 0u;
        if (ma_context_get_devices(&_audio->ma_ctx, &pb, &pb_cnt, &cap, &cap_cnt) == MA_SUCCESS) {
            for (ma_uint32 i = 0u; i < pb_cnt; ++i) {
                NSString *nm = [NSString stringWithUTF8String:pb[i].name];
                NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:nm action:@selector(pickOutputDevice:) keyEquivalent:@""];
                it.target = self;
                it.representedObject = nm;
                it.state = (strcmp(_audio->cfg.out_device_query, pb[i].name) == 0) ? NSControlStateValueOn : NSControlStateValueOff;
                [outDevMenu addItem:it];
            }
        }
    }
    outDevParent.submenu = outDevMenu;
    [_audioMenu addItem:outDevParent];

    NSMenuItem *srParent = [[NSMenuItem alloc] initWithTitle:@"Sample Rate" action:nil keyEquivalent:@""];
    NSMenu *srMenu = [[NSMenu alloc] initWithTitle:@"Sample Rate"];
    static const uint32_t kRates[4] = { 44100u, 48000u, 88200u, 96000u };
    for (int i = 0; i < 4; ++i) {
        NSString *lbl = [NSString stringWithFormat:@"%u Hz", kRates[i]];
        NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:lbl action:@selector(pickSampleRate:) keyEquivalent:@""];
        it.target = self;
        it.tag = (NSInteger)kRates[i];
        it.state = (_audio->cfg.req_sample_rate == kRates[i]) ? NSControlStateValueOn : NSControlStateValueOff;
        [srMenu addItem:it];
    }
    srParent.submenu = srMenu;
    [_audioMenu addItem:srParent];

    NSMenuItem *bsParent = [[NSMenuItem alloc] initWithTitle:@"Buffer Size" action:nil keyEquivalent:@""];
    NSMenu *bsMenu = [[NSMenu alloc] initWithTitle:@"Buffer Size"];
    static const uint32_t kBufs[5] = { 32u, 64u, 128u, 256u, 512u };
    for (int i = 0; i < 5; ++i) {
        NSString *lbl = [NSString stringWithFormat:@"%u frames", kBufs[i]];
        NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:lbl action:@selector(pickBufferSize:) keyEquivalent:@""];
        it.target = self;
        it.tag = (NSInteger)kBufs[i];
        it.state = (_audio->cfg.req_period_frames == kBufs[i]) ? NSControlStateValueOn : NSControlStateValueOff;
        [bsMenu addItem:it];
    }
    bsParent.submenu = bsMenu;
    [_audioMenu addItem:bsParent];
}

- (void)menuNeedsUpdate:(NSMenu *)menu {
    if (menu == _audioMenu) [self rebuildAudioMenu];
}

- (void)toggleLiveInput:(id)sender {
    (void)sender;
    if (!_audio || _audio->cfg.main_in_ch == 0u) return;
    _audio->cfg.live_input = !_audio->cfg.live_input;
    _audio->cfg.monitor_armed = false;
    audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}

- (void)toggleMonitor:(id)sender {
    (void)sender;
    if (!_audio || !_audio->stats.duplex_active) return;
    bool next = !atomic_load_explicit(&_audio->monitor_armed, memory_order_acquire);
    _audio->cfg.monitor_armed = next;
    atomic_store_explicit(&_audio->monitor_armed, next, memory_order_release);
    fprintf(stderr, "[OK] Live input monitoring %s\n", next ? "ARMED (ON)" : "MUTED (OFF)");
    [self rebuildAudioMenu];
}

- (void)toggleDemoTone:(id)sender {
    (void)sender;
    if (!_audio || _audio->cfg.main_in_ch == 0u) return;
    bool next = !atomic_load_explicit(&_audio->demo_tone_on, memory_order_acquire);
    _audio->cfg.demo_tone = next;
    atomic_store_explicit(&_audio->demo_tone_on, next, memory_order_release);
    [self rebuildAudioMenu];
}

- (void)pickInputDevice:(NSMenuItem *)sender {
    if (!_audio) return;
    NSString *nm = (NSString *)sender.representedObject;
    blood_sa_copy_str(_audio->cfg.in_device_query, sizeof(_audio->cfg.in_device_query), nm ? nm.UTF8String : "");
    _audio->cfg.live_input = true;
    _audio->cfg.monitor_armed = false;
    audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}

- (void)pickOutputDevice:(NSMenuItem *)sender {
    if (!_audio) return;
    NSString *nm = (NSString *)sender.representedObject;
    blood_sa_copy_str(_audio->cfg.out_device_query, sizeof(_audio->cfg.out_device_query), nm ? nm.UTF8String : "");
    _audio->cfg.monitor_armed = false;
    audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}

- (void)pickInputChannel:(NSMenuItem *)sender {
    if (!_audio || sender.tag < 1) return;
    _audio->cfg.in_channel_0 = (uint32_t)(sender.tag - 1);
    if (_audio->cfg.live_input) audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}

- (void)pickSampleRate:(NSMenuItem *)sender {
    if (!_audio || sender.tag < 8000) return;
    _audio->cfg.req_sample_rate = (uint32_t)sender.tag;
    audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}

- (void)pickBufferSize:(NSMenuItem *)sender {
    if (!_audio || sender.tag < 16) return;
    _audio->cfg.req_period_frames = (uint32_t)sender.tag;
    audio_engine_open_device(_audio);
    [self rebuildAudioMenu];
}
#endif

- (void)setupMenus {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    [appItem setSubmenu:appMenu];
#ifdef BLOOD_STANDALONE_AUDIO
    NSMenuItem *audioItem = [[NSMenuItem alloc] initWithTitle:@"Audio" action:nil keyEquivalent:@""];
    _audioMenu = [[NSMenu alloc] initWithTitle:@"Audio"];
    _audioMenu.delegate = self;
    [audioItem setSubmenu:_audioMenu];
    [bar addItem:audioItem];
#endif
    [NSApp setMainMenu:bar];
}

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    (void)note;
    [self setupMenus];
#ifdef BLOOD_STANDALONE_HAS_EMBEDDED_ICON
    if (kBloodPluginIconPngLen > 0u) {
        NSData *iconData = [NSData dataWithBytesNoCopy:(void *)kBloodPluginIconPng
                                                length:(NSUInteger)kBloodPluginIconPngLen
                                          freeWhenDone:NO];
        NSImage *iconImg = [[NSImage alloc] initWithData:iconData];
        if (iconImg) {
            [NSApp setApplicationIconImage:iconImg];
        }
    }
#endif
#ifdef BLOOD_STANDALONE_AUDIO
    if (_audio) {
        audio_engine_start(_audio, _handles, &_audioCfg);
        [self rebuildAudioMenu];
    }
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

static const uint32_t STANDALONE_PTR_LEAVE = 7u;

#define CLI_OFFLINE_BLOCK 128u

typedef enum CliActionKind {
    CLI_ACT_CLICK  = 0,
    CLI_ACT_DRAG   = 1,
    CLI_ACT_SCROLL = 2,
    CLI_ACT_HOVER  = 3,
    CLI_ACT_LEAVE  = 4,
    CLI_ACT_KEY    = 5,
    CLI_ACT_TYPE   = 6,
    CLI_ACT_NOTE   = 7,
    CLI_ACT_AUDIO  = 8,
    CLI_ACT_FILE   = 9,
    CLI_ACT_MIDI   = 10,
    CLI_ACT_DOUBLE = 11,
} CliActionKind;

typedef struct CliAction {
    CliActionKind kind;
    float         x;
    float         y;
    float         x1;
    float         y1;
    float         delta;
    float         ms;
    int           midi_note;
    int           midi_vel;
    const char   *text;
} CliAction;

typedef struct CliActionList {
    CliAction *items;
    size_t     count;
    size_t     cap;
} CliActionList;

static bool cli_actions_push(CliActionList *list, CliAction act) {
    if (!list) return false;
    if (list->count >= list->cap) {
        size_t next_cap = (list->cap == 0u) ? 64u : (list->cap * 2u);
        CliAction *grown = (CliAction *)realloc(list->items, next_cap * sizeof(CliAction));
        if (!grown) return false;
        list->items = grown;
        list->cap = next_cap;
    }
    list->items[list->count++] = act;
    return true;
}

static void cli_actions_free(CliActionList *list) {
    if (!list) return;
    free(list->items);
    list->items = NULL;
    list->count = 0u;
    list->cap = 0u;
}

/* Parses `count` float values from CLI args starting at argv[*idx + 1], accepting
 * either space-separated args ("10 20 30 40"), comma-separated ("10,20,30,40"),
 * or mixed ("10,20 30,40"). Advances *idx to the last consumed argv entry. */
static bool parse_cli_floats(int argc, const char **argv, int *idx, int count, float *out) {
    int j = *idx;
    int got = 0;
    while (got < count) {
        if (j + 1 >= argc) return false;
        j++;
        const char *p = argv[j];
        if (!p || !*p) return false;
        while (*p) {
            if (got >= count) return false;
            char *end = NULL;
            float v = strtof(p, &end);
            if (end == p) return false;
            out[got++] = v;
            if (*end == ',') {
                p = end + 1;
                if (!*p) return false;
            } else if (*end == '\0') {
                p = end;
            } else {
                return false;
            }
        }
    }
    *idx = j;
    return true;
}

typedef struct CliMidiMsg {
    uint8_t  status;
    uint8_t  d1;
    uint8_t  d2;
    uint8_t  pad;
    uint8_t *sysex;      /* owned copy of a whole SysEx message (F0 ... F7), or NULL */
    uint32_t sysex_len;
} CliMidiMsg;

typedef struct CliOfflineAudio {
    BloodInstanceHandlesV1 handles;
    bool                   activated;
    CliMidiMsg            *midi_queue;
    size_t                 midi_count;
    size_t                 midi_cap;
    int64_t                sample_pos;
    double                 song_beats;
    double                 song_seconds;
    double                 phase[4];
    float                  env;
    uint32_t               step_samples;
} CliOfflineAudio;

static void cli_offline_init(CliOfflineAudio *oa, BloodInstanceHandlesV1 handles, bool already_activated) {
    memset(oa, 0, sizeof(*oa));
    oa->handles = handles;
    oa->activated = already_activated;
}

static void cli_offline_destroy(CliOfflineAudio *oa) {
    if (!oa) return;
    for (size_t i = 0u; i < oa->midi_count; ++i) free(oa->midi_queue[i].sysex);
    free(oa->midi_queue);
    oa->midi_queue = NULL;
    oa->midi_count = 0u;
    oa->midi_cap = 0u;
}

static void cli_offline_queue_midi(CliOfflineAudio *oa, uint8_t status, uint8_t d1, uint8_t d2) {
    if (!oa) return;
    if (oa->midi_count >= oa->midi_cap) {
        size_t next_cap = (oa->midi_cap == 0u) ? 64u : (oa->midi_cap * 2u);
        CliMidiMsg *grown = (CliMidiMsg *)realloc(oa->midi_queue, next_cap * sizeof(CliMidiMsg));
        if (!grown) return;
        oa->midi_queue = grown;
        oa->midi_cap = next_cap;
    }
    oa->midi_queue[oa->midi_count].status = status;
    oa->midi_queue[oa->midi_count].d1 = d1;
    oa->midi_queue[oa->midi_count].d2 = d2;
    oa->midi_queue[oa->midi_count].pad = 0u;
    oa->midi_queue[oa->midi_count].sysex = NULL;
    oa->midi_queue[oa->midi_count].sysex_len = 0u;
    oa->midi_count++;
}

/* Parses "90 3C 60" / "90,3c,60" into bytes. Returns the count, 0 on a bad digit or no bytes. */
static uint32_t cli_parse_hex_bytes(const char *text, uint8_t *out, uint32_t cap) {
    uint32_t n = 0u;
    const char *p = text ? text : "";
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '\t') ++p;
        if (!*p) break;
        unsigned v = 0u;
        int digits = 0;
        while (digits < 2 && *p) {
            char c = *p;
            unsigned d;
            if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a') + 10u;
            else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A') + 10u;
            else break;
            v = (v << 4) | d;
            ++digits;
            ++p;
        }
        if (digits == 0 || n >= cap) return 0u;
        out[n++] = (uint8_t)v;
    }
    return n;
}

/* Queues one raw message for the next --audio pump: a short message, or a whole SysEx. */
static void cli_offline_queue_raw(CliOfflineAudio *oa, const char *text) {
    uint8_t bytes[2048];
    uint32_t n = cli_parse_hex_bytes(text, bytes, (uint32_t)sizeof(bytes));
    if (!oa || n == 0u || bytes[0] < 0x80u) {
        fprintf(stderr, "WARN: --midi ignored: \"%s\" is not a MIDI message in hex\n", text ? text : "");
        return;
    }
    size_t before = oa->midi_count;
    cli_offline_queue_midi(oa, bytes[0], (n > 1u) ? bytes[1] : 0u, (n > 2u) ? bytes[2] : 0u);
    if (bytes[0] == 0xF0u && oa->midi_count == before + 1u) {
        uint8_t *copy = (uint8_t *)malloc(n);
        if (!copy) return;
        memcpy(copy, bytes, n);
        oa->midi_queue[before].sysex = copy;
        oa->midi_queue[before].sysex_len = n;
    }
}

static void cli_offline_drain_gui_midi(CliOfflineAudio *oa) {
    if (!oa) return;
#if defined(BLOOD_STANDALONE_AUDIO) || defined(BLOOD_STANDALONE_HW_MIDI)
    uint8_t st = 0u, d1 = 0u, d2 = 0u;
    while (blood_dsp_v1_gui_pop_midi(oa->handles.shared_handle, &st, &d1, &d2) > 0) {
        cli_offline_queue_midi(oa, st, d1, d2);
    }
#endif
}

static bool cli_offline_ensure_activated(CliOfflineAudio *oa) {
    if (!oa) return false;
    if (oa->activated) return true;
    BloodChannelPairConfigV1 layout = { BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_AUDIO_OUT };
    if (blood_dsp_v1_activate(&oa->handles, 48000.0, 1u, CLI_OFFLINE_BLOCK, &layout) != BLOOD_OK) {
        fprintf(stderr, "[WARN] Offline audio activate failed\n");
        return false;
    }
    oa->activated = true;
    return true;
}

static void cli_offline_pump_ms(CliOfflineAudio *oa, float ms) {
    if (!oa || ms <= 0.0f) return;
    if (!cli_offline_ensure_activated(oa)) return;
    cli_offline_drain_gui_midi(oa);

    uint64_t total_samples = (uint64_t)ceil((double)ms * 48.0);
    if (total_samples == 0u) return;

    BloodEventV1 stack_evs[64];
    BloodEventV1 *in_evs = stack_evs;
    uint32_t ev_cnt = (uint32_t)oa->midi_count;
    if (ev_cnt > 64u) {
        in_evs = (BloodEventV1 *)calloc(ev_cnt, sizeof(BloodEventV1));
        if (!in_evs) {
            in_evs = stack_evs;
            ev_cnt = 64u;
        }
    }
    /* SysEx copies stay alive until the pump is done; the queue itself may be reused. */
    uint8_t **sysex_owned = (ev_cnt > 0u) ? (uint8_t **)calloc(ev_cnt, sizeof(uint8_t *)) : NULL;
    for (uint32_t i = 0u; i < ev_cnt; ++i) {
        CliMidiMsg m = oa->midi_queue[i];
        memset(&in_evs[i], 0, sizeof(BloodEventV1));
        in_evs[i].sample_offset = 0u;
        in_evs[i].note_id = -1;
        if (m.sysex && sysex_owned) {
            in_evs[i].kind = BLOOD_EVT_MIDI_SYSEX;
            in_evs[i].channel = -1;
            in_evs[i].key = -1;
            in_evs[i].sysex_ptr = m.sysex;
            in_evs[i].sysex_size = m.sysex_len;
            sysex_owned[i] = m.sysex;
        } else {
            in_evs[i].kind = BLOOD_EVT_MIDI1;
            in_evs[i].channel = (int16_t)(m.status & 0x0Fu);
            in_evs[i].midi_bytes[0] = m.status;
            in_evs[i].midi_bytes[1] = m.d1;
            in_evs[i].midi_bytes[2] = m.d2;
            free(m.sysex);
        }
    }
    /* Messages past the stack buffer (allocation failed) are not sent: free their copies. */
    for (size_t i = ev_cnt; i < oa->midi_count; ++i) free(oa->midi_queue[i].sysex);
    oa->midi_count = 0u;
    /* Room for everything the plugin may send back in the first block (a MIDI thru plugin
     * returns every input event). */
    uint32_t out_cap = (ev_cnt > 64u) ? ev_cnt : 64u;
    BloodEventV1 *out_evs = (BloodEventV1 *)calloc(out_cap, sizeof(BloodEventV1));
    static uint8_t out_sysex_arena[8192];
    if (!out_evs) out_cap = 0u;

    float in_l[CLI_OFFLINE_BLOCK];
    float in_r[CLI_OFFLINE_BLOCK];
    float sc_l[CLI_OFFLINE_BLOCK];
    float sc_r[CLI_OFFLINE_BLOCK];
    float out_l[CLI_OFFLINE_BLOCK];
    float out_r[CLI_OFFLINE_BLOCK];

    const uint32_t in_bus_cnt = (BLOOD_STANDALONE_AUDIO_IN >= 4u) ? 2u : ((BLOOD_STANDALONE_AUDIO_IN > 0u) ? 1u : 0u);
    const uint32_t out_bus_cnt = (BLOOD_STANDALONE_AUDIO_OUT > 0u) ? 1u : 0u;

    BloodInF32ChanV1 in_chs0[2] = { { in_l }, { in_r } };
    BloodInF32ChanV1 in_chs1[2] = { { sc_l }, { sc_r } };
    BloodAudioBusPtrsV1 in_buses[2] = {
        { in_chs0, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
        { in_chs1, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
    };
    BloodOutF32ChanV1 out_chs[2] = { { out_l }, { out_r } };
    BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };

#ifdef BLOOD_STANDALONE_AUDIO
    BloodFtzGuard ftz = blood_ftz_enter();
#endif

    uint64_t done = 0u;
    while (done < total_samples) {
        uint32_t chunk = (total_samples - done > (uint64_t)CLI_OFFLINE_BLOCK)
            ? CLI_OFFLINE_BLOCK
            : (uint32_t)(total_samples - done);

        memset(out_l, 0, sizeof(out_l));
        memset(out_r, 0, sizeof(out_r));

        /* For audio effects (AUDIO_IN > 0), feed a clean stereo test impulse + harmonic chord
         * so level meters, oscilloscopes, and STFT spectral displays light up in headless PNGs. */
        if (BLOOD_STANDALONE_AUDIO_IN > 0u) {
            static const double kChordHz[4] = { 220.0, 277.1826, 329.6276, 440.0 };
            for (uint32_t i = 0u; i < chunk; ++i) {
                if ((oa->step_samples % 6000u) == 0u) {
                    oa->env = 0.65f;
                }
                float impulse = (oa->step_samples == 0u) ? 0.5f : 0.0f;
                oa->step_samples++;
                float sum_l = impulse;
                float sum_r = impulse;
                for (int v = 0; v < 4; ++v) {
                    oa->phase[v] += kChordHz[v] / 48000.0;
                    if (oa->phase[v] >= 1.0) oa->phase[v] -= 1.0;
                    float saw = (float)(2.0 * oa->phase[v] - 1.0);
                    float sine = (float)sin(oa->phase[v] * 6.283185307179586);
                    float sig = (0.55f * saw + 0.45f * sine) * 0.25f * oa->env;
                    sum_l += sig * ((v & 1) ? 0.85f : 1.0f);
                    sum_r += sig * ((v & 1) ? 1.0f : 0.85f);
                }
                in_l[i] = sum_l;
                in_r[i] = sum_r;
                sc_l[i] = sum_l;
                sc_r[i] = sum_r;
                oa->env *= 0.99985f;
            }
        }

        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

        BloodTransportV1 tr;
        memset(&tr, 0, sizeof(tr));
        tr.flags = (1u << 0) | (1u << 1) | (1u << 4);
        tr.tempo_bpm = 120.0;
        tr.song_pos_beats = oa->song_beats;
        tr.song_pos_seconds = oa->song_seconds;
        tr.tsig_num = 4u;
        tr.tsig_denom = 4u;

        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = oa->sample_pos;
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
        bp.out_event_cap = out_cap;
        bp.out_events = out_evs;
        bp.out_event_count = &out_ev;
        bp.out_sysex_arena = out_sysex_arena;
        bp.out_sysex_cap = (uint32_t)sizeof(out_sysex_arena);
        bp.out_sysex_used = &out_sx;
        bp.out_dropped_events = &out_drop;

        int32_t rc = blood_dsp_v1_process(oa->handles.audio_handle, &bp);
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
            blood_dsp_v1_unstrand_after_trap(oa->handles.audio_handle);
            break;
        }

        oa->sample_pos += (int64_t)chunk;
        oa->song_seconds += (double)chunk / 48000.0;
        oa->song_beats += ((double)chunk / 48000.0) * (120.0 / 60.0);
        done += (uint64_t)chunk;
    }

#ifdef BLOOD_STANDALONE_AUDIO
    blood_ftz_leave(ftz);
#endif

    if (in_evs != stack_evs) {
        free(in_evs);
    }
    if (sysex_owned) {
        for (uint32_t i = 0u; i < ev_cnt; ++i) free(sysex_owned[i]);
        free(sysex_owned);
    }
    free(out_evs);
}

static void dispatch_cli_type_text(uint64_t shared_handle, const char *text) {
#ifdef BLOOD_UI_KEY_INPUT
    if (!text) return;
    const uint8_t *p = (const uint8_t *)text;
    while (*p) {
        uint32_t cp = 0u;
        if (*p < 0x80u) {
            cp = (uint32_t)(*p++);
        } else if ((*p & 0xE0u) == 0xC0u && p[1]) {
            cp = ((uint32_t)(p[0] & 0x1Fu) << 6u) | (uint32_t)(p[1] & 0x3Fu);
            p += 2;
        } else if ((*p & 0xF0u) == 0xE0u && p[1] && p[2]) {
            cp = ((uint32_t)(p[0] & 0x0Fu) << 12u)
               | ((uint32_t)(p[1] & 0x3Fu) << 6u)
               |  (uint32_t)(p[2] & 0x3Fu);
            p += 3;
        } else if ((*p & 0xF8u) == 0xF0u && p[1] && p[2] && p[3]) {
            cp = ((uint32_t)(p[0] & 0x07u) << 18u)
               | ((uint32_t)(p[1] & 0x3Fu) << 12u)
               | ((uint32_t)(p[2] & 0x3Fu) << 6u)
               |  (uint32_t)(p[3] & 0x3Fu);
            p += 4;
        } else {
            cp = (uint32_t)(*p++);
        }
        if (cp == '\n' || cp == '\r') {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_ENTER, 0u, 0u);
        } else if (cp == '\t') {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_TAB, 0u, 0u);
        } else if (cp == '\b' || cp == 0x7Fu) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_BACKSPACE, 0u, 0u);
        } else if (cp >= 32u) {
            blood_dsp_v1_gui_key(shared_handle, BLOOD_KEY_CHAR, cp, 0u);
        }
    }
#else
    (void)shared_handle;
    (void)text;
#endif
}

static void replay_cli_action(uint64_t shared_handle, CliOfflineAudio *offline, const CliAction *act) {
    if (!act) return;
    switch (act->kind) {
        case CLI_ACT_CLICK:
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_MOVE, act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP,   act->x, act->y, 0.0f, 0u);
            cli_offline_drain_gui_midi(offline);
            break;

        case CLI_ACT_DOUBLE: /* as AppKit sends it: the second press arrives as DOUBLE_CLICK */
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_MOVE, act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP,   act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOUBLE_CLICK, act->x, act->y, 0.0f, 0u);
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP,   act->x, act->y, 0.0f, 0u);
            cli_offline_drain_gui_midi(offline);
            break;

        case CLI_ACT_DRAG: {
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, act->x, act->y, 0.0f, 0u);
            for (int step = 1; step <= 8; ++step) {
                float t = (float)step / 8.0f;
                float ix = act->x + (act->x1 - act->x) * t;
                float iy = act->y + (act->y1 - act->y) * t;
                blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DRAG, ix, iy, 0.0f, 0u);
            }
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP, act->x1, act->y1, 0.0f, 0u);
            cli_offline_drain_gui_midi(offline);
            break;
        }

        case CLI_ACT_SCROLL:
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_SCROLL, act->x, act->y, act->delta, 0u);
            cli_offline_drain_gui_midi(offline);
            break;

        case CLI_ACT_HOVER:
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_MOVE, act->x, act->y, 0.0f, 0u);
            break;

        case CLI_ACT_LEAVE:
            blood_dsp_v1_gui_pointer(shared_handle, STANDALONE_PTR_LEAVE, -1.0f, -1.0f, 0.0f, 0u);
            break;

        case CLI_ACT_KEY: {
#ifdef BLOOD_UI_KEY_INPUT
            const char *name = act->text;
            if (!name || !name[0]) break;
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
            cli_offline_drain_gui_midi(offline);
#else
            (void)shared_handle;
#endif
            break;
        }

        case CLI_ACT_TYPE:
            dispatch_cli_type_text(shared_handle, act->text);
            cli_offline_drain_gui_midi(offline);
            break;

        case CLI_ACT_NOTE: {
            int n = act->midi_note;
            int v = act->midi_vel;
            if (n < 0) n = 0;
            if (n > 127) n = 127;
            if (v < 0) v = 0;
            if (v > 127) v = 127;
            uint8_t status = (v > 0) ? 0x90u : 0x80u;
            cli_offline_queue_midi(offline, status, (uint8_t)n, (uint8_t)v);
            break;
        }

        case CLI_ACT_MIDI:
            cli_offline_queue_raw(offline, act->text);
            break;

        case CLI_ACT_AUDIO:
            cli_offline_pump_ms(offline, act->ms);
            break;

        case CLI_ACT_FILE:
#ifdef BLOOD_PLUGIN_FILE_INPUT
            /* The same call a drop and the open panel end in. */
            (void)blood_ui_file_deliver_path(shared_handle, act->text, "cli");
#else
            fprintf(stderr, "WARN: --file ignored: this plugin declares no \"file_types\"\n");
#endif
            break;
    }
#ifdef BLOOD_PLUGIN_FILE_INPUT
    /* An action may have pressed the editor's LOAD button: answer it from BLOOD_FILE_DIALOG_RESULT. */
    if (blood_ui_file_poll_request(shared_handle) == 1 && blood_ui_file_log_enabled()) {
        fprintf(stderr, "[blood-file] via=dialog request pending (no BLOOD_FILE_DIALOG_RESULT in a headless run)\n");
    }
#endif
#ifdef BLOOD_PLUGIN_EXPORT
    /* An action may have pressed a COPY or SAVE button. A headless run shows no panel and leaves the
     * user's clipboard alone: the export is answered from BLOOD_EXPORT_CLIPBOARD_FILE /
     * BLOOD_EXPORT_SAVE_RESULT, or dropped. */
    {
        BloodUiExport ex;
        if (blood_ui_export_poll(shared_handle, &ex) == 1) {
            blood_ui_export_log(&ex, BLOOD_EXPORT_CANCELLED, NULL);
            blood_ui_export_free(&ex);
        }
    }
#endif
}

static void replay_cli_actions_with_layout(
    uint64_t               shared_handle,
    CliOfflineAudio       *offline,
    uint32_t               w,
    uint32_t               h,
    const CliActionList   *actions
) {
    if (!actions || actions->count == 0u) return;
#ifdef BLOOD_UI_CANVAS
    BloodDrawCmdV1 *cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
    BloodPathSegV1 *segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
    uint8_t *text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
    uint32_t clen = 0u, slen = 0u, tlen = 0u, cur = 0u;
    (void)w;
    (void)h;
    if (cmds && segs && text) {
        blood_dsp_v1_gui_build_canvas(
            shared_handle, cmds, CANVAS_MAX_CMDS, &clen, segs, CANVAS_MAX_SEGS, &slen, text, CANVAS_MAX_TEXT, &tlen, &cur
        );
        for (size_t i = 0u; i < actions->count; ++i) {
            replay_cli_action(shared_handle, offline, &actions->items[i]);
            blood_dsp_v1_gui_build_canvas(
                shared_handle, cmds, CANVAS_MAX_CMDS, &clen, segs, CANVAS_MAX_SEGS, &slen, text, CANVAS_MAX_TEXT, &tlen, &cur
            );
        }
    }
    free(cmds);
    free(segs);
    free(text);
#else
    uint32_t *px = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (px) {
        blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
        for (size_t i = 0u; i < actions->count; ++i) {
            replay_cli_action(shared_handle, offline, &actions->items[i]);
            blood_dsp_v1_gui_render_bgra(shared_handle, px, w, h, 1.0f);
        }
        free(px);
    }
#endif
}

static int run_gui_bench(uint64_t shared_handle, CliOfflineAudio *offline, uint32_t w, uint32_t h) {
#ifdef BLOOD_UI_CANVAS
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

#ifdef BLOOD_UI_METAL
    if (!standalone_metal_env_disabled()) {
        BloodUiMetal *metal = blood_ui_metal_create(w, h, 2.0f);
        if (metal) {
            uint64_t t_full = mach_absolute_time();
            blood_ui_metal_render(metal, cmds, clen, segs, slen, text, tlen);
            double ms_full2x = mach_ms_since(t_full);

            double steady_wall = 0.0, steady_enc = 0.0, steady_gpu = 0.0;
            BloodUiMetalStats st_steady;
            memset(&st_steady, 0, sizeof(st_steady));
            for (int i = 0; i < 10; ++i) {
                uint64_t ts = mach_absolute_time();
                blood_ui_metal_render(metal, cmds, clen, segs, slen, text, tlen);
                steady_wall += mach_ms_since(ts);
                blood_ui_metal_get_stats(metal, &st_steady);
                steady_enc += st_steady.encode_ms;
                steady_gpu += st_steady.gpu_ms;
            }

            /* Simulate dragging across 10 frames (matches CG bench coordinates) */
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DOWN, 303.0f, 113.0f, 0.0f, 0u);
            double drag_ms = 0.0;
            for (int i = 0; i < 10; ++i) {
                blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_DRAG, 303.0f, 113.0f - (float)(i * 4 + 4), 0.0f, 0u);
                uint64_t td = mach_absolute_time();
                uint32_t dc = 0, ds = 0, dt = 0, dcur = 0;
                if (blood_dsp_v1_gui_build_canvas(shared_handle, cmds, CANVAS_MAX_CMDS, &dc, segs, CANVAS_MAX_SEGS, &ds, text, CANVAS_MAX_TEXT, &dt, &dcur) > 0) {
                    blood_ui_metal_render(metal, cmds, dc, segs, ds, text, dt);
                }
                drag_ms += mach_ms_since(td);
            }
            blood_dsp_v1_gui_pointer(shared_handle, BLOOD_PTR_UP, 303.0f, 70.0f, 0.0f, 0u);

            /* What a running plugin costs: 16.7 ms of audio, then the frame it changes. The audio is
             * outside the clock. The worst frame matters as much as the mean. */
            double live_ms = 0.0, live_build = 0.0, live_worst = 0.0;
            int live_frames = 0;
            uint32_t live_cmds = 0u, live_segs = 0u;
            for (int i = 0; i < 120; ++i) {
                cli_offline_pump_ms(offline, 16.7f);
                uint64_t td = mach_absolute_time();
                uint32_t dc = 0, ds = 0, dt = 0, dcur = 0;
                int32_t moved = blood_dsp_v1_gui_build_canvas(shared_handle, cmds, CANVAS_MAX_CMDS, &dc, segs, CANVAS_MAX_SEGS, &ds, text, CANVAS_MAX_TEXT, &dt, &dcur);
                double built = mach_ms_since(td);
                if (moved <= 0) continue;
                blood_ui_metal_render(metal, cmds, dc, segs, ds, text, dt);
                double total = mach_ms_since(td);
                live_build += built;
                live_ms += total;
                if (total > live_worst) live_worst = total;
                live_cmds = dc;
                live_segs = ds;
                ++live_frames;
            }

            char dev_name[128];
            snprintf(dev_name, sizeof(dev_name), "%s", blood_ui_metal_device_name(metal));
            blood_ui_metal_destroy(metal);
            free(cmds); free(segs); free(text);
            fprintf(stderr,
                    "[BENCH Metal GPU 2x Retina (%s)] %ux%u | build=%.2f ms (%u cmds, %u segs) | idle=%.3f ms (changed=%d) | full2x=%.2f ms | steady2x=%.2f ms (enc=%.2f, gpu=%.2f) | avg_drag2x=%.2f ms (inst=%u, calls=%u)\n",
                    dev_name, w * 2u, h * 2u, ms_build, clen, slen, ms_idle, changed_idle,
                    ms_full2x, steady_wall / 10.0, steady_enc / 10.0, steady_gpu / 10.0,
                    drag_ms / 10.0, st_steady.instances_drawn, st_steady.draw_calls);
            if (live_frames > 0) {
                fprintf(stderr, "[BENCH Metal GPU 2x Retina, audio running] avg=%.2f ms (build=%.2f) | worst=%.2f ms | %d of 120 frames changed (%u cmds, %u segs)\n",
                        live_ms / live_frames, live_build / live_frames, live_worst, live_frames, live_cmds, live_segs);
            }
            return 0;
        }
    }
#endif

    BloodMacCanvasCtx *r = blood_mac_canvas_create();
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
    const char          *path,
    uint64_t             shared_handle,
    CliOfflineAudio     *offline,
    uint32_t             w,
    uint32_t             h,
    float                scale,
    const CliActionList *actions
) {
#ifdef BLOOD_UI_CANVAS
    BloodDrawCmdV1 *cmds = (BloodDrawCmdV1 *)calloc(CANVAS_MAX_CMDS, sizeof(BloodDrawCmdV1));
    BloodPathSegV1 *segs = (BloodPathSegV1 *)calloc(CANVAS_MAX_SEGS, sizeof(BloodPathSegV1));
    uint8_t *text = (uint8_t *)calloc(CANVAS_MAX_TEXT, sizeof(uint8_t));
    uint32_t clen = 0, slen = 0, tlen = 0, cur = 0;

    /* Initial build populates hit-test rects before any sequential CLI actions! */
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        shared_handle, cmds, CANVAS_MAX_CMDS, &clen, segs, CANVAS_MAX_SEGS, &slen, text, CANVAS_MAX_TEXT, &tlen, &cur
    );
    const size_t n_act = actions ? actions->count : 0u;
    for (size_t i = 0u; i < n_act && rc >= 0; ++i) {
        replay_cli_action(shared_handle, offline, &actions->items[i]);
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
#ifdef BLOOD_UI_METAL
        if (!standalone_metal_env_disabled()) {
            float eff_scale = (scale < 1.0f) ? 1.0f : scale;
            BloodUiMetal *metal = blood_ui_metal_create(w, h, eff_scale);
            if (metal) {
                if (blood_ui_metal_render(metal, cmds, clen, segs, slen, text, tlen) == 0
                    && blood_ui_metal_write_png(metal, path) == 0) {
                    uint32_t pw = (uint32_t)((float)w * eff_scale + 0.5f);
                    uint32_t ph = (uint32_t)((float)h * eff_scale + 0.5f);
                    fprintf(stderr, "[OK] Wrote Metal GPU PNG snapshot -> %s (%ux%u @ %.1fx on %s)\n",
                            path, pw, ph, (double)eff_scale, blood_ui_metal_device_name(metal));
                    blood_ui_metal_destroy(metal);
                    free(cmds); free(segs); free(text);
                    return 0;
                }
                blood_ui_metal_destroy(metal);
            }
        }
#endif
        BloodMacCanvasCtx *r = blood_mac_canvas_create();
        if (r) {
            out = blood_mac_canvas_write_png(r, path, w, h, scale, cmds, clen, segs, slen, text, tlen);
            blood_mac_canvas_destroy(r);
        }
    }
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
    const size_t n_act = actions ? actions->count : 0u;
    for (size_t i = 0u; i < n_act; ++i) {
        replay_cli_action(shared_handle, offline, &actions->items[i]);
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

        float snap_scale = 2.0f;
        const char *snap_path = NULL;
        bool do_bench = false;
        CliActionList actions = { NULL, 0u, 0u };
#ifdef BLOOD_STANDALONE_AUDIO
        BloodStandaloneAudioConfig audio_cfg;
        blood_sa_config_init(&audio_cfg, BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_MAIN_OUT_CH);
#endif

        for (int i = 1; i < argc; ++i) {
            if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
                snap_scale = strtof(argv[++i], NULL);
            } else if (strcmp(argv[i], "--click") == 0 || strcmp(argv[i], "--double") == 0) {
                const char *flag = argv[i];
                float v[2] = { 0.0f, 0.0f };
                if (parse_cli_floats(argc, argv, &i, 2, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = (strcmp(flag, "--double") == 0) ? CLI_ACT_DOUBLE : CLI_ACT_CLICK;
                    a.x = v[0];
                    a.y = v[1];
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: %s requires <x> <y> or <x,y>\n", flag);
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--drag") == 0) {
                float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                if (parse_cli_floats(argc, argv, &i, 4, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = CLI_ACT_DRAG;
                    a.x = v[0];
                    a.y = v[1];
                    a.x1 = v[2];
                    a.y1 = v[3];
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: --drag requires <x0,y0,x1,y1> or 4 args\n");
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--scroll") == 0) {
                float v[3] = { 0.0f, 0.0f, 0.0f };
                if (parse_cli_floats(argc, argv, &i, 3, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = CLI_ACT_SCROLL;
                    a.x = v[0];
                    a.y = v[1];
                    a.delta = v[2];
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: --scroll requires <x,y,dy> or 3 args\n");
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--hover") == 0) {
                float v[2] = { 0.0f, 0.0f };
                if (parse_cli_floats(argc, argv, &i, 2, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = CLI_ACT_HOVER;
                    a.x = v[0];
                    a.y = v[1];
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: --hover requires <x,y> or 2 args\n");
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--leave") == 0) {
                CliAction a;
                memset(&a, 0, sizeof(a));
                a.kind = CLI_ACT_LEAVE;
                cli_actions_push(&actions, a);
            } else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
                CliAction a;
                memset(&a, 0, sizeof(a));
                a.kind = CLI_ACT_KEY;
                a.text = argv[++i];
                cli_actions_push(&actions, a);
            } else if (strcmp(argv[i], "--type") == 0 && i + 1 < argc) {
                CliAction a;
                memset(&a, 0, sizeof(a));
                a.kind = CLI_ACT_TYPE;
                a.text = argv[++i];
                cli_actions_push(&actions, a);
            } else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
                CliAction a;
                memset(&a, 0, sizeof(a));
                a.kind = CLI_ACT_FILE;
                a.text = argv[++i];
                cli_actions_push(&actions, a);
            } else if (strcmp(argv[i], "--midi") == 0 && i + 1 < argc) {
                CliAction a;
                memset(&a, 0, sizeof(a));
                a.kind = CLI_ACT_MIDI;
                a.text = argv[++i];
                cli_actions_push(&actions, a);
            } else if (strcmp(argv[i], "--note") == 0) {
                float v[2] = { 0.0f, 0.0f };
                if (parse_cli_floats(argc, argv, &i, 2, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = CLI_ACT_NOTE;
                    a.midi_note = (int)lroundf(v[0]);
                    a.midi_vel = (int)lroundf(v[1]);
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: --note requires <midi_note,vel> or 2 args\n");
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--audio") == 0) {
                float v[1] = { 0.0f };
                if (parse_cli_floats(argc, argv, &i, 1, v)) {
                    CliAction a;
                    memset(&a, 0, sizeof(a));
                    a.kind = CLI_ACT_AUDIO;
                    a.ms = v[0];
                    cli_actions_push(&actions, a);
                } else {
                    fprintf(stderr, "ERROR: --audio requires <ms>\n");
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            } else if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
                snap_path = argv[++i];
            } else if (strcmp(argv[i], "--bench") == 0) {
                do_bench = true;
            } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
                fprintf(stderr, "Usage: %s [--snapshot <png>] [--scale <f>] [--bench] [--file <path>]\n", argv[0]);
#ifdef BLOOD_STANDALONE_AUDIO
                blood_sa_print_audio_cli_help();
#endif
                cli_actions_free(&actions);
                blood_dsp_v1_destroy(&handles);
                blood_dsp_v1_module_deinit();
                return 0;
            }
#ifdef BLOOD_STANDALONE_AUDIO
            else {
                int prc = blood_sa_parse_arg(&audio_cfg, argc, argv, &i);
                if (prc < 0) {
                    cli_actions_free(&actions);
                    blood_dsp_v1_destroy(&handles);
                    blood_dsp_v1_module_deinit();
                    return 1;
                }
            }
#endif
        }

#ifdef BLOOD_STANDALONE_AUDIO
        if (audio_cfg.list_devices) {
            cli_actions_free(&actions);
            blood_dsp_v1_destroy(&handles);
            blood_dsp_v1_module_deinit();
            return blood_sa_list_devices_ma();
        }
#endif

        const bool is_headless = (snap_path != NULL || do_bench);
        BloodChannelPairConfigV1 layout = { BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_MAIN_OUT_CH };
        const uint32_t max_frames = is_headless ? CLI_OFFLINE_BLOCK : 2048u;
        bool activated = (blood_dsp_v1_activate(&handles, 48000.0, 1u, max_frames, &layout) == BLOOD_OK);

        uint32_t w = 1200u, h = 744u;
        blood_dsp_v1_gui_size(handles.shared_handle, &w, &h);

        CliOfflineAudio offline;
        cli_offline_init(&offline, handles, activated);

        if (do_bench) {
            replay_cli_actions_with_layout(handles.shared_handle, &offline, w, h, &actions);
            int rc = run_gui_bench(handles.shared_handle, &offline, w, h);
            cli_offline_destroy(&offline);
            cli_actions_free(&actions);
            blood_dsp_v1_deactivate(&handles);
            blood_dsp_v1_destroy(&handles);
            blood_dsp_v1_module_deinit();
            return rc;
        }
        if (snap_path) {
            int rc = write_png_snapshot(snap_path, handles.shared_handle, &offline, w, h, snap_scale, &actions);
            cli_offline_destroy(&offline);
            cli_actions_free(&actions);
            blood_dsp_v1_deactivate(&handles);
            blood_dsp_v1_destroy(&handles);
            blood_dsp_v1_module_deinit();
            return rc;
        }

        replay_cli_actions_with_layout(handles.shared_handle, &offline, w, h, &actions);
        cli_offline_destroy(&offline);
        cli_actions_free(&actions);

        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
#ifdef BLOOD_STANDALONE_AUDIO
        BloodAppDelegate *del = [[BloodAppDelegate alloc] initWithHandles:handles w:w h:h audioCfg:&audio_cfg];
#else
        BloodAppDelegate *del = [[BloodAppDelegate alloc] initWithHandles:handles w:w h:h];
#endif
        [NSApp setDelegate:del];
        [NSApp run];
    }
    return 0;
}
