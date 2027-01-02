// Real upstream iPlug2 CLAP plugin benchmark (`NO_IGRAPHICS`, `CLAP_API`) for `eq4` and `comp`.
// Uses iPlug2's native `IPlugCLAP` + `IPlugProcessor` audio path with matching reference C++ DSP.

#include "IPlug_include_in_plug_hdr.h"
#include "bench_common.h"

class IPlug2Bench final : public iplug::Plugin {
#if BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
    bench_dsp::StereoCompressor mDsp{};
#else
    bench_dsp::StereoEq4 mDsp{};
#endif

public:
    explicit IPlug2Bench(const iplug::InstanceInfo &info);
    void OnReset() override;
    void ProcessBlock(iplug::sample **inputs, iplug::sample **outputs, int nFrames) override;
};

#include "IPlug_include_in_plug_src.h"

IPlug2Bench::IPlug2Bench(const iplug::InstanceInfo &info)
    : iplug::Plugin(info, iplug::MakeConfig(0, 0))
{
    mDsp.prepare(48000.0);
}

void IPlug2Bench::OnReset() {
    double sr = GetSampleRate();
    if (sr <= 0.0) sr = 48000.0;
    mDsp.prepare(sr);
}

void IPlug2Bench::ProcessBlock(iplug::sample **inputs, iplug::sample **outputs, int nFrames) {
    if (nFrames <= 0) return;
    mDsp.processBlock(inputs[0], inputs[1], outputs[0], outputs[1], static_cast<uint32_t>(nFrames));
}
