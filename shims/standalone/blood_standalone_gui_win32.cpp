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
struct StandaloneMidiMsg {
    uint8_t st, d1, d2, pad;
};

struct StandaloneAudioCtx {
    BloodInstanceHandlesV1 handles;
    uint32_t               audio_in_ch;
    uint32_t               audio_out_ch;
    std::atomic<bool>      active;
    std::atomic<bool>      faulted;
    std::atomic<uint32_t>  midi_r;
    std::atomic<uint32_t>  midi_w;
    StandaloneMidiMsg      midi_q[STANDALONE_MIDI_CAP];
    float                  in_l[4096];
    float                  in_r[4096];
    float                  out_l[4096];
    float                  out_r[4096];
    int64_t                sample_pos;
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

static void ma_data_cb(ma_device *dev, void *pOut, const void *pIn, ma_uint32 frameCount) {
    StandaloneAudioCtx *ctx = static_cast<StandaloneAudioCtx *>(dev->pUserData);
    float *out = static_cast<float *>(pOut);
    const float *in = static_cast<const float *>(pIn);
    if (!ctx || !out) return;
    uint32_t n = (frameCount > 4096u) ? 4096u : (uint32_t)frameCount;
    if (!ctx->active.load(std::memory_order_acquire) || ctx->faulted.load(std::memory_order_acquire)) {
        std::memset(out, 0, (size_t)frameCount * 2u * sizeof(float));
        return;
    }

    BLOOD_RT_THREAD_ENTER();
    BloodFtzGuard ftz = blood_ftz_enter();

    if (in && ctx->audio_in_ch >= 2u) {
        for (uint32_t i = 0u; i < n; ++i) {
            ctx->in_l[i] = in[i * 2u];
            ctx->in_r[i] = in[i * 2u + 1u];
        }
    } else {
        std::memset(ctx->in_l, 0, n * sizeof(float));
        std::memset(ctx->in_r, 0, n * sizeof(float));
    }
    std::memset(ctx->out_l, 0, n * sizeof(float));
    std::memset(ctx->out_r, 0, n * sizeof(float));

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

    BloodInF32ChanV1 in_chs[2] = { { ctx->in_l }, { ctx->in_r } };
    BloodOutF32ChanV1 out_chs[2] = { { ctx->out_l }, { ctx->out_r } };
    BloodAudioBusPtrsV1 in_bus{};
    in_bus.in_f32 = (ctx->audio_in_ch > 0u) ? in_chs : nullptr;
    in_bus.channel_count = (ctx->audio_in_ch > 0u) ? 2u : 0u;
    in_bus.sample_bits = 32u;
    BloodAudioBusPtrsV1 out_bus{};
    out_bus.out_f32 = (ctx->audio_out_ch > 0u) ? out_chs : nullptr;
    out_bus.channel_count = (ctx->audio_out_ch > 0u) ? 2u : 0u;
    out_bus.sample_bits = 32u;
    BloodEventV1 out_evs[64];
    uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

    BloodTransportV1 tr{};
    tr.flags = (1u << 0) | (1u << 1) | (1u << 4);
    tr.tempo_bpm = 120.0;
    tr.song_pos_beats = ((double)ctx->sample_pos / 48000.0) * (120.0 / 60.0);
    tr.tsig_num = 4u;
    tr.tsig_denom = 4u;

    BloodProcessV1 proc{};
    proc.steady_time = ctx->sample_pos;
    proc.frames_count = n;
    proc.transport = &tr;
    proc.audio_input_count = (ctx->audio_in_ch > 0u) ? 1u : 0u;
    proc.audio_output_count = (ctx->audio_out_ch > 0u) ? 1u : 0u;
    proc.audio_inputs = (ctx->audio_in_ch > 0u) ? &in_bus : nullptr;
    proc.audio_outputs = (ctx->audio_out_ch > 0u) ? &out_bus : nullptr;
    proc.in_events = (ev_count > 0u) ? evs : nullptr;
    proc.in_event_count = ev_count;
    proc.out_event_cap = 64u;
    proc.out_events = out_evs;
    proc.out_event_count = &out_ev;
    proc.out_sysex_used = &out_sx;
    proc.out_dropped_events = &out_drop;

    int32_t rc = blood_dsp_v1_process(ctx->handles.audio_handle, &proc);
    if (rc == BLOOD_TRAP_OR_FAULT || BLOOD_RT_LAST_TRAP_CODE() != 0) {
        blood_dsp_v1_unstrand_after_trap(ctx->handles.audio_handle);
        ctx->faulted.store(true, std::memory_order_release);
        std::memset(out, 0, (size_t)frameCount * 2u * sizeof(float));
    } else {
        for (uint32_t i = 0u; i < n; ++i) {
            out[i * 2u] = ctx->out_l[i];
            out[i * 2u + 1u] = ctx->out_r[i];
        }
        if (frameCount > n) {
            std::memset(out + (size_t)n * 2u, 0, (size_t)(frameCount - n) * 2u * sizeof(float));
        }
    }
    ctx->sample_pos += (int64_t)n;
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

    /* The wide command line, so paths outside the ANSI code page survive. */
    int wargc = 0;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    for (int i = 1; wargv && i < wargc; ++i) {
        std::string arg = wide_to_utf8(wargv[i]);
        std::string val = (i + 1 < wargc) ? wide_to_utf8(wargv[i + 1]) : std::string();
        bool has_val = (i + 1 < wargc);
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
        }
    }
    if (wargv) LocalFree(wargv);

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
    audio_ctx->audio_in_ch = BLOOD_STANDALONE_AUDIO_IN;
    audio_ctx->audio_out_ch = BLOOD_STANDALONE_AUDIO_OUT;
    BloodChannelPairConfigV1 layout{ BLOOD_STANDALONE_AUDIO_IN, BLOOD_STANDALONE_AUDIO_OUT };
    blood_dsp_v1_activate(&app->handles, 48000.0, 1u, 4096u, &layout);
    audio_ctx->active.store(true, std::memory_order_release);

    ma_device_config cfg = ma_device_config_init(
        (BLOOD_STANDALONE_AUDIO_IN > 0u) ? ma_device_type_duplex : ma_device_type_playback
    );
    cfg.sampleRate = 48000u;
    cfg.periodSizeInFrames = 256u;
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2u;
    if (BLOOD_STANDALONE_AUDIO_IN > 0u) {
        cfg.capture.format = ma_format_f32;
        cfg.capture.channels = 2u;
    }
    cfg.dataCallback = ma_data_cb;
    cfg.pUserData = audio_ctx;

    ma_device dev{};
    bool audio_started = false;
    if (ma_device_init(nullptr, &cfg, &dev) == MA_SUCCESS) {
        if (ma_device_start(&dev) == MA_SUCCESS) {
            audio_started = true;
        } else {
            ma_device_uninit(&dev);
        }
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
