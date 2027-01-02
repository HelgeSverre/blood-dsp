/*
 * Cross-framework CLAP DSP benchmark & numerical-parity host.
 *
 * Drives real compiled CLAP plugins (Blood DSP, JUCE, DPF, iPlug2) through identical
 * CLAP 1.2.11 `clap_plugin_t::process()` calls:
 *   1. Verifies audio/numerical parity, measured algorithmic latency, and 1 kHz THD sanity.
 *   2. Measures RT CPU latency (p50, p99, max, missed deadlines) over N runs with rotated
 *      call order per block and warm-up blocks excluded (`CLOCK_MONOTONIC_RAW`).
 *   3. Counts exact libc malloc/free calls during every timed RT callback via `alloc_spy`.
 */

#include <clap/clap.h>
#include "bench_common.h"

#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define MAX_TRIALS 8
#define MAX_FRAMES 512
#define SAMPLE_RATE 48000.0
#define PI 3.14159265358979323846

typedef void (*spy_begin_fn)(void);
typedef void (*spy_end_fn)(uint64_t *, uint64_t *);

typedef struct {
    char label[64];
    char path[512];
    char plugin_id[256];
    void *lib;
    const clap_plugin_entry_t *entry;
    const clap_plugin_t *plugin;
    uint32_t reported_latency;
    int32_t measured_latency;
    double parity_metric;      /* eq4: rms_err, comp: gr_db, cab2048: rms_err vs ref */
    double parity_max_err;     /* eq4/cab2048: max sample err, comp: gr_diff_db vs blood */
    double tail_diff_db;       /* cab2048: tail energy diff dB vs analytical IR */
    double thd_pct;            /* 1 kHz coherent THD (%) */
    double gain_1k_db;         /* 1 kHz gain (dB) */
    uint64_t raw_bytes;
    uint64_t stripped_bytes;
    uint64_t *elapsed;
    float out[2][MAX_FRAMES];
} Trial;

static uint32_t ev_size(const clap_input_events_t *ev) { (void)ev; return 0u; }
static const clap_event_header_t *ev_get(const clap_input_events_t *ev, uint32_t i) {
    (void)ev; (void)i; abort();
}
static bool ev_push(const clap_output_events_t *ev, const clap_event_header_t *e) {
    (void)ev; (void)e; return true;
}
static const void *host_get_ext(const clap_host_t *h, const char *id) { (void)h; (void)id; return NULL; }
static void host_noop(const clap_host_t *h) { (void)h; }

static const clap_host_t g_host = {
    CLAP_VERSION_INIT,
    NULL,
    "Blood DSP Compare Host",
    "Blood DSP",
    "https://github.com/HelgeSverre/blood-dsp",
    "1.0.0",
    host_get_ext,
    host_noop,
    host_noop,
    host_noop,
};

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int cmp_u64(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

static int cmp_dbl(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static int parse_spec(Trial *t, const char *spec) {
    memset(t, 0, sizeof(*t));
    t->measured_latency = -1;
    const char *c1 = strchr(spec, ':');
    if (!c1 || c1 == spec) {
        fprintf(stderr, "Invalid plugin spec '%s' (expected label:path[:plugin_id])\n", spec);
        return 1;
    }
    size_t l_len = (size_t)(c1 - spec);
    if (l_len >= sizeof(t->label)) l_len = sizeof(t->label) - 1;
    memcpy(t->label, spec, l_len);
    t->label[l_len] = '\0';

    const char *rest = c1 + 1;
    const char *c2 = strchr(rest, ':');
    if (c2) {
        size_t p_len = (size_t)(c2 - rest);
        if (p_len >= sizeof(t->path)) p_len = sizeof(t->path) - 1;
        memcpy(t->path, rest, p_len);
        t->path[p_len] = '\0';
        snprintf(t->plugin_id, sizeof(t->plugin_id), "%s", c2 + 1);
    } else {
        snprintf(t->path, sizeof(t->path), "%s", rest);
        t->plugin_id[0] = '\0';
    }
    return 0;
}

static int open_trial(Trial *t, uint32_t frames) {
    struct stat st;
    if (stat(t->path, &st) == 0) t->raw_bytes = (uint64_t)st.st_size;
    char stripped_path[540];
    snprintf(stripped_path, sizeof(stripped_path), "%s.stripped", t->path);
    if (stat(stripped_path, &st) == 0) t->stripped_bytes = (uint64_t)st.st_size;
    else t->stripped_bytes = t->raw_bytes;

    t->lib = dlopen(t->path, RTLD_NOW | RTLD_LOCAL);
    if (!t->lib) {
        fprintf(stderr, "dlopen(%s) failed: %s\n", t->path, dlerror());
        return 1;
    }
    t->entry = (const clap_plugin_entry_t *)dlsym(t->lib, "clap_entry");
    if (!t->entry || !t->entry->init || !t->entry->init(t->path)) {
        fprintf(stderr, "clap_entry init failed for %s (%s)\n", t->label, t->path);
        return 1;
    }
    const clap_plugin_factory_t *factory =
        (const clap_plugin_factory_t *)t->entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
    if (!factory) {
        fprintf(stderr, "Missing CLAP plugin factory for %s\n", t->label);
        return 1;
    }
    uint32_t count = factory->get_plugin_count(factory);
    if (count == 0) {
        fprintf(stderr, "CLAP factory has 0 plugins for %s\n", t->label);
        return 1;
    }
    const char *chosen_id = NULL;
    if (t->plugin_id[0] != '\0') {
        for (uint32_t i = 0; i < count; ++i) {
            const clap_plugin_descriptor_t *d = factory->get_plugin_descriptor(factory, i);
            if (d && d->id && strcmp(d->id, t->plugin_id) == 0) {
                chosen_id = d->id;
                break;
            }
        }
        if (!chosen_id) {
            fprintf(stderr, "Plugin ID '%s' not found in %s\n", t->plugin_id, t->path);
            return 1;
        }
    } else {
        const clap_plugin_descriptor_t *d = factory->get_plugin_descriptor(factory, 0);
        if (!d || !d->id) {
            fprintf(stderr, "Missing descriptor 0 in %s\n", t->path);
            return 1;
        }
        chosen_id = d->id;
        snprintf(t->plugin_id, sizeof(t->plugin_id), "%s", chosen_id);
    }

    t->plugin = factory->create_plugin(factory, &g_host, chosen_id);
    const clap_plugin_t *p = t->plugin;
    if (!p || !p->init(p) || !p->activate(p, SAMPLE_RATE, frames, frames) || !p->start_processing(p)) {
        fprintf(stderr, "Failed CLAP lifecycle startup for %s (%s)\n", t->label, chosen_id);
        return 1;
    }
    if (p->get_extension) {
        const clap_plugin_latency_t *lat =
            (const clap_plugin_latency_t *)p->get_extension(p, CLAP_EXT_LATENCY);
        if (lat && lat->get) {
            t->reported_latency = lat->get(p);
        }
    }
    return 0;
}

static int reset_trial(Trial *t, uint32_t frames) {
    const clap_plugin_t *p = t->plugin;
    p->stop_processing(p);
    p->deactivate(p);
    if (!p->activate(p, SAMPLE_RATE, frames, frames) || !p->start_processing(p)) {
        fprintf(stderr, "Failed to re-activate %s\n", t->label);
        return 1;
    }
    if (p->reset) p->reset(p);
    return 0;
}

static void close_trial(Trial *t) {
    if (t->plugin) {
        t->plugin->stop_processing(t->plugin);
        t->plugin->deactivate(t->plugin);
        t->plugin->destroy(t->plugin);
        t->plugin = NULL;
    }
    if (t->entry && t->entry->deinit) {
        t->entry->deinit();
        t->entry = NULL;
    }
    free(t->elapsed);
    t->elapsed = NULL;
}

static int run_block(
    const Trial *t,
    const float *in_l,
    const float *in_r,
    float *out_l,
    float *out_r,
    uint32_t frames,
    int64_t steady_time)
{
    static clap_input_events_t in_ev = { NULL, ev_size, ev_get };
    static clap_output_events_t out_ev = { NULL, ev_push };
    float *in_ptrs[2] = { (float *)in_l, (float *)in_r };
    float *out_ptrs[2] = { out_l, out_r };
    clap_audio_buffer_t src = { .data32 = in_ptrs, .channel_count = 2 };
    clap_audio_buffer_t dst = { .data32 = out_ptrs, .channel_count = 2 };
    clap_process_t proc = {
        .steady_time = steady_time,
        .frames_count = frames,
        .transport = NULL,
        .audio_inputs = &src,
        .audio_outputs = &dst,
        .audio_inputs_count = 1,
        .audio_outputs_count = 1,
        .in_events = &in_ev,
        .out_events = &out_ev,
    };
    int st = t->plugin->process(t->plugin, &proc);
    return (st > 0) ? 0 : 1;
}

/* Coherent 1 kHz sine DFT + THD calculation over `n_meas` samples (multiple of 48 @ 48 kHz). */
static void measure_sine_thd_and_gain(
    Trial *t,
    uint32_t frames,
    double amp_lin,
    int warmup_samples,
    int meas_samples,
    double *out_gain_db,
    double *out_thd_pct)
{
    float in_l[MAX_FRAMES], in_r[MAX_FRAMES], out_l[MAX_FRAMES], out_r[MAX_FRAMES];
    int total = warmup_samples + meas_samples;
    double *cap = (double *)calloc((size_t)meas_samples, sizeof(double));
    double sum_in_sq = 0.0, sum_out_sq = 0.0;

    int pos = 0;
    while (pos < total) {
        for (uint32_t i = 0; i < frames; ++i) {
            int idx = pos + (int)i;
            float s = (float)(amp_lin * sin(2.0 * PI * 1000.0 * (double)idx / SAMPLE_RATE));
            in_l[i] = s;
            in_r[i] = s;
        }
        if (run_block(t, in_l, in_r, out_l, out_r, frames, pos) != 0) {
            fprintf(stderr, "Sine check process error for %s\n", t->label);
            exit(1);
        }
        for (uint32_t i = 0; i < frames; ++i) {
            int idx = pos + (int)i;
            if (idx >= warmup_samples && idx < total) {
                double xi = (double)in_l[i];
                double yi = (double)out_l[i];
                cap[idx - warmup_samples] = yi;
                sum_in_sq += xi * xi;
                sum_out_sq += yi * yi;
            }
        }
        pos += (int)frames;
    }

    *out_gain_db = 10.0 * log10((sum_out_sq + 1e-30) / (sum_in_sq + 1e-30));

    /* Exact coherent DFT bins for harmonics 1..5 of 1 kHz */
    double h_mag2[6] = { 0 };
    for (int h = 1; h <= 5; ++h) {
        double re = 0.0, im = 0.0;
        double w = 2.0 * PI * (1000.0 * (double)h) / SAMPLE_RATE;
        for (int n = 0; n < meas_samples; ++n) {
            double ang = w * (double)n;
            re += cap[n] * cos(ang);
            im -= cap[n] * sin(ang);
        }
        h_mag2[h] = re * re + im * im;
    }
    double harm_sq = h_mag2[2] + h_mag2[3] + h_mag2[4] + h_mag2[5];
    *out_thd_pct = (h_mag2[1] > 1e-30) ? (100.0 * sqrt(harm_sq / h_mag2[1])) : 0.0;
    free(cap);
}

static int verify_eq4(Trial *trials, int count, uint32_t frames) {
    printf("=== Parity & THD Verification: eq4 (%u frames @ 48 kHz) ===\n", frames);
    for (int k = 0; k < count; ++k) {
        if (reset_trial(&trials[k], frames) != 0) return 1;
    }

    const int n_blocks = (1024 + (int)frames - 1) / (int)frames;
    const int n_samples = n_blocks * (int)frames;
    float *ref_l = (float *)calloc((size_t)n_samples, sizeof(float));
    float *ref_r = (float *)calloc((size_t)n_samples, sizeof(float));
    double sq_err[MAX_TRIALS] = { 0 };
    double max_err[MAX_TRIALS] = { 0 };

    uint32_t seed_l = 127u, seed_r = 991u;
    float in_l[MAX_FRAMES], in_r[MAX_FRAMES];
    for (int b = 0; b < n_blocks; ++b) {
        for (uint32_t i = 0; i < frames; ++i) {
            seed_l = 1664525u * seed_l + 1013904223u;
            seed_r = 1664525u * seed_r + 1013904223u;
            in_l[i] = ((int)(seed_l >> 16) - 32768) * (0.5f / 32768.0f);
            in_r[i] = ((int)(seed_r >> 16) - 32768) * (0.5f / 32768.0f);
        }
        for (int k = 0; k < count; ++k) {
            if (run_block(&trials[k], in_l, in_r, trials[k].out[0], trials[k].out[1],
                          frames, (int64_t)b * frames) != 0) return 1;
            if (k == 0) {
                memcpy(ref_l + b * (int)frames, trials[0].out[0], frames * sizeof(float));
                memcpy(ref_r + b * (int)frames, trials[0].out[1], frames * sizeof(float));
            } else {
                for (uint32_t i = 0; i < frames; ++i) {
                    double dl = fabs((double)trials[k].out[0][i] - (double)ref_l[b * (int)frames + (int)i]);
                    double dr = fabs((double)trials[k].out[1][i] - (double)ref_r[b * (int)frames + (int)i]);
                    if (dl > max_err[k]) max_err[k] = dl;
                    if (dr > max_err[k]) max_err[k] = dr;
                    sq_err[k] += dl * dl + dr * dr;
                }
            }
        }
    }
    free(ref_l);
    free(ref_r);

    int fail = 0;
    const double amp_m6 = pow(10.0, -6.0 / 20.0);
    for (int k = 0; k < count; ++k) {
        double rms = sqrt(sq_err[k] / (2.0 * (double)n_samples));
        trials[k].parity_metric = rms;
        trials[k].parity_max_err = max_err[k];
        if (reset_trial(&trials[k], frames) != 0) return 1;
        measure_sine_thd_and_gain(&trials[k], frames, amp_m6, 4800, 4800,
                                  &trials[k].gain_1k_db, &trials[k].thd_pct);
        printf("  %-10s rms_err=%.3e max_err=%.3e gain_1k=%+.4f dB thd=%.6f%% latency=%u\n",
               trials[k].label, rms, max_err[k], trials[k].gain_1k_db, trials[k].thd_pct,
               trials[k].reported_latency);
        if (k > 0 && (rms >= 1.0e-4 || max_err[k] >= 1.0e-4)) {
            fprintf(stderr, "FAIL: eq4 parity error exceeded 1e-4 for %s\n", trials[k].label);
            fail = 1;
        }
        if (trials[k].thd_pct >= 0.01) {
            fprintf(stderr, "FAIL: eq4 THD too high (%.6f%%) for %s\n", trials[k].thd_pct, trials[k].label);
            fail = 1;
        }
    }
    return fail;
}

static int verify_comp(Trial *trials, int count, uint32_t frames) {
    printf("=== Parity & THD Verification: comp (%u frames @ 48 kHz) ===\n", frames);
    const double amp_m6  = pow(10.0, -6.0 / 20.0);
    const double amp_m24 = pow(10.0, -24.0 / 20.0);
    int fail = 0;
    double ref_gr = 0.0;

    for (int k = 0; k < count; ++k) {
        if (reset_trial(&trials[k], frames) != 0) return 1;
        double gain_m6_db = 0.0, thd_m6 = 0.0;
        measure_sine_thd_and_gain(&trials[k], frames, amp_m6, 48000, 4800, &gain_m6_db, &thd_m6);
        double gr_db = -gain_m6_db;

        if (reset_trial(&trials[k], frames) != 0) return 1;
        double gain_m24_db = 0.0, thd_m24 = 0.0;
        measure_sine_thd_and_gain(&trials[k], frames, amp_m24, 9600, 4800, &gain_m24_db, &thd_m24);

        if (k == 0) ref_gr = gr_db;
        double diff = fabs(gr_db - ref_gr);
        trials[k].parity_metric = gr_db;
        trials[k].parity_max_err = diff;
        trials[k].gain_1k_db = gain_m6_db;
        trials[k].thd_pct = thd_m6;

        printf("  %-10s gr_-6dBFS=%.4f dB (diff=%.4f dB) unity_-24dBFS=%+.4f dB thd=%.4f%% latency=%u\n",
               trials[k].label, gr_db, diff, gain_m24_db, thd_m6, trials[k].reported_latency);

        if (gr_db < 6.5 || gr_db > 9.5) {
            fprintf(stderr, "FAIL: comp GR out of expected range for %s (%.4f dB)\n", trials[k].label, gr_db);
            fail = 1;
        }
        if (diff > 0.5) {
            fprintf(stderr, "FAIL: comp GR diff > 0.5 dB for %s (%.4f dB vs %.4f dB)\n",
                    trials[k].label, gr_db, ref_gr);
            fail = 1;
        }
        if (fabs(gain_m24_db) > 0.05) {
            fprintf(stderr, "FAIL: comp below-threshold unity check failed for %s (%+.4f dB)\n",
                    trials[k].label, gain_m24_db);
            fail = 1;
        }
    }
    return fail;
}

static int verify_cab2048(Trial *trials, int count, uint32_t frames) {
    printf("=== Parity, Latency & Tail Energy Verification: cab2048 (%u frames @ 48 kHz) ===\n", frames);
    float expected_ir[BENCH_CABINET_TAPS];
    bench_fill_cabinet_ir(expected_ir, BENCH_CABINET_TAPS);

    double ref_head_e = 0.0, ref_tail_e = 0.0;
    for (int i = 0; i < 64; ++i) ref_head_e += (double)expected_ir[i] * (double)expected_ir[i];
    for (int i = 64; i < BENCH_CABINET_TAPS; ++i) ref_tail_e += (double)expected_ir[i] * (double)expected_ir[i];

    const int n_blocks = (2304 + (int)frames - 1) / (int)frames;
    const int n_samples = n_blocks * (int)frames;
    float in_l[MAX_FRAMES], in_r[MAX_FRAMES], out_l[MAX_FRAMES], out_r[MAX_FRAMES];
    int fail = 0;
    const double amp_m6 = pow(10.0, -6.0 / 20.0);

    for (int k = 0; k < count; ++k) {
        if (reset_trial(&trials[k], frames) != 0) return 1;
        double sq_err = 0.0, max_err = 0.0, stereo_diff = 0.0;
        double head_e = 0.0, tail_e = 0.0;
        int onset = -1;

        for (int b = 0; b < n_blocks; ++b) {
            memset(in_l, 0, frames * sizeof(float));
            memset(in_r, 0, frames * sizeof(float));
            if (b == 0) {
                in_l[0] = 1.0f;
                in_r[0] = 1.0f;
            }
            if (run_block(&trials[k], in_l, in_r, out_l, out_r, frames, (int64_t)b * frames) != 0) return 1;
            for (uint32_t i = 0; i < frames; ++i) {
                int idx = b * (int)frames + (int)i;
                double yl = (double)out_l[i];
                double yr = (double)out_r[i];
                double sd = fabs(yl - yr);
                if (sd > stereo_diff) stereo_diff = sd;
                if (onset < 0 && fabs(yl) > 0.1) onset = idx;
                double exp_v = (idx < BENCH_CABINET_TAPS) ? (double)expected_ir[idx] : 0.0;
                double d = fabs(yl - exp_v);
                if (d > max_err) max_err = d;
                sq_err += d * d;
                if (idx < 64) head_e += yl * yl;
                else if (idx < BENCH_CABINET_TAPS) tail_e += yl * yl;
            }
        }
        double rms_err = sqrt(sq_err / (double)n_samples);
        double tail_diff_db = 10.0 * log10((tail_e + 1e-30) / (ref_tail_e + 1e-30));
        double head_diff_db = 10.0 * log10((head_e + 1e-30) / (ref_head_e + 1e-30));
        trials[k].measured_latency = onset;
        trials[k].parity_metric = rms_err;
        trials[k].parity_max_err = max_err;
        trials[k].tail_diff_db = tail_diff_db;

        if (reset_trial(&trials[k], frames) != 0) return 1;
        measure_sine_thd_and_gain(&trials[k], frames, amp_m6, 4800, 4800,
                                  &trials[k].gain_1k_db, &trials[k].thd_pct);

        printf("  %-10s latency(rep/meas)=%u/%d rms_err=%.3e max_err=%.3e head_dB=%+.5f tail_dB=%+.5f L-R=%.2e thd=%.6f%%\n",
               trials[k].label, trials[k].reported_latency, onset, rms_err, max_err,
               head_diff_db, tail_diff_db, stereo_diff, trials[k].thd_pct);

        if (onset != 0 || trials[k].reported_latency != 0) {
            fprintf(stderr, "FAIL: cab2048 non-zero latency for %s (reported=%u measured=%d)\n",
                    trials[k].label, trials[k].reported_latency, onset);
            fail = 1;
        }
        if (rms_err >= 1.0e-4 || max_err >= 1.0e-4 || fabs(tail_diff_db) >= 0.05 || stereo_diff >= 1.0e-5) {
            fprintf(stderr, "FAIL: cab2048 IR parity failed for %s\n", trials[k].label);
            fail = 1;
        }
        if (trials[k].thd_pct >= 0.01) {
            fprintf(stderr, "FAIL: cab2048 THD too high (%.6f%%) for %s\n", trials[k].thd_pct, trials[k].label);
            fail = 1;
        }
    }
    return fail;
}

int main(int argc, char **argv) {
    const char *workload = "eq4";
    uint32_t frames = 64;
    int num_runs = 5;
    int warmup = 2048;
    int blocks = 65536;
    const char *csv_path = NULL;
    const char *specs[MAX_TRIALS];
    int count = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--workload") == 0 && i + 1 < argc) {
            workload = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            frames = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--runs") == 0 && i + 1 < argc) {
            num_runs = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--warmup") == 0 && i + 1 < argc) {
            warmup = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--blocks") == 0 && i + 1 < argc) {
            blocks = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        } else {
            if (count >= MAX_TRIALS) {
                fprintf(stderr, "Too many plugins (max %d)\n", MAX_TRIALS);
                return 1;
            }
            specs[count++] = argv[i];
        }
    }

    if (count < 1 || frames == 0 || frames > MAX_FRAMES || num_runs < 1 || blocks < 1) {
        fprintf(stderr,
                "Usage: %s --workload <eq4|comp|cab2048> --frames <64|128> [--runs 5] [--warmup 2048] "
                "[--blocks 65536] [--csv file.csv] <label:path[:plugin_id]> ...\n",
                argc > 0 ? argv[0] : "host");
        return 1;
    }

    spy_begin_fn alloc_spy_begin = (spy_begin_fn)dlsym(RTLD_DEFAULT, "alloc_spy_begin");
    spy_end_fn alloc_spy_end = (spy_end_fn)dlsym(RTLD_DEFAULT, "alloc_spy_end");
    if (!alloc_spy_begin || !alloc_spy_end) {
        fprintf(stderr, "WARNING: alloc_spy not preloaded (RT malloc counts will read 0!)\n");
    } else {
        printf("[alloc_spy] OS-level malloc/free interposition ACTIVE\n");
    }

    static Trial trials[MAX_TRIALS];
    for (int k = 0; k < count; ++k) {
        if (parse_spec(&trials[k], specs[k]) != 0) return 1;
        if (open_trial(&trials[k], frames) != 0) return 1;
        trials[k].elapsed = (uint64_t *)malloc(sizeof(uint64_t) * (size_t)blocks);
        if (!trials[k].elapsed) {
            fprintf(stderr, "Out of memory\n");
            return 1;
        }
    }

    /* Phase 1: Audio/numerical parity, latency & THD verification */
    int parity_rc = 0;
    if (strcmp(workload, "eq4") == 0) {
        parity_rc = verify_eq4(trials, count, frames);
    } else if (strcmp(workload, "comp") == 0) {
        parity_rc = verify_comp(trials, count, frames);
    } else if (strcmp(workload, "cab2048") == 0) {
        parity_rc = verify_cab2048(trials, count, frames);
    } else {
        fprintf(stderr, "Unknown workload: %s\n", workload);
        return 1;
    }
    if (parity_rc != 0) {
        for (int k = 0; k < count; ++k) close_trial(&trials[k]);
        return 1;
    }

    /* Phase 2: Multi-run rotated RT timing + exact heap allocation counting */
    FILE *csv = NULL;
    if (csv_path) {
        bool write_hdr = false;
        FILE *probe = fopen(csv_path, "r");
        if (!probe) write_hdr = true;
        else fclose(probe);
        csv = fopen(csv_path, "a");
        if (!csv) {
            fprintf(stderr, "Failed to open CSV '%s'\n", csv_path);
            return 1;
        }
        if (write_hdr) {
            fprintf(csv,
                    "workload,frames,run,framework,p50_ns,p99_ns,max_ns,misses,"
                    "rt_mallocs,rt_frees,latency_samples,parity_metric,parity_max_err,thd_pct,"
                    "raw_bytes,stripped_bytes\n");
        }
    }

    double p50_runs[MAX_TRIALS][32];
    double p99_runs[MAX_TRIALS][32];
    uint64_t overall_max[MAX_TRIALS] = { 0 };
    uint64_t overall_misses[MAX_TRIALS] = { 0 };
    uint64_t overall_mallocs[MAX_TRIALS] = { 0 };
    uint64_t overall_frees[MAX_TRIALS] = { 0 };

    clap_input_events_t in_ev = { NULL, ev_size, ev_get };
    clap_output_events_t out_ev = { NULL, ev_push };
    float input[2][MAX_FRAMES];
    float *in_ptrs[2] = { input[0], input[1] };
    clap_audio_buffer_t src = { .data32 = in_ptrs, .channel_count = 2 };

    const uint64_t deadline_ns = (uint64_t)frames * 1000000000ULL / 48000ULL;

    for (int r = 0; r < num_runs; ++r) {
        uint64_t run_mallocs[MAX_TRIALS] = { 0 };
        uint64_t run_frees[MAX_TRIALS] = { 0 };

        for (int k = 0; k < count; ++k) {
            if (reset_trial(&trials[k], frames) != 0) return 1;
        }

        uint32_t seed = 127u + (uint32_t)r * 7919u;
        for (int b = 0; b < warmup + blocks; ++b) {
            for (int c = 0; c < 2; ++c) {
                for (uint32_t i = 0; i < frames; ++i) {
                    seed = 1664525u * seed + 1013904223u;
                    input[c][i] = ((int)(seed >> 16) - 32768) * (0.5f / 32768.0f);
                }
            }
            for (int j = 0; j < count; ++j) {
                int idx = (b + j) % count;
                Trial *t = &trials[idx];
                float *out_ptrs[2] = { t->out[0], t->out[1] };
                clap_audio_buffer_t dst = { .data32 = out_ptrs, .channel_count = 2 };
                clap_process_t proc = {
                    .steady_time = (int64_t)b * frames,
                    .frames_count = frames,
                    .transport = NULL,
                    .audio_inputs = &src,
                    .audio_outputs = &dst,
                    .audio_inputs_count = 1,
                    .audio_outputs_count = 1,
                    .in_events = &in_ev,
                    .out_events = &out_ev,
                };
                if (b >= warmup && alloc_spy_begin) alloc_spy_begin();
                uint64_t t0 = now_ns();
                int st = t->plugin->process(t->plugin, &proc);
                uint64_t dt = now_ns() - t0;
                uint64_t m = 0, f = 0;
                if (b >= warmup && alloc_spy_end) alloc_spy_end(&m, &f);

                if (st <= 0) {
                    fprintf(stderr, "Process failed for %s (run %d block %d status %d)\n",
                            t->label, r + 1, b, st);
                    return 1;
                }
                if (b >= warmup) {
                    t->elapsed[b - warmup] = dt;
                    run_mallocs[idx] += m;
                    run_frees[idx] += f;
                }
            }
        }

        /* Sanity check final output samples are finite */
        for (int k = 0; k < count; ++k) {
            for (int c = 0; c < 2; ++c) {
                for (uint32_t i = 0; i < frames; ++i) {
                    if (!isfinite(trials[k].out[c][i])) {
                        fprintf(stderr, "FAIL: non-finite output from %s on run %d\n",
                                trials[k].label, r + 1);
                        return 1;
                    }
                }
            }
        }

        for (int k = 0; k < count; ++k) {
            qsort(trials[k].elapsed, (size_t)blocks, sizeof(uint64_t), cmp_u64);
            uint64_t p50 = trials[k].elapsed[blocks / 2];
            uint64_t p99 = trials[k].elapsed[(blocks * 99) / 100];
            uint64_t mx  = trials[k].elapsed[blocks - 1];
            uint64_t misses = 0;
            for (int i = 0; i < blocks; ++i) {
                if (trials[k].elapsed[i] > deadline_ns) misses++;
            }
            if (r < 32) {
                p50_runs[k][r] = (double)p50;
                p99_runs[k][r] = (double)p99;
            }
            if (mx > overall_max[k]) overall_max[k] = mx;
            overall_misses[k] += misses;
            overall_mallocs[k] += run_mallocs[k];
            overall_frees[k] += run_frees[k];

            uint32_t lat_out = (trials[k].measured_latency >= 0)
                                   ? (uint32_t)trials[k].measured_latency
                                   : trials[k].reported_latency;
            if (csv) {
                fprintf(csv, "%s,%u,%d,%s,%llu,%llu,%llu,%llu,%llu,%llu,%u,%.8g,%.8g,%.6f,%llu,%llu\n",
                        workload, frames, r + 1, trials[k].label,
                        (unsigned long long)p50, (unsigned long long)p99, (unsigned long long)mx,
                        (unsigned long long)misses,
                        (unsigned long long)run_mallocs[k], (unsigned long long)run_frees[k],
                        lat_out, trials[k].parity_metric, trials[k].parity_max_err, trials[k].thd_pct,
                        (unsigned long long)trials[k].raw_bytes,
                        (unsigned long long)trials[k].stripped_bytes);
            }
        }
    }

    if (csv) fclose(csv);

    printf("\n--- Summary (%s, %u frames @ 48 kHz, %d runs x %d callbacks, deadline %.3f ms) ---\n",
           workload, frames, num_runs, blocks, (double)deadline_ns / 1.0e6);
    printf("%-10s %10s %10s %10s %8s %10s %10s\n",
           "framework", "p50_us", "p99_us", "max_us", "misses", "rt_malloc", "rt_free");
    int nr = num_runs < 32 ? num_runs : 32;
    for (int k = 0; k < count; ++k) {
        qsort(p50_runs[k], (size_t)nr, sizeof(double), cmp_dbl);
        qsort(p99_runs[k], (size_t)nr, sizeof(double), cmp_dbl);
        double med_p50_us = p50_runs[k][nr / 2] / 1000.0;
        double med_p99_us = p99_runs[k][nr / 2] / 1000.0;
        double max_us = (double)overall_max[k] / 1000.0;
        printf("%-10s %10.3f %10.3f %10.3f %8llu %10llu %10llu\n",
               trials[k].label, med_p50_us, med_p99_us, max_us,
               (unsigned long long)overall_misses[k],
               (unsigned long long)overall_mallocs[k],
               (unsigned long long)overall_frees[k]);
    }
    printf("\n");

    for (int k = 0; k < count; ++k) close_trial(&trials[k]);
    return 0;
}
