/*
 * Blood DSP — Plugin-Agnostic Linux X11 + Cairo/Pango GUI Standalone Host
 *
 * Reuses `shims/clap_entry/blood_clap_gui_linux.c` + `shims/ui_native/blood_ui_linux.c`
 * (Cairo + Pango + 11 embedded SIL OFL fonts + AT-SPI2 / keyboard accessibility) inside a
 * top-level X11 window with `_NET_WM_ICON` decoded from `blood_plugin_icon.h`.
 *
 * Two operating modes via compile flags:
 *   1. Audio / Instrument / FX (`-DBLOOD_STANDALONE_AUDIO=1`):
 *      Live ALSA/PulseAudio stereo I/O via `miniaudio` (48 kHz / 256 frames, `BloodFtzGuard`),
 *      lock-free RT MIDI ring fed by GUI keybed (`blood_dsp_v1_gui_pop_midi`).
 *   2. Hardware MIDI Editor (`-DBLOOD_STANDALONE_HW_MIDI=1`):
 *      Zero audio device opened; bidirectional `/dev/snd/midiC*D*` short MIDI + SysEx I/O
 *      via `blood_midi_hw_linux.c`, XDG `~/.local/share/blood-dsp/<slug>.bdsp` state persistence.
 *
 * CLI flags:
 *   --snapshot <path.png>  Render headless PNG (no X server needed!) and exit
 *   --scale <f>            Snapshot scale factor (default 2.0)
 *   --quit-after-ms <N>    Open live X11 window, run for N ms, and exit cleanly (for Xvfb CI)
 *   --file <path>          Hand a file to the plugin at startup, as a drop or the open dialog would
 *                          (plugins with "file_types"; BLOOD_FILE_LOG=1 prints the result)
 */

#if defined(__linux__)

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "blood_clap_gui_linux.h"
#include "blood_dsp_ui_v1.h"
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"
#include "blood_ui_linux.h"
#include "blood_ui_file.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <cairo/cairo.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include("blood_plugin_icon.h")
#include "blood_plugin_icon.h"
#define BLOOD_LINUX_HAS_EMBEDDED_ICON 1
#endif
#endif

#ifdef BLOOD_STANDALONE_HW_MIDI
#include "blood_midi_hw_linux.h"
#else
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"
#include "blood_standalone_audio.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#endif

#ifndef BLOOD_STANDALONE_TITLE
#define BLOOD_STANDALONE_TITLE "Blood DSP"
#endif
#ifndef BLOOD_STANDALONE_SLUG
#define BLOOD_STANDALONE_SLUG "plugin"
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

static volatile sig_atomic_t g_sig_quit = 0;
static void on_sig_quit(int sig) {
    (void)sig;
    g_sig_quit = 1;
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000l);
}

#ifdef BLOOD_LINUX_HAS_EMBEDDED_ICON
typedef struct PngReadCur {
    const uint8_t *data;
    uint32_t       len;
    uint32_t       pos;
} PngReadCur;

static cairo_status_t png_read_cb(void *closure, unsigned char *dst, unsigned int length) {
    PngReadCur *c = (PngReadCur *)closure;
    if (!c || c->pos + length > c->len) return CAIRO_STATUS_READ_ERROR;
    memcpy(dst, c->data + c->pos, length);
    c->pos += length;
    return CAIRO_STATUS_SUCCESS;
}

static void linux_set_net_wm_icon(Display *dpy, Window win) {
    if (!dpy || !win || kBloodPluginIconPngLen == 0u) return;
    PngReadCur cur = { kBloodPluginIconPng, kBloodPluginIconPngLen, 0u };
    cairo_surface_t *surf = cairo_image_surface_create_from_png_stream(png_read_cb, &cur);
    if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        if (surf) cairo_surface_destroy(surf);
        return;
    }
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    const uint8_t *px = cairo_image_surface_get_data(surf);
    if (w > 0 && h > 0 && w <= 512 && h <= 512 && px) {
        size_t n = 2u + (size_t)w * (size_t)h;
        unsigned long *icon = (unsigned long *)malloc(n * sizeof(unsigned long));
        if (icon) {
            icon[0] = (unsigned long)w;
            icon[1] = (unsigned long)h;
            for (int y = 0; y < h; ++y) {
                const uint32_t *row = (const uint32_t *)(px + (size_t)y * (size_t)stride);
                for (int x = 0; x < w; ++x) {
                    uint32_t p = row[x];
                    uint32_t a = (p >> 24u) & 0xFFu;
                    uint32_t r = (p >> 16u) & 0xFFu;
                    uint32_t g = (p >> 8u) & 0xFFu;
                    uint32_t b = p & 0xFFu;
                    if (a > 0u && a < 255u) {
                        r = (r * 255u) / a; if (r > 255u) r = 255u;
                        g = (g * 255u) / a; if (g > 255u) g = 255u;
                        b = (b * 255u) / a; if (b > 255u) b = 255u;
                    }
                    icon[2u + (size_t)y * (size_t)w + (size_t)x] =
                        (unsigned long)((a << 24u) | (r << 16u) | (g << 8u) | b);
                }
            }
            Atom net_wm_icon = XInternAtom(dpy, "_NET_WM_ICON", False);
            XChangeProperty(dpy, win, net_wm_icon, XA_CARDINAL, 32, PropModeReplace,
                            (const unsigned char *)icon, (int)n);
            free(icon);
        }
    }
    cairo_surface_destroy(surf);
}
#endif

#ifndef BLOOD_STANDALONE_HW_MIDI
/* Wait-free SPSC MIDI ring: GUI/main thread -> audio thread */
#define STANDALONE_MIDI_CAP 256u
#define STANDALONE_CHUNK_MAX 2048u
typedef struct StandaloneMidiMsg {
    uint8_t st, d1, d2, pad;
} StandaloneMidiMsg;

typedef struct StandaloneAudioCtx {
    BloodInstanceHandlesV1     handles;
    BloodStandaloneAudioConfig cfg;
    BloodStandaloneAudioStats  stats;
    double                     sample_rate;
    uint32_t                   main_in_ch;
    uint32_t                   total_in_ch;
    uint32_t                   main_out_ch;
    atomic_bool                active;
    atomic_bool                faulted;
    atomic_bool                monitor_armed;
    atomic_uint                midi_r;
    atomic_uint                midi_w;
    StandaloneMidiMsg          midi_q[STANDALONE_MIDI_CAP];
    float                      in_l[STANDALONE_CHUNK_MAX];
    float                      in_r[STANDALONE_CHUNK_MAX];
    float                      sc_l[STANDALONE_CHUNK_MAX];
    float                      sc_r[STANDALONE_CHUNK_MAX];
    float                      out_l[STANDALONE_CHUNK_MAX];
    float                      out_r[STANDALONE_CHUNK_MAX];
    double                     demo_phase;
    float                      demo_env;
    double                     demo_freq;
    uint32_t                   demo_step;
    uint32_t                   demo_cnt;
    int64_t                    sample_pos;
} StandaloneAudioCtx;

static void standalone_push_midi(StandaloneAudioCtx *ctx, uint8_t st, uint8_t d1, uint8_t d2) {
    if (!ctx) return;
    uint32_t w = atomic_load_explicit(&ctx->midi_w, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&ctx->midi_r, memory_order_acquire);
    if ((w - r) >= STANDALONE_MIDI_CAP) return;
    ctx->midi_q[w & (STANDALONE_MIDI_CAP - 1u)] = (StandaloneMidiMsg){ st, d1, d2, 0u };
    atomic_store_explicit(&ctx->midi_w, w + 1u, memory_order_release);
}

static void on_gui_midi_audio(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    standalone_push_midi((StandaloneAudioCtx *)user_data, st, d1, d2);
}

static void ma_notify_cb(const ma_device_notification *n) {
    if (!n || !n->pDevice) return;
    StandaloneAudioCtx *ctx = (StandaloneAudioCtx *)n->pDevice->pUserData;
    if (!ctx) return;
    if (n->type == ma_device_notification_type_stopped
        || n->type == ma_device_notification_type_rerouted
        || n->type == ma_device_notification_type_interruption_began) {
        if (atomic_exchange_explicit(&ctx->monitor_armed, false, memory_order_acq_rel)) {
            fprintf(stderr, "[WARN] Audio device stopped/rerouted -> live monitoring disarmed for safety\n");
        }
    }
}

static void ma_data_cb(ma_device *dev, void *pOut, const void *pIn, ma_uint32 frameCount) {
    StandaloneAudioCtx *ctx = (StandaloneAudioCtx *)dev->pUserData;
    float *out = (float *)pOut;
    const float *in = (const float *)pIn;
    if (!ctx || !out) return;
    const uint32_t dev_out_ch = (dev->playback.channels > 0u) ? (uint32_t)dev->playback.channels : 2u;
    const uint32_t dev_in_ch = (uint32_t)dev->capture.channels;
    blood_sa_record_callback_frames(&ctx->stats, (uint32_t)frameCount);

    if (!atomic_load_explicit(&ctx->active, memory_order_acquire)
        || atomic_load_explicit(&ctx->faulted, memory_order_acquire)) {
        memset(out, 0, (size_t)frameCount * (size_t)dev_out_ch * sizeof(float));
        return;
    }

    BLOOD_RT_THREAD_ENTER();
    BloodFtzGuard ftz = blood_ftz_enter();

    BloodEventV1 evs[64];
    uint32_t ev_count = 0u;
    uint32_t r = atomic_load_explicit(&ctx->midi_r, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&ctx->midi_w, memory_order_acquire);
    while (r != w && ev_count < 64u) {
        StandaloneMidiMsg m = ctx->midi_q[r & (STANDALONE_MIDI_CAP - 1u)];
        r++;
        BloodEventV1 *e = &evs[ev_count++];
        memset(e, 0, sizeof(*e));
        e->kind = BLOOD_EVT_MIDI1;
        e->midi_bytes[0] = m.st;
        e->midi_bytes[1] = m.d1;
        e->midi_bytes[2] = m.d2;
    }
    atomic_store_explicit(&ctx->midi_r, r, memory_order_release);

    const bool cap_armed = ctx->stats.duplex_active
        && atomic_load_explicit(&ctx->monitor_armed, memory_order_acquire);
    const bool has_sc = (ctx->total_in_ch > ctx->main_in_ch);
    const uint32_t in_bus_cnt = (ctx->main_in_ch == 0u) ? 0u : (has_sc ? 2u : 1u);
    const uint32_t out_bus_cnt = (ctx->main_out_ch > 0u) ? 1u : 0u;
    const uint32_t out_bus_ch = (ctx->main_out_ch == 1u) ? 1u : ((ctx->main_out_ch >= 2u) ? 2u : 0u);

    ma_uint32 done = 0u;
    while (done < frameCount) {
        uint32_t n = (uint32_t)(frameCount - done);
        if (n > STANDALONE_CHUNK_MAX) n = STANDALONE_CHUNK_MAX;
        const float *in_chunk = (in && dev_in_ch > 0u) ? (in + (size_t)done * (size_t)dev_in_ch) : NULL;

        uint32_t main_bus_ch = 0u;
        if (ctx->main_in_ch > 0u && ctx->cfg.demo_tone && !ctx->stats.duplex_active) {
            static const double kNotes[8] = { 220.0, 261.6256, 329.6276, 391.9954, 440.0, 329.6276, 293.6648, 246.9417 };
            for (uint32_t i = 0u; i < n; ++i) {
                if ((ctx->demo_cnt % 18000u) == 0u) {
                    ctx->demo_freq = kNotes[ctx->demo_step & 7u];
                    ctx->demo_step++;
                    ctx->demo_env = 0.42f;
                }
                ctx->demo_cnt++;
                ctx->demo_phase += ctx->demo_freq / ctx->sample_rate;
                if (ctx->demo_phase >= 1.0) ctx->demo_phase -= 1.0;
                float s = (float)(2.0 * ctx->demo_phase - 1.0) * ctx->demo_env;
                ctx->in_l[i] = s;
                ctx->in_r[i] = (ctx->main_in_ch >= 2u) ? (s * 0.92f) : 0.0f;
                ctx->demo_env *= 0.99972f;
            }
            main_bus_ch = (ctx->main_in_ch == 1u) ? 1u : 2u;
        } else {
            main_bus_ch = blood_sa_deinterleave_capture(
                in_chunk, n, dev_in_ch, ctx->cfg.in_channel_0, ctx->main_in_ch,
                cap_armed, ctx->in_l, ctx->in_r
            );
        }
        if (has_sc) {
            memset(ctx->sc_l, 0, (size_t)n * sizeof(float));
            memset(ctx->sc_r, 0, (size_t)n * sizeof(float));
        }
        memset(ctx->out_l, 0, (size_t)n * sizeof(float));
        memset(ctx->out_r, 0, (size_t)n * sizeof(float));

        BloodInF32ChanV1 in_chs0[2] = { { ctx->in_l }, { ctx->in_r } };
        BloodInF32ChanV1 in_chs1[2] = { { ctx->sc_l }, { ctx->sc_r } };
        BloodAudioBusPtrsV1 in_buses[2] = {
            { (main_bus_ch > 0u) ? in_chs0 : NULL, NULL, NULL, NULL, main_bus_ch, 32u, 0u, 0u, 0u },
            { in_chs1, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u },
        };
        BloodOutF32ChanV1 out_chs[2] = { { ctx->out_l }, { ctx->out_r } };
        BloodAudioBusPtrsV1 out_bus = { NULL, (out_bus_ch > 0u) ? out_chs : NULL, NULL, NULL, out_bus_ch, 32u, 0u, 0u, 0u };
        BloodEventV1 out_evs[64];
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

        BloodTransportV1 tr;
        memset(&tr, 0, sizeof(tr));
        tr.flags = (1u << 0) | (1u << 1) | (1u << 4);
        tr.tempo_bpm = 120.0;
        tr.song_pos_beats = ((double)ctx->sample_pos / ctx->sample_rate) * (120.0 / 60.0);
        tr.tsig_num = 4u;
        tr.tsig_denom = 4u;

        BloodProcessV1 proc;
        memset(&proc, 0, sizeof(proc));
        proc.steady_time = ctx->sample_pos;
        proc.frames_count = n;
        proc.transport = &tr;
        proc.audio_input_count = in_bus_cnt;
        proc.audio_output_count = out_bus_cnt;
        proc.audio_inputs = (in_bus_cnt > 0u) ? in_buses : NULL;
        proc.audio_outputs = (out_bus_cnt > 0u) ? &out_bus : NULL;
        if (done == 0u && ev_count > 0u) {
            proc.in_events = evs;
            proc.in_event_count = ev_count;
        }
        proc.out_event_cap = 64u;
        proc.out_events = out_evs;
        proc.out_event_count = &out_ev;
        proc.out_sysex_used = &out_sx;
        proc.out_dropped_events = &out_drop;

        int32_t rc = blood_dsp_v1_process(ctx->handles.audio_handle, &proc);
        if (rc == BLOOD_TRAP_OR_FAULT || BLOOD_RT_LAST_TRAP_CODE() != 0) {
            blood_dsp_v1_unstrand_after_trap(ctx->handles.audio_handle);
            atomic_store_explicit(&ctx->faulted, true, memory_order_release);
            memset(out + (size_t)done * (size_t)dev_out_ch, 0, (size_t)(frameCount - done) * (size_t)dev_out_ch * sizeof(float));
            break;
        }
        const float *r_src = (out_bus_ch == 1u) ? ctx->out_l : ctx->out_r;
        blood_sa_interleave_playback(ctx->out_l, r_src, n, dev_out_ch, ctx->cfg.out_pair_0,
                                     out + (size_t)done * (size_t)dev_out_ch);
        ctx->sample_pos += (int64_t)n;
        done += n;
    }
    blood_ftz_leave(ftz);
}
#else
/* Hardware MIDI persistence & callbacks */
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
    if (!m || !buf || m->len + len > (uint64_t)m->cap) return -1;
    memcpy(m->data + m->len, buf, (size_t)len);
    m->len += (uint32_t)len;
    return (int64_t)len;
}

typedef struct HwMidiCtx {
    BloodMidiHwLinux *hw;
    uint64_t          shared_handle;
    pthread_mutex_t  *mu;
} HwMidiCtx;

static void on_gui_midi_hw(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    HwMidiCtx *c = (HwMidiCtx *)user_data;
    if (!c || !c->hw) return;
    uint32_t sel_port = 0u;
    pthread_mutex_lock(c->mu);
    int32_t ok = blood_dsp_v1_hw_get_selected_port(c->shared_handle, &sel_port);
    pthread_mutex_unlock(c->mu);
    if (ok > 0 && blood_midi_hw_linux_port_is_valid_hw(c->hw, sel_port)) {
        blood_midi_hw_linux_send_midi(c->hw, sel_port, st, d1, d2);
    }
}
#endif

static int run_headless_snapshot(BloodInstanceHandlesV1 *handles, const char *out_path, float scale) {
    uint32_t lw = 640u, lh = 400u;
    blood_dsp_v1_gui_size(handles->shared_handle, &lw, &lh);
    BloodDrawCmdV1 *cmds = (BloodDrawCmdV1 *)calloc(16384u, sizeof(BloodDrawCmdV1));
    BloodPathSegV1 *segs = (BloodPathSegV1 *)calloc(65536u, sizeof(BloodPathSegV1));
    uint8_t *text = (uint8_t *)calloc(65536u, 1);
    uint32_t cl = 0u, sl = 0u, tl = 0u, cur = 0u;
    blood_dsp_v1_gui_build_canvas(
        handles->shared_handle,
        cmds, 16384u, &cl, segs, 65536u, &sl, text, 65536u, &tl, &cur
    );
    BloodLinuxCanvasCtx *ctx = blood_linux_canvas_create();
    int rc = blood_linux_canvas_write_png(ctx, out_path, lw, lh, scale, cmds, cl, segs, sl, text, tl);
    blood_linux_canvas_destroy(ctx);
    free(cmds);
    free(segs);
    free(text);
    return (rc == 0) ? 0 : 1;
}

int main(int argc, char **argv) {
    const char *snapshot_path = NULL;
    float snapshot_scale = 2.0f;
    uint64_t quit_after_ms = 0ull;
    const char *file_path = NULL;
#ifndef BLOOD_STANDALONE_HW_MIDI
    BloodStandaloneAudioConfig audio_cfg;
    blood_sa_config_init(&audio_cfg, BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_MAIN_OUT_CH);
#endif

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) {
            snapshot_path = argv[++i];
        } else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
            snapshot_scale = (float)atof(argv[++i]);
            if (snapshot_scale <= 0.0f) snapshot_scale = 1.0f;
        } else if (strcmp(argv[i], "--quit-after-ms") == 0 && i + 1 < argc) {
            quit_after_ms = (uint64_t)strtoull(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
            file_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            fprintf(stderr, "Usage: %s [--snapshot <png>] [--scale <f>] [--quit-after-ms <ms>] [--file <path>]\n", argv[0]);
#ifndef BLOOD_STANDALONE_HW_MIDI
            blood_sa_print_audio_cli_help();
#endif
            return 0;
        }
#ifndef BLOOD_STANDALONE_HW_MIDI
        else {
            int prc = blood_sa_parse_arg(&audio_cfg, argc, (const char *const *)argv, &i);
            if (prc < 0) return 1;
        }
#endif
    }

#ifndef BLOOD_STANDALONE_HW_MIDI
    if (audio_cfg.list_devices) {
        return blood_sa_list_devices_ma();
    }
#endif

    signal(SIGINT, on_sig_quit);
    signal(SIGTERM, on_sig_quit);

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_module_init() != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
        return 1;
    }

    BloodInstanceHandlesV1 handles = {0};
    if (blood_dsp_v1_create(BLOOD_STANDALONE_PLUGIN_INDEX, &handles) != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_create failed\n");
        blood_dsp_v1_module_deinit();
        return 1;
    }

#ifndef BLOOD_PLUGIN_FILE_INPUT
    if (file_path) fprintf(stderr, "WARN: --file ignored: the plugin declares no file_types\n");
#endif

    if (snapshot_path) {
#ifdef BLOOD_PLUGIN_FILE_INPUT
        if (file_path) blood_ui_file_deliver_path(handles.shared_handle, file_path, "cli");
#endif
        int rc = run_headless_snapshot(&handles, snapshot_path, snapshot_scale);
        blood_dsp_v1_destroy(&handles);
        blood_dsp_v1_module_deinit();
        return rc;
    }

    pthread_mutex_t shared_mu = PTHREAD_MUTEX_INITIALIZER;

#ifdef BLOOD_STANDALONE_HW_MIDI
    {
        uint8_t *buf = (uint8_t *)malloc(512u * 1024u);
        uint32_t n = 0u;
        if (buf && blood_linux_load_app_state(BLOOD_STANDALONE_SLUG, buf, 512u * 1024u, &n) > 0 && n > 0u) {
            MemStreamBuf ms = { buf, n, 512u * 1024u, 0u };
            BloodStreamV1 st = { &ms, mem_stream_read, NULL };
            blood_dsp_v1_state_load(&handles, &st, 0u);
        }
        free(buf);
    }
    BloodMidiHwLinux *hw = blood_midi_hw_linux_create(BLOOD_STANDALONE_TITLE);
    if (hw) {
        uint8_t names[4096];
        uint32_t nlen = 0u;
        uint32_t pcnt = blood_midi_hw_linux_copy_port_names_nul(hw, names, sizeof(names), &nlen);
        blood_dsp_v1_hw_sync_ports(handles.shared_handle, pcnt, names, nlen);
    }
    HwMidiCtx hw_ctx = { hw, handles.shared_handle, &shared_mu };
    BloodClapGuiLinux *gui = blood_clap_gui_linux_create(
        handles.shared_handle, &shared_mu, BLOOD_STANDALONE_TITLE, on_gui_midi_hw, &hw_ctx
    );
#else
    StandaloneAudioCtx audio_ctx;
    memset(&audio_ctx, 0, sizeof(audio_ctx));
    audio_ctx.handles = handles;
    audio_ctx.cfg = audio_cfg;
    blood_sa_stats_reset(&audio_ctx.stats);
    audio_ctx.main_in_ch = audio_cfg.main_in_ch;
    audio_ctx.total_in_ch = audio_cfg.total_in_ch;
    audio_ctx.main_out_ch = audio_cfg.main_out_ch;
    audio_ctx.sample_rate = (double)audio_cfg.req_sample_rate;
    atomic_store_explicit(&audio_ctx.monitor_armed, audio_cfg.monitor_armed, memory_order_release);

    if (audio_cfg.live_input && audio_ctx.main_in_ch == 0u) {
        fprintf(stderr, "[WARN] --live-input ignored: plugin declares 0 audio input channels (instrument/MIDI)\n");
        audio_ctx.cfg.live_input = false;
        atomic_store_explicit(&audio_ctx.monitor_armed, false, memory_order_release);
    }

    ma_context ma_ctx;
    bool ma_ctx_ok = (ma_context_init(NULL, 0u, NULL, &ma_ctx) == MA_SUCCESS);
    ma_device_id in_id, out_id;
    bool has_in_id = false, has_out_id = false;
    uint32_t max_in_ch = 2u, max_out_ch = 2u;
    bool want_duplex = (audio_ctx.main_in_ch > 0u && audio_ctx.cfg.live_input);
    if (ma_ctx_ok) {
        (void)blood_sa_resolve_device_ma(&ma_ctx, false, audio_ctx.cfg.out_device_query, &out_id, &has_out_id,
                                         audio_ctx.stats.out_device_name, sizeof(audio_ctx.stats.out_device_name), &max_out_ch);
        if (want_duplex) {
            if (!blood_sa_resolve_device_ma(&ma_ctx, true, audio_ctx.cfg.in_device_query, &in_id, &has_in_id,
                                            audio_ctx.stats.in_device_name, sizeof(audio_ctx.stats.in_device_name), &max_in_ch)) {
                fprintf(stderr, "[WARN] Capture interface unavailable; continuing with playback-only (no fallback test tone)\n");
                want_duplex = false;
                atomic_store_explicit(&audio_ctx.monitor_armed, false, memory_order_release);
            }
        }
    }

    ma_device_config cfg = ma_device_config_init(want_duplex ? ma_device_type_duplex : ma_device_type_playback);
    cfg.sampleRate = audio_ctx.cfg.req_sample_rate;
    cfg.periodSizeInFrames = audio_ctx.cfg.req_period_frames;
    cfg.playback.format = ma_format_f32;
    uint32_t want_out_ch = (audio_ctx.cfg.out_pair_0 + 2u > 2u) ? (audio_ctx.cfg.out_pair_0 + 2u) : 2u;
    if (max_out_ch > 0u && want_out_ch > max_out_ch) want_out_ch = max_out_ch;
    cfg.playback.channels = want_out_ch;
    if (has_out_id) cfg.playback.pDeviceID = &out_id;
    if (want_duplex) {
        cfg.capture.format = ma_format_f32;
        uint32_t want_in_ch = audio_ctx.cfg.in_channel_0 + 1u;
        if (audio_ctx.main_in_ch > want_in_ch) want_in_ch = audio_ctx.main_in_ch;
        if (max_in_ch > 0u && want_in_ch > max_in_ch) want_in_ch = max_in_ch;
        cfg.capture.channels = (want_in_ch > 0u) ? want_in_ch : 1u;
        if (has_in_id) cfg.capture.pDeviceID = &in_id;
    }
    cfg.dataCallback = ma_data_cb;
    cfg.notificationCallback = ma_notify_cb;
    cfg.pUserData = &audio_ctx;

    ma_device dev;
    bool audio_started = false;
    if (ma_device_init(ma_ctx_ok ? &ma_ctx : NULL, &cfg, &dev) == MA_SUCCESS) {
        audio_ctx.sample_rate = (dev.sampleRate > 0u) ? (double)dev.sampleRate : (double)audio_ctx.cfg.req_sample_rate;
        audio_ctx.stats.actual_sample_rate = dev.sampleRate;
        audio_ctx.stats.actual_playback_period = dev.playback.internalPeriodSizeInFrames;
        audio_ctx.stats.actual_capture_period = want_duplex ? dev.capture.internalPeriodSizeInFrames : 0u;
        audio_ctx.stats.actual_playback_ch = dev.playback.channels;
        audio_ctx.stats.actual_capture_ch = want_duplex ? dev.capture.channels : 0u;
        audio_ctx.stats.duplex_active = want_duplex;
        BloodChannelPairConfigV1 layout = { audio_ctx.main_in_ch, audio_ctx.main_out_ch };
        blood_dsp_v1_activate(&handles, audio_ctx.sample_rate, 1u, STANDALONE_CHUNK_MAX, &layout);
        atomic_store_explicit(&audio_ctx.active, true, memory_order_release);
        if (ma_device_start(&dev) == MA_SUCCESS) {
            audio_started = true;
            blood_sa_log_negotiated_ma(&audio_ctx.cfg, &audio_ctx.stats);
        } else {
            ma_device_uninit(&dev);
        }
    } else {
        fprintf(stderr, "[WARN] Audio device init failed (requested %u Hz / %u frames); continuing headless audio\n",
                (unsigned)audio_ctx.cfg.req_sample_rate, (unsigned)audio_ctx.cfg.req_period_frames);
        BloodChannelPairConfigV1 layout = { audio_ctx.main_in_ch, audio_ctx.main_out_ch };
        blood_dsp_v1_activate(&handles, audio_ctx.sample_rate, 1u, STANDALONE_CHUNK_MAX, &layout);
    }

    BloodClapGuiLinux *gui = blood_clap_gui_linux_create(
        handles.shared_handle, &shared_mu, BLOOD_STANDALONE_TITLE, on_gui_midi_audio, &audio_ctx
    );
#endif

    if (!gui) {
        fprintf(stderr, "ERROR: failed to create Linux GUI\n");
        return 1;
    }

#ifdef BLOOD_PLUGIN_FILE_INPUT
    /* After activation, so the plugin knows the sample rate; before the editor thread starts. */
    if (file_path) blood_ui_file_deliver_path(handles.shared_handle, file_path, "cli");
#endif

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "ERROR: XOpenDisplay(NULL) failed (set DISPLAY or pass --snapshot)\n");
        blood_clap_gui_linux_destroy(gui);
        return 1;
    }

    uint32_t lw = 640u, lh = 400u;
    blood_clap_gui_linux_get_size(gui, &lw, &lh);
    int screen = DefaultScreen(dpy);
    Window top = XCreateSimpleWindow(
        dpy, RootWindow(dpy, screen), 60, 60, lw, lh, 0,
        BlackPixel(dpy, screen), BlackPixel(dpy, screen)
    );
    XSelectInput(dpy, top, StructureNotifyMask | KeyPressMask);
    XStoreName(dpy, top, BLOOD_STANDALONE_TITLE);
    Atom net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom utf8_str = XInternAtom(dpy, "UTF8_STRING", False);
    XChangeProperty(dpy, top, net_wm_name, utf8_str, 8, PropModeReplace,
                    (const unsigned char *)BLOOD_STANDALONE_TITLE, (int)strlen(BLOOD_STANDALONE_TITLE));
    Atom wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, top, &wm_delete, 1);
#ifdef BLOOD_LINUX_HAS_EMBEDDED_ICON
    linux_set_net_wm_icon(dpy, top);
#endif
    XMapRaised(dpy, top);
    XSync(dpy, False);

    if (!blood_clap_gui_linux_set_parent(gui, (unsigned long)top)) {
        fprintf(stderr, "ERROR: failed to attach Blood GUI to top-level X11 window\n");
        XDestroyWindow(dpy, top);
        XCloseDisplay(dpy);
        blood_clap_gui_linux_destroy(gui);
        return 1;
    }

    uint64_t start_ms = monotonic_ms();
    uint64_t last_tick_ms = start_ms;
    bool running = true;

    while (running && !g_sig_quit) {
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == ClientMessage && (Atom)ev.xclient.data.l[0] == wm_delete) {
                running = false;
            } else if (ev.type == ConfigureNotify) {
                if (ev.xconfigure.width > 0 && ev.xconfigure.height > 0) {
                    blood_clap_gui_linux_set_size(
                        gui, (uint32_t)ev.xconfigure.width, (uint32_t)ev.xconfigure.height
                    );
                }
            }
        }

        uint64_t now = monotonic_ms();
        if (quit_after_ms > 0ull && (now - start_ms) >= quit_after_ms) {
            running = false;
            break;
        }

#ifdef BLOOD_STANDALONE_HW_MIDI
        if (hw) {
            if (blood_midi_hw_linux_ports_dirty(hw)) {
                blood_midi_hw_linux_refresh_ports(hw);
                uint8_t names[4096];
                uint32_t nlen = 0u;
                uint32_t pcnt = blood_midi_hw_linux_copy_port_names_nul(hw, names, sizeof(names), &nlen);
                pthread_mutex_lock(&shared_mu);
                blood_dsp_v1_hw_sync_ports(handles.shared_handle, pcnt, names, nlen);
                pthread_mutex_unlock(&shared_mu);
            }
            uint8_t rx_syx[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
            uint32_t rx_len = 0u;
            while (blood_midi_hw_linux_pop_rx_sysex(hw, rx_syx, sizeof(rx_syx), &rx_len) > 0 && rx_len > 0u) {
                pthread_mutex_lock(&shared_mu);
                blood_dsp_v1_hw_push_rx_sysex(handles.shared_handle, rx_syx, rx_len);
                pthread_mutex_unlock(&shared_mu);
            }
            uint32_t sel_port = 0u;
            pthread_mutex_lock(&shared_mu);
            bool has_sel = (blood_dsp_v1_hw_get_selected_port(handles.shared_handle, &sel_port) > 0);
            pthread_mutex_unlock(&shared_mu);
            if (has_sel) {
                uint8_t st = 0u, d1 = 0u, d2 = 0u;
                while (blood_midi_hw_linux_pop_rx_midi(hw, sel_port, &st, &d1, &d2) > 0) {
                    pthread_mutex_lock(&shared_mu);
                    blood_dsp_v1_hw_push_rx_midi(handles.shared_handle, st, d1, d2);
                    pthread_mutex_unlock(&shared_mu);
                }
            }
            uint32_t dt_ms = (now > last_tick_ms) ? (uint32_t)(now - last_tick_ms) : 16u;
            if (dt_ms > 100u) dt_ms = 100u;
            last_tick_ms = now;
            pthread_mutex_lock(&shared_mu);
            blood_dsp_v1_hw_tick(handles.shared_handle, dt_ms);
            uint8_t tx_syx[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
            uint32_t tx_len = 0u;
            while (blood_dsp_v1_hw_pop_tx_sysex(handles.shared_handle, tx_syx, sizeof(tx_syx), &tx_len) > 0 && tx_len > 0u) {
                if (has_sel && blood_midi_hw_linux_port_is_valid_hw(hw, sel_port)) {
                    blood_midi_hw_linux_send_sysex(hw, sel_port, tx_syx, tx_len);
                }
            }
            uint32_t fact = BLOOD_FILE_ACTION_NONE;
            int32_t fpop = blood_dsp_v1_hw_pop_file_action(handles.shared_handle, &fact);
            pthread_mutex_unlock(&shared_mu);
            if (fpop > 0 && fact != BLOOD_FILE_ACTION_NONE) {
                if (fact == BLOOD_FILE_ACTION_IMPORT_SYX) {
                    uint8_t ibuf[65536];
                    uint32_t ilen = 0u;
                    if (blood_linux_open_syx_file(ibuf, sizeof(ibuf), &ilen) > 0 && ilen > 0u) {
                        pthread_mutex_lock(&shared_mu);
                        blood_dsp_v1_hw_apply_imported_syx(handles.shared_handle, ibuf, ilen);
                        pthread_mutex_unlock(&shared_mu);
                    }
                } else if (fact == BLOOD_FILE_ACTION_EXPORT_SYX || fact == BLOOD_FILE_ACTION_BACKUP_BANK) {
                    uint8_t ebuf[65536];
                    uint32_t elen = 0u;
                    pthread_mutex_lock(&shared_mu);
                    int32_t ok = blood_dsp_v1_hw_build_export_syx(
                        handles.shared_handle, fact, ebuf, sizeof(ebuf), &elen
                    );
                    pthread_mutex_unlock(&shared_mu);
                    if (ok > 0 && elen > 0u) {
                        const char *def_name = (fact == BLOOD_FILE_ACTION_BACKUP_BANK) ? "bank.syx" : "patch.syx";
                        blood_linux_save_syx_file(def_name, ebuf, elen);
                    }
                }
            }
        }
#else
        (void)last_tick_ms;
#endif

        struct timespec ts = { 0, 16 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }

    blood_clap_gui_linux_destroy(gui);
    XDestroyWindow(dpy, top);
    XCloseDisplay(dpy);

#ifdef BLOOD_STANDALONE_HW_MIDI
    {
        uint8_t *buf = (uint8_t *)malloc(512u * 1024u);
        if (buf) {
            MemStreamBuf ms = { buf, 0u, 512u * 1024u, 0u };
            BloodStreamV1 st = { &ms, NULL, mem_stream_write };
            if (blood_dsp_v1_state_save(handles.shared_handle, &st, 0u) == BLOOD_OK && ms.len > 0u) {
                blood_linux_save_app_state(BLOOD_STANDALONE_SLUG, ms.data, ms.len);
            }
            free(buf);
        }
    }
    if (hw) blood_midi_hw_linux_destroy(hw);
#else
    atomic_store_explicit(&audio_ctx.active, false, memory_order_release);
    if (audio_started) ma_device_uninit(&dev);
    if (ma_ctx_ok) ma_context_uninit(&ma_ctx);
    blood_dsp_v1_deactivate(&handles);
#endif

    blood_dsp_v1_destroy(&handles);
    blood_dsp_v1_module_deinit();
    pthread_mutex_destroy(&shared_mu);
    return 0;
}

#endif /* __linux__ */
