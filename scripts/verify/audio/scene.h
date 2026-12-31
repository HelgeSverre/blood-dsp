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
