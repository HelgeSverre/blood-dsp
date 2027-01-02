/*
 * OS-level real-time heap allocation spy for macOS (`DYLD_INSERT_LIBRARIES`)
 * and Linux (`LD_PRELOAD`).
 *
 * Counts exact libc malloc/calloc/realloc/free calls per calling thread while armed.
 */

#ifndef __APPLE__
#define _GNU_SOURCE
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

static _Thread_local int tls_armed = 0;
static _Thread_local uint64_t tls_mallocs = 0;
static _Thread_local uint64_t tls_frees = 0;

__attribute__((visibility("default")))
void alloc_spy_begin(void) {
    tls_mallocs = 0;
    tls_frees = 0;
    tls_armed = 1;
}

__attribute__((visibility("default")))
void alloc_spy_end(uint64_t *out_mallocs, uint64_t *out_frees) {
    tls_armed = 0;
    if (out_mallocs) *out_mallocs = tls_mallocs;
    if (out_frees) *out_frees = tls_frees;
}

#ifdef __APPLE__

static void *spy_malloc(size_t sz) {
    if (tls_armed) tls_mallocs++;
    return malloc(sz);
}

static void *spy_calloc(size_t n, size_t sz) {
    if (tls_armed) tls_mallocs++;
    return calloc(n, sz);
}

static void *spy_realloc(void *p, size_t sz) {
    if (tls_armed) tls_mallocs++;
    return realloc(p, sz);
}

static void spy_free(void *p) {
    if (tls_armed && p != NULL) tls_frees++;
    free(p);
}

#define DYLD_INTERPOSE(_repl, _orig) \
    __attribute__((used)) static struct { const void *repl; const void *orig; } _interpose_##_orig \
    __attribute__((section("__DATA,__interpose"))) = { \
        (const void *)(uintptr_t)&_repl, (const void *)(uintptr_t)&_orig \
    };

DYLD_INTERPOSE(spy_malloc, malloc)
DYLD_INTERPOSE(spy_calloc, calloc)
DYLD_INTERPOSE(spy_realloc, realloc)
DYLD_INTERPOSE(spy_free, free)

#else

#include <dlfcn.h>
#include <string.h>

static void *(*real_malloc)(size_t) = NULL;
static void *(*real_calloc)(size_t, size_t) = NULL;
static void *(*real_realloc)(void *, size_t) = NULL;
static void (*real_free)(void *) = NULL;
static int spy_resolving = 0;
static unsigned char boot_buf[65536];
static size_t boot_pos = 0;

static void resolve_real(void) {
    if (real_malloc) return;
    spy_resolving = 1;
    real_malloc = (void *(*)(size_t))dlsym(RTLD_NEXT, "malloc");
    real_calloc = (void *(*)(size_t, size_t))dlsym(RTLD_NEXT, "calloc");
    real_realloc = (void *(*)(void *, size_t))dlsym(RTLD_NEXT, "realloc");
    real_free = (void (*)(void *))dlsym(RTLD_NEXT, "free");
    spy_resolving = 0;
}

static int is_boot_ptr(void *p) {
    uintptr_t u = (uintptr_t)p;
    uintptr_t lo = (uintptr_t)boot_buf;
    return u >= lo && u < lo + sizeof(boot_buf);
}

__attribute__((visibility("default")))
void *malloc(size_t sz) {
    if (!real_malloc) resolve_real();
    if (tls_armed) tls_mallocs++;
    return real_malloc(sz);
}

__attribute__((visibility("default")))
void *calloc(size_t n, size_t sz) {
    if (spy_resolving) {
        size_t total = (n * sz + 15u) & ~(size_t)15u;
        if (boot_pos + total <= sizeof(boot_buf)) {
            void *p = boot_buf + boot_pos;
            boot_pos += total;
            memset(p, 0, total);
            return p;
        }
        return NULL;
    }
    if (!real_calloc) resolve_real();
    if (tls_armed) tls_mallocs++;
    return real_calloc(n, sz);
}

__attribute__((visibility("default")))
void *realloc(void *p, size_t sz) {
    if (!real_realloc) resolve_real();
    if (tls_armed) tls_mallocs++;
    if (is_boot_ptr(p)) {
        void *q = real_malloc(sz);
        if (q) memcpy(q, p, sz);
        return q;
    }
    return real_realloc(p, sz);
}

__attribute__((visibility("default")))
void free(void *p) {
    if (is_boot_ptr(p)) return;
    if (!real_free) resolve_real();
    if (tls_armed && p != NULL) tls_frees++;
    real_free(p);
}

#endif
