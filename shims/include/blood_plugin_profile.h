#ifndef BLOOD_PLUGIN_PROFILE_H
#define BLOOD_PLUGIN_PROFILE_H

/*
 * Blood DSP — Declarative Single- & Multi-Plugin Metadata Profiles (M1/M2/M3)
 *
 * Drives CLAP, VST3, AUv2 (`clap-wrapper`), and Direct LV2 from one shared table
 * supporting 1..N plugins per binary (`--suite`), 4->2 stereo sidechain, and
 * 0->0 MIDI-only note effects (`aumi`).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLOOD_PROFILE_GAIN           1
#define BLOOD_PROFILE_REVERBERB      2
#define BLOOD_PROFILE_THREEOHTHREE   3
#define BLOOD_PROFILE_PATHOGEN_SUITE 4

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
    bool        is_automatable;
    bool        lv2_invert_enabled;
} BloodParamMeta;

typedef struct BloodPluginProfile {
    const char           *id;
    const char           *name;
    const char           *desc;
    const char           *vst3_features;
    uint8_t               vst3_cid[16];
    const char           *auv2_type;
    const char           *auv2_subt;
    uint32_t              audio_in_buses;   /* 0, 1 (2ch), or 2 (2ch main + 2ch sidechain) */
    uint32_t              audio_out_buses;  /* 0 or 1 (2ch) */
    bool                  has_note_in;
    bool                  has_note_out;
    const char *const    *clap_features;
    const char           *lv2_uri;
    const char           *lv2_state_key;
    const BloodParamMeta *params;
    uint32_t              param_count;
} BloodPluginProfile;

#if BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_GAIN

static const char *const kGainClapFeatures[] = { "audio-effect", "utility", "stereo", NULL };
static const BloodParamMeta kGainParams[] = {
    { 0u, "gain",    "Gain",   "Output",  0.0, 2.0, 1.0, false, true, false },
    { 1u, "enabled", "Bypass", "Routing", 0.0, 1.0, 0.0, true,  true, true  },
};
static const BloodPluginProfile kBloodPlugins[] = {
    {
        "com.helgesverre.blood-dsp.gain",
        "Blood DSP Gain",
        "Blood DSP stereo gain reference plugin compiled with Blood 0.0.26",
        "Fx|Tools",
        { 0x01, 0xD5, 0x00, 0xB1, 0x4E, 0x01, 0x6A, 0x1A, 0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x01 },
        "aufx", "Gain", 1u, 1u, true, false, kGainClapFeatures,
        "https://helge.audio/plugins/blood-dsp-gain",
        "https://helge.audio/plugins/blood-dsp-gain#state",
        kGainParams, 2u,
    },
};

#elif BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_REVERBERB

static const char *const kRvrbClapFeatures[] = { "audio-effect", "reverb", "stereo", NULL };

#define BLOOD_RVRB_BANK_PARAMS(base, pfx, grp) \
    { (base)+0u,  pfx "_decay",          grp " Decay",          grp,    0.0,     1.0,     0.5,  false, true, false }, \
    { (base)+1u,  pfx "_damping",        grp " Damping",        grp,    0.0,     1.0,     0.3,  false, true, false }, \
    { (base)+2u,  pfx "_predelay",       grp " Predelay",       grp,    0.0,   250.0,    10.0,  false, true, false }, \
    { (base)+3u,  pfx "_low_cut",        grp " Low Cut",        grp,   20.0,  1000.0,   250.0,  false, true, false }, \
    { (base)+4u,  pfx "_diffusion",      grp " Diffusion",      grp,    0.0,     1.0,     0.75, false, true, false }, \
    { (base)+5u,  pfx "_mod_depth",      grp " Mod Depth",      grp,    0.0,     1.0,     0.25, false, true, false }, \
    { (base)+6u,  pfx "_mod_rate",       grp " Mod Rate",       grp,    0.01,    8.0,     0.9,  false, true, false }, \
    { (base)+7u,  pfx "_width",          grp " Width",          grp,    0.0,     2.0,     1.0,  false, true, false }, \
    { (base)+8u,  pfx "_input_high_cut", grp " Input High Cut", grp, 1000.0, 20000.0, 10000.0,  false, true, false }, \
    { (base)+9u,  pfx "_freeze",         grp " Freeze",         grp,    0.0,     1.0,     0.0,  false, true, false }, \
    { (base)+10u, pfx "_size",           grp " Size",           grp,    0.5,     2.0,     1.0,  false, true, false }

static const BloodParamMeta kRvrbParams[] = {
    { 0u, "mix",         "Mix",         "Global",   0.0,  1.0, 0.35, false, true, false },
    { 1u, "output_gain", "Output Gain", "Global", -30.0, 12.0, 0.0,  false, true, false },
    { 2u, "morph",       "Morph",       "Global",   0.0,  1.0, 0.0,  false, true, false },
    BLOOD_RVRB_BANK_PARAMS(3u,  "a", "Bank A"),
    BLOOD_RVRB_BANK_PARAMS(14u, "b", "Bank B"),
    BLOOD_RVRB_BANK_PARAMS(25u, "c", "Bank C"),
};
static const BloodPluginProfile kBloodPlugins[] = {
    {
        "com.helgesverre.blood-dsp.reverberb",
        "Blood DSP Reverberb",
        "Morphing 3-bank Dattorro plate reverb written in Blood 0.0.26",
        "Fx|Reverb",
        { 0x02, 0xD5, 0x00, 0xB1, 0x52, 0x56, 0x52, 0x42, 0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x02 },
        "aufx", "Rvrb", 1u, 1u, false, false, kRvrbClapFeatures,
        "https://helge.audio/plugins/blood-dsp-reverberb",
        "https://helge.audio/plugins/blood-dsp-reverberb#state",
        kRvrbParams, 36u,
    },
};

#elif BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_THREEOHTHREE

static const char *const k303ClapFeatures[] = { "instrument", "synthesizer", "stereo", NULL };
static const BloodParamMeta k303Params[] = {
    {  0u, "waveform",   "Waveform",   "Osc",      0.0,    1.0,   0.0, true,  true, false },
    {  1u, "tuning",     "Tuning",     "Osc",     -7.0,    7.0,   0.0, false, true, false },
    {  2u, "cutoff",     "Cutoff",     "Filter", 200.0, 2400.0, 800.0, false, true, false },
    {  3u, "resonance",  "Resonance",  "Filter",   0.0,  100.0,   0.0, false, true, false },
    {  4u, "env_mod",    "Env Mod",    "Filter",   0.0,  100.0,  50.0, false, true, false },
    {  5u, "decay",      "Decay",      "Env",    200.0, 2000.0, 400.0, false, true, false },
    {  6u, "accent",     "Accent",     "Env",      0.0,  100.0,  50.0, false, true, false },
    {  7u, "volume",     "Volume",     "Out",    -60.0,    6.0,  -6.0, false, true, false },
    {  8u, "tempo",      "Tempo",      "Seq",     40.0,  300.0, 120.0, false, true, false },
    {  9u, "tempo_sync", "Tempo Sync", "Seq",      0.0,    1.0,   1.0, true,  true, false },
    { 10u, "run",        "Run",        "Seq",      0.0,    1.0,   1.0, true,  true, false },
    { 11u, "slide_time", "Slide Time", "Seq",      5.0,  100.0,  22.0, false, true, false },
};
static const BloodPluginProfile kBloodPlugins[] = {
    {
        "com.helgesverre.blood-dsp.threeohthree",
        "Blood DSP ThreeOhThree",
        "TB-303 acid bassline synthesizer and 16-step sequencer written in Blood 0.0.26",
        "Instrument|Synth",
        { 0x03, 0xD5, 0x00, 0xB1, 0x33, 0x30, 0x33, 0x42, 0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x03 },
        "aumu", "303B", 0u, 1u, true, false, k303ClapFeatures,
        "https://helge.audio/plugins/blood-dsp-threeohthree",
        "https://helge.audio/plugins/blood-dsp-threeohthree#state",
        k303Params, 12u,
    },
};

#elif BLOOD_PLUGIN_PROFILE == BLOOD_PROFILE_PATHOGEN_SUITE

static const char *const kPfxClapFeatures[] = { "audio-effect", "reverb", "delay", "stereo", NULL };
static const char *const kParpClapFeatures[] = { "note-effect", "utility", NULL };

static const BloodParamMeta kPfxParams[] = {
    {  0u, "unit",                   "Unit",                   "Global",     0.0,   6.0,   0.0, true,  false, false },
    {  1u, "mix",                    "Mix",                    "Global",     0.0,   1.0,   0.5, false, true,  false },
    {  2u, "chorus_delay",           "Chorus Delay",           "Chorus",     0.0, 127.0,  32.0, true,  true,  false },
    {  3u, "chorus_depth",           "Chorus Depth",           "Chorus",     0.0, 127.0,  64.0, true,  true,  false },
    {  4u, "chorus_rate",            "Chorus Rate",            "Chorus",     0.0, 127.0,  64.0, true,  true,  false },
    {  5u, "chorus_feedback",        "Chorus Feedback",        "Chorus",     0.0, 127.0,  64.0, true,  true,  false },
    {  6u, "chorus_shape",           "Chorus Shape",           "Chorus",     0.0,  67.0,   1.0, true,  false, false },
    {  7u, "reverb_room",            "Reverb Room",            "Reverb",     0.0,   3.0,   0.0, true,  false, false },
    {  8u, "reverb_mode",            "Reverb Mode",            "Reverb",     2.0,   4.0,   2.0, true,  false, false },
    {  9u, "reverb_decay",           "Reverb Decay",           "Reverb",     0.0, 127.0, 102.0, true,  true,  false },
    { 10u, "reverb_damping",         "Reverb Damping",         "Reverb",     0.0, 127.0,   0.0, true,  true,  false },
    { 11u, "reverb_send",            "Reverb Send",            "Reverb",     0.0, 127.0,  64.0, true,  true,  false },
    { 12u, "reverb_delay_time",      "Reverb Delay Time",      "Reverb",     0.0, 127.0,   0.0, true,  true,  false },
    { 13u, "reverb_feedback",        "Reverb Feedback",        "Reverb",     0.0, 127.0,   0.0, true,  true,  false },
    { 14u, "reverb_colour",          "Reverb Colour",          "Reverb",     0.0, 127.0,  64.0, true,  true,  false },
    { 15u, "delay_mode",             "Delay Mode",             "Delay",      0.0,  25.0,   1.0, true,  false, false },
    { 16u, "delay_time",             "Delay Time",             "Delay",      0.0, 127.0,  32.0, true,  true,  false },
    { 17u, "delay_sync",             "Delay Sync",             "Delay",      0.0,  16.0,   0.0, true,  false, false },
    { 18u, "delay_feedback",         "Delay Feedback",         "Delay",      0.0, 127.0,   0.0, true,  true,  false },
    { 19u, "delay_mod_rate",         "Delay Mod Rate",         "Delay",      0.0, 127.0,  64.0, true,  true,  false },
    { 20u, "delay_mod_depth",        "Delay Mod Depth",        "Delay",      0.0, 127.0,   0.0, true,  true,  false },
    { 21u, "delay_tone",             "Delay Tone",             "Delay",      0.0, 127.0,  64.0, true,  true,  false },
    { 22u, "fallback_tempo",         "Fallback Tempo",         "Delay",     30.0, 300.0, 120.0, false, true,  false },
    { 23u, "phaser_mix",             "Phaser Mix",             "Phaser",     0.0, 127.0,   0.0, true,  true,  false },
    { 24u, "phaser_rate",            "Phaser Rate",            "Phaser",     0.0, 127.0,  36.0, true,  true,  false },
    { 25u, "phaser_depth",           "Phaser Depth",           "Phaser",     0.0, 127.0,  48.0, true,  true,  false },
    { 26u, "phaser_centre",          "Phaser Centre",          "Phaser",     0.0, 127.0, 112.0, true,  true,  false },
    { 27u, "phaser_feedback",        "Phaser Feedback",        "Phaser",     0.0, 127.0,  64.0, true,  true,  false },
    { 28u, "phaser_spread",          "Phaser Spread",          "Phaser",     0.0, 127.0, 127.0, true,  true,  false },
    { 29u, "distortion_curve",       "Distortion Type",        "Distortion", 0.0,  11.0,   0.0, true,  false, false },
    { 30u, "distortion_amount",      "Distortion Intensity",   "Distortion", 0.0, 127.0,   0.0, true,  true,  false },
    { 31u, "ring_mod_amount",        "Ring Mod Amount",        "RingMod",    0.0, 127.0,   0.0, true,  true,  false },
    { 32u, "ring_mod_source",        "Ring Mod Source",        "RingMod",    0.0,   5.0,   4.0, true,  false, false },
    { 33u, "analog_boost_intensity", "Analog Boost Intensity", "EQ",         0.0, 127.0,   0.0, true,  true,  false },
    { 34u, "analog_boost_tune",      "Analog Boost Tune",      "EQ",         0.0, 127.0,  64.0, true,  true,  false },
    { 35u, "low_eq_gain",            "Low EQ Gain",            "EQ",         0.0, 127.0,  64.0, true,  true,  false },
    { 36u, "low_eq_frequency",       "Low EQ Frequency",       "EQ",         0.0, 127.0,  43.0, true,  true,  false },
    { 37u, "mid_eq_gain",            "Mid EQ Gain",            "EQ",         0.0, 127.0,  64.0, true,  true,  false },
    { 38u, "mid_eq_frequency",       "Mid EQ Frequency",       "EQ",         0.0, 127.0,  71.0, true,  true,  false },
    { 39u, "mid_eq_q",               "Mid EQ Q",               "EQ",         0.0, 127.0,  51.0, true,  true,  false },
    { 40u, "high_eq_gain",           "High EQ Gain",           "EQ",         0.0, 127.0,  64.0, true,  true,  false },
    { 41u, "high_eq_frequency",      "High EQ Frequency",      "EQ",         0.0, 127.0,  85.0, true,  true,  false },
    { 42u, "delay_mod_shape",        "Delay LFO Shape",        "Delay",      0.0,   5.0,   0.0, true,  false, false },
    { 43u, "phaser_stages",          "Phaser Stages",          "Phaser",     0.0,   6.0,   3.0, true,  false, false },
};

static const BloodParamMeta kParpParams[] = {
    { 0u, "mode",           "Mode",           "Arp",  0.0,   6.0,   1.0, true,  false, false },
    { 1u, "pattern",        "Pattern",        "Arp",  0.0,  63.0,   0.0, true,  false, false },
    { 2u, "octaves",        "Octaves",        "Arp",  0.0,   3.0,   0.0, true,  false, false },
    { 3u, "hold",           "Hold",           "Arp",  0.0,   1.0,   0.0, true,  false, false },
    { 4u, "note_length",    "Note Length",    "Arp",  0.0, 127.0,  64.0, true,  true,  false },
    { 5u, "swing",          "Swing",          "Arp",  0.0, 127.0,   0.0, true,  true,  false },
    { 6u, "clock",          "Clock",          "Arp",  0.0,  17.0,   4.0, true,  false, false },
    { 7u, "fallback_tempo", "Fallback Tempo", "Arp", 30.0, 300.0, 120.0, false, true,  false },
};

static const BloodPluginProfile kBloodPlugins[] = {
    {
        "com.helgesverre.blood-dsp.pathogen-fx",
        "Blood DSP Pathogen FX",
        "4->2 46.875 kHz 7-unit multi-FX with stereo sidechain written in Blood 0.0.26",
        "Fx|Reverb|Delay",
        { 0x04, 0xD5, 0x00, 0xB1, 0x50, 0x46, 0x58, 0x31, 0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x04 },
        "aufx", "Pfx1", 2u, 1u, false, false, kPfxClapFeatures,
        "https://helge.audio/plugins/blood-dsp-pathogen-fx",
        "https://helge.audio/plugins/blood-dsp-pathogen-fx#state",
        kPfxParams, 44u,
    },
    {
        "com.helgesverre.blood-dsp.pathogen-arp",
        "Blood DSP Pathogen ARP",
        "0->0 64-pattern MIDI arpeggiator note effect written in Blood 0.0.26",
        "Fx|Tools",
        { 0x05, 0xD5, 0x00, 0xB1, 0x50, 0x41, 0x52, 0x31, 0x9C, 0x3D, 0x8F, 0x11, 0x00, 0x00, 0x00, 0x05 },
        "aumi", "Par1", 0u, 0u, true, true, kParpClapFeatures,
        "https://helge.audio/plugins/blood-dsp-pathogen-arp",
        "https://helge.audio/plugins/blood-dsp-pathogen-arp#state",
        kParpParams, 8u,
    },
};

#else
#error "Unknown BLOOD_PLUGIN_PROFILE"
#endif

#define BLOOD_PLUGIN_PROFILE_COUNT ((uint32_t)(sizeof(kBloodPlugins) / sizeof(kBloodPlugins[0])))
#define BLOOD_MAX_PARAMS_PER_PLUGIN 64u

#endif /* BLOOD_PLUGIN_PROFILE_H */
