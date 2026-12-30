#include <stdbool.h>
#include <stdint.h>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

/*
 * Hardware FTZ/DAZ floating-point mode guard for Blood DSP test suites.
 * Mirrors `shims/include/blood_rt_guard.h` so tests run under the exact same
 * subnormal handling as the native CLAP / VST3 / AUv2 / LV2 / Standalone shims:
 *   - ARM64 / Apple Silicon: FPCR.FZ (bit 24)
 *   - x86_64:                MXCSR FTZ (bit 15) + DAZ (bit 6) = 0x8040
 */

static inline uint64_t blood_arm64_read_fpcr(void) {
#if defined(__aarch64__) && defined(__clang__)
    return __builtin_arm_rsr64("fpcr");
#elif defined(__aarch64__)
    uint64_t fpcr = 0;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    return fpcr;
#else
    return 0;
#endif
}

static inline void blood_arm64_write_fpcr(uint64_t val) {
#if defined(__aarch64__) && defined(__clang__)
    __builtin_arm_wsr64("fpcr", val);
#elif defined(__aarch64__)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(val));
#else
    (void)val;
#endif
}

uint64_t blood_dsp_test_ftz_enter(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    uint64_t fpcr = blood_arm64_read_fpcr();
    blood_arm64_write_fpcr(fpcr | (1ULL << 24));
    return fpcr;
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    unsigned int mxcsr = _mm_getcsr();
    _mm_setcsr(mxcsr | 0x8040u);
    return (uint64_t)mxcsr;
#elif defined(__x86_64__)
    unsigned int mxcsr = __builtin_ia32_stmxcsr();
    __builtin_ia32_ldmxcsr(mxcsr | 0x8040u);
    return (uint64_t)mxcsr;
#else
    return 0;
#endif
}

void blood_dsp_test_ftz_leave(uint64_t saved) {
#if defined(__aarch64__) || defined(_M_ARM64)
    blood_arm64_write_fpcr(saved);
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_setcsr((unsigned int)saved);
#elif defined(__x86_64__)
    __builtin_ia32_ldmxcsr((unsigned int)saved);
#else
    (void)saved;
#endif
}

uint64_t blood_dsp_test_ftz_read_raw(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return blood_arm64_read_fpcr();
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return (uint64_t)_mm_getcsr();
#elif defined(__x86_64__)
    return (uint64_t)__builtin_ia32_stmxcsr();
#else
    return 0;
#endif
}

bool blood_dsp_test_ftz_is_enabled(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return (blood_dsp_test_ftz_read_raw() & (1ULL << 24)) != 0;
#elif defined(__x86_64__) || defined(_M_X64)
    return (blood_dsp_test_ftz_read_raw() & 0x8040u) == 0x8040u;
#else
    return false;
#endif
}

/*
 * Volatile floating-point addition barrier so `--release` (-O3) cannot
 * constant-fold subnormal arithmetic away when verifying hardware FTZ/DAZ.
 */
float blood_dsp_test_ftz_add_f32(float a, float b) {
    volatile float va = a;
    volatile float vb = b;
    return va + vb;
}
