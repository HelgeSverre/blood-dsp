/*
 * Blood DSP — Direct C99 Standalone Runner
 *
 * Uses `miniaudio` (MIT-0) over Blood's `blood_dsp_v1_*` C-ABI:
 *   - Offline deterministic WAV renderer (`--render-wav out.wav --frames N --block-size B --gain G --bypass 0|1`)
 *     using `BLOOD_PROCESS_OFFLINE` + `BLOOD_RENDER_OFFLINE` for headless CI verification.
 *   - Live CoreAudio / cross-platform audio device mode with Apple Silicon
 *     `os_workgroup_join` (`kAudioDevicePropertyIOThreadOSWorkgroup`) on the RT thread,
 *     zero RT heap allocations, external FTZ/DAZ guard, and trap-safe fault latching.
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
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>
#endif

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "miniaudio.h"

#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

#ifdef __APPLE__
#include <CoreAudio/CoreAudio.h>
#include <os/workgroup.h>
#endif

#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STANDALONE_MAX_CHUNK 4096u
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static volatile sig_atomic_t g_keep_running = 1;

static void on_sigint(int sig) {
    (void)sig;
    g_keep_running = 0;
}

typedef struct StandaloneCtx {
    BloodInstanceHandlesV1 handles;
    double                 sample_rate;
    double                 phase_l;
    double                 phase_r;
#if defined(_WIN32)
    volatile LONG          fault_latched;
#else
    atomic_int             fault_latched;
#endif
    float                  in_l[STANDALONE_MAX_CHUNK];
    float                  in_r[STANDALONE_MAX_CHUNK];
    float                  out_l[STANDALONE_MAX_CHUNK];
    float                  out_r[STANDALONE_MAX_CHUNK];
#ifdef __APPLE__
    os_workgroup_t            workgroup;
    bool                      wg_joined;
    os_workgroup_join_token_s wg_token;
#endif
} StandaloneCtx;

#ifdef __APPLE__
static os_workgroup_t query_default_output_workgroup(void) {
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
    os_workgroup_t wg = NULL;
    sz = sizeof(wg);
    if (AudioObjectGetPropertyData(dev_id, &wg_addr, 0, NULL, &sz, &wg) != noErr) {
        return NULL;
    }
    return wg;
}
#endif

static void standalone_audio_cb(ma_device *dev, void *pOutput, const void *pInput, ma_uint32 frameCount) {
    (void)pInput;
    StandaloneCtx *ctx = (StandaloneCtx *)dev->pUserData;
    float *out = (float *)pOutput;
    if (!ctx || !out) return;

#ifdef __APPLE__
    if (ctx->workgroup && !ctx->wg_joined) {
        if (os_workgroup_join(ctx->workgroup, &ctx->wg_token) == 0) {
            ctx->wg_joined = true;
        }
    }
#endif

#if defined(_WIN32)
    if (InterlockedCompareExchange(&ctx->fault_latched, 0, 0) != 0) {
#else
    if (atomic_load_explicit(&ctx->fault_latched, memory_order_acquire) != 0) {
#endif
        memset(out, 0, (size_t)frameCount * 2u * sizeof(float));
        return;
    }

    const double inc_l = 2.0 * M_PI * 440.0 / ctx->sample_rate;
    const double inc_r = 2.0 * M_PI * 660.0 / ctx->sample_rate;

    BloodFtzGuard ftz = blood_ftz_enter();
    ma_uint32 done = 0u;
    while (done < frameCount) {
        ma_uint32 chunk = frameCount - done;
        if (chunk > STANDALONE_MAX_CHUNK) chunk = STANDALONE_MAX_CHUNK;

        for (ma_uint32 i = 0u; i < chunk; ++i) {
            ctx->in_l[i] = 0.25f * (float)sin(ctx->phase_l);
            ctx->in_r[i] = 0.25f * (float)sin(ctx->phase_r);
            ctx->phase_l += inc_l;
            ctx->phase_r += inc_r;
            if (ctx->phase_l >= 2.0 * M_PI) ctx->phase_l -= 2.0 * M_PI;
            if (ctx->phase_r >= 2.0 * M_PI) ctx->phase_r -= 2.0 * M_PI;
        }

        BloodInF32ChanV1 in_chs[2] = { { ctx->in_l }, { ctx->in_r } };
        BloodOutF32ChanV1 out_chs[2] = { { ctx->out_l }, { ctx->out_r } };
        BloodAudioBusPtrsV1 in_bus = { in_chs, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;
        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = -1;
        bp.frames_count = chunk;
        bp.audio_input_count = 1u;
        bp.audio_output_count = 1u;
        bp.audio_inputs = &in_bus;
        bp.audio_outputs = &out_bus;
        bp.out_event_count = &out_ev;
        bp.out_sysex_used = &out_sx;
        bp.out_dropped_events = &out_drop;

        int32_t rc = blood_dsp_v1_process(ctx->handles.audio_handle, &bp);
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc == BLOOD_TRAP_OR_FAULT) {
#if defined(_WIN32)
            InterlockedExchange(&ctx->fault_latched, 1);
#else
            atomic_store_explicit(&ctx->fault_latched, 1, memory_order_release);
#endif
            blood_dsp_v1_unstrand_after_trap(ctx->handles.audio_handle);
            memset(out + done * 2u, 0, (size_t)(frameCount - done) * 2u * sizeof(float));
            break;
        }

        for (ma_uint32 i = 0u; i < chunk; ++i) {
            out[(done + i) * 2u + 0u] = ctx->out_l[i];
            out[(done + i) * 2u + 1u] = ctx->out_r[i];
        }
        done += chunk;
    }
    blood_ftz_leave(ftz);
}

static void write_u16_le(FILE *f, uint16_t v) {
    uint8_t b[2] = { (uint8_t)(v & 0xFFu), (uint8_t)((v >> 8u) & 0xFFu) };
    fwrite(b, 1, 2, f);
}

static void write_u32_le(FILE *f, uint32_t v) {
    uint8_t b[4] = {
        (uint8_t)(v & 0xFFu),
        (uint8_t)((v >> 8u) & 0xFFu),
        (uint8_t)((v >> 16u) & 0xFFu),
        (uint8_t)((v >> 24u) & 0xFFu),
    };
    fwrite(b, 1, 4, f);
}

static int render_offline_wav(
    const char *path,
    uint32_t sample_rate,
    uint32_t block_size,
    uint32_t total_frames,
    double gain,
    double bypass
) {
    if (block_size == 0u || block_size > STANDALONE_MAX_CHUNK) {
        fprintf(stderr, "ERROR: block_size must be in 1..%u\n", STANDALONE_MAX_CHUNK);
        return 1;
    }
    if (blood_dsp_v1_module_init() != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
        return 1;
    }

    BLOOD_RT_THREAD_ENTER();
    BloodInstanceHandlesV1 h = { 0, 0 };
    if (blood_dsp_v1_create(0u, &h) != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_create failed\n");
        blood_dsp_v1_module_deinit();
        return 1;
    }

    BloodChannelPairConfigV1 layout = { 2u, 2u };
    if (blood_dsp_v1_activate(&h, (double)sample_rate, 1u, block_size, &layout) != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_activate failed\n");
        blood_dsp_v1_destroy(&h);
        blood_dsp_v1_module_deinit();
        return 1;
    }
    blood_dsp_v1_set_render_mode(&h, BLOOD_RENDER_OFFLINE);
    blood_dsp_v1_param_set(h.shared_handle, 0u, gain);
    blood_dsp_v1_param_set(h.shared_handle, 1u, bypass);

    FILE *f = fopen(path, "wb");
    if (!f) {
        fprintf(stderr, "ERROR: unable to open '%s' for writing\n", path);
        blood_dsp_v1_destroy(&h);
        blood_dsp_v1_module_deinit();
        return 1;
    }

    /* 32-bit IEEE float stereo WAV (format tag 3) for exact lossless DSP inspection! */
    const uint16_t num_ch = 2u;
    const uint16_t bits_per_sample = 32u;
    const uint32_t data_bytes = total_frames * num_ch * (bits_per_sample / 8u);
    fwrite("RIFF", 1, 4, f);
    write_u32_le(f, 36u + data_bytes);
    fwrite("WAVE", 1, 4, f);
    fwrite("fmt ", 1, 4, f);
    write_u32_le(f, 16u);
    write_u16_le(f, 3u); /* WAVE_FORMAT_IEEE_FLOAT */
    write_u16_le(f, num_ch);
    write_u32_le(f, sample_rate);
    write_u32_le(f, sample_rate * num_ch * (bits_per_sample / 8u));
    write_u16_le(f, num_ch * (bits_per_sample / 8u));
    write_u16_le(f, bits_per_sample);
    fwrite("data", 1, 4, f);
    write_u32_le(f, data_bytes);

    float in_l[STANDALONE_MAX_CHUNK], in_r[STANDALONE_MAX_CHUNK];
    float out_l[STANDALONE_MAX_CHUNK], out_r[STANDALONE_MAX_CHUNK];
    float interleaved[STANDALONE_MAX_CHUNK * 2u];

    const double inc_l = 2.0 * M_PI * 440.0 / (double)sample_rate;
    const double inc_r = 2.0 * M_PI * 880.0 / (double)sample_rate;
    double phase_l = 0.0, phase_r = 0.0;
    double peak_l = 0.0, peak_r = 0.0;

    BloodFtzGuard ftz = blood_ftz_enter();
    uint32_t rendered = 0u;
    while (rendered < total_frames) {
        uint32_t n = total_frames - rendered;
        if (n > block_size) n = block_size;
        for (uint32_t i = 0u; i < n; ++i) {
            in_l[i] = 0.5f * (float)sin(phase_l);
            in_r[i] = 0.25f * (float)sin(phase_r);
            phase_l += inc_l;
            phase_r += inc_r;
        }

        BloodInF32ChanV1 in_chs[2] = { { in_l }, { in_r } };
        BloodOutF32ChanV1 out_chs[2] = { { out_l }, { out_r } };
        BloodAudioBusPtrsV1 in_bus = { in_chs, NULL, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        BloodAudioBusPtrsV1 out_bus = { NULL, out_chs, NULL, NULL, 2u, 32u, 0u, 0u, 0u };
        uint32_t out_ev = 0u, out_sx = 0u, out_drop = 0u;

        BloodProcessV1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.steady_time = (int64_t)rendered;
        bp.frames_count = n;
        bp.process_flags = BLOOD_PROCESS_OFFLINE;
        bp.audio_input_count = 1u;
        bp.audio_output_count = 1u;
        bp.audio_inputs = &in_bus;
        bp.audio_outputs = &out_bus;
        bp.out_event_count = &out_ev;
        bp.out_sysex_used = &out_sx;
        bp.out_dropped_events = &out_drop;

        int32_t rc = blood_dsp_v1_process(h.audio_handle, &bp);
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc < 0) {
            blood_ftz_leave(ftz);
            fprintf(stderr, "ERROR: offline process failed rc=%d trap=%d\n", rc, BLOOD_RT_LAST_TRAP_CODE());
            fclose(f);
            blood_dsp_v1_destroy(&h);
            blood_dsp_v1_module_deinit();
            return 1;
        }

        for (uint32_t i = 0u; i < n; ++i) {
            interleaved[i * 2u + 0u] = out_l[i];
            interleaved[i * 2u + 1u] = out_r[i];
            double al = fabs((double)out_l[i]);
            double ar = fabs((double)out_r[i]);
            if (al > peak_l) peak_l = al;
            if (ar > peak_r) peak_r = ar;
        }
        fwrite(interleaved, sizeof(float), (size_t)n * 2u, f);
        rendered += n;
    }
    blood_ftz_leave(ftz);

    fclose(f);
    blood_dsp_v1_deactivate(&h);
    blood_dsp_v1_destroy(&h);
    blood_dsp_v1_module_deinit();

    printf("[OK] Standalone offline WAV rendered: %s (%u frames @ %u Hz, block=%u, gain=%.3f, bypass=%.0f, peakL=%.6f, peakR=%.6f)\n",
           path, total_frames, sample_rate, block_size, gain, bypass, peak_l, peak_r);
    return 0;
}

static void print_usage(const char *prog) {
    printf("Usage: %s [options]\n"
           "  --render-wav <path>   Headless offline stereo f32 WAV render (CI mode)\n"
           "  --sample-rate <hz>    Sample rate (default: 48000)\n"
           "  --block-size <n>      Block size in frames (default: 256)\n"
           "  --frames <n>          Total frames for offline render (default: 4800)\n"
           "  --gain <val>          Linear gain 0.0..2.0 (default: 1.0)\n"
           "  --bypass <0|1>        Bypass toggle (default: 0)\n"
           "  --duration <sec>      Auto-stop live mode after N seconds (default: until Ctrl-C)\n",
           prog);
}

int main(int argc, char **argv) {
    const char *render_wav = NULL;
    uint32_t sample_rate = 48000u;
    uint32_t block_size = 256u;
    uint32_t total_frames = 4800u;
    double gain = 1.0;
    double bypass = 0.0;
    int duration_sec = -1;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--render-wav") == 0 && i + 1 < argc) {
            render_wav = argv[++i];
        } else if (strcmp(argv[i], "--sample-rate") == 0 && i + 1 < argc) {
            sample_rate = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--block-size") == 0 && i + 1 < argc) {
            block_size = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            total_frames = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--gain") == 0 && i + 1 < argc) {
            gain = strtod(argv[++i], NULL);
        } else if (strcmp(argv[i], "--bypass") == 0 && i + 1 < argc) {
            bypass = strtod(argv[++i], NULL);
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            duration_sec = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        }
    }

    if (render_wav) {
        return render_offline_wav(render_wav, sample_rate, block_size, total_frames, gain, bypass);
    }

    /* Live mode via miniaudio + macOS CoreAudio os_workgroup_join */
    if (blood_dsp_v1_module_init() != BLOOD_OK) {
        fprintf(stderr, "ERROR: blood_dsp_v1_module_init failed\n");
        return 1;
    }

    StandaloneCtx *ctx = (StandaloneCtx *)calloc(1, sizeof(StandaloneCtx));
    if (!ctx) return 1;
    ctx->sample_rate = (double)sample_rate;

    BLOOD_RT_THREAD_ENTER();
    if (blood_dsp_v1_create(0u, &ctx->handles) != BLOOD_OK) {
        free(ctx);
        blood_dsp_v1_module_deinit();
        return 1;
    }
    BloodChannelPairConfigV1 layout = { 2u, 2u };
    blood_dsp_v1_activate(&ctx->handles, ctx->sample_rate, 1u, STANDALONE_MAX_CHUNK, &layout);
    blood_dsp_v1_param_set(ctx->handles.shared_handle, 0u, gain);
    blood_dsp_v1_param_set(ctx->handles.shared_handle, 1u, bypass);

#ifdef __APPLE__
    ctx->workgroup = query_default_output_workgroup();
#endif

    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format   = ma_format_f32;
    cfg.playback.channels = 2u;
    cfg.sampleRate        = sample_rate;
    cfg.periodSizeInFrames = block_size;
    cfg.dataCallback      = standalone_audio_cb;
    cfg.pUserData         = ctx;

    ma_device device;
    if (ma_device_init(NULL, &cfg, &device) != MA_SUCCESS) {
        fprintf(stderr, "ERROR: ma_device_init failed\n");
        blood_dsp_v1_destroy(&ctx->handles);
        free(ctx);
        blood_dsp_v1_module_deinit();
        return 1;
    }

    signal(SIGINT, on_sigint);
    if (ma_device_start(&device) != MA_SUCCESS) {
        fprintf(stderr, "ERROR: ma_device_start failed\n");
        ma_device_uninit(&device);
        blood_dsp_v1_destroy(&ctx->handles);
        free(ctx);
        blood_dsp_v1_module_deinit();
        return 1;
    }

    printf("[OK] Blood DSP Gain Standalone running @ %u Hz (gain=%.3f, bypass=%.0f)\n",
           sample_rate, gain, bypass);
    int elapsed = 0;
    while (g_keep_running) {
#if defined(_WIN32)
        Sleep(100);
#else
        struct timespec ts = { 0, 100000000L };
        nanosleep(&ts, NULL);
#endif
        elapsed++;
        if (duration_sec >= 0 && elapsed >= duration_sec * 10) break;
    }

    ma_device_uninit(&device);
#ifdef __APPLE__
    if (ctx->workgroup && ctx->wg_joined) {
        os_workgroup_leave(ctx->workgroup, &ctx->wg_token);
    }
    if (ctx->workgroup) {
        os_release(ctx->workgroup);
    }
#endif
    blood_dsp_v1_deactivate(&ctx->handles);
    blood_dsp_v1_destroy(&ctx->handles);
    free(ctx);
    blood_dsp_v1_module_deinit();
    return 0;
}
