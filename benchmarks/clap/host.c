// Offline CLAP adapter microbenchmark. Exactly one instance of each adapter.
#include "filter.h"
#include <clap/clap.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { Warmup = 2048, Runs = 65536, Count = 5, Frames = 128 };
typedef struct {
    const char *name;
    const clap_plugin_entry_t *entry;
    const clap_plugin_t *plugin;
    uint64_t elapsed[Runs];
    float data[2][Frames];
} Trial;

static uint32_t size(const clap_input_events_t *ev) { (void)ev; return 0; }
static const clap_event_header_t *get(const clap_input_events_t *ev, uint32_t i) { (void)ev; (void)i; abort(); }
static bool push(const clap_output_events_t *ev, const clap_event_header_t *e) { (void)ev; (void)e; abort(); }
static const void *extension(const clap_host_t *h, const char *id) { (void)h; (void)id; return NULL; }
static void noop(const clap_host_t *h) { (void)h; }
static const clap_host_t host = {CLAP_VERSION,
                                 NULL,
                                 "Callback probe",
                                 "Blood DSP",
                                 "https://github.com/HelgeSverre/blood-dsp",
                                 "1",
                                 extension,
                                 noop,
                                 noop,
                                 noop};

static int open_trial(Trial *t, const char *path) {
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    t->entry = dlsym(lib, "clap_entry");
    if (!t->entry || !t->entry->init || !t->entry->init(path)) {
        fprintf(stderr, "Failed to initialize CLAP entry for %s\n", path);
        return 1;
    }
    const clap_plugin_factory_t *factory = t->entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
    if (!factory || factory->get_plugin_count(factory) != 1) {
        fprintf(stderr, "Expected single-plugin CLAP factory for %s\n", path);
        return 1;
    }
    const clap_plugin_descriptor_t *desc = factory->get_plugin_descriptor(factory, 0);
    if (!desc || !desc->id) {
        fprintf(stderr, "Missing plugin descriptor for %s\n", path);
        return 1;
    }
    t->plugin = factory->create_plugin(factory, &host, desc->id);
    const clap_plugin_t *p = t->plugin;
    if (!p || !p->init(p) || !p->activate(p, 48000, Frames, Frames) || !p->start_processing(p)) {
        fprintf(stderr, "Failed to start CLAP plugin lifecycle for %s\n", path);
        return 1;
    }
    t->name = path;
    return 0;
}
static uint64_t now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}
static int compare(const void *a, const void *b) {
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}
int main(int argc, char **argv) {
    if (argc != Count) {
        fprintf(stderr, "Usage: %s <blood.clap> <vessel.clap> <cplug.clap> <dpf.clap>\n",
                argc > 0 ? argv[0] : "host");
        return 1;
    }
    static Trial trials[Count];
    trials[0].name = "raw";
    Filter state = {0};
    for (int k = 1; k < Count; k++) {
        if (open_trial(&trials[k], argv[k]) != 0) return 1;
    }
    clap_input_events_t events = {NULL, size, get};
    clap_output_events_t emitted = {NULL, push};
    float input[2][Frames];
    float *in[] = {input[0], input[1]};
    clap_audio_buffer_t src = {.data32 = in, .channel_count = 2};
    uint32_t seed = 127;
    for (int b = 0; b < Warmup + Runs; b++) {
        for (int c = 0; c < 2; c++)
            for (int i = 0; i < Frames; i++) {
                seed = 1664525u * seed + 1013904223u;
                input[c][i] = ((int)(seed >> 16) - 32768) * (1.0f / 32768.0f);
            }
        // Rotate the first callback. Compare every output before timing the next block.
        for (int j = 0; j < Count; j++) {
            Trial *t = &trials[(b + j) % Count];
            const clap_plugin_t *p = t->plugin;
            float *out[] = {t->data[0], t->data[1]};
            clap_audio_buffer_t dst = {.data32 = out, .channel_count = 2};
            clap_process_t proc = {.steady_time = (int64_t)b * Frames,
                                   .frames_count = Frames,
                                   .audio_inputs = &src,
                                   .audio_outputs = &dst,
                                   .audio_inputs_count = 1,
                                   .audio_outputs_count = 1,
                                   .in_events = &events,
                                   .out_events = &emitted};
            int status = CLAP_PROCESS_CONTINUE;
            uint64_t start = now();
            if (p)
                status = p->process(p, &proc);
            else
                filter(&state, in[0], in[1], out[0], out[1], Frames);
            uint64_t duration = now() - start;
            if (status <= 0) {
                fprintf(stderr, "Process failed for %s in block %d (status=%d)\n", t->name, b, status);
                return 1;
            }
            if (b >= Warmup)
                t->elapsed[b - Warmup] = duration;
        }
        for (int k = 1; k < Count; k++) {
            if (memcmp(trials[0].data, trials[k].data, sizeof(input))) {
                fprintf(stderr, "Output mismatch for %s in block %d\n", trials[k].name, b);
                return 1;
            }
        }
    }
    puts("path,median_ns,p99_ns,max_ns,misses");
    for (int k = 0; k < Count; k++) {
        Trial *t = &trials[k];
        const clap_plugin_t *p = t->plugin;
        if (p) {
            p->stop_processing(p);
            p->deactivate(p);
            p->destroy(p);
            t->entry->deinit();
        }
        qsort(t->elapsed, Runs, sizeof(uint64_t), compare);
        int misses = 0;
        for (int i = 0; i < Runs; i++)
            if (t->elapsed[i] * 48000ull > Frames * 1000000000ull)
                misses++;
        printf("%s,%llu,%llu,%llu,%d\n", t->name, (unsigned long long)t->elapsed[Runs / 2],
               (unsigned long long)t->elapsed[Runs * 99 / 100], (unsigned long long)t->elapsed[Runs - 1],
               misses);
    }
}
