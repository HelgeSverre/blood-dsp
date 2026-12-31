// Reuse Gain's real lifecycle, metadata and runtime with one test instance.
// Redirect only its DSP callback when compiling clap_entry_shim.c.
#include "blood_dsp_v1.h"
#include "filter.h"
int32_t probe_process(uint64_t handle, const BloodProcessV1 *p) {
    static Filter s;
    filter(&s, p->audio_inputs[0].in_f32[0].ptr, p->audio_inputs[0].in_f32[1].ptr,
           p->audio_outputs[0].out_f32[0].ptr, p->audio_outputs[0].out_f32[1].ptr, p->frames_count);
    return BLOOD_PROC_CONTINUE;
}
