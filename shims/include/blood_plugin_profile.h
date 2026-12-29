#ifndef BLOOD_PLUGIN_PROFILE_H
#define BLOOD_PLUGIN_PROFILE_H

/*
 * Blood DSP — Declarative Multi-Plugin Metadata Profiles (M1/M2)
 *
 * Keeps CLAP, VST3, AUv2 (`clap-wrapper`), and LV2 adapters 100% unified across
 * reference plugins via `-DBLOOD_PLUGIN_PROFILE=<1|2|3>` with zero per-plugin shim duplication.
 */

#include <stdbool.h>
#include <stdint.h>

#define BLOOD_PROFILE_GAIN         1
#define BLOOD_PROFILE_REVERBERB    2
#define BLOOD_PROFILE_THREEOHTHREE 3

#ifndef BLOOD_PLUGIN_PROFILE
#define BLOOD_PLUGIN_PROFILE BLOOD_PROFILE_GAIN
#endif

typedef struct BloodParamMeta {
    uint32_t    id;
    const char *symbol;
    const char *name;
    const char *module;
    double      min_val;
    double      max_val;
    double      def_val;
    bool        is_stepped;
    bool        lv2_invert_enabled; /* true only for Gain's lv2:enabled <-> Bypass mapping */
} BloodParamMeta;

#if BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_GAIN

#define BLOOD_PLUGIN_ID          "com.helgesverre.blood-dsp.gain"
#define BLOOD_PLUGIN_NAME        "Blood DSP Gain"
#define BLOOD_PLUGIN_DESC        "Blood DSP stereo gain reference plugin compiled with Blood 0.0.26"
#define BLOOD_VST3_FEATURES      "Fx|Tools"
#define BLOOD_AUV2_TYPE          "aufx"
#define BLOOD_AUV2_SUBT          "Gain"
#define BLOOD_AUDIO_IN_PORTS     1u
#define BLOOD_IS_INSTRUMENT      0
#define BLOOD_LV2_URI            "https://helge.audio/plugins/blood-dsp-gain"
#define BLOOD_LV2_STATE_KEY      "https://helge.audio/plugins/blood-dsp-gain#state"

static const uint8_t kBloodVst3Cid[16] = {
    0x01, 0xD5, 0x00, 0xB1, 0x4E, 0x01, 0x6A, 0x1A,
    0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x01,
};

static const BloodParamMeta kBloodParamMeta[] = {
    { 0u, "gain",    "Gain",   "Output",  0.0, 2.0, 1.0, false, false },
    { 1u, "enabled", "Bypass", "Routing", 0.0, 1.0, 0.0, true,  true  },
};

#elif BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_REVERBERB

#define BLOOD_PLUGIN_ID          "com.helgesverre.blood-dsp.reverberb"
#define BLOOD_PLUGIN_NAME        "Blood DSP Reverberb"
#define BLOOD_PLUGIN_DESC        "Morphing 3-bank Dattorro plate reverb written in Blood 0.0.26"
#define BLOOD_VST3_FEATURES      "Fx|Reverb"
#define BLOOD_AUV2_TYPE          "aufx"
#define BLOOD_AUV2_SUBT          "Rvrb"
#define BLOOD_AUDIO_IN_PORTS     1u
#define BLOOD_IS_INSTRUMENT      0
#define BLOOD_LV2_URI            "https://helge.audio/plugins/blood-dsp-reverberb"
#define BLOOD_LV2_STATE_KEY      "https://helge.audio/plugins/blood-dsp-reverberb#state"

static const uint8_t kBloodVst3Cid[16] = {
    0x02, 0xD5, 0x00, 0xB1, 0x52, 0x56, 0x52, 0x42,
    0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x02,
};

#define BLOOD_RVRB_BANK_PARAMS(base, pfx, grp) \
    { (base)+0u,  pfx "_decay",          grp " Decay",          grp,    0.0,     1.0,     0.5,  false, false }, \
    { (base)+1u,  pfx "_damping",        grp " Damping",        grp,    0.0,     1.0,     0.3,  false, false }, \
    { (base)+2u,  pfx "_predelay",       grp " Predelay",       grp,    0.0,   250.0,    10.0,  false, false }, \
    { (base)+3u,  pfx "_low_cut",        grp " Low Cut",        grp,   20.0,  1000.0,   250.0,  false, false }, \
    { (base)+4u,  pfx "_diffusion",      grp " Diffusion",      grp,    0.0,     1.0,     0.75, false, false }, \
    { (base)+5u,  pfx "_mod_depth",      grp " Mod Depth",      grp,    0.0,     1.0,     0.25, false, false }, \
    { (base)+6u,  pfx "_mod_rate",       grp " Mod Rate",       grp,    0.01,    8.0,     0.9,  false, false }, \
    { (base)+7u,  pfx "_width",          grp " Width",          grp,    0.0,     2.0,     1.0,  false, false }, \
    { (base)+8u,  pfx "_input_high_cut", grp " Input High Cut", grp, 1000.0, 20000.0, 10000.0,  false, false }, \
    { (base)+9u,  pfx "_freeze",         grp " Freeze",         grp,    0.0,     1.0,     0.0,  false, false }, \
    { (base)+10u, pfx "_size",           grp " Size",           grp,    0.5,     2.0,     1.0,  false, false }

static const BloodParamMeta kBloodParamMeta[] = {
    { 0u, "mix",         "Mix",         "Global",   0.0,  1.0, 0.35, false, false },
    { 1u, "output_gain", "Output Gain", "Global", -30.0, 12.0, 0.0,  false, false },
    { 2u, "morph",       "Morph",       "Global",   0.0,  1.0, 0.0,  false, false },
    BLOOD_RVRB_BANK_PARAMS(3u,  "a", "Bank A"),
    BLOOD_RVRB_BANK_PARAMS(14u, "b", "Bank B"),
    BLOOD_RVRB_BANK_PARAMS(25u, "c", "Bank C"),
};

#elif BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_THREEOHTHREE

#define BLOOD_PLUGIN_ID          "com.helgesverre.blood-dsp.threeohthree"
#define BLOOD_PLUGIN_NAME        "Blood DSP ThreeOhThree"
#define BLOOD_PLUGIN_DESC        "TB-303 acid bassline synthesizer and 16-step sequencer written in Blood 0.0.26"
#define BLOOD_VST3_FEATURES      "Instrument|Synth"
#define BLOOD_AUV2_TYPE          "aumu"
#define BLOOD_AUV2_SUBT          "303B"
#define BLOOD_AUDIO_IN_PORTS     0u
#define BLOOD_IS_INSTRUMENT      1
#define BLOOD_LV2_URI            "https://helge.audio/plugins/blood-dsp-threeohthree"
#define BLOOD_LV2_STATE_KEY      "https://helge.audio/plugins/blood-dsp-threeohthree#state"

static const uint8_t kBloodVst3Cid[16] = {
    0x03, 0xD5, 0x00, 0xB1, 0x33, 0x30, 0x33, 0x42,
    0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x03,
};

static const BloodParamMeta kBloodParamMeta[] = {
    {  0u, "waveform",   "Waveform",   "Osc",      0.0,    1.0,   0.0, true,  false },
    {  1u, "tuning",     "Tuning",     "Osc",     -7.0,    7.0,   0.0, false, false },
    {  2u, "cutoff",     "Cutoff",     "Filter", 200.0, 2400.0, 800.0, false, false },
    {  3u, "resonance",  "Resonance",  "Filter",   0.0,  100.0,   0.0, false, false },
    {  4u, "env_mod",    "Env Mod",    "Filter",   0.0,  100.0,  50.0, false, false },
    {  5u, "decay",      "Decay",      "Env",    200.0, 2000.0, 400.0, false, false },
    {  6u, "accent",     "Accent",     "Env",      0.0,  100.0,  50.0, false, false },
    {  7u, "volume",     "Volume",     "Out",    -60.0,    6.0,  -6.0, false, false },
    {  8u, "tempo",      "Tempo",      "Seq",     40.0,  300.0, 120.0, false, false },
    {  9u, "tempo_sync", "Tempo Sync", "Seq",      0.0,    1.0,   1.0, true,  false },
    { 10u, "run",        "Run",        "Seq",      0.0,    1.0,   1.0, true,  false },
    { 11u, "slide_time", "Slide Time", "Seq",      5.0,  100.0,  22.0, false, false },
};

#else
#error "Unknown BLOOD_PLUGIN_PROFILE"
#endif

#define BLOOD_PARAM_META_COUNT ((uint32_t)(sizeof(kBloodParamMeta) / sizeof(kBloodParamMeta[0])))

#endif /* BLOOD_PLUGIN_PROFILE_H */
