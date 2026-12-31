/*
 * vst3_latency_host — a minimal VST3 host in C that checks `restartComponent(kLatencyChanged)`.
 *
 *   vst3_latency_host <plugin binary> --param ID --value PLAIN [--back PLAIN0]
 *
 * The plugin binary is the file inside the bundle:
 *   macOS    X.vst3/Contents/MacOS/X
 *   Linux    X.vst3/Contents/<arch>-linux/X.so
 *   Windows  X.vst3/Contents/x86_64-win/X.vst3
 *
 * Steps: create the component, hand it an IComponentHandler, activate and process silence (no
 * restart may be requested), set the parameter (edit controller and input parameter changes), keep processing while
 * the main thread's event loop runs, and expect exactly one `restartComponent` with
 * kLatencyChanged, on the main thread, after which `getLatencySamples` returns a new value.
 *
 * The plugin's main-thread timer needs an event loop: this host runs the CFRunLoop on macOS, pumps
 * window messages on Windows, and on Linux offers `Steinberg::Linux::IRunLoop` through the host
 * context and fires the timers the plugin registers.
 *
 * Build (macOS):  clang -std=c11 -O2 -Wall -Wextra -Werror -I shims/direct_vst3 \
 *                   scripts/verify/latency/vst3_latency_host.c -o vst3_latency_host -framework CoreFoundation
 * Build (Linux):  cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/direct_vst3 \
 *                   scripts/verify/latency/vst3_latency_host.c -o vst3_latency_host -ldl -lpthread
 * Build (MSVC):   cl /nologo /std:c11 /O2 /W3 /WX /I shims\direct_vst3 scripts\verify\latency\vst3_latency_host.c user32.lib
 */

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#else
#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 700
#endif
#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#endif
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

#include "blood_vst3_c_abi.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define UID(a, b, c, d) { \
    (uint8_t)((a) & 0xFFu), (uint8_t)(((a) >> 8) & 0xFFu), (uint8_t)(((a) >> 16) & 0xFFu), (uint8_t)(((a) >> 24) & 0xFFu), \
    (uint8_t)(((b) >> 16) & 0xFFu), (uint8_t)(((b) >> 24) & 0xFFu), (uint8_t)((b) & 0xFFu), (uint8_t)(((b) >> 8) & 0xFFu), \
    (uint8_t)(((c) >> 24) & 0xFFu), (uint8_t)(((c) >> 16) & 0xFFu), (uint8_t)(((c) >> 8) & 0xFFu), (uint8_t)((c) & 0xFFu), \
    (uint8_t)(((d) >> 24) & 0xFFu), (uint8_t)(((d) >> 16) & 0xFFu), (uint8_t)(((d) >> 8) & 0xFFu), (uint8_t)((d) & 0xFFu) }
#else
#define UID(a, b, c, d) { \
    (uint8_t)(((a) >> 24) & 0xFFu), (uint8_t)(((a) >> 16) & 0xFFu), (uint8_t)(((a) >> 8) & 0xFFu), (uint8_t)((a) & 0xFFu), \
    (uint8_t)(((b) >> 24) & 0xFFu), (uint8_t)(((b) >> 16) & 0xFFu), (uint8_t)(((b) >> 8) & 0xFFu), (uint8_t)((b) & 0xFFu), \
    (uint8_t)(((c) >> 24) & 0xFFu), (uint8_t)(((c) >> 16) & 0xFFu), (uint8_t)(((c) >> 8) & 0xFFu), (uint8_t)((c) & 0xFFu), \
    (uint8_t)(((d) >> 24) & 0xFFu), (uint8_t)(((d) >> 16) & 0xFFu), (uint8_t)(((d) >> 8) & 0xFFu), (uint8_t)((d) & 0xFFu) }
#endif

static const blood_tuid kFUnknownIID         = UID(0x00000000u, 0x00000000u, 0xC0000000u, 0x00000046u);
static const blood_tuid kIComponentIID       = UID(0xE831FF31u, 0xF2D54301u, 0x928EBBEEu, 0x25697802u);
static const blood_tuid kIAudioProcessorIID  = UID(0x42043F99u, 0xB7DA453Cu, 0xA569E79Du, 0x9AAEC33Du);
static const blood_tuid kIEditControllerIID  = UID(0xDCD7BBE3u, 0x7742448Du, 0xA874AACCu, 0x979C759Eu);
static const blood_tuid kIComponentHandlerIID = UID(0x93A0BEA3u, 0x0BD045DBu, 0x8E890B0Cu, 0xC1E46AC6u);
static const blood_tuid kIRunLoopIID         = UID(0x18C35366u, 0x97764F1Au, 0x9C5B8385u, 0x7A871389u);

/* Vtable layouts of the interfaces this host calls (pluginterfaces/vst). */
typedef struct IComponentVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *initialize)(void *self, void *context);
    blood_tresult (BLOOD_VST3_API *terminate)(void *self);
    blood_tresult (BLOOD_VST3_API *getControllerClassId)(void *self, blood_tuid cid);
    blood_tresult (BLOOD_VST3_API *setIoMode)(void *self, int32_t mode);
    int32_t       (BLOOD_VST3_API *getBusCount)(void *self, int32_t type, int32_t dir);
    blood_tresult (BLOOD_VST3_API *getBusInfo)(void *self, int32_t type, int32_t dir, int32_t idx, BloodBusInfo *info);
    blood_tresult (BLOOD_VST3_API *getRoutingInfo)(void *self, void *inInfo, void *outInfo);
    blood_tresult (BLOOD_VST3_API *activateBus)(void *self, int32_t type, int32_t dir, int32_t idx, uint8_t state);
    blood_tresult (BLOOD_VST3_API *setActive)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *setState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *getState)(void *self, void *state);
} IComponentVtbl;

typedef struct IAudioProcessorVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *setBusArrangements)(void *self, uint64_t *in, int32_t ni, uint64_t *out, int32_t no);
    blood_tresult (BLOOD_VST3_API *getBusArrangement)(void *self, int32_t dir, int32_t idx, uint64_t *arr);
    blood_tresult (BLOOD_VST3_API *canProcessSampleSize)(void *self, int32_t sz);
    uint32_t      (BLOOD_VST3_API *getLatencySamples)(void *self);
    blood_tresult (BLOOD_VST3_API *setupProcessing)(void *self, BloodProcessSetup *setup);
    blood_tresult (BLOOD_VST3_API *setProcessing)(void *self, uint8_t state);
    blood_tresult (BLOOD_VST3_API *process)(void *self, BloodProcessData *data);
    uint32_t      (BLOOD_VST3_API *getTailSamples)(void *self);
} IAudioProcessorVtbl;

typedef struct IEditControllerVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *initialize)(void *self, void *context);
    blood_tresult (BLOOD_VST3_API *terminate)(void *self);
    blood_tresult (BLOOD_VST3_API *setComponentState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *setState)(void *self, void *state);
    blood_tresult (BLOOD_VST3_API *getState)(void *self, void *state);
    int32_t       (BLOOD_VST3_API *getParameterCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getParameterInfo)(void *self, int32_t idx, BloodParameterInfo *info);
    blood_tresult (BLOOD_VST3_API *getParamStringByValue)(void *self, uint32_t id, double norm, blood_char16 *str128);
    blood_tresult (BLOOD_VST3_API *getParamValueByString)(void *self, uint32_t id, blood_char16 *str, double *norm);
    double        (BLOOD_VST3_API *normalizedParamToPlain)(void *self, uint32_t id, double norm);
    double        (BLOOD_VST3_API *plainParamToNormalized)(void *self, uint32_t id, double plain);
    double        (BLOOD_VST3_API *getParamNormalized)(void *self, uint32_t id);
    blood_tresult (BLOOD_VST3_API *setParamNormalized)(void *self, uint32_t id, double norm);
    blood_tresult (BLOOD_VST3_API *setComponentHandler)(void *self, void *handler);
    void         *(BLOOD_VST3_API *createView)(void *self, const char *name);
} IEditControllerVtbl;

typedef struct { const IComponentVtbl *v; } IComponent;
typedef struct { const IAudioProcessorVtbl *v; } IAudioProcessor;
typedef struct { const IEditControllerVtbl *v; } IEditController;
typedef struct { const BloodIPluginFactoryVtbl *v; } IPluginFactory;

#define BLOCK 256
#define MAX_BUS 8
#define K_LATENCY_CHANGED (1 << 3)

static int g_fail = 0;
static int g_restarts = 0, g_restart_flags = 0, g_restarts_off_main = 0;

static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

#if defined(_WIN32)
static DWORD g_main_thread;
static bool on_main_thread(void) { return GetCurrentThreadId() == g_main_thread; }
#else
static pthread_t g_main_thread;
static bool on_main_thread(void) { return pthread_equal(pthread_self(), g_main_thread) != 0; }
#endif

static bool uid_eq(const blood_tuid a, const blood_tuid b) { return memcmp(a, b, 16) == 0; }

/* --- IComponentHandler ------------------------------------------------------------------------ */
static blood_tresult BLOOD_VST3_API h_qi(void *s, const blood_tuid iid, void **obj) {
    if (uid_eq(iid, kFUnknownIID) || uid_eq(iid, kIComponentHandlerIID)) { *obj = s; return BLOOD_K_OK; }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}
static uint32_t BLOOD_VST3_API h_ref(void *s) { (void)s; return 1u; }
static blood_tresult BLOOD_VST3_API h_edit(void *s, uint32_t id) { (void)s; (void)id; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API h_perform(void *s, uint32_t id, double v) { (void)s; (void)id; (void)v; return BLOOD_K_OK; }
static blood_tresult BLOOD_VST3_API h_restart(void *s, int32_t flags) {
    (void)s;
    g_restarts++;
    g_restart_flags |= flags;
    if (!on_main_thread()) g_restarts_off_main++;
    return BLOOD_K_OK;
}
static const BloodIComponentHandlerVtbl k_handler_vtbl = { { h_qi, h_ref, h_ref }, h_edit, h_perform, h_edit, h_restart };
static BloodIComponentHandler g_handler = { &k_handler_vtbl };

/* --- Host context: FUnknown, plus IRunLoop on Linux --------------------------------------------- */
typedef struct TimerHandlerVtbl {
    BloodFUnknownVtbl base;
    void (BLOOD_VST3_API *onTimer)(void *self);
} TimerHandlerVtbl;
typedef struct { const TimerHandlerVtbl *v; } TimerHandler;

typedef struct RunLoopVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *registerEventHandler)(void *self, void *handler, int fd);
    blood_tresult (BLOOD_VST3_API *unregisterEventHandler)(void *self, void *handler);
    blood_tresult (BLOOD_VST3_API *registerTimer)(void *self, void *handler, uint64_t ms);
    blood_tresult (BLOOD_VST3_API *unregisterTimer)(void *self, void *handler);
} RunLoopVtbl;

static TimerHandler *g_timers[4];
static int g_timer_registrations = 0;

static blood_tresult BLOOD_VST3_API rl_qi(void *s, const blood_tuid iid, void **obj) {
#if defined(__linux__)
    bool run_loop = uid_eq(iid, kIRunLoopIID);
#else
    bool run_loop = false; /* macOS and Windows plugins use the system's own main-thread timers */
    (void)kIRunLoopIID;
#endif
    if (uid_eq(iid, kFUnknownIID) || run_loop) { *obj = s; return BLOOD_K_OK; }
    *obj = NULL;
    return BLOOD_K_NO_INTERFACE;
}
static blood_tresult BLOOD_VST3_API rl_ev(void *s, void *h, int fd) { (void)s; (void)h; (void)fd; return BLOOD_K_NOT_IMPL; }
static blood_tresult BLOOD_VST3_API rl_unev(void *s, void *h) { (void)s; (void)h; return BLOOD_K_NOT_IMPL; }
static blood_tresult BLOOD_VST3_API rl_timer(void *s, void *h, uint64_t ms) {
    (void)s;
    (void)ms;
    for (int i = 0; i < 4; ++i) {
        if (!g_timers[i]) { g_timers[i] = (TimerHandler *)h; g_timer_registrations++; return BLOOD_K_OK; }
    }
    return BLOOD_K_INTERNAL_ERR;
}
static blood_tresult BLOOD_VST3_API rl_untimer(void *s, void *h) {
    (void)s;
    for (int i = 0; i < 4; ++i) if (g_timers[i] == (TimerHandler *)h) g_timers[i] = NULL;
    return BLOOD_K_OK;
}
static const RunLoopVtbl k_run_loop_vtbl = { { rl_qi, h_ref, h_ref }, rl_ev, rl_unev, rl_timer, rl_untimer };
static struct { const RunLoopVtbl *v; } g_host_context = { &k_run_loop_vtbl };

/* Lets the main thread's event loop run for about `seconds`. */
static void pump(double seconds) {
#if defined(__APPLE__)
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds, false);
#elif defined(_WIN32)
    DWORD end = GetTickCount() + (DWORD)(seconds * 1000.0);
    while (GetTickCount() < end) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(5);
    }
#else
    struct timespec ts = { 0, (long)(seconds * 1.0e9) };
    nanosleep(&ts, NULL);
    for (int i = 0; i < 4; ++i) if (g_timers[i]) g_timers[i]->v->onTimer(g_timers[i]);
#endif
}

/* --- One parameter change for one process call (IParameterChanges with a single queue) ---------- */
static uint32_t g_change_id;
static double g_change_value;
static bool g_change_armed = false;

static blood_tresult BLOOD_VST3_API pc_qi(void *s, const blood_tuid iid, void **obj) {
    (void)iid;
    *obj = s; /* the plugin only asks these objects for themselves */
    return BLOOD_K_OK;
}
static uint32_t BLOOD_VST3_API q_id(void *s) { (void)s; return g_change_id; }
static int32_t BLOOD_VST3_API q_count(void *s) { (void)s; return 1; }
static blood_tresult BLOOD_VST3_API q_point(void *s, int32_t index, int32_t *offset, double *value) {
    (void)s;
    if (index != 0) return BLOOD_K_INVALID_ARG;
    if (offset) *offset = 0;
    if (value) *value = g_change_value;
    return BLOOD_K_OK;
}
static blood_tresult BLOOD_VST3_API q_add(void *s, int32_t offset, double value, int32_t *index) {
    (void)s; (void)offset; (void)value; (void)index;
    return BLOOD_K_NOT_IMPL;
}
static const BloodIParamValueQueueVtbl k_queue_vtbl = { { pc_qi, h_ref, h_ref }, q_id, q_count, q_point, q_add };
static BloodIParamValueQueue g_queue = { &k_queue_vtbl };

static int32_t BLOOD_VST3_API pc_count(void *s) { (void)s; return 1; }
static BloodIParamValueQueue *BLOOD_VST3_API pc_data(void *s, int32_t index) { (void)s; return index == 0 ? &g_queue : NULL; }
static BloodIParamValueQueue *BLOOD_VST3_API pc_add(void *s, const uint32_t *id, int32_t *index) {
    (void)s; (void)id; (void)index;
    return NULL;
}
static const BloodIParameterChangesVtbl k_changes_vtbl = { { pc_qi, h_ref, h_ref }, pc_count, pc_data, pc_add };
static BloodIParameterChanges g_changes = { &k_changes_vtbl };

static float g_buf[2][MAX_BUS][2][BLOCK];
static float *g_ptrs[2][MAX_BUS][2];
static BloodAudioBusBuffers g_bus[2][MAX_BUS];
static int32_t g_bus_count[2];

static void process_blocks(IAudioProcessor *proc, int blocks) {
    BloodProcessData d;
    memset(&d, 0, sizeof(d));
    d.numSamples = BLOCK;
    d.numInputs = g_bus_count[0];
    d.numOutputs = g_bus_count[1];
    d.inputs = g_bus[0];
    d.outputs = g_bus[1];
    for (int i = 0; i < blocks; ++i) {
        /* A pending change travels in the first block, as a host's automation would. */
        d.inputParameterChanges = g_change_armed ? &g_changes : NULL;
        g_change_armed = false;
        proc->v->process(proc, &d);
    }
}

static void run(IAudioProcessor *proc, double seconds) {
    for (int s = 0; s < 10; ++s) {
        process_blocks(proc, 10);
        pump(seconds / 10.0);
    }
}

int main(int argc, char **argv) {
    const char *path = NULL;
    uint32_t param = 0u;
    double value = 0.0, back = 0.0;
    bool have_param = false, have_back = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--param") == 0 && i + 1 < argc) { param = (uint32_t)strtoul(argv[++i], NULL, 0); have_param = true; }
        else if (strcmp(argv[i], "--value") == 0 && i + 1 < argc) value = atof(argv[++i]);
        else if (strcmp(argv[i], "--back") == 0 && i + 1 < argc) { back = atof(argv[++i]); have_back = true; }
        else path = argv[i];
    }
    if (!path || !have_param) {
        fprintf(stderr, "usage: vst3_latency_host <plugin binary> --param ID --value PLAIN [--back PLAIN0]\n");
        return 1;
    }

    typedef void *(BLOOD_VST3_API *FactoryFn)(void);
    FactoryFn get_factory = NULL;
#if defined(_WIN32)
    g_main_thread = GetCurrentThreadId();
    HMODULE lib = LoadLibraryA(path);
    if (!lib) { fprintf(stderr, "LoadLibrary failed (%lu)\n", (unsigned long)GetLastError()); return 1; }
    typedef bool (*InitFn)(void);
    InitFn init = (InitFn)(void *)GetProcAddress(lib, "InitDll");
    if (init) init();
    get_factory = (FactoryFn)(void *)GetProcAddress(lib, "GetPluginFactory");
#else
    g_main_thread = pthread_self();
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    typedef bool (*EntryFn)(void *);
#if defined(__APPLE__)
    EntryFn entry = (EntryFn)dlsym(lib, "bundleEntry");
#else
    EntryFn entry = (EntryFn)dlsym(lib, "ModuleEntry");
#endif
    if (entry) entry(NULL);
    get_factory = (FactoryFn)dlsym(lib, "GetPluginFactory");
#endif
    IPluginFactory *fac = get_factory ? (IPluginFactory *)get_factory() : NULL;
    if (!fac) { fprintf(stderr, "no GetPluginFactory\n"); return 1; }

    BloodPClassInfo ci;
    memset(&ci, 0, sizeof(ci));
    void *obj = NULL;
    if (fac->v->getClassInfo(fac, 0, &ci) != BLOOD_K_OK
        || fac->v->createInstance(fac, (const char *)ci.cid, (const char *)kIComponentIID, &obj) != BLOOD_K_OK || !obj) {
        fprintf(stderr, "could not create the component\n");
        return 1;
    }
    printf("plugin: %s\n", ci.name);
    IComponent *comp = (IComponent *)obj;
    IAudioProcessor *proc = NULL;
    IEditController *ctrl = NULL;
    check(comp->v->initialize(comp, &g_host_context) == BLOOD_K_OK, "component initializes");
    check(comp->v->base.queryInterface(comp, kIAudioProcessorIID, (void **)&proc) == BLOOD_K_OK && proc
          && comp->v->base.queryInterface(comp, kIEditControllerIID, (void **)&ctrl) == BLOOD_K_OK && ctrl,
          "audio processor and edit controller found");
    if (!proc || !ctrl) return 1;
    ctrl->v->initialize(ctrl, &g_host_context);
    check(ctrl->v->setComponentHandler(ctrl, &g_handler) == BLOOD_K_OK, "component handler set");
#if defined(__linux__)
    check(g_timer_registrations == 1, "plugin registered one timer with the host run loop");
#endif

    for (int dir = 0; dir < 2; ++dir) {
        int32_t n = comp->v->getBusCount(comp, 0, dir);
        if (n > MAX_BUS) n = MAX_BUS;
        g_bus_count[dir] = n;
        for (int32_t b = 0; b < n; ++b) {
            comp->v->activateBus(comp, 0, dir, b, 1u);
            g_ptrs[dir][b][0] = g_buf[dir][b][0];
            g_ptrs[dir][b][1] = g_buf[dir][b][1];
            g_bus[dir][b].numChannels = 2;
            g_bus[dir][b].channelBuffers32 = g_ptrs[dir][b];
        }
    }
    BloodProcessSetup setup = { 0, 0, BLOCK, 48000.0 };
    check(proc->v->setupProcessing(proc, &setup) == BLOOD_K_OK, "setupProcessing");
    check(comp->v->setActive(comp, 1u) == BLOOD_K_OK, "setActive(true)");
    proc->v->setProcessing(proc, 1u);

    run(proc, 0.5);
    uint32_t known = proc->v->getLatencySamples(proc); /* the host's view from here on */
    g_restarts = 0;
    g_restart_flags = 0;
    run(proc, 0.6);
    check(g_restarts == 0, "idle: no restartComponent");

    double targets[2] = { value, back };
    int rounds = have_back ? 2 : 1;
    for (int r = 0; r < rounds; ++r) {
        int had = g_restarts;
        g_restart_flags = 0;
        double norm = ctrl->v->plainParamToNormalized(ctrl, param, targets[r]);
        /* Both routes a host uses: the edit controller on the UI thread, and the processor's input
         * parameter changes. A separate-controller plugin only acts on the second. */
        check(ctrl->v->setParamNormalized(ctrl, param, norm) == BLOOD_K_OK, "parameter set through the edit controller");
        g_change_id = param;
        g_change_value = norm;
        g_change_armed = true;
        run(proc, 0.8);
        int got = g_restarts - had;
        printf("      param %u = %g: restartComponent x%d, flags 0x%x\n", (unsigned)param, targets[r], got, (unsigned)g_restart_flags);
        check(got == 1, "restartComponent called exactly once");
        check((g_restart_flags & K_LATENCY_CHANGED) != 0, "flags include kLatencyChanged");
        /* What a host does next: restart the component and ask again. */
        proc->v->setProcessing(proc, 0u);
        comp->v->setActive(comp, 0u);
        comp->v->setActive(comp, 1u);
        proc->v->setProcessing(proc, 1u);
        uint32_t now = proc->v->getLatencySamples(proc);
        printf("      getLatencySamples: %u -> %u\n", (unsigned)known, (unsigned)now);
        check(now != known, "getLatencySamples returns a new value");
        known = now;
        run(proc, 0.6);
        check(g_restarts - had == 1, "no repeated restartComponent for the same value");
    }
    check(g_restarts_off_main == 0, "every restartComponent arrived on the main thread");

    proc->v->setProcessing(proc, 0u);
    comp->v->setActive(comp, 0u);
    ctrl->v->setComponentHandler(ctrl, NULL);
    ctrl->v->terminate(ctrl);
    comp->v->terminate(comp);
#if defined(__linux__)
    check(g_timers[0] == NULL, "plugin unregistered its timer on terminate");
#endif
    ctrl->v->base.release(ctrl);
    proc->v->base.release(proc);
    comp->v->base.release(comp);
    printf("%s\n", g_fail == 0 ? "OK" : "FAILED");
    return g_fail == 0 ? 0 : 1;
}
