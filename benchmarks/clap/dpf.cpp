#include "DistrhoPlugin.hpp"
#include "filter.h"
START_NAMESPACE_DISTRHO
class Probe final : public Plugin {
    Filter state{};

  public:
    Probe() : Plugin(0, 0, 0) {}
    const char *getLabel() const noexcept override { return "Probe"; }
    const char *getMaker() const noexcept override { return "Probe"; }
    const char *getLicense() const noexcept override { return "MIT"; }
    uint32_t getVersion() const noexcept override { return 1; }
    void run(const float **in, float **out, uint32_t n) override {
        filter(&state, in[0], in[1], out[0], out[1], n);
    }
};
Plugin *createPlugin() { return new Probe(); }
END_NAMESPACE_DISTRHO
