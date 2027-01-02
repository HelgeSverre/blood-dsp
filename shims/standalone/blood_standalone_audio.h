/*
 * Shared standalone audio device configuration, CLI parsing, deinterleaving/interleaving,
 * safe monitoring arming, and requested-vs-actual diagnostics for all four Blood DSP
 * standalone runners (macOS GUI, Linux GUI, Windows GUI, and headless CLI).
 *
 * Compatible with C11, Objective-C (ARC), and C++17. Zero heap allocations in callback helpers.
 */
#ifndef BLOOD_STANDALONE_AUDIO_H
#define BLOOD_STANDALONE_AUDIO_H

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __cplusplus
#include <atomic>
#define BLOOD_SA_ATOMIC_BOOL std::atomic<bool>
#define BLOOD_SA_ATOMIC_U32  std::atomic<uint32_t>
#define BLOOD_SA_LOAD(a)     (a).load(std::memory_order_acquire)
#define BLOOD_SA_LOAD_RLX(a) (a).load(std::memory_order_relaxed)
#define BLOOD_SA_STORE(a, v) (a).store((v), std::memory_order_release)
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define BLOOD_SA_ATOMIC_BOOL volatile LONG
#define BLOOD_SA_ATOMIC_U32  volatile LONG
#define BLOOD_SA_LOAD(a)     ((bool)(InterlockedCompareExchange(&(a), 0, 0) != 0))
#define BLOOD_SA_LOAD_RLX(a) ((uint32_t)InterlockedCompareExchange(&(a), 0, 0))
#define BLOOD_SA_STORE(a, v) ((void)InterlockedExchange(&(a), (LONG)(v)))
#else
#include <stdatomic.h>
#define BLOOD_SA_ATOMIC_BOOL _Atomic bool
#define BLOOD_SA_ATOMIC_U32  _Atomic uint32_t
#define BLOOD_SA_LOAD(a)     atomic_load_explicit(&(a), memory_order_acquire)
#define BLOOD_SA_LOAD_RLX(a) atomic_load_explicit(&(a), memory_order_relaxed)
#define BLOOD_SA_STORE(a, v) atomic_store_explicit(&(a), (v), memory_order_release)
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

typedef struct BloodStandaloneAudioConfig {
    uint32_t main_in_ch;          /* Declared main input bus width (0, 1, or 2), distinct from sidechain */
    uint32_t total_in_ch;         /* Total declared input channels across all buses */
    uint32_t main_out_ch;         /* Declared main output bus width (0, 1, or 2) */
    uint32_t req_sample_rate;     /* Requested sample rate in Hz (default 48000) */
    uint32_t req_period_frames;   /* Requested period size in frames (default 256; supports 32/64/128/...) */
    uint32_t in_channel_0;        /* 0-based instrument capture channel (CLI --input-channel is 1-based) */
    uint32_t out_pair_0;          /* 0-based output stereo pair start (CLI --output-pair is 1-based) */
    bool     live_input;          /* Explicit opt-in duplex capture (only valid when main_in_ch > 0) */
    bool     monitor_armed;       /* Explicit monitor enable; defaults false for feedback safety */
    bool     demo_tone;           /* Explicit synthetic demo pluck/tone source */
    bool     list_devices;        /* Print devices and exit */
    char     in_device_query[128];
    char     out_device_query[128];
} BloodStandaloneAudioConfig;

typedef struct BloodStandaloneAudioStats {
    uint32_t actual_sample_rate;
    uint32_t actual_playback_period;
    uint32_t actual_capture_period;
    uint32_t actual_playback_ch;
    uint32_t actual_capture_ch;
    bool     duplex_active;
    bool     capture_denied;
    char     in_device_name[128];
    char     out_device_name[128];
    BLOOD_SA_ATOMIC_U32 obs_min_frames;
    BLOOD_SA_ATOMIC_U32 obs_max_frames;
    BLOOD_SA_ATOMIC_U32 obs_last_frames;
    BLOOD_SA_ATOMIC_U32 callback_count;
} BloodStandaloneAudioStats;

static inline void blood_sa_config_init(
    BloodStandaloneAudioConfig *cfg,
    uint32_t main_in_ch,
    uint32_t total_in_ch,
    uint32_t main_out_ch
) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->main_in_ch = main_in_ch;
    cfg->total_in_ch = (total_in_ch >= main_in_ch) ? total_in_ch : main_in_ch;
    cfg->main_out_ch = main_out_ch;
    cfg->req_sample_rate = 48000u;
    cfg->req_period_frames = 256u;
    cfg->in_channel_0 = 0u;
    cfg->out_pair_0 = 0u;
    cfg->live_input = false;
    cfg->monitor_armed = false;
    cfg->demo_tone = false;
    cfg->list_devices = false;
}

static inline void blood_sa_stats_reset(BloodStandaloneAudioStats *st) {
    if (!st) return;
    st->actual_sample_rate = 0u;
    st->actual_playback_period = 0u;
    st->actual_capture_period = 0u;
    st->actual_playback_ch = 0u;
    st->actual_capture_ch = 0u;
    st->duplex_active = false;
    st->capture_denied = false;
    st->in_device_name[0] = '\0';
    st->out_device_name[0] = '\0';
    BLOOD_SA_STORE(st->obs_min_frames, 0xFFFFFFFFu);
    BLOOD_SA_STORE(st->obs_max_frames, 0u);
    BLOOD_SA_STORE(st->obs_last_frames, 0u);
    BLOOD_SA_STORE(st->callback_count, 0u);
}

static inline void blood_sa_record_callback_frames(BloodStandaloneAudioStats *st, uint32_t frames) {
    if (!st || frames == 0u) return;
    BLOOD_SA_STORE(st->obs_last_frames, frames);
    uint32_t cur_min = BLOOD_SA_LOAD_RLX(st->obs_min_frames);
    if (frames < cur_min) BLOOD_SA_STORE(st->obs_min_frames, frames);
    uint32_t cur_max = BLOOD_SA_LOAD_RLX(st->obs_max_frames);
    if (frames > cur_max) BLOOD_SA_STORE(st->obs_max_frames, frames);
    uint32_t cnt = BLOOD_SA_LOAD_RLX(st->callback_count);
    BLOOD_SA_STORE(st->callback_count, cnt + 1u);
}

static inline void blood_sa_copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static inline bool blood_sa_parse_uint(const char *s, uint32_t *out) {
    if (!s || !s[0] || !out) return false;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (!end || *end != '\0') return false;
    *out = (uint32_t)v;
    return true;
}

static inline bool blood_sa_strcasestr(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

/*
 * Shared CLI audio flag parser. Returns 1 if argv[*idx] was consumed (advancing *idx when a value
 * follows), 0 if unrecognized, or -1 on invalid flag value.
 */
static inline int blood_sa_parse_arg(
    BloodStandaloneAudioConfig *cfg,
    int argc,
    const char *const *argv,
    int *idx
) {
    if (!cfg || !argv || !idx || *idx >= argc) return 0;
    const char *arg = argv[*idx];
    if (strcmp(arg, "--list-devices") == 0) {
        cfg->list_devices = true;
        return 1;
    }
    if (strcmp(arg, "--live-input") == 0) {
        cfg->live_input = true;
        return 1;
    }
    if (strcmp(arg, "--monitor") == 0) {
        cfg->live_input = true;
        cfg->monitor_armed = true;
        return 1;
    }
    if (strcmp(arg, "--demo-tone") == 0) {
        cfg->demo_tone = true;
        return 1;
    }
    if (strcmp(arg, "--input-device") == 0) {
        if (*idx + 1 >= argc) { fprintf(stderr, "ERROR: --input-device requires an index or name\n"); return -1; }
        blood_sa_copy_str(cfg->in_device_query, sizeof(cfg->in_device_query), argv[++(*idx)]);
        cfg->live_input = true;
        return 1;
    }
    if (strcmp(arg, "--output-device") == 0) {
        if (*idx + 1 >= argc) { fprintf(stderr, "ERROR: --output-device requires an index or name\n"); return -1; }
        blood_sa_copy_str(cfg->out_device_query, sizeof(cfg->out_device_query), argv[++(*idx)]);
        return 1;
    }
    if (strcmp(arg, "--input-channel") == 0) {
        uint32_t ch = 0u;
        if (*idx + 1 >= argc || !blood_sa_parse_uint(argv[++(*idx)], &ch) || ch == 0u || ch > 64u) {
            fprintf(stderr, "ERROR: --input-channel requires a 1-based channel number (1..64)\n");
            return -1;
        }
        cfg->in_channel_0 = ch - 1u;
        return 1;
    }
    if (strcmp(arg, "--output-pair") == 0) {
        uint32_t ch = 0u;
        if (*idx + 1 >= argc || !blood_sa_parse_uint(argv[++(*idx)], &ch) || ch == 0u || ch > 63u) {
            fprintf(stderr, "ERROR: --output-pair requires a 1-based channel number (1..63)\n");
            return -1;
        }
        cfg->out_pair_0 = ch - 1u;
        return 1;
    }
    if (strcmp(arg, "--sample-rate") == 0) {
        uint32_t sr = 0u;
        if (*idx + 1 >= argc || !blood_sa_parse_uint(argv[++(*idx)], &sr) || sr < 8000u || sr > 384000u) {
            fprintf(stderr, "ERROR: --sample-rate requires Hz in 8000..384000\n");
            return -1;
        }
        cfg->req_sample_rate = sr;
        return 1;
    }
    if (strcmp(arg, "--buffer-size") == 0 || strcmp(arg, "--period") == 0 || strcmp(arg, "--block-size") == 0) {
        uint32_t bs = 0u;
        if (*idx + 1 >= argc || !blood_sa_parse_uint(argv[++(*idx)], &bs) || bs < 16u || bs > 4096u) {
            fprintf(stderr, "ERROR: %s requires frames in 16..4096 (e.g. 32, 64, 128, 256)\n", arg);
            return -1;
        }
        cfg->req_period_frames = bs;
        return 1;
    }
    return 0;
}

static inline void blood_sa_print_audio_cli_help(void) {
    fprintf(stderr,
            "Audio / live-input options:\n"
            "  --list-devices            List available audio playback and capture devices and exit\n"
            "  --live-input              Opt-in live duplex audio capture (input-capable effects only)\n"
            "  --monitor                 Arm live input monitoring (muted by default for feedback safety)\n"
            "  --demo-tone               Feed synthetic demo pluck/tone into input-capable effects\n"
            "  --input-device <idx|name> Select capture interface by index or substring (implies --live-input)\n"
            "  --output-device <idx|name>Select playback interface by index or substring\n"
            "  --input-channel <1..64>   1-based capture channel for mono/instrument input (default: 1)\n"
            "  --output-pair <1..63>     1-based stereo output channel pair start (default: 1)\n"
            "  --sample-rate <hz>        Request sample rate (default: 48000)\n"
            "  --buffer-size <frames>    Request period size in frames: 32, 64, 128, 256, 512 (default: 256)\n");
}

/*
 * Real-time allocation-free capture deinterleaver (#13, #14, #15, #17).
 *
 * Uses the actual device capture stride (`dev_in_ch`), maps the chosen instrument channel
 * (`in_ch0`), keeps main bus width (`main_in_ch`) distinct from total channels (sidechains),
 * and outputs silence whenever capture is unavailable, NULL, or monitoring is disarmed.
 *
 * Returns the exact channel count to advertise on the plugin's main input bus (0, 1, or 2).
 */
static inline uint32_t blood_sa_deinterleave_capture(
    const float *in,
    uint32_t frames,
    uint32_t dev_in_ch,
    uint32_t in_ch0,
    uint32_t main_in_ch,
    bool capture_allowed,
    float *dst_l,
    float *dst_r
) {
    if (frames == 0u) return (main_in_ch >= 2u) ? 2u : main_in_ch;
    if (main_in_ch == 0u) {
        if (dst_l) memset(dst_l, 0, (size_t)frames * sizeof(float));
        if (dst_r) memset(dst_r, 0, (size_t)frames * sizeof(float));
        return 0u;
    }
    const uint32_t bus_ch = (main_in_ch == 1u) ? 1u : 2u;
    if (!capture_allowed || !in || dev_in_ch == 0u) {
        if (dst_l) memset(dst_l, 0, (size_t)frames * sizeof(float));
        if (dst_r) memset(dst_r, 0, (size_t)frames * sizeof(float));
        return bus_ch;
    }
    const uint32_t c0 = (in_ch0 < dev_in_ch) ? in_ch0 : 0u;
    if (bus_ch == 1u) {
        /* Mono main input bus: map chosen instrument channel to dst_l only, publish 1 channel! */
        for (uint32_t i = 0u; i < frames; ++i) {
            dst_l[i] = in[(size_t)i * (size_t)dev_in_ch + (size_t)c0];
        }
        if (dst_r) memset(dst_r, 0, (size_t)frames * sizeof(float));
        return 1u;
    }
    /* Stereo main input bus (2 channels): map stereo pair or duplicate chosen mono channel */
    const uint32_t c1 = (c0 + 1u < dev_in_ch) ? (c0 + 1u) : c0;
    for (uint32_t i = 0u; i < frames; ++i) {
        const size_t base = (size_t)i * (size_t)dev_in_ch;
        dst_l[i] = in[base + (size_t)c0];
        dst_r[i] = in[base + (size_t)c1];
    }
    return 2u;
}

/*
 * Real-time allocation-free playback interleaver supporting arbitrary device strides and
 * output stereo pair offsets (`out_pair0`, 0-based).
 */
static inline void blood_sa_interleave_playback(
    const float *src_l,
    const float *src_r,
    uint32_t frames,
    uint32_t dev_out_ch,
    uint32_t out_pair0,
    float *out
) {
    if (!out || frames == 0u || dev_out_ch == 0u) return;
    if (dev_out_ch == 2u && out_pair0 == 0u) {
        for (uint32_t i = 0u; i < frames; ++i) {
            out[(size_t)i * 2u + 0u] = src_l ? src_l[i] : 0.0f;
            out[(size_t)i * 2u + 1u] = src_r ? src_r[i] : 0.0f;
        }
        return;
    }
    memset(out, 0, (size_t)frames * (size_t)dev_out_ch * sizeof(float));
    const uint32_t c0 = (out_pair0 < dev_out_ch) ? out_pair0 : 0u;
    if (dev_out_ch == 1u) {
        for (uint32_t i = 0u; i < frames; ++i) {
            float l = src_l ? src_l[i] : 0.0f;
            float r = src_r ? src_r[i] : 0.0f;
            out[i] = 0.5f * (l + r);
        }
        return;
    }
    const uint32_t c1 = (c0 + 1u < dev_out_ch) ? (c0 + 1u) : c0;
    for (uint32_t i = 0u; i < frames; ++i) {
        const size_t base = (size_t)i * (size_t)dev_out_ch;
        out[base + (size_t)c0] = src_l ? src_l[i] : 0.0f;
        if (c1 != c0) out[base + (size_t)c1] = src_r ? src_r[i] : 0.0f;
    }
}

/* ============================================================================
 * Optional miniaudio device enumeration, resolution, and diagnostics helpers
 * (enabled when miniaudio.h has already been included before this header)
 * ============================================================================ */
#ifdef miniaudio_h

static inline int blood_sa_list_devices_ma(void) {
    ma_context ctx;
    if (ma_context_init(NULL, 0u, NULL, &ctx) != MA_SUCCESS) {
        fprintf(stderr, "ERROR: failed to initialize audio context for device enumeration\n");
        return 1;
    }
    ma_device_info *pb = NULL;
    ma_uint32 pb_cnt = 0u;
    ma_device_info *cap = NULL;
    ma_uint32 cap_cnt = 0u;
    if (ma_context_get_devices(&ctx, &pb, &pb_cnt, &cap, &cap_cnt) != MA_SUCCESS) {
        fprintf(stderr, "ERROR: failed to enumerate audio devices\n");
        ma_context_uninit(&ctx);
        return 1;
    }
    printf("Playback devices (%u):\n", (unsigned)pb_cnt);
    for (ma_uint32 i = 0u; i < pb_cnt; ++i) {
        ma_device_info full;
        uint32_t max_ch = 2u;
        if (ma_context_get_device_info(&ctx, ma_device_type_playback, &pb[i].id, &full) == MA_SUCCESS) {
            for (ma_uint32 f = 0u; f < full.nativeDataFormatCount; ++f) {
                if (full.nativeDataFormats[f].channels > max_ch) max_ch = full.nativeDataFormats[f].channels;
            }
        }
        printf("  [%u] %s%s (up to %u ch)\n", (unsigned)i, pb[i].name,
               pb[i].isDefault ? " [default]" : "", (unsigned)max_ch);
    }
    printf("Capture devices (%u):\n", (unsigned)cap_cnt);
    for (ma_uint32 i = 0u; i < cap_cnt; ++i) {
        ma_device_info full;
        uint32_t max_ch = 1u;
        if (ma_context_get_device_info(&ctx, ma_device_type_capture, &cap[i].id, &full) == MA_SUCCESS) {
            for (ma_uint32 f = 0u; f < full.nativeDataFormatCount; ++f) {
                if (full.nativeDataFormats[f].channels > max_ch) max_ch = full.nativeDataFormats[f].channels;
            }
        }
        printf("  [%u] %s%s (up to %u ch)\n", (unsigned)i, cap[i].name,
               cap[i].isDefault ? " [default]" : "", (unsigned)max_ch);
    }
    ma_context_uninit(&ctx);
    return 0;
}

static inline bool blood_sa_resolve_device_ma(
    ma_context *ctx,
    bool is_capture,
    const char *query,
    ma_device_id *out_id,
    bool *out_has_id,
    char *out_name,
    size_t out_name_cap,
    uint32_t *out_max_ch
) {
    if (out_has_id) *out_has_id = false;
    if (out_name && out_name_cap > 0u) blood_sa_copy_str(out_name, out_name_cap, "Default");
    if (out_max_ch) *out_max_ch = is_capture ? 2u : 2u;
    if (!ctx) return false;

    ma_device_info *pb = NULL, *cap = NULL;
    ma_uint32 pb_cnt = 0u, cap_cnt = 0u;
    if (ma_context_get_devices(ctx, &pb, &pb_cnt, &cap, &cap_cnt) != MA_SUCCESS) {
        return false;
    }
    ma_device_info *list = is_capture ? cap : pb;
    ma_uint32 cnt = is_capture ? cap_cnt : pb_cnt;
    if (cnt == 0u) return false;

    ma_uint32 picked = cnt;
    if (!query || !query[0]) {
        for (ma_uint32 i = 0u; i < cnt; ++i) {
            if (list[i].isDefault) { picked = i; break; }
        }
        if (picked >= cnt) picked = 0u;
    } else {
        uint32_t num = 0u;
        if (blood_sa_parse_uint(query, &num)) {
            if (num < cnt) picked = num;
        } else {
            for (ma_uint32 i = 0u; i < cnt; ++i) {
                if (blood_sa_strcasestr(list[i].name, query)) { picked = i; break; }
            }
        }
        if (picked >= cnt) {
            fprintf(stderr, "[WARN] No %s audio device matching '%s' (run --list-devices to inspect)\n",
                    is_capture ? "capture" : "playback", query);
            return false;
        }
        if (out_id && out_has_id) {
            *out_id = list[picked].id;
            *out_has_id = true;
        }
    }

    if (out_name && out_name_cap > 0u) {
        blood_sa_copy_str(out_name, out_name_cap, list[picked].name);
    }
    if (out_max_ch) {
        ma_device_info full;
        uint32_t max_ch = 0u;
        if (ma_context_get_device_info(ctx, is_capture ? ma_device_type_capture : ma_device_type_playback,
                                       &list[picked].id, &full) == MA_SUCCESS) {
            for (ma_uint32 f = 0u; f < full.nativeDataFormatCount; ++f) {
                if (full.nativeDataFormats[f].channels > max_ch) max_ch = full.nativeDataFormats[f].channels;
            }
        }
        *out_max_ch = (max_ch > 0u) ? max_ch : (is_capture ? 1u : 2u);
    }
    return true;
}

static inline void blood_sa_log_negotiated_ma(
    const BloodStandaloneAudioConfig *cfg,
    const BloodStandaloneAudioStats *st
) {
    if (!cfg || !st) return;
    fprintf(stderr,
            "[OK] Audio %s: out='%s' (%u ch)%s%s%s | req=%uHz/%uf -> actual=%uHz/pb=%uf",
            st->duplex_active ? "DUPLEX" : "PLAYBACK",
            st->out_device_name[0] ? st->out_device_name : "Default",
            (unsigned)st->actual_playback_ch,
            st->duplex_active ? " in='" : "",
            st->duplex_active ? (st->in_device_name[0] ? st->in_device_name : "Default") : "",
            st->duplex_active ? "'" : "",
            (unsigned)cfg->req_sample_rate,
            (unsigned)cfg->req_period_frames,
            (unsigned)st->actual_sample_rate,
            (unsigned)st->actual_playback_period);
    if (st->duplex_active) {
        fprintf(stderr, "/cap=%uf (%u ch, src ch %u) | monitor=%s",
                (unsigned)st->actual_capture_period,
                (unsigned)st->actual_capture_ch,
                (unsigned)(cfg->in_channel_0 + 1u),
                cfg->monitor_armed ? "ON" : "OFF (muted; use --monitor or Audio menu to arm)");
    } else if (cfg->demo_tone && cfg->main_in_ch > 0u) {
        fprintf(stderr, " | source=DEMO-TONE");
    }
    fprintf(stderr, "\n");
    if (st->actual_sample_rate != cfg->req_sample_rate) {
        fprintf(stderr, "[WARN] Requested sample rate %u Hz rejected/adjusted -> using actual %u Hz\n",
                (unsigned)cfg->req_sample_rate, (unsigned)st->actual_sample_rate);
    }
    if (st->actual_playback_period > 0u && st->actual_playback_period != cfg->req_period_frames) {
        fprintf(stderr, "[WARN] Requested period %u frames adjusted by driver -> actual playback=%u frames\n",
                (unsigned)cfg->req_period_frames, (unsigned)st->actual_playback_period);
    }
}

#endif /* miniaudio_h */

#endif /* BLOOD_STANDALONE_AUDIO_H */
