/*
 * Automated verification for shared standalone audio routing, CLI config, and safe monitoring
 * (#13 mono input deinterleave, #14 macOS live duplex opt-in, #15 device/channel/buffer/monitor,
 * #17 headless standalone capture). Compiles cleanly as both C11 and C++17 with -Wall -Wextra -Werror.
 */
#include "blood_standalone_audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; fprintf(stderr, "FAIL: %s (line %d)\n", (msg), __LINE__); } \
} while (0)

static bool nearf(float a, float b) {
    return fabsf(a - b) < 1e-6f;
}

int main(void) {
    /* 1. #13 reproduction: distinct L/R interleaved frames (0.25, -0.5), (0.125, -0.75) with mono plugin */
    {
        const float in2[4] = { 0.25f, -0.5f, 0.125f, -0.75f };
        float l[4] = { 9.0f, 9.0f, 9.0f, 9.0f };
        float r[4] = { 9.0f, 9.0f, 9.0f, 9.0f };

        /* Mono plugin (main_in_ch=1) on stereo interface (dev_in_ch=2), ch 0 */
        uint32_t bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 0u, 1u, true, l, r);
        CHECK(bus_ch == 1u, "mono plugin publishes 1-channel main input bus");
        CHECK(nearf(l[0], 0.25f) && nearf(l[1], 0.125f), "mono plugin receives ch 0 at stride 2 (not silenced)");
        CHECK(nearf(r[0], 0.0f) && nearf(r[1], 0.0f), "mono plugin zeroes unused right scratch");

        /* Mono plugin selecting higher channel (ch 1 = right channel) */
        bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 1u, 1u, true, l, r);
        CHECK(bus_ch == 1u, "mono plugin ch 1 publishes 1-channel bus");
        CHECK(nearf(l[0], -0.5f) && nearf(l[1], -0.75f), "mono plugin selects ch 1 accurately");

        /* Mono plugin on mono interface (dev_in_ch=1) */
        const float in1[2] = { 0.4f, -0.2f };
        bus_ch = blood_sa_deinterleave_capture(in1, 2u, 1u, 0u, 1u, true, l, r);
        CHECK(bus_ch == 1u && nearf(l[0], 0.4f) && nearf(l[1], -0.2f), "mono plugin on 1-ch device");

        /* Mono plugin on 4-ch interface selecting ch 2 (1-based ch 3) */
        const float in4[8] = { 0.1f, 0.2f, 0.3f, 0.4f, -0.1f, -0.2f, -0.3f, -0.4f };
        bus_ch = blood_sa_deinterleave_capture(in4, 2u, 4u, 2u, 1u, true, l, r);
        CHECK(bus_ch == 1u && nearf(l[0], 0.3f) && nearf(l[1], -0.3f), "mono plugin on 4-ch device selects ch 3");
    }

    /* 2. Stereo plugin (main_in_ch=2) on 1-ch, 2-ch, and 4-ch interfaces */
    {
        float l[2] = { 0.0f, 0.0f }, r[2] = { 0.0f, 0.0f };
        const float in1[2] = { 0.6f, -0.3f };
        uint32_t bus_ch = blood_sa_deinterleave_capture(in1, 2u, 1u, 0u, 2u, true, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], 0.6f) && nearf(r[0], 0.6f), "stereo plugin duplicates 1-ch mono interface");

        const float in2[4] = { 0.25f, -0.5f, 0.125f, -0.75f };
        bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 0u, 2u, true, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], 0.25f) && nearf(r[0], -0.5f) && nearf(l[1], 0.125f) && nearf(r[1], -0.75f),
              "stereo plugin preserves distinct L/R ramps");

        /* Stereo plugin with top mono instrument channel (ch 2 on 2-ch interface) */
        bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 1u, 2u, true, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], -0.5f) && nearf(r[0], -0.5f),
              "stereo plugin maps top instrument channel to L & R");

        /* Stereo plugin on 4-ch interface starting at ch 2 (pair 3-4) */
        const float in4[8] = { 0.1f, 0.2f, 0.3f, 0.4f, -0.1f, -0.2f, -0.3f, -0.4f };
        bus_ch = blood_sa_deinterleave_capture(in4, 2u, 4u, 2u, 2u, true, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], 0.3f) && nearf(r[0], 0.4f) && nearf(l[1], -0.3f) && nearf(r[1], -0.4f),
              "stereo plugin selects higher-numbered stereo pair 3-4");
    }

    /* 3. Null capture, disarmed monitoring, and zero-input instrument */
    {
        float l[2] = { 1.0f, 1.0f }, r[2] = { 1.0f, 1.0f };
        const float in2[4] = { 0.8f, -0.8f, 0.5f, -0.5f };

        uint32_t bus_ch = blood_sa_deinterleave_capture(NULL, 2u, 2u, 0u, 2u, true, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], 0.0f) && nearf(r[0], 0.0f), "null capture produces silence");

        l[0] = 1.0f; r[0] = 1.0f;
        bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 0u, 2u, false, l, r);
        CHECK(bus_ch == 2u && nearf(l[0], 0.0f) && nearf(r[0], 0.0f), "disarmed monitoring outputs silence");

        l[0] = 1.0f; r[0] = 1.0f;
        bus_ch = blood_sa_deinterleave_capture(in2, 2u, 2u, 0u, 0u, true, l, r);
        CHECK(bus_ch == 0u && nearf(l[0], 0.0f) && nearf(r[0], 0.0f), "zero-input instrument publishes 0 input channels");
    }

    /* 4. Playback interleaving with output pair offset */
    {
        const float l[2] = { 0.5f, -0.25f };
        const float r[2] = { -0.5f, 0.75f };
        float out4[8];
        for (int i = 0; i < 8; ++i) out4[i] = 9.0f;
        blood_sa_interleave_playback(l, r, 2u, 4u, 2u, out4);
        CHECK(nearf(out4[0], 0.0f) && nearf(out4[1], 0.0f) && nearf(out4[2], 0.5f) && nearf(out4[3], -0.5f),
              "output pair 3-4 writes ch 2-3 and zeroes ch 0-1 (frame 0)");
        CHECK(nearf(out4[4], 0.0f) && nearf(out4[5], 0.0f) && nearf(out4[6], -0.25f) && nearf(out4[7], 0.75f),
              "output pair 3-4 writes ch 2-3 and zeroes ch 0-1 (frame 1)");
    }

    /* 5. CLI parser and config defaults (#14, #15, #17) */
    {
        BloodStandaloneAudioConfig cfg;
        blood_sa_config_init(&cfg, 1u, 3u, 2u); /* mono main + stereo sidechain */
        CHECK(cfg.main_in_ch == 1u && cfg.total_in_ch == 3u, "main bus width stays distinct from sidechain total");
        CHECK(!cfg.live_input && !cfg.monitor_armed && !cfg.demo_tone, "defaults are safe: live=off, monitor=off, demo=off");

        const char *argv[] = {
            "prog", "--live-input", "--input-channel", "2", "--output-pair", "3",
            "--sample-rate", "96000", "--buffer-size", "32",
            "--input-device", "Scarlett", "--output-device", "1"
        };
        int argc = (int)(sizeof(argv) / sizeof(argv[0]));
        for (int i = 1; i < argc; ++i) {
            CHECK(blood_sa_parse_arg(&cfg, argc, argv, &i) == 1, "parses valid CLI audio flag");
        }
        CHECK(cfg.live_input && !cfg.monitor_armed, "--live-input starts with monitor disarmed");
        CHECK(cfg.in_channel_0 == 1u && cfg.out_pair_0 == 2u, "1-based channels convert to 0-based");
        CHECK(cfg.req_sample_rate == 96000u && cfg.req_period_frames == 32u, "supports 96kHz / 32-frame request");
        CHECK(strcmp(cfg.in_device_query, "Scarlett") == 0 && strcmp(cfg.out_device_query, "1") == 0,
              "stores device queries");

        const char *mon_argv[] = { "prog", "--monitor" };
        int mi = 1;
        CHECK(blood_sa_parse_arg(&cfg, 2, mon_argv, &mi) == 1 && cfg.monitor_armed, "--monitor arms live monitoring");

        const char *bad_argv[] = { "prog", "--buffer-size", "4" };
        int bi = 1;
        CHECK(blood_sa_parse_arg(&cfg, 3, bad_argv, &bi) == -1, "rejects unsupported tiny buffer size");
    }

    /* 6. Observed callback size tracking (#15) */
    {
        BloodStandaloneAudioStats st;
        blood_sa_stats_reset(&st);
        blood_sa_record_callback_frames(&st, 64u);
        blood_sa_record_callback_frames(&st, 32u);
        blood_sa_record_callback_frames(&st, 127u);
        CHECK(BLOOD_SA_LOAD_RLX(st.obs_min_frames) == 32u, "tracks min observed frames");
        CHECK(BLOOD_SA_LOAD_RLX(st.obs_max_frames) == 127u, "tracks max observed frames");
        CHECK(BLOOD_SA_LOAD_RLX(st.obs_last_frames) == 127u, "tracks last observed frames");
        CHECK(BLOOD_SA_LOAD_RLX(st.callback_count) == 3u, "counts callbacks");
    }

    printf("[OK] standalone_audio_test: %d passed, %d failed\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
