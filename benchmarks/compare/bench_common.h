#ifndef BENCH_COMMON_H
#define BENCH_COMMON_H

/*
 * Shared DSP parameters, deterministic cabinet IR generator, and reference C++ DSP kernels
 * for wrapper frameworks without built-in parametric EQ / compressor widgets (DPF, iPlug2).
 */

#include <math.h>
#include <stdint.h>

#define BENCH_WORKLOAD_EQ4     0
#define BENCH_WORKLOAD_COMP    1
#define BENCH_WORKLOAD_CAB2048 2

#define BENCH_CABINET_TAPS 2048

/* Workload 1: 4-band stereo parametric EQ @ 48 kHz */
#define BENCH_EQ_HPF_HZ      80.0
#define BENCH_EQ_HPF_Q       0.7071
#define BENCH_EQ_BELL1_HZ    250.0
#define BENCH_EQ_BELL1_Q     1.2
#define BENCH_EQ_BELL1_DB   -3.0
#define BENCH_EQ_BELL2_HZ    2500.0
#define BENCH_EQ_BELL2_Q     1.0
#define BENCH_EQ_BELL2_DB    4.0
#define BENCH_EQ_HSHELF_HZ   8000.0
#define BENCH_EQ_HSHELF_Q    0.7071
#define BENCH_EQ_HSHELF_DB   2.0

/* Workload 2: Stereo feed-forward bus compressor @ 48 kHz */
#define BENCH_COMP_THRESH_DB -18.0
#define BENCH_COMP_RATIO      4.0
#define BENCH_COMP_ATTACK_MS  10.0
#define BENCH_COMP_RELEASE_MS 120.0

/*
 * Deterministic 2,048-sample mono cabinet IR generator.
 * Bit-identical to `make_cabinet_ir()` in `bench_plugins.blood`:
 *   - ir[0] = 0.35f (zero-delay direct impulse onset)
 *   - ir[1..2047] = xorshift64 noise * 0.08 / (1 + 0.012 * i)
 */
static inline void bench_fill_cabinet_ir(float *ir, int n) {
    if (n <= 0) return;
    ir[0] = 0.35f;
    uint64_t x = 0x123456789ABCDEFULL;
    for (int i = 1; i < n; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        double v = (double)(x & 0x7FFFFFFFULL) / 2147483647.0;
        double env = 1.0 / (1.0 + 0.012 * (double)i);
        ir[i] = (float)((v * 2.0 - 1.0) * 0.08 * env);
    }
}

#ifdef __cplusplus

#include <cmath>

namespace bench_dsp {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 6.28318530717958647692;
constexpr double kLn10Over20 = 0.11512925464970228420;

inline double flushDenormal(double x) noexcept {
    return (std::fabs(x) < 1.0e-30) ? 0.0 : x;
}

struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double s1 = 0.0, s2 = 0.0;

    void reset() noexcept {
        s1 = 0.0;
        s2 = 0.0;
    }

    void setNormalised(double nb0, double nb1, double nb2, double na0, double na1, double na2) noexcept {
        double inv = 1.0 / na0;
        b0 = nb0 * inv;
        b1 = nb1 * inv;
        b2 = nb2 * inv;
        a1 = na1 * inv;
        a2 = na2 * inv;
    }

    void setRbjHighpass(double sr, double freq, double q) noexcept {
        double w0 = kTau * freq / sr;
        double alpha = std::sin(w0) / (2.0 * q);
        double ch = std::cos(0.5 * w0);
        double h = ch * ch;
        setNormalised(h, -2.0 * h, h, 1.0 + alpha, -2.0 * std::cos(w0), 1.0 - alpha);
    }

    void setRbjPeaking(double sr, double freq, double q, double gainDb) noexcept {
        double w0 = kTau * freq / sr;
        double A = std::pow(10.0, gainDb / 40.0);
        double alpha = std::sin(w0) / (2.0 * q);
        double m = -2.0 * std::cos(w0);
        setNormalised(1.0 + alpha * A, m, 1.0 - alpha * A, 1.0 + alpha / A, m, 1.0 - alpha / A);
    }

    void setRbjHighShelf(double sr, double freq, double q, double gainDb) noexcept {
        double w0 = kTau * freq / sr;
        double A = std::pow(10.0, gainDb / 40.0);
        double c = std::cos(w0);
        double t = std::sqrt(A) * std::sin(w0) / q;
        double p = A + 1.0;
        double m = A - 1.0;
        setNormalised(
            A * (p + m * c + t), -2.0 * A * (m + p * c), A * (p + m * c - t),
            p - m * c + t, 2.0 * (m - p * c), p - m * c - t
        );
    }

    inline double process(double x) noexcept {
        double y = b0 * x + s1;
        s1 = flushDenormal(b1 * x - a1 * y + s2);
        s2 = flushDenormal(b2 * x - a2 * y);
        return y;
    }
};

struct StereoEq4 {
    Biquad l[4];
    Biquad r[4];

    void prepare(double sr) noexcept {
        l[0].setRbjHighpass(sr, BENCH_EQ_HPF_HZ, BENCH_EQ_HPF_Q);
        l[1].setRbjPeaking(sr, BENCH_EQ_BELL1_HZ, BENCH_EQ_BELL1_Q, BENCH_EQ_BELL1_DB);
        l[2].setRbjPeaking(sr, BENCH_EQ_BELL2_HZ, BENCH_EQ_BELL2_Q, BENCH_EQ_BELL2_DB);
        l[3].setRbjHighShelf(sr, BENCH_EQ_HSHELF_HZ, BENCH_EQ_HSHELF_Q, BENCH_EQ_HSHELF_DB);
        for (int i = 0; i < 4; ++i) {
            r[i] = l[i];
        }
        reset();
    }

    void reset() noexcept {
        for (int i = 0; i < 4; ++i) {
            l[i].reset();
            r[i].reset();
        }
    }

    template <typename TIn, typename TOut>
    inline void processBlock(const TIn *inL, const TIn *inR, TOut *outL, TOut *outR, uint32_t n) noexcept {
        for (uint32_t i = 0; i < n; ++i) {
            double xl = static_cast<double>(inL[i]);
            double xr = static_cast<double>(inR[i]);
            xl = l[3].process(l[2].process(l[1].process(l[0].process(xl))));
            xr = r[3].process(r[2].process(r[1].process(r[0].process(xr))));
            outL[i] = static_cast<TOut>(xl);
            outR[i] = static_cast<TOut>(xr);
        }
    }
};

struct StereoCompressor {
    double kAtt = 0.0;
    double kRel = 0.0;
    double slope = (1.0 / BENCH_COMP_RATIO) - 1.0;
    double grDb = 0.0;

    void prepare(double sr) noexcept {
        kAtt = 1.0 - std::exp(-1.0 / (BENCH_COMP_ATTACK_MS * 0.001 * sr));
        kRel = 1.0 - std::exp(-1.0 / (BENCH_COMP_RELEASE_MS * 0.001 * sr));
        slope = (1.0 / BENCH_COMP_RATIO) - 1.0;
        reset();
    }

    void reset() noexcept {
        grDb = 0.0;
    }

    template <typename TIn, typename TOut>
    inline void processBlock(const TIn *inL, const TIn *inR, TOut *outL, TOut *outR, uint32_t n) noexcept {
        double gr = grDb;
        for (uint32_t i = 0; i < n; ++i) {
            double xl = static_cast<double>(inL[i]);
            double xr = static_cast<double>(inR[i]);
            double peak = std::fabs(xl);
            double ar = std::fabs(xr);
            if (ar > peak) peak = ar;
            double lvlDb = (peak > 1.0e-12) ? (20.0 * std::log10(peak)) : -240.0;
            double over = lvlDb - BENCH_COMP_THRESH_DB;
            double target = (over > 0.0) ? (slope * over) : 0.0;
            double k = (target < gr) ? kAtt : kRel;
            gr = flushDenormal(gr + k * (target - gr));
            double gain = (gr < 0.0) ? std::exp(gr * kLn10Over20) : 1.0;
            outL[i] = static_cast<TOut>(xl * gain);
            outR[i] = static_cast<TOut>(xr * gain);
        }
        grDb = gr;
    }
};

} // namespace bench_dsp

#endif /* __cplusplus */

#endif /* BENCH_COMMON_H */
