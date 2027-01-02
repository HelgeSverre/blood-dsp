/*
 * Blood DSP — Plugin-Agnostic Windows Direct2D/DirectWrite GUI Standalone Host
 *
 * Reuses `shims/clap_entry/blood_clap_gui_win32.cpp` + `shims/ui_native/blood_ui_win32.cpp`
 * (Direct2D + DirectWrite embedded OFL fonts + Per-Monitor V2 DPI + UIA accessibility) inside
 * a top-level Win32 window with embedded resource icon (`MAKEINTRESOURCEW(1)`).
 *
 * Two operating modes via compile flags:
 *   1. Audio / Instrument / FX (default):
 *      Live WASAPI stereo I/O via `miniaudio` (48 kHz / 256 frames, `BloodFtzGuard`),
 *      lock-free RT MIDI ring fed by GUI keybed (`blood_dsp_v1_gui_pop_midi`).
 *   2. Hardware MIDI Editor (`-DBLOOD_STANDALONE_HW_MIDI=1`):
 *      Zero audio device opened; bidirectional WinMM short MIDI + SysEx I/O via
 *      `blood_midi_hw_win32.c`, native `.syx` dialogs, and `%APPDATA%\Blood DSP\<slug>.bdsp`.
 *
 * CLI flags:
 *   --quit-after-ms <N>    Open live Win32 Direct2D window, run for N ms, and exit cleanly
 *   --file <path>          Hand a file to the plugin at startup, as a drop or the open dialog would
 *                          (plugins with "file_types"; BLOOD_FILE_LOG=1 prints the result to stderr)
 *
 * Test actions, run in order about half a second after the window opens, 250 ms apart:
 *   --click <x,y>          Left click at logical editor coordinates
 *   --drop <path>          Post WM_DROPFILES with this file to the editor window
 *   --ole-drop <path>      Drop this file through the editor's registered IDropTarget
 */

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "blood_clap_gui_win32.h"
#include "blood_dsp_ui_v1.h"
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"
#include "blood_ui_file.h"

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#if defined(_MSC_VER)
#pragma comment(lib, "shell32.lib") /* CommandLineToArgvW */
#endif
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifdef BLOOD_STANDALONE_HW_MIDI
#include "blood_midi_hw_win32.h"
#else
#if defined(_MSC_VER)
#pragma warning(push, 0)
#elif defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"
#include "blood_standalone_audio.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#elif defined(__clang__) || defined(__GNUC__)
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

#define STANDALONE_TIMER_ID 202u

static std::wstring utf8_to_wide(const char *s) {
    if (!s || !*s) return L"Blood DSP";
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    if (n <= 0) return L"Blood DSP";
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, -1, &out[0], n);
    if (!out.empty() && out.back() == L'\0') out.pop_back();
    return out;
}

#ifndef BLOOD_STANDALONE_HW_MIDI
#define STANDALONE_MIDI_CAP 256u
#define STANDALONE_CHUNK_MAX 2048u
struct StandaloneMidiMsg {
    uint8_t st, d1, d2, pad;
};

struct StandaloneAudioCtx {
    BloodInstanceHandlesV1     handles;
    BloodStandaloneAudioConfig cfg;
    BloodStandaloneAudioStats  stats;
    double                     sample_rate;
    uint32_t                   main_in_ch;
    uint32_t                   total_in_ch;
    uint32_t                   main_out_ch;
    std::atomic<bool>          active;
    std::atomic<bool>          faulted;
    std::atomic<bool>          monitor_armed;
    std::atomic<uint32_t>      midi_r;
    std::atomic<uint32_t>      midi_w;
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
};

static void standalone_push_midi(StandaloneAudioCtx *ctx, uint8_t st, uint8_t d1, uint8_t d2) {
    if (!ctx) return;
    uint32_t w = ctx->midi_w.load(std::memory_order_relaxed);
    uint32_t r = ctx->midi_r.load(std::memory_order_acquire);
    if ((w - r) >= STANDALONE_MIDI_CAP) return;
    ctx->midi_q[w & (STANDALONE_MIDI_CAP - 1u)] = StandaloneMidiMsg{ st, d1, d2, 0u };
    ctx->midi_w.store(w + 1u, std::memory_order_release);
}

static void on_gui_midi_audio(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    standalone_push_midi(static_cast<StandaloneAudioCtx *>(user_data), st, d1, d2);
}

static void ma_notify_cb(const ma_device_notification *n) {
    if (!n || !n->pDevice) return;
    StandaloneAudioCtx *ctx = static_cast<StandaloneAudioCtx *>(n->pDevice->pUserData);
    if (!ctx) return;
    if (n->type == ma_device_notification_type_stopped
        || n->type == ma_device_notification_type_rerouted
        || n->type == ma_device_notification_type_interruption_began) {
        if (ctx->monitor_armed.exchange(false, std::memory_order_acq_rel)) {
            std::fprintf(stderr, "[WARN] Audio device stopped/rerouted -> live monitoring disarmed for safety\n");
        }
    }
}

static void ma_data_cb(ma_device *dev, void *pOut, const void *pIn, ma_uint32 frameCount) {
    StandaloneAudioCtx *ctx = static_cast<StandaloneAudioCtx *>(dev->pUserData);
    float *out = static_cast<float *>(pOut);
    const float *in = static_cast<const float *>(pIn);
    if (!ctx || !out) return;
    const uint32_t dev_out_ch = (dev->playback.channels > 0u) ? (uint32_t)dev->playback.channels : 2u;
    const uint32_t dev_in_ch = (uint32_t)dev->capture.channels;
    blood_sa_record_callback_frames(&ctx->stats, (uint32_t)frameCount);

    if (!ctx->active.load(std::memory_order_acquire) || ctx->faulted.load(std::memory_order_acquire)) {
        std::memset(out, 0, (size_t)frameCount * (size_t)dev_out_ch * sizeof(float));
        return;
    }

    BLOOD_RT_THREAD_ENTER();
    BloodFtzGuard ftz = blood_ftz_enter();

    BloodEventV1 evs[64];
    uint32_t ev_count = 0u;
    uint32_t r = ctx->midi_r.load(std::memory_order_relaxed);
    uint32_t w = ctx->midi_w.load(std::memory_order_acquire);
    while (r != w && ev_count < 64u) {
        StandaloneMidiMsg m = ctx->midi_q[r & (STANDALONE_MIDI_CAP - 1u)];
        r++;
        BloodEventV1 *e = &evs[ev_count++];
        std::memset(e, 0, sizeof(*e));
        e->kind = BLOOD_EVT_MIDI1;
        e->midi_bytes[0] = m.st;
        e->midi_bytes[1] = m.d1;
        e->midi_bytes[2] = m.d2;
    }
    ctx->midi_r.store(r, std::memory_order_release);

    const bool cap_armed = ctx->stats.duplex_active && ctx->monitor_armed.load(std::memory_order_acquire);
    const bool has_sc = (ctx->total_in_ch > ctx->main_in_ch);
    const uint32_t in_bus_cnt = (ctx->main_in_ch == 0u) ? 0u : (has_sc ? 2u : 1u);
    const uint32_t out_bus_cnt = (ctx->main_out_ch > 0u) ? 1u : 0u;
    const uint32_t out_bus_ch = (ctx->main_out_ch == 1u) ? 1u : ((ctx->main_out_ch >= 2u) ? 2u : 0u);

    ma_uint32 done = 0u;
    while (done < frameCount) {
        uint32_t n = (uint32_t)(frameCount - done);
        if (n > STANDALONE_CHUNK_MAX) n = STANDALONE_CHUNK_MAX;
        const float *in_chunk = (in && dev_in_ch > 0u) ? (in + (size_t)done * (size_t)dev_in_ch) : nullptr;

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
            std::memset(ctx->sc_l, 0, (size_t)n * sizeof(float));
            std::memset(ctx->sc_r, 0, (size_t)n * sizeof(float));
        }
        std::memset(ctx->out_l, 0, (size_t)n * sizeof(float));
        std::memset(ctx->out_r, 0, (size_t)n * sizeof(float));

        BloodInF32ChanV1 in_chs0[2] = { { ctx->in_l }, { ctx->in_r } };
        BloodInF32ChanV1 in_chs1[2] = { { ctx->sc_l }, { ctx->sc_r } };
        BloodAudioBusPtrsV1 in_buses[2]{};
        in_buses[0].in_f32 = (main_bus_ch > 0u) ? in_chs0 : nullptr;
        in_buses[0].channel_count = main_bus_ch;
        in_buses[0].sample_bits = 32u;
        in_buses[1].in_f32 = in_chs1;
        in_buses[1].channel_count = 2u;
        in_buses[1].sample_bits = 32u;

        BloodOutF32ChanV1 out_chs[2] = { { ctx->out_l }, { ctx->out_r } };
        BloodAudioBusPtrsV1 out_bus{};
        out_bus.out_f32 = (out_bus_ch > 0u) ? out_chs : nullptr;
        out_bus.channel_count = out_bus_ch;
        out_bus.sample_bits = 32u;
        BloodEventV1 out_evs[64];
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

        BloodTransportV1 tr{};
        tr.flags = (1u << 0) | (1u << 1) | (1u << 4);
        tr.tempo_bpm = 120.0;
        tr.song_pos_beats = ((double)ctx->sample_pos / ctx->sample_rate) * (120.0 / 60.0);
        tr.tsig_num = 4u;
        tr.tsig_denom = 4u;

        BloodProcessV1 proc{};
        proc.steady_time = ctx->sample_pos;
        proc.frames_count = n;
        proc.transport = &tr;
        proc.audio_input_count = in_bus_cnt;
        proc.audio_output_count = out_bus_cnt;
        proc.audio_inputs = (in_bus_cnt > 0u) ? in_buses : nullptr;
        proc.audio_outputs = (out_bus_cnt > 0u) ? &out_bus : nullptr;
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
            ctx->faulted.store(true, std::memory_order_release);
            std::memset(out + (size_t)done * (size_t)dev_out_ch, 0, (size_t)(frameCount - done) * (size_t)dev_out_ch * sizeof(float));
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
struct MemStreamBuf {
    uint8_t *data;
    uint32_t len;
    uint32_t cap;
    uint32_t pos;
};

static int64_t mem_stream_read(void *ctx, uint8_t *buf, uint64_t cap) {
    MemStreamBuf *m = static_cast<MemStreamBuf *>(ctx);
    if (!m || !buf || m->pos >= m->len) return 0;
    uint32_t avail = m->len - m->pos;
    uint32_t n = (cap < (uint64_t)avail) ? (uint32_t)cap : avail;
    std::memcpy(buf, m->data + m->pos, n);
    m->pos += n;
    return (int64_t)n;
}

static int64_t mem_stream_write(void *ctx, const uint8_t *buf, uint64_t len) {
    MemStreamBuf *m = static_cast<MemStreamBuf *>(ctx);
    if (!m || !buf || m->len + len > (uint64_t)m->cap) return -1;
    std::memcpy(m->data + m->len, buf, (size_t)len);
    m->len += (uint32_t)len;
    return (int64_t)len;
}

struct HwMidiCtx {
    BloodMidiHwWin   *hw;
    uint64_t          shared_handle;
    CRITICAL_SECTION *cs;
};

static void on_gui_midi_hw(void *user_data, uint8_t st, uint8_t d1, uint8_t d2) {
    HwMidiCtx *c = static_cast<HwMidiCtx *>(user_data);
    if (!c || !c->hw) return;
    uint32_t sel_port = 0u;
    EnterCriticalSection(c->cs);
    int32_t ok = blood_dsp_v1_hw_get_selected_port(c->shared_handle, &sel_port);
    LeaveCriticalSection(c->cs);
    if (ok > 0 && blood_midi_hw_win_port_is_valid_hw(c->hw, sel_port)) {
        blood_midi_hw_win_send_midi(c->hw, sel_port, st, d1, d2);
    }
}
#endif

#define STANDALONE_MAX_ACTIONS 16

struct WinStandaloneAction {
    int   kind; /* BLOOD_CLAP_GUI_TEST_* */
    float x, y;
    char  path[2048];
};

struct WinStandaloneApp {
    WinStandaloneAction    actions[STANDALONE_MAX_ACTIONS];
    int                    action_count;
    int                    action_next;
    ULONGLONG              next_action_ms;
    BloodInstanceHandlesV1 handles;
    CRITICAL_SECTION       shared_cs;
    BloodClapGuiWin       *gui;
    ULONGLONG              start_ms;
    ULONGLONG              last_tick_ms;
    ULONGLONG              quit_after_ms;
#ifdef BLOOD_STANDALONE_HW_MIDI
    BloodMidiHwWin        *hw;
#endif
};

static LRESULT CALLBACK win_standalone_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinStandaloneApp *app = reinterpret_cast<WinStandaloneApp *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_SIZE:
            if (app && app->gui) {
                uint32_t w = (uint32_t)LOWORD(lp);
                uint32_t h = (uint32_t)HIWORD(lp);
                if (w > 0u && h > 0u) {
                    blood_clap_gui_win_set_size(app->gui, w, h);
                }
            }
            return 0;

        case WM_TIMER:
            if (app && wp == STANDALONE_TIMER_ID) {
                ULONGLONG now = GetTickCount64();
                if (app->gui && app->action_next < app->action_count && now >= app->next_action_ms) {
                    const WinStandaloneAction *act = &app->actions[app->action_next++];
                    app->next_action_ms = now + 250ull;
                    blood_clap_gui_win_test_action(app->gui, act->kind, act->path, act->x, act->y);
                }
                if (app->quit_after_ms > 0ull && (now - app->start_ms) >= app->quit_after_ms) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                }

#ifdef BLOOD_STANDALONE_HW_MIDI
                if (app->hw) {
                    if (blood_midi_hw_win_ports_dirty(app->hw)) {
                        blood_midi_hw_win_refresh_ports(app->hw);
                        uint8_t names[4096];
                        uint32_t nlen = 0u;
                        uint32_t pcnt = blood_midi_hw_win_copy_port_names_nul(app->hw, names, sizeof(names), &nlen);
                        EnterCriticalSection(&app->shared_cs);
                        blood_dsp_v1_hw_sync_ports(app->handles.shared_handle, pcnt, names, nlen);
                        LeaveCriticalSection(&app->shared_cs);
                    }
                    uint8_t rx_syx[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
                    uint32_t rx_len = 0u;
                    while (blood_midi_hw_win_pop_rx_sysex(app->hw, rx_syx, sizeof(rx_syx), &rx_len) > 0 && rx_len > 0u) {
                        EnterCriticalSection(&app->shared_cs);
                        blood_dsp_v1_hw_push_rx_sysex(app->handles.shared_handle, rx_syx, rx_len);
                        LeaveCriticalSection(&app->shared_cs);
                    }
                    uint32_t sel_port = 0u;
                    EnterCriticalSection(&app->shared_cs);
                    bool has_sel = (blood_dsp_v1_hw_get_selected_port(app->handles.shared_handle, &sel_port) > 0);
                    LeaveCriticalSection(&app->shared_cs);
                    if (has_sel) {
                        uint8_t st = 0u, d1 = 0u, d2 = 0u;
                        while (blood_midi_hw_win_pop_rx_midi(app->hw, sel_port, &st, &d1, &d2) > 0) {
                            EnterCriticalSection(&app->shared_cs);
                            blood_dsp_v1_hw_push_rx_midi(app->handles.shared_handle, st, d1, d2);
                            LeaveCriticalSection(&app->shared_cs);
                        }
                    }
                    uint32_t dt_ms = (now > app->last_tick_ms) ? (uint32_t)(now - app->last_tick_ms) : 16u;
                    if (dt_ms > 100u) dt_ms = 100u;
                    app->last_tick_ms = now;
                    EnterCriticalSection(&app->shared_cs);
                    blood_dsp_v1_hw_tick(app->handles.shared_handle, dt_ms);
                    uint8_t tx_syx[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
                    uint32_t tx_len = 0u;
                    while (blood_dsp_v1_hw_pop_tx_sysex(app->handles.shared_handle, tx_syx, sizeof(tx_syx), &tx_len) > 0 && tx_len > 0u) {
                        if (has_sel && blood_midi_hw_win_port_is_valid_hw(app->hw, sel_port)) {
                            blood_midi_hw_win_send_sysex(app->hw, sel_port, tx_syx, tx_len);
                        }
                    }
                    uint32_t fact = BLOOD_FILE_ACTION_NONE;
                    int32_t fpop = blood_dsp_v1_hw_pop_file_action(app->handles.shared_handle, &fact);
                    LeaveCriticalSection(&app->shared_cs);
                    if (fpop > 0 && fact != BLOOD_FILE_ACTION_NONE) {
                        if (fact == BLOOD_FILE_ACTION_IMPORT_SYX) {
                            uint8_t ibuf[65536];
                            uint32_t ilen = 0u;
                            if (blood_win_open_syx_file(ibuf, sizeof(ibuf), &ilen) > 0 && ilen > 0u) {
                                EnterCriticalSection(&app->shared_cs);
                                blood_dsp_v1_hw_apply_imported_syx(app->handles.shared_handle, ibuf, ilen);
                                LeaveCriticalSection(&app->shared_cs);
                            }
                        } else if (fact == BLOOD_FILE_ACTION_EXPORT_SYX || fact == BLOOD_FILE_ACTION_BACKUP_BANK) {
                            uint8_t ebuf[65536];
                            uint32_t elen = 0u;
                            EnterCriticalSection(&app->shared_cs);
                            int32_t ok = blood_dsp_v1_hw_build_export_syx(
                                app->handles.shared_handle, fact, ebuf, sizeof(ebuf), &elen
                            );
                            LeaveCriticalSection(&app->shared_cs);
                            if (ok > 0 && elen > 0u) {
                                const char *def_name = (fact == BLOOD_FILE_ACTION_BACKUP_BANK) ? "bank.syx" : "patch.syx";
                                blood_win_save_syx_file(def_name, ebuf, elen);
                            }
                        }
                    }
                }
#endif
            }
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, STANDALONE_TIMER_ID);
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

static std::string wide_to_utf8(const wchar_t *w) {
    if (!w || !w[0]) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &out[0], n, nullptr, nullptr);
    out.resize((size_t)n - 1u);
    return out;
}

int main(int, char **) {
    ULONGLONG quit_after_ms = 0ull;
    std::string file_path;
    WinStandaloneAction actions[STANDALONE_MAX_ACTIONS];
    int action_count = 0;
    std::memset(actions, 0, sizeof(actions));
#ifndef BLOOD_STANDALONE_HW_MIDI
    BloodStandaloneAudioConfig audio_cfg;
    blood_sa_config_init(&audio_cfg, BLOOD_STANDALONE_MAIN_IN_CH, BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_MAIN_OUT_CH);
#endif

    /* The wide command line, so paths outside the ANSI code page survive. */
    int wargc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::string> u8_args;
    std::vector<const char *> u8_ptrs;
    for (int i = 0; wargv && i < wargc; ++i) u8_args.push_back(wide_to_utf8(wargv[i]));
    for (auto &s : u8_args) u8_ptrs.push_back(s.c_str());
    for (int i = 1; i < (int)u8_args.size(); ++i) {
        const std::string &arg = u8_args[(size_t)i];
        bool has_val = (i + 1 < (int)u8_args.size());
        const std::string val = has_val ? u8_args[(size_t)(i + 1)] : std::string();
        if (arg == "--quit-after-ms" && has_val) {
            quit_after_ms = (ULONGLONG)std::strtoull(val.c_str(), nullptr, 10);
            ++i;
        } else if (arg == "--file" && has_val) {
            file_path = val;
            ++i;
        } else if ((arg == "--drop" || arg == "--ole-drop" || arg == "--click") && has_val) {
            if (action_count < STANDALONE_MAX_ACTIONS) {
                WinStandaloneAction *act = &actions[action_count];
                if (arg == "--click") {
                    act->kind = BLOOD_CLAP_GUI_TEST_CLICK;
                    if (std::sscanf(val.c_str(), "%f,%f", &act->x, &act->y) == 2) ++action_count;
                } else if (val.size() < sizeof(act->path)) {
                    act->kind = (arg == "--drop") ? BLOOD_CLAP_GUI_TEST_WM_DROPFILES : BLOOD_CLAP_GUI_TEST_OLE_DROP;
                    std::memcpy(act->path, val.c_str(), val.size() + 1u);
                    ++action_count;
                }
            }
            ++i;
        } else if (arg == "--help" || arg == "-h") {
            std::fprintf(stderr, "Usage: %s [--quit-after-ms <ms>] [--file <path>]\n",
                         u8_ptrs.empty() ? "standalone" : u8_ptrs[0]);
#ifndef BLOOD_STANDALONE_HW_MIDI
            blood_sa_print_audio_cli_help();
#endif
            if (wargv) LocalFree(wargv);
            return 0;
        }
#ifndef BLOOD_STANDALONE_HW_MIDI
        else {
            int prc = blood_sa_parse_arg(&audio_cfg, (int)u8_ptrs.size(), u8_ptrs.data(), &i);
            if (prc < 0) {
                if (wargv) LocalFree(wargv);
                return 1;
            }
        }
#endif
    }
    if (wargv) LocalFree(wargv);

#ifndef BLOOD_STANDALONE_HW_MIDI
    if (audio_cfg.list_devices) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        int rc = blood_sa_list_devices_ma();
        CoUninitialize();
        return rc;
    }
#endif

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_module_init() != BLOOD_OK) {
        std::fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
        CoUninitialize();
        return 1;
    }

    WinStandaloneApp *app = new WinStandaloneApp();
    std::memset(app, 0, sizeof(*app));
    InitializeCriticalSection(&app->shared_cs);
    app->start_ms = GetTickCount64();
    app->last_tick_ms = app->start_ms;
    app->quit_after_ms = quit_after_ms;

    if (blood_dsp_v1_create(BLOOD_STANDALONE_PLUGIN_INDEX, &app->handles) != BLOOD_OK) {
        std::fprintf(stderr, "ERROR: blood_dsp_v1_create failed\n");
        DeleteCriticalSection(&app->shared_cs);
        delete app;
        blood_dsp_v1_module_deinit();
        CoUninitialize();
        return 1;
    }

#ifdef BLOOD_STANDALONE_HW_MIDI
    {
        uint8_t *buf = static_cast<uint8_t *>(std::malloc(512u * 1024u));
        uint32_t n = 0u;
        if (buf && blood_win_load_app_state(BLOOD_STANDALONE_SLUG, buf, 512u * 1024u, &n) > 0 && n > 0u) {
            MemStreamBuf ms{ buf, n, 512u * 1024u, 0u };
            BloodStreamV1 st{ &ms, mem_stream_read, nullptr };
            blood_dsp_v1_state_load(&app->handles, &st, 0u);
        }
        std::free(buf);
    }
    app->hw = blood_midi_hw_win_create(BLOOD_STANDALONE_TITLE);
    if (app->hw) {
        uint8_t names[4096];
        uint32_t nlen = 0u;
        uint32_t pcnt = blood_midi_hw_win_copy_port_names_nul(app->hw, names, sizeof(names), &nlen);
        blood_dsp_v1_hw_sync_ports(app->handles.shared_handle, pcnt, names, nlen);
    }
    HwMidiCtx hw_ctx{ app->hw, app->handles.shared_handle, &app->shared_cs };
    app->gui = blood_clap_gui_win_create(
        app->handles.shared_handle, &app->shared_cs, BLOOD_STANDALONE_TITLE, on_gui_midi_hw, &hw_ctx
    );
#else
    StandaloneAudioCtx *audio_ctx = new StandaloneAudioCtx();
    std::memset(audio_ctx, 0, sizeof(*audio_ctx));
    audio_ctx->handles = app->handles;
    audio_ctx->cfg = audio_cfg;
    blood_sa_stats_reset(&audio_ctx->stats);
    audio_ctx->main_in_ch = audio_cfg.main_in_ch;
    audio_ctx->total_in_ch = audio_cfg.total_in_ch;
    audio_ctx->main_out_ch = audio_cfg.main_out_ch;
    audio_ctx->sample_rate = (double)audio_cfg.req_sample_rate;
    audio_ctx->monitor_armed.store(audio_cfg.monitor_armed, std::memory_order_release);

    if (audio_cfg.live_input && audio_ctx->main_in_ch == 0u) {
        std::fprintf(stderr, "[WARN] --live-input ignored: plugin declares 0 audio input channels (instrument/MIDI)\n");
        audio_ctx->cfg.live_input = false;
        audio_ctx->monitor_armed.store(false, std::memory_order_release);
    }

    ma_context ma_ctx{};
    bool ma_ctx_ok = (ma_context_init(nullptr, 0u, nullptr, &ma_ctx) == MA_SUCCESS);
    ma_device_id in_id{}, out_id{};
    bool has_in_id = false, has_out_id = false;
    uint32_t max_in_ch = 2u, max_out_ch = 2u;
    bool want_duplex = (audio_ctx->main_in_ch > 0u && audio_ctx->cfg.live_input);
    if (ma_ctx_ok) {
        (void)blood_sa_resolve_device_ma(&ma_ctx, false, audio_ctx->cfg.out_device_query, &out_id, &has_out_id,
                                         audio_ctx->stats.out_device_name, sizeof(audio_ctx->stats.out_device_name), &max_out_ch);
        if (want_duplex) {
            if (!blood_sa_resolve_device_ma(&ma_ctx, true, audio_ctx->cfg.in_device_query, &in_id, &has_in_id,
                                            audio_ctx->stats.in_device_name, sizeof(audio_ctx->stats.in_device_name), &max_in_ch)) {
                std::fprintf(stderr, "[WARN] Capture interface unavailable; continuing playback-only (no fallback test tone)\n");
                want_duplex = false;
                audio_ctx->monitor_armed.store(false, std::memory_order_release);
            }
        }
    }

    ma_device_config cfg = ma_device_config_init(want_duplex ? ma_device_type_duplex : ma_device_type_playback);
    cfg.sampleRate = audio_ctx->cfg.req_sample_rate;
    cfg.periodSizeInFrames = audio_ctx->cfg.req_period_frames;
    cfg.playback.format = ma_format_f32;
    uint32_t want_out_ch = (audio_ctx->cfg.out_pair_0 + 2u > 2u) ? (audio_ctx->cfg.out_pair_0 + 2u) : 2u;
    if (max_out_ch > 0u && want_out_ch > max_out_ch) want_out_ch = max_out_ch;
    cfg.playback.channels = want_out_ch;
    if (has_out_id) cfg.playback.pDeviceID = &out_id;
    if (want_duplex) {
        cfg.capture.format = ma_format_f32;
        uint32_t want_in_ch = audio_ctx->cfg.in_channel_0 + 1u;
        if (audio_ctx->main_in_ch > want_in_ch) want_in_ch = audio_ctx->main_in_ch;
        if (max_in_ch > 0u && want_in_ch > max_in_ch) want_in_ch = max_in_ch;
        cfg.capture.channels = (want_in_ch > 0u) ? want_in_ch : 1u;
        if (has_in_id) cfg.capture.pDeviceID = &in_id;
    }
    cfg.dataCallback = ma_data_cb;
    cfg.notificationCallback = ma_notify_cb;
    cfg.pUserData = audio_ctx;

    ma_device dev{};
    bool audio_started = false;
    if (ma_device_init(ma_ctx_ok ? &ma_ctx : nullptr, &cfg, &dev) == MA_SUCCESS) {
        audio_ctx->sample_rate = (dev.sampleRate > 0u) ? (double)dev.sampleRate : (double)audio_ctx->cfg.req_sample_rate;
        audio_ctx->stats.actual_sample_rate = dev.sampleRate;
        audio_ctx->stats.actual_playback_period = dev.playback.internalPeriodSizeInFrames;
        audio_ctx->stats.actual_capture_period = want_duplex ? dev.capture.internalPeriodSizeInFrames : 0u;
        audio_ctx->stats.actual_playback_ch = dev.playback.channels;
        audio_ctx->stats.actual_capture_ch = want_duplex ? dev.capture.channels : 0u;
        audio_ctx->stats.duplex_active = want_duplex;
        BloodChannelPairConfigV1 layout{ audio_ctx->main_in_ch, audio_ctx->main_out_ch };
        blood_dsp_v1_activate(&app->handles, audio_ctx->sample_rate, 1u, STANDALONE_CHUNK_MAX, &layout);
        audio_ctx->active.store(true, std::memory_order_release);
        if (ma_device_start(&dev) == MA_SUCCESS) {
            audio_started = true;
            blood_sa_log_negotiated_ma(&audio_ctx->cfg, &audio_ctx->stats);
        } else {
            ma_device_uninit(&dev);
        }
    } else {
        std::fprintf(stderr, "[WARN] Audio device init failed (requested %u Hz / %u frames)\n",
                     (unsigned)audio_ctx->cfg.req_sample_rate, (unsigned)audio_ctx->cfg.req_period_frames);
        BloodChannelPairConfigV1 layout{ audio_ctx->main_in_ch, audio_ctx->main_out_ch };
        blood_dsp_v1_activate(&app->handles, audio_ctx->sample_rate, 1u, STANDALONE_CHUNK_MAX, &layout);
    }

    app->gui = blood_clap_gui_win_create(
        app->handles.shared_handle, &app->shared_cs, BLOOD_STANDALONE_TITLE, on_gui_midi_audio, audio_ctx
    );
#endif

    std::memcpy(app->actions, actions, sizeof(actions));
    app->action_count = action_count;
    app->next_action_ms = GetTickCount64() + 500ull;

    if (!file_path.empty()) {
#ifdef BLOOD_PLUGIN_FILE_INPUT
        /* After activation, so the plugin knows the sample rate. */
        EnterCriticalSection(&app->shared_cs);
        blood_ui_file_deliver_path(app->handles.shared_handle, file_path.c_str(), "cli");
        LeaveCriticalSection(&app->shared_cs);
#else
        std::fprintf(stderr, "WARN: --file ignored: the plugin declares no file_types\n");
#endif
    }

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = win_standalone_wndproc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW((ULONG_PTR)IDC_ARROW));
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"BloodDspStandaloneWndClass";
    RegisterClassExW(&wc);

    uint32_t lw = 640u, lh = 400u;
    if (app->gui) blood_clap_gui_win_get_logical_size(app->gui, &lw, &lh);
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT wr{ 0, 0, (LONG)lw, (LONG)lh };
    AdjustWindowRectEx(&wr, style, FALSE, 0);

    std::wstring wtitle = utf8_to_wide(BLOOD_STANDALONE_TITLE);
    HWND top = CreateWindowExW(
        0, wc.lpszClassName, wtitle.c_str(), style,
        CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
        nullptr, nullptr, hinst, nullptr
    );
    if (!top) {
        std::fprintf(stderr, "ERROR: CreateWindowExW failed\n");
        return 1;
    }

    SetWindowLongPtrW(top, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    UINT dpi = GetDpiForWindow(top);
    float scale = (dpi > 0u) ? ((float)dpi / 96.0f) : 1.0f;
    RECT dpi_rc{ 0, 0, (LONG)(lw * scale + 0.5f), (LONG)(lh * scale + 0.5f) };
    AdjustWindowRectExForDpi(&dpi_rc, style, FALSE, 0, dpi > 0u ? dpi : 96u);
    SetWindowPos(top, nullptr, 0, 0, dpi_rc.right - dpi_rc.left, dpi_rc.bottom - dpi_rc.top,
                 SWP_NOMOVE | SWP_NOZORDER);

    if (app->gui) {
        blood_clap_gui_win_set_parent(app->gui, top);
        blood_clap_gui_win_show(app->gui);
    }

    SetTimer(top, STANDALONE_TIMER_ID, 16u, nullptr);
    ShowWindow(top, SW_SHOW);
    UpdateWindow(top);

    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    if (app->gui) {
        blood_clap_gui_win_destroy(app->gui);
        app->gui = nullptr;
    }

#ifdef BLOOD_STANDALONE_HW_MIDI
    {
        uint8_t *buf = static_cast<uint8_t *>(std::malloc(512u * 1024u));
        if (buf) {
            MemStreamBuf ms{ buf, 0u, 512u * 1024u, 0u };
            BloodStreamV1 st{ &ms, nullptr, mem_stream_write };
            if (blood_dsp_v1_state_save(app->handles.shared_handle, &st, 0u) == BLOOD_OK && ms.len > 0u) {
                blood_win_save_app_state(BLOOD_STANDALONE_SLUG, ms.data, ms.len);
            }
            std::free(buf);
        }
    }
    if (app->hw) {
        blood_midi_hw_win_destroy(app->hw);
        app->hw = nullptr;
    }
#else
    audio_ctx->active.store(false, std::memory_order_release);
    if (audio_started) ma_device_uninit(&dev);
    if (ma_ctx_ok) ma_context_uninit(&ma_ctx);
    blood_dsp_v1_deactivate(&app->handles);
    delete audio_ctx;
#endif

    blood_dsp_v1_destroy(&app->handles);
    DeleteCriticalSection(&app->shared_cs);
    delete app;
    blood_dsp_v1_module_deinit();
    CoUninitialize();
    return 0;
}

#endif /* _WIN32 */
