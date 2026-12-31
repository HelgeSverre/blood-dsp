// One render per process. run.mjs supplies a sequence of blocks and their events.
#pragma once
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blood_dsp_v1.h"
#ifdef _WIN32
#include <windows.h>
static inline void *open_binary(const char *path) { return LoadLibraryA(path); }
#define symbol(handle, name) GetProcAddress((HMODULE)handle, name)
#else
#include <dlfcn.h>
static inline void *open_binary(const char *path) {
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib)
        fprintf(stderr, "%s\n", dlerror());
    return lib;
}
#define symbol dlsym
#endif

enum { CAP = 512 };
typedef struct {
    int frames, count;
    int64_t time;
    int inputs;
    float in[2][CAP], out[2][CAP];
    BloodEventV1 events[CAP];
} Block;
extern Block block;
int next_block(void);
void save_block(void);

// Post uses MIDI 1.0 on LV2 and AUv2. Require the same float velocity as on native.
static inline void encode_note(BloodEventV1 e, uint8_t msg[3]) {
    assert(e.kind == BLOOD_EVT_NOTE_ON || e.kind == BLOOD_EVT_NOTE_OFF);
    msg[0] = e.kind == BLOOD_EVT_NOTE_ON ? 0x90 : 0x80;
    msg[1] = (uint8_t)e.key;
    msg[2] = (uint8_t)(e.value * 127.0 + 0.5);
    assert((float)e.value == msg[2] / 127.0f);
}
