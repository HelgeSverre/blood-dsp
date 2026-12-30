#ifndef BLOOD_RT_GUARD_H
#define BLOOD_RT_GUARD_H

#include <stdint.h>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#elif defined(_MSC_VER) && defined(_M_ARM64)
#include <intrin.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodFtzGuard {
    uint64_t saved;
} BloodFtzGuard;

static inline BloodFtzGuard blood_ftz_enter(void) {
    BloodFtzGuard g = { 0 };
#if defined(__aarch64__) && defined(__clang__)
    uint64_t fpcr = __builtin_arm_rsr64("fpcr");
    g.saved = fpcr;
    __builtin_arm_wsr64("fpcr", fpcr | (1ULL << 24)); /* FPCR.FZ */
#elif defined(__aarch64__)
    uint64_t fpcr = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    g.saved = fpcr;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (1ULL << 24))); /* FPCR.FZ */
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    unsigned int mxcsr = _mm_getcsr();
    g.saved = (uint64_t)mxcsr;
    _mm_setcsr(mxcsr | 0x8040u); /* FTZ (bit 15) + DAZ (bit 6) */
#elif defined(__x86_64__)
    unsigned int mxcsr = __builtin_ia32_stmxcsr();
    g.saved = (uint64_t)mxcsr;
    __builtin_ia32_ldmxcsr(mxcsr | 0x8040u); /* FTZ (bit 15) + DAZ (bit 6) */
#endif
    return g;
}

static inline void blood_ftz_leave(BloodFtzGuard g) {
#if defined(__aarch64__) && defined(__clang__)
    __builtin_arm_wsr64("fpcr", g.saved);
#elif defined(__aarch64__)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(g.saved));
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_setcsr((unsigned int)g.saved);
#elif defined(__x86_64__)
    __builtin_ia32_ldmxcsr((unsigned int)g.saved);
#else
    (void)g;
#endif
}

static inline uint64_t blood_ftz_read_raw(void) {
#if defined(__aarch64__) && defined(__clang__)
    return __builtin_arm_rsr64("fpcr");
#elif defined(__aarch64__)
    uint64_t fpcr = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    return fpcr;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return (uint64_t)_mm_getcsr();
#elif defined(__x86_64__)
    return (uint64_t)__builtin_ia32_stmxcsr();
#else
    return 0;
#endif
}

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_RT_GUARD_H */
