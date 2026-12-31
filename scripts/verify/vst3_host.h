/* Shared VST3 host interfaces and component lifecycle for offline probes. */
#pragma once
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

#if defined(_WIN32)
static DWORD g_main_thread;
static bool on_main_thread(void) { return GetCurrentThreadId() == g_main_thread; }
#else
static pthread_t g_main_thread;
static bool on_main_thread(void) { return pthread_equal(pthread_self(), g_main_thread) != 0; }
#endif

static uint32_t BLOOD_VST3_API h_ref(void *s) { (void)s; return 1u; }
static bool uid_eq(const blood_tuid a, const blood_tuid b) { return memcmp(a, b, 16) == 0; }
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

static IPluginFactory *open_factory(const char *path) {
    typedef void *(BLOOD_VST3_API *FactoryFn)(void);
    FactoryFn get_factory = NULL;
#if defined(_WIN32)
    g_main_thread = GetCurrentThreadId();
    HMODULE lib = LoadLibraryA(path);
    if (!lib) { fprintf(stderr, "LoadLibrary failed (%lu)\n", (unsigned long)GetLastError()); return NULL; }
    typedef bool (*InitFn)(void);
    InitFn init = (InitFn)(void *)GetProcAddress(lib, "InitDll");
    if (init) init();
    get_factory = (FactoryFn)(void *)GetProcAddress(lib, "GetPluginFactory");
#else
    g_main_thread = pthread_self();
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return NULL; }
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
    return fac;
}
