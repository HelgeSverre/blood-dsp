/*
 * clap_latency_host — a minimal CLAP host that checks how a plugin reports a run-time change of
 * latency (and, with --expect tail, of its tail).
 *
 *   clap_latency_host <plugin binary> --param ID --value V [--back V0] [--expect latency|tail]
 *
 * The plugin binary is the file inside the bundle on macOS (X.clap/Contents/MacOS/X) and the .clap
 * file itself on Linux and Windows.
 *
 * What it does, following the CLAP rules:
 *   1. activate, start processing, run silent blocks; nothing may be requested
 *   2. send one parameter event (ID = V) in a process call, keep processing, and call
 *      `on_main_thread` between blocks whenever the plugin asked with `request_callback`
 *   latency: 3. expect `request_restart`; `latency.changed` must NOT have been called while active
 *            4. deactivate, activate: expect `latency.changed` inside `activate`, and a new value
 *               from `latency.get`
 *            5. with --back: the same again with the parameter set to V0
 *   tail:    3. expect `tail.changed` during a process call (the audio thread), and a new value
 *               from `tail.get`
 *
 * Exit code 0 when every expectation held.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/vendor/clap/include \
 *          scripts/verify/latency/clap_latency_host.c -o clap_latency_host -ldl
 *        cl /nologo /std:c11 /O2 /W3 /WX /I shims\vendor\clap\include scripts\verify\latency\clap_latency_host.c
 */

#if defined(_WIN32)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <clap/clap.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 256u
#define MAX_PORTS 8u
#define MAX_CH 8u

typedef struct Host {
    clap_host_t host;
    int  callback_requests;
    int  restart_requests;
    int  latency_changed_calls;
    int  latency_changed_while_active;
    int  latency_changed_in_activate;
    int  tail_changed_calls;
    int  tail_changed_outside_process;
    bool callback_pending;
    bool in_activate;
    bool in_process;
    bool active;
} Host;

static Host g;
static int g_fail = 0;

static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

static void host_latency_changed(const clap_host_t *h) {
    (void)h;
    g.latency_changed_calls++;
    if (g.in_activate) g.latency_changed_in_activate++;
    else if (g.active) g.latency_changed_while_active++;
}
static void host_tail_changed(const clap_host_t *h) {
    (void)h;
    g.tail_changed_calls++;
    if (!g.in_process) g.tail_changed_outside_process++;
}
static const clap_host_latency_t k_host_latency = { host_latency_changed };
static const clap_host_tail_t k_host_tail = { host_tail_changed };

static const void *host_get_extension(const clap_host_t *h, const char *id) {
    (void)h;
    if (strcmp(id, CLAP_EXT_LATENCY) == 0) return &k_host_latency;
    if (strcmp(id, CLAP_EXT_TAIL) == 0) return &k_host_tail;
    return NULL;
}
static void host_request_restart(const clap_host_t *h) { (void)h; g.restart_requests++; }
static void host_request_process(const clap_host_t *h) { (void)h; }
static void host_request_callback(const clap_host_t *h) {
    (void)h;
    g.callback_requests++;
    g.callback_pending = true;
}

/* One optional parameter event per block. */
typedef struct EvList {
    clap_input_events_t      in;
    clap_event_param_value_t ev;
    bool                     has;
} EvList;
static uint32_t ev_size(const clap_input_events_t *l) { return ((const EvList *)l->ctx)->has ? 1u : 0u; }
static const clap_event_header_t *ev_get(const clap_input_events_t *l, uint32_t i) {
    const EvList *e = (const EvList *)l->ctx;
    return (e->has && i == 0u) ? &e->ev.header : NULL;
}
static bool out_try_push(const clap_output_events_t *l, const clap_event_header_t *e) {
    (void)l;
    (void)e;
    return true;
}

static float g_in[MAX_PORTS][MAX_CH][BLOCK];
static float g_out[MAX_PORTS][MAX_CH][BLOCK];
static float *g_in_ptrs[MAX_PORTS][MAX_CH];
static float *g_out_ptrs[MAX_PORTS][MAX_CH];
static clap_audio_buffer_t g_in_bufs[MAX_PORTS];
static clap_audio_buffer_t g_out_bufs[MAX_PORTS];
static uint32_t g_in_count, g_out_count;
static int64_t g_steady;

static void setup_ports(const clap_plugin_t *pl) {
    const clap_plugin_audio_ports_t *ap = (const clap_plugin_audio_ports_t *)pl->get_extension(pl, CLAP_EXT_AUDIO_PORTS);
    for (int is_in = 0; is_in < 2; ++is_in) {
        uint32_t n = ap ? ap->count(pl, is_in != 0) : 0u;
        if (n > MAX_PORTS) n = MAX_PORTS;
        for (uint32_t i = 0u; i < n; ++i) {
            clap_audio_port_info_t info;
            memset(&info, 0, sizeof(info));
            uint32_t ch = (ap->get(pl, i, is_in != 0, &info) && info.channel_count <= MAX_CH) ? info.channel_count : 2u;
            clap_audio_buffer_t *b = is_in ? &g_in_bufs[i] : &g_out_bufs[i];
            memset(b, 0, sizeof(*b));
            for (uint32_t c = 0u; c < ch; ++c) {
                if (is_in) g_in_ptrs[i][c] = g_in[i][c];
                else g_out_ptrs[i][c] = g_out[i][c];
            }
            b->data32 = is_in ? g_in_ptrs[i] : g_out_ptrs[i];
            b->channel_count = ch;
        }
        if (is_in) g_in_count = n;
        else g_out_count = n;
    }
}

/* One audio block, then the main-thread callback if the plugin asked for one. */
static void run_block(const clap_plugin_t *pl, const clap_event_param_value_t *ev) {
    EvList el;
    memset(&el, 0, sizeof(el));
    el.in.ctx = &el;
    el.in.size = ev_size;
    el.in.get = ev_get;
    if (ev) {
        el.ev = *ev;
        el.has = true;
    }
    clap_output_events_t out = { NULL, out_try_push };
    clap_process_t p;
    memset(&p, 0, sizeof(p));
    p.steady_time = g_steady;
    p.frames_count = BLOCK;
    p.audio_inputs = g_in_bufs;
    p.audio_outputs = g_out_bufs;
    p.audio_inputs_count = g_in_count;
    p.audio_outputs_count = g_out_count;
    p.in_events = &el.in;
    p.out_events = &out;
    g.in_process = true;
    pl->process(pl, &p);
    g.in_process = false;
    g_steady += BLOCK;
    if (g.callback_pending) {
        g.callback_pending = false;
        pl->on_main_thread(pl);
    }
}

static void run_blocks(const clap_plugin_t *pl, uint32_t n) {
    for (uint32_t i = 0u; i < n; ++i) run_block(pl, NULL);
}

static bool activate(const clap_plugin_t *pl) {
    g.in_activate = true;
    bool ok = pl->activate(pl, 48000.0, 1u, BLOCK);
    g.in_activate = false;
    g.active = ok;
    return ok && pl->start_processing(pl);
}
static void deactivate(const clap_plugin_t *pl) {
    pl->stop_processing(pl);
    pl->deactivate(pl);
    g.active = false;
}

static clap_event_param_value_t param_event(clap_id id, double value) {
    clap_event_param_value_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.header.size = sizeof(ev);
    ev.header.type = CLAP_EVENT_PARAM_VALUE;
    ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    ev.param_id = id;
    ev.note_id = -1;
    ev.port_index = -1;
    ev.channel = -1;
    ev.key = -1;
    ev.value = value;
    return ev;
}

/* Sends the parameter and processes about 0.4 s. */
static void change_param(const clap_plugin_t *pl, clap_id id, double value) {
    clap_event_param_value_t ev = param_event(id, value);
    run_block(pl, &ev);
    run_blocks(pl, 75u);
}

static void latency_round(const clap_plugin_t *pl, const clap_plugin_latency_t *lat, clap_id id, double value) {
    char msg[160];
    uint32_t before = lat->get(pl);
    int restarts = g.restart_requests, changed = g.latency_changed_calls;
    change_param(pl, id, value);
    uint32_t reported = lat->get(pl);
    printf("      param %u = %g: latency %u -> %u samples, request_callback x%d, request_restart x%d\n",
           (unsigned)id, value, (unsigned)before, (unsigned)reported, g.callback_requests,
           g.restart_requests - restarts);
    check(reported != before, "the plugin's latency value changed");
    check(g.restart_requests - restarts == 1, "request_restart called exactly once");
    check(g.latency_changed_calls == changed, "latency.changed not called while active");
    run_blocks(pl, 200u); /* about a second more: no repeated requests for the same value */
    check(g.restart_requests - restarts == 1, "no further request_restart for the same value");

    int in_act = g.latency_changed_in_activate;
    deactivate(pl);
    check(activate(pl), "plugin activates again");
    snprintf(msg, sizeof(msg), "latency.changed called inside activate (now %u samples)", (unsigned)lat->get(pl));
    check(g.latency_changed_in_activate - in_act == 1, msg);
    check(lat->get(pl) == reported, "latency.get matches after the restart");
    run_blocks(pl, 200u);
    check(g.restart_requests - restarts == 1, "no request_restart after the restart");
}

int main(int argc, char **argv) {
    const char *path = NULL;
    const char *expect = "latency";
    clap_id param = 0u;
    double value = 0.0, back = 0.0;
    bool have_param = false, have_back = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--param") == 0 && i + 1 < argc) { param = (clap_id)strtoul(argv[++i], NULL, 0); have_param = true; }
        else if (strcmp(argv[i], "--value") == 0 && i + 1 < argc) value = atof(argv[++i]);
        else if (strcmp(argv[i], "--back") == 0 && i + 1 < argc) { back = atof(argv[++i]); have_back = true; }
        else if (strcmp(argv[i], "--expect") == 0 && i + 1 < argc) expect = argv[++i];
        else path = argv[i];
    }
    if (!path || !have_param) {
        fprintf(stderr, "usage: clap_latency_host <plugin binary> --param ID --value V [--back V0] [--expect latency|tail]\n");
        return 1;
    }

#if defined(_WIN32)
    HMODULE lib = LoadLibraryA(path);
    if (!lib) { fprintf(stderr, "LoadLibrary failed (%lu)\n", (unsigned long)GetLastError()); return 1; }
    const clap_plugin_entry_t *entry = (const clap_plugin_entry_t *)(void *)GetProcAddress(lib, "clap_entry");
#else
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    const clap_plugin_entry_t *entry = (const clap_plugin_entry_t *)dlsym(lib, "clap_entry");
#endif
    if (!entry || !entry->init(path)) { fprintf(stderr, "no clap_entry or init failed\n"); return 1; }
    const clap_plugin_factory_t *fac = (const clap_plugin_factory_t *)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
    const clap_plugin_descriptor_t *desc = (fac && fac->get_plugin_count(fac) > 0u) ? fac->get_plugin_descriptor(fac, 0u) : NULL;
    if (!desc) { fprintf(stderr, "no plugin in the factory\n"); return 1; }

    memset(&g, 0, sizeof(g));
    g.host.clap_version = CLAP_VERSION;
    g.host.name = "clap_latency_host";
    g.host.vendor = "Blood DSP";
    g.host.url = "";
    g.host.version = "1";
    g.host.get_extension = host_get_extension;
    g.host.request_restart = host_request_restart;
    g.host.request_process = host_request_process;
    g.host.request_callback = host_request_callback;

    const clap_plugin_t *pl = fac->create_plugin(fac, &g.host, desc->id);
    if (!pl || !pl->init(pl)) { fprintf(stderr, "create or init failed\n"); return 1; }
    printf("plugin: %s (%s)\n", desc->name, desc->id);
    setup_ports(pl);

    const clap_plugin_latency_t *lat = (const clap_plugin_latency_t *)pl->get_extension(pl, CLAP_EXT_LATENCY);
    const clap_plugin_tail_t *tail = (const clap_plugin_tail_t *)pl->get_extension(pl, CLAP_EXT_TAIL);
    check(lat != NULL && tail != NULL, "plugin has clap.latency and clap.tail");
    if (!lat || !tail) return 1;

    check(activate(pl), "plugin activates");
    int startup_changed = g.latency_changed_calls;
    run_blocks(pl, 400u); /* about two seconds with no parameter traffic */
    check(g.restart_requests == 0, "idle: no request_restart");
    check(g.latency_changed_calls == startup_changed && g.tail_changed_calls == 0, "idle: no latency.changed or tail.changed");
    printf("      idle: %d request_callback in 400 blocks\n", g.callback_requests);
    check(g.callback_requests <= 4, "idle: at most about one main-thread look a second");

    if (strcmp(expect, "tail") == 0) {
        uint32_t before = tail->get(pl);
        change_param(pl, param, value);
        uint32_t after = tail->get(pl);
        printf("      param %u = %g: tail %u -> %u samples, tail.changed x%d\n",
               (unsigned)param, value, (unsigned)before, (unsigned)after, g.tail_changed_calls);
        check(after != before, "the plugin's tail value changed");
        check(g.tail_changed_calls == 1, "tail.changed called exactly once");
        check(g.tail_changed_outside_process == 0, "tail.changed called during process (audio thread)");
        check(g.restart_requests == 0, "a tail change does not request a restart");
    } else {
        latency_round(pl, lat, param, value);
        if (have_back) latency_round(pl, lat, param, back);
    }
    check(g.latency_changed_while_active == 0, "latency.changed never called while active");

    deactivate(pl);
    pl->destroy(pl);
    entry->deinit();
    printf("%s\n", g_fail == 0 ? "OK" : "FAILED");
    return g_fail == 0 ? 0 : 1;
}
