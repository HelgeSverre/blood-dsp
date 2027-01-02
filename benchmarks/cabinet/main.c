#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern uint64_t cab_bench_create(void);
extern float cab_bench_run_block(uint64_t h, const float *in_ptr, float *out_ptr, uint32_t frames, uint32_t mode, uint32_t os_factor);
extern uint32_t cab_bench_publish_swap(uint64_t h, uint32_t which);
extern void cab_bench_destroy(uint64_t h);

typedef void (*spy_begin_fn)(void);
typedef void (*spy_end_fn)(uint64_t *, uint64_t *);

static int cmp_dbl(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

int main(void) {
    uint64_t h = cab_bench_create();
    if (!h) { fprintf(stderr, "create failed\n"); return 1; }
    spy_begin_fn alloc_spy_begin = (spy_begin_fn)dlsym(RTLD_DEFAULT, "alloc_spy_begin");
    spy_end_fn alloc_spy_end = (spy_end_fn)dlsym(RTLD_DEFAULT, "alloc_spy_end");

    float in[64], out[64];
    uint64_t seed = 42;
    for (int i = 0; i < 64; i++) {
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        in[i] = (float)((double)(seed & 0x7FFFFFFF) / 2147483647.0 * 2.0 - 1.0);
    }

    const int N = 10000;
    double *times = (double *)malloc(sizeof(double) * N);
    const char *modes[3] = {"direct", "hybrid", "proc_xswap"};
    uint32_t blocks[2] = {32, 64};
    uint32_t os_vals[3] = {0, 2, 4};

    printf("frames mode        os   p50_us   p99_us   max_us  hopMax_us  late  mallocs  frees\n");
    for (int bi = 0; bi < 2; bi++) {
        uint32_t blk = blocks[bi];
        double budget_us = (double)blk * 1e6 / 48000.0;
        for (int mi = 0; mi < 3; mi++) {
            for (int oi = 0; oi < 3; oi++) {
                uint32_t os = os_vals[oi];
                // Warmup
                for (int w = 0; w < 512; w++) {
                    cab_bench_run_block(h, in, out, blk, (uint32_t)mi, os);
                }
                double hop_max = 0.0;
                int late = 0;
                uint64_t tot_m = 0, tot_f = 0;
                for (int n = 0; n < N; n++) {
                    if (mi == 2 && (n & 127) == 0) {
                        cab_bench_publish_swap(h, (uint32_t)((n >> 7) & 1));
                    }
                    if (alloc_spy_begin) alloc_spy_begin();
                    uint64_t t0 = now_ns();
                    volatile float s = cab_bench_run_block(h, in, out, blk, (uint32_t)mi, os);
                    (void)s;
                    uint64_t t1 = now_ns();
                    uint64_t m = 0, f = 0;
                    if (alloc_spy_end) alloc_spy_end(&m, &f);
                    tot_m += m; tot_f += f;
                    double us = (double)(t1 - t0) / 1000.0;
                    times[n] = us;
                    if (us > budget_us) late++;
                    if (blk == 64 || (n & 1) == 1) {
                        if (us > hop_max) hop_max = us;
                    }
                }
                qsort(times, N, sizeof(double), cmp_dbl);
                printf("%6u %-11s %ux %8.2f %8.2f %8.2f %10.2f %5d %8llu %6llu\n",
                       blk, modes[mi], os, times[N / 2], times[(N * 99) / 100], times[N - 1],
                       hop_max, late, (unsigned long long)tot_m, (unsigned long long)tot_f);
            }
        }
    }

    free(times);
    cab_bench_destroy(h);
    return 0;
}
