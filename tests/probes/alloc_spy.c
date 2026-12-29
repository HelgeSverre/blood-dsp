/*
 * macOS DYLD_INSERT_LIBRARIES OS-level malloc/calloc/realloc/free interposer.
 * Counts actual libc heap allocations and deallocations per calling thread!
 */

#include <stdint.h>
#include <stdlib.h>

static _Thread_local int tls_armed = 0;
static _Thread_local uint64_t tls_mallocs = 0;
static _Thread_local uint64_t tls_frees = 0;

void alloc_spy_begin(void) {
    tls_mallocs = 0;
    tls_frees = 0;
    tls_armed = 1;
}

void alloc_spy_end(uint64_t *out_mallocs, uint64_t *out_frees) {
    tls_armed = 0;
    if (out_mallocs) *out_mallocs = tls_mallocs;
    if (out_frees) *out_frees = tls_frees;
}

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
