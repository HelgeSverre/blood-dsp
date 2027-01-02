// Real upstream DISTRHO/DPF CLAP plugin benchmark for `eq4` and `comp`.
// DPF is a plugin-wrapper framework without built-in parametric EQ / compressor widgets,
// so it runs the matching reference C++ DSP implementations from `bench_common.h`.

#include "DistrhoPlugin.hpp"
#include "bench_common.h"

START_NAMESPACE_DISTRHO

class DpfBenchPlugin final : public Plugin {
#if BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
    bench_dsp::StereoCompressor dsp{};
#else
    bench_dsp::StereoEq4 dsp{};
#endif

public:
    DpfBenchPlugin() : Plugin(0, 0, 0) {
        dsp.prepare(getSampleRate());
    }

protected:
    const char *getLabel() const noexcept override { return DISTRHO_PLUGIN_NAME; }
    const char *getMaker() const noexcept override { return DISTRHO_PLUGIN_BRAND; }
    const char *getLicense() const noexcept override { return "MIT"; }
    uint32_t getVersion() const noexcept override { return d_version(0, 1, 0); }

    void activate() override {
        dsp.prepare(getSampleRate());
    }

    void sampleRateChanged(double newSampleRate) override {
        dsp.prepare(newSampleRate);
    }

    void run(const float **in, float **out, uint32_t frames) override {
        dsp.processBlock(in[0], in[1], out[0], out[1], frames);
    }
};

Plugin *createPlugin() {
    return new DpfBenchPlugin();
}

END_NAMESPACE_DISTRHO
