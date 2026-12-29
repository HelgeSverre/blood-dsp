#ifndef BLOOD_RT_GUARD_H
#define BLOOD_RT_GUARD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodFtzGuard {
    uint64_t saved;
} BloodFtzGuard;

static inline BloodFtzGuard blood_ftz_enter(void) {
    BloodFtzGuard g = { 0 };
#if defined(__aarch64__) || defined(_M_ARM64)
    uint64_t fpcr = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    g.saved = fpcr;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (1ULL << 24))); /* FPCR.FZ */
#elif defined(__x86_64__) || defined(_M_X64)
    unsigned int mxcsr = __builtin_ia32_stmxcsr();
    g.saved = (uint64_t)mxcsr;
    __builtin_ia32_ldmxcsr(mxcsr | 0x8040u); /* FTZ (bit 15) + DAZ (bit 6) */
#endif
    return g;
}

static inline void blood_ftz_leave(BloodFtzGuard g) {
#if defined(__aarch64__) || defined(_M_ARM64)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(g.saved));
#elif defined(__x86_64__) || defined(_M_X64)
    __builtin_ia32_ldmxcsr((unsigned int)g.saved);
#else
    (void)g;
#endif
}

static inline uint64_t blood_ftz_read_raw(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    uint64_t fpcr = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    return fpcr;
#elif defined(__x86_64__) || defined(_M_X64)
    return (uint64_t)__builtin_ia32_stmxcsr();
#else
    return 0;
#endif
}

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_RT_GUARD_H */
