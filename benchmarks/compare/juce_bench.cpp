// Real upstream JUCE (`juce_core` + `juce_audio_basics` + `juce_audio_formats` + `juce_dsp`)
// benchmark plugin exposed through a minimal CLAP 1.2.11 entry wrapper (`clap_entry`).
//
// Select workload via `-DBENCH_WORKLOAD=0` (eq4), `1` (comp), or `2` (cab2048).

#include <clap/clap.h>
#include <juce_dsp/juce_dsp.h>
#include "bench_common.h"

#include <cstring>
#include <memory>

#ifndef BENCH_WORKLOAD
#define BENCH_WORKLOAD BENCH_WORKLOAD_EQ4
#endif

namespace {

#if BENCH_WORKLOAD == BENCH_WORKLOAD_EQ4
constexpr const char *kPluginId   = "com.helgesverre.blood-dsp.bench.juce.eq4";
constexpr const char *kPluginName = "JUCE Bench EQ4";
constexpr const char *kPluginDesc = "JUCE juce::dsp::IIR::Filter 4-band stereo parametric EQ";
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
constexpr const char *kPluginId   = "com.helgesverre.blood-dsp.bench.juce.comp";
constexpr const char *kPluginName = "JUCE Bench Comp";
constexpr const char *kPluginDesc = "JUCE juce::dsp::Compressor stereo feed-forward compressor";
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
constexpr const char *kPluginId   = "com.helgesverre.blood-dsp.bench.juce.cab2048";
constexpr const char *kPluginName = "JUCE Bench Cab2048";
constexpr const char *kPluginDesc = "JUCE juce::dsp::Convolution 2048-tap zero-delay cabinet IR";
#else
#error "Unsupported BENCH_WORKLOAD"
#endif

static const char *const kFeatures[] = {
    CLAP_PLUGIN_FEATURE_AUDIO_EFFECT,
    CLAP_PLUGIN_FEATURE_STEREO,
    nullptr,
};

static const clap_plugin_descriptor_t kDescriptor = {
    CLAP_VERSION_INIT,
    kPluginId,
    kPluginName,
    "JUCE (benchmark harness)",
    "https://juce.com",
    "",
    "",
    "8.0.18",
    kPluginDesc,
    kFeatures,
};

struct JuceBenchPlugin {
    clap_plugin_t plugin{};
    const clap_host_t *host = nullptr;

#if BENCH_WORKLOAD == BENCH_WORKLOAD_EQ4
    using Band = juce::dsp::ProcessorDuplicator<
        juce::dsp::IIR::Filter<float>,
        juce::dsp::IIR::Coefficients<float>>;
    juce::dsp::ProcessorChain<Band, Band, Band, Band> eqChain;
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
    juce::dsp::Compressor<float> compressor;
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
#ifdef JUCE_CONV_NONUNIFORM
    juce::dsp::Convolution convolver{ juce::dsp::Convolution::NonUniform{ 64 } };
#else
    juce::dsp::Convolution convolver;
#endif
#endif

    bool activate(double sampleRate, uint32_t maxFrames) {
#if BENCH_WORKLOAD == BENCH_WORKLOAD_EQ4
        *eqChain.get<0>().state = juce::dsp::IIR::ArrayCoefficients<float>::makeHighPass(
            sampleRate,
            static_cast<float>(BENCH_EQ_HPF_HZ),
            static_cast<float>(BENCH_EQ_HPF_Q));
        *eqChain.get<1>().state = juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter(
            sampleRate,
            static_cast<float>(BENCH_EQ_BELL1_HZ),
            static_cast<float>(BENCH_EQ_BELL1_Q),
            juce::Decibels::decibelsToGain(static_cast<float>(BENCH_EQ_BELL1_DB)));
        *eqChain.get<2>().state = juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter(
            sampleRate,
            static_cast<float>(BENCH_EQ_BELL2_HZ),
            static_cast<float>(BENCH_EQ_BELL2_Q),
            juce::Decibels::decibelsToGain(static_cast<float>(BENCH_EQ_BELL2_DB)));
        *eqChain.get<3>().state = juce::dsp::IIR::ArrayCoefficients<float>::makeHighShelf(
            sampleRate,
            static_cast<float>(BENCH_EQ_HSHELF_HZ),
            static_cast<float>(BENCH_EQ_HSHELF_Q),
            juce::Decibels::decibelsToGain(static_cast<float>(BENCH_EQ_HSHELF_DB)));
        juce::dsp::ProcessSpec spec{ sampleRate, maxFrames, 2 };
        eqChain.prepare(spec);
        eqChain.reset();
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
        compressor.setThreshold(static_cast<float>(BENCH_COMP_THRESH_DB));
        compressor.setRatio(static_cast<float>(BENCH_COMP_RATIO));
        compressor.setAttack(static_cast<float>(BENCH_COMP_ATTACK_MS));
        compressor.setRelease(static_cast<float>(BENCH_COMP_RELEASE_MS));
        juce::dsp::ProcessSpec spec{ sampleRate, maxFrames, 2 };
        compressor.prepare(spec);
        compressor.reset();
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
        juce::AudioBuffer<float> irBuf(1, BENCH_CABINET_TAPS);
        bench_fill_cabinet_ir(irBuf.getWritePointer(0), BENCH_CABINET_TAPS);
        convolver.loadImpulseResponse(
            std::move(irBuf),
            sampleRate,
            juce::dsp::Convolution::Stereo::no,
            juce::dsp::Convolution::Trim::no,
            juce::dsp::Convolution::Normalise::no);
        juce::dsp::ProcessSpec spec{ sampleRate, maxFrames, 1 };
        convolver.prepare(spec);
        convolver.reset();
#endif
        return true;
    }

    void reset() noexcept {
#if BENCH_WORKLOAD == BENCH_WORKLOAD_EQ4
        eqChain.reset();
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
        compressor.reset();
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
        convolver.reset();
#endif
    }

    uint32_t getLatency() const noexcept {
#if BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
        int lat = convolver.getLatency();
        return lat > 0 ? static_cast<uint32_t>(lat) : 0u;
#else
        return 0u;
#endif
    }

    clap_process_status process(const clap_process_t *proc) noexcept {
        if (!proc || proc->frames_count == 0) return CLAP_PROCESS_CONTINUE;
        if (proc->audio_inputs_count == 0 || proc->audio_outputs_count == 0) return CLAP_PROCESS_CONTINUE;

        const float *const *in  = proc->audio_inputs[0].data32;
        float *const       *out = proc->audio_outputs[0].data32;
        const size_t n = proc->frames_count;
        if (!in || !out) return CLAP_PROCESS_CONTINUE;

        juce::ScopedNoDenormals noDenormals;

#if BENCH_WORKLOAD == BENCH_WORKLOAD_EQ4
        const float *inPtrs[2] = { in[0], in[1] };
        float       *outPtrs[2] = { out[0], out[1] };
        juce::dsp::AudioBlock<const float> inBlock(inPtrs, 2, n);
        juce::dsp::AudioBlock<float>       outBlock(outPtrs, 2, n);
        juce::dsp::ProcessContextNonReplacing<float> ctx(inBlock, outBlock);
        eqChain.process(ctx);
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_COMP
        const float *inPtrs[2] = { in[0], in[1] };
        float       *outPtrs[2] = { out[0], out[1] };
        juce::dsp::AudioBlock<const float> inBlock(inPtrs, 2, n);
        juce::dsp::AudioBlock<float>       outBlock(outPtrs, 2, n);
        juce::dsp::ProcessContextNonReplacing<float> ctx(inBlock, outBlock);
        compressor.process(ctx);
#elif BENCH_WORKLOAD == BENCH_WORKLOAD_CAB2048
        const float *inPtr[1] = { in[0] };
        float       *outPtr[1] = { out[0] };
        juce::dsp::AudioBlock<const float> inMono(inPtr, 1, n);
        juce::dsp::AudioBlock<float>       outMono(outPtr, 1, n);
        juce::dsp::ProcessContextNonReplacing<float> ctx(inMono, outMono);
        convolver.process(ctx);
        std::memcpy(out[1], out[0], n * sizeof(float));
#endif
        return CLAP_PROCESS_CONTINUE;
    }
};

static uint32_t CLAP_ABI ext_audio_ports_count(const clap_plugin_t *, bool) { return 1u; }
static bool CLAP_ABI ext_audio_ports_get(
    const clap_plugin_t *, uint32_t index, bool is_input, clap_audio_port_info_t *info)
{
    if (index != 0 || !info) return false;
    std::memset(info, 0, sizeof(*info));
    info->id = is_input ? 0u : 1u;
    std::snprintf(info->name, sizeof(info->name), "%s", is_input ? "Main Input" : "Main Output");
    info->flags = CLAP_AUDIO_PORT_IS_MAIN;
    info->channel_count = 2u;
    info->port_type = CLAP_PORT_STEREO;
    info->in_place_pair = is_input ? 1u : 0u;
    return true;
}
static const clap_plugin_audio_ports_t kExtAudioPorts = {
    ext_audio_ports_count,
    ext_audio_ports_get,
};

static uint32_t CLAP_ABI ext_latency_get(const clap_plugin_t *pl) {
    auto *p = static_cast<const JuceBenchPlugin *>(pl->plugin_data);
    return p ? p->getLatency() : 0u;
}
static const clap_plugin_latency_t kExtLatency = { ext_latency_get };

static bool CLAP_ABI p_init(const clap_plugin_t *) { return true; }
static void CLAP_ABI p_destroy(const clap_plugin_t *pl) {
    delete static_cast<JuceBenchPlugin *>(pl->plugin_data);
}
static bool CLAP_ABI p_activate(
    const clap_plugin_t *pl, double sample_rate, uint32_t, uint32_t max_frames)
{
    return static_cast<JuceBenchPlugin *>(pl->plugin_data)->activate(sample_rate, max_frames);
}
static void CLAP_ABI p_deactivate(const clap_plugin_t *) {}
static bool CLAP_ABI p_start_processing(const clap_plugin_t *) { return true; }
static void CLAP_ABI p_stop_processing(const clap_plugin_t *) {}
static void CLAP_ABI p_reset(const clap_plugin_t *pl) {
    static_cast<JuceBenchPlugin *>(pl->plugin_data)->reset();
}
static clap_process_status CLAP_ABI p_process(const clap_plugin_t *pl, const clap_process_t *proc) {
    return static_cast<JuceBenchPlugin *>(pl->plugin_data)->process(proc);
}
static const void *CLAP_ABI p_get_extension(const clap_plugin_t *, const char *id) {
    if (!id) return nullptr;
    if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) return &kExtAudioPorts;
    if (std::strcmp(id, CLAP_EXT_LATENCY) == 0) return &kExtLatency;
    return nullptr;
}
static void CLAP_ABI p_on_main_thread(const clap_plugin_t *) {}

static uint32_t CLAP_ABI factory_get_plugin_count(const clap_plugin_factory_t *) { return 1u; }
static const clap_plugin_descriptor_t *CLAP_ABI factory_get_plugin_descriptor(
    const clap_plugin_factory_t *, uint32_t index)
{
    return index == 0u ? &kDescriptor : nullptr;
}
static const clap_plugin_t *CLAP_ABI factory_create_plugin(
    const clap_plugin_factory_t *, const clap_host_t *host, const char *plugin_id)
{
    if (!plugin_id || std::strcmp(plugin_id, kPluginId) != 0) return nullptr;
    auto *p = new JuceBenchPlugin();
    p->host = host;
    p->plugin.desc = &kDescriptor;
    p->plugin.plugin_data = p;
    p->plugin.init = p_init;
    p->plugin.destroy = p_destroy;
    p->plugin.activate = p_activate;
    p->plugin.deactivate = p_deactivate;
    p->plugin.start_processing = p_start_processing;
    p->plugin.stop_processing = p_stop_processing;
    p->plugin.reset = p_reset;
    p->plugin.process = p_process;
    p->plugin.get_extension = p_get_extension;
    p->plugin.on_main_thread = p_on_main_thread;
    return &p->plugin;
}

static const clap_plugin_factory_t kFactory = {
    factory_get_plugin_count,
    factory_get_plugin_descriptor,
    factory_create_plugin,
};

static bool CLAP_ABI entry_init(const char *) { return true; }
static void CLAP_ABI entry_deinit(void) {}
static const void *CLAP_ABI entry_get_factory(const char *factory_id) {
    if (factory_id && std::strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0) return &kFactory;
    return nullptr;
}

} // namespace

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION_INIT,
    entry_init,
    entry_deinit,
    entry_get_factory,
};
