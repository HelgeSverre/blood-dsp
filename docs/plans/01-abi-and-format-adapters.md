# Plan 01: `blood_dsp_v1` C-ABI, Format Adapters & Packaging Architecture

> **Status**: Wave 3 Architecture Specification (aligned with `docs/plans/00-blood-dsp-master-plan.md`, `02-dsp-stdlib-and-rt-safety.md`, `03-gui-tooling-and-testing.md`, and research reports `01`–`08`, including Web/WASM, MIDI 1.0/MPE/MIDI 2.0 UMP, and SysEx Hardware Editors).
> **Toolchain Target**: Anomaly Blood `0.0.25` (strictly adhering to verified native & `wasm32-unknown` ground truth in `02-blood-language-capabilities.md` and `06-web-audio-and-wasm.md`).
> **Target Formats**: **CLAP `1.2.11`**, **VST3 `3.8.1+`** (MIT), **AUv2** (macOS `26.2` SDK / Apache-2.0 `AudioUnitSDK`), **AUv3** (macOS + iOS `.appex`), **LV2 `1.18.10`** (ISC), **Standalone**, and **Web/WASM (`AudioWorklet` ESM, WAM 2.0, WCLAP32)** — plus **`shims/midi_hw/`** Direct OS MIDI Port Transport for Aura-class hardware synth editors.

---

## 1. System Boundary & Adapter Layering

Every Blood DSP plugin is authored **once** in pure, capability-free Blood (`caps: []`, `needs {}` on DSP) against `blood_dsp_plugin`, `blood_dsp_core`, `blood_dsp_params`, `blood_dsp_midi`, `blood_dsp_synth`, and optionally `blood_dsp_hw` (`service MidiHardware`, strictly off the RT audio thread). All format-specific ABI plumbing, C/Obj-C/JS shims, external native FTZ/DAZ guards, in-place pointer dispatch, and OS MIDI port handles live strictly below the `blood_dsp_cabi` / `blood_dsp_web` boundary.

```mermaid
flowchart TD
    User["User Plugin Crate (caps: [])\nblood_dsp_plugin + blood_dsp_core + blood_dsp_params\n+ blood_dsp_midi + blood_dsp_synth + blood_dsp_ui (+ blood_dsp_hw)"]
    CABI["blood_dsp_cabi (Native FFI quarantine)\nExports blood_dsp_v1 C-ABI + std.hot 2-Handle Split\n(--rt-prefix plugin_slug)"]
    WebABI["packages/blood_dsp_web (wasm32-unknown, 0 imports)\nExports blood_dsp_wasm_v1 + split ui.wasm"]

    User --> CABI
    User --> WebABI

    subgraph Phase1["Phase 1: Native Desktop & Mobile Formats (M0–M6)"]
        ClapShim["shims/clap_entry/\n~25-LOC C clap_entry + FTZ/DAZ guard"]
        ClapOut["Native .clap (CLAP 1.2.11, all 4 note dialects)\n+ clapwrapper/{vst3,auv2}.h exts"]
        ClapWrap["shims/clap_wrapper/\nfree-audio/clap-wrapper v0.14.0 (MIT)"]
        Vst3P1[".vst3 Bundle\n(MIT VST3 SDK 3.8.1+ + moduleinfo.json)"]
        Au2P1[".component Bundle (AUv2)\n(Apache-2.0 AudioUnitSDK)"]
        Au3P1[".app + .appex (AUv3, M6)\n(macOS + iOS staticlib)"]
        Lv2Shim["shims/lv2/ + Direct LV2 Adapter\n(Pure C LV2 1.18.10 + FTZ/DAZ guard)"]
        Lv2Out[".lv2 Bundle\n+ blood-dsp auto-generated manifest.ttl / plugin.ttl"]
        StShim["shims/standalone/\nminiaudio + UMP MIDI + preview/CLI"]
        HwShim["shims/midi_hw/ (Off RT Thread!)\nCoreMIDI UMP / Win MIDI Services / ALSA-PW / WebMIDI"]
    end

    subgraph WebTargets["Web / WebAssembly Targets (shims/web/, M1/M3/M5/M6)"]
        WasmEsm["--format wasm (Standalone AudioWorklet ESM)\nDual SAB + MessagePort + Shadow DOM ui.wasm"]
        Wam2["--format wam2 (WAM 2.0)\nZero-GC BloodWamProcessor + descriptor.json"]
        Wclap["--format wclap (WCLAP32 via BLOOD_WASM_LD)\n0-import .wclap.wasm + optional clap.webview/3"]
    end

    subgraph Phase2["Phase 2: Optional Zero-C++ Direct Upgrades (M6)"]
        Vst3P2["shims/vst3/\nDirect C99 vst3_c_api.h (BSD-3) + 3.8.1 IMidiMapping2"]
        Au2P2["shims/auv2/\nDirect C99 AudioComponentPlugInInterface + UMP + OfflineRender"]
    end

    CABI --> ClapShim
    ClapShim --> ClapOut
    ClapShim --> ClapWrap
    ClapWrap --> Vst3P1
    ClapWrap --> Au2P1
    ClapWrap --> Au3P1
    CABI --> Lv2Shim --> Lv2Out
    CABI --> StShim
    CABI <--> HwShim
    CABI -.-> Vst3P2
    CABI -.-> Au2P2

    WebABI --> WasmEsm
    WebABI --> Wam2
    WebABI -. "reuses shims/clap_entry" .-> Wclap
    ClapShim -. "BLOOD_WASM_LD" .-> Wclap
```

### Non-Negotiable Design Invariants (From Blood `0.0.25` Verification)

1. **Zero Format Leaks Above `blood_dsp_cabi` / `blood_dsp_web`**: User plugin crates never import CLAP, VST3, AU, LV2, CoreMIDI, or Web Audio headers and hold `caps: []` in `package.blood`.
2. **CLAP-Superset Internal Model (`blood_dsp_v1`)**: `blood_dsp_v1` models plain `f64` parameters with explicit scaling curves, 31-bit immutable IDs (`< 0x8000_0000`) plus LV2 ASCII symbols, arbitrary bus topologies (`0->2`, `0->12`, `4->2`, `1->1`, `2->2`, `0->0`, plus hybrid hardware `aumu`/`aumf`), sample-accurate events across **MIDI 1.0, MPE v1.0, MIDI 2.0 UMP, CLAP Note Expressions, and SysEx**, non-destructive polyphonic modulation, versioned binary state (bit-compatible between native DAWs and WASM!), and out-of-process-safe telemetry.
3. **Dual Denormal Protection — External Native FTZ/DAZ + Mandatory Algorithmic `DENORM_BIAS`**: On native CPUs, LLVM sinks pure `fmul` instructions past inline C `fpcr`/`mxcsr` calls inside Blood functions (`02-blood-language-capabilities.md` §5.4), so **every** native format shim brackets Blood `process()` externally with `blood_ftz_enter()` / `blood_ftz_leave()` (`MXCSR |= 0x8040` on x86_64; `FPCR |= (1ULL << 24)` on ARM64). On **WebAssembly**, there is **no hardware FTZ/DAZ register at all** (`06-web-audio-and-wasm.md` §1.4), so algorithmic `DENORM_BIAS` / feedback flushing inside `blood_dsp_core` is simultaneously mandatory.
4. **Raw Pointers at Audio FFI Boundary (Native & WASM)**: Because Blood `@export` slice pairs `(in: [f32], mut out: [f32])` trap (`assertion_failed` natively; `WebAssembly.RuntimeError: unreachable` on `wasm32`) when `in == out`, both `blood_dsp_v1` and `blood_dsp_wasm_v1` pass raw `Ptr<f32>`/`MutPtr<f32>` pointers across FFI and convert them into aliasing-safe `ChannelPair` views (`InPlace` vs `OutOfPlace`).
5. **Two-Handle `std.hot` Instance Split (Clack 3-Domain Model)**: Store `Shared` (atomic params, telemetry rings, read-only metadata) and `Audio` (`Box<AudioProcessor>`, 8 bytes) under **separate** `std.hot` handles keyed by `const BoxKey<T>` (`try_box_lease` + `box_restore`). Moving an 8-byte `Box<T>` avoids stack `memcpy` of large DSP structs, avoids per-block BLAKE3 rehashing, and guarantees main/UI thread reads never contend with the audio thread's atomic CAS lease.
6. **Per-Plugin `--rt-prefix <slug>`**: Every native plugin compiles with a unique `--rt-prefix` (e.g., `--rt-prefix blood_awakth`) so multiple Blood DSP plugins loaded simultaneously into one DAW process never collide on Blood's 5 exported runtime hooks.
7. **Direct OS MIDI Quarantine (`service MidiHardware` Strictly Off RT Thread)**: Because real DAWs strip or filter host-routed SysEx (Ableton Live strips SysEx on tracks, Logic ignores `MIDIOutputCallback` on `aumu`, Cubase filters SysEx by default, LV2 caps `Atom_Sequence` via `rsz:minimumSize`), hardware synth editors route bulk dumps and paced edits via `shims/midi_hw/` on a dedicated worker thread — never from `AudioProcessor` (`needs {}` statically rejects `MidiHardware`).

---

## 2. Canonical Internal C-ABI Specification (`blood_dsp_v1`)

`blood_dsp_v1` is a pure C11 ABI (`shims/include/blood_dsp_v1.h`) mirrored 1:1 by `@repr(C) @derive(Copy, abi.C)` types in `blood_dsp_cabi`. Every struct size and alignment is verified at build time by `--emit-header`'s `_Static_assert` checks.

### 2.1 Versioning, Flags & Static Descriptor Types (C11 Contract)

```c
// shims/include/blood_dsp_v1.h (C11, ABI v1.0)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLOOD_DSP_ABI_VERSION 0x00010000u

enum {
    BLOOD_FEATURE_INSTRUMENT    = 1u << 0,
    BLOOD_FEATURE_AUDIO_EFFECT  = 1u << 1,
    BLOOD_FEATURE_NOTE_EFFECT   = 1u << 2,
    BLOOD_FEATURE_ANALYZER      = 1u << 3,
    BLOOD_FEATURE_SYNTHESIZER   = 1u << 4,
    BLOOD_FEATURE_DRUM_MACHINE  = 1u << 5,
    BLOOD_FEATURE_REVERB        = 1u << 6,
    BLOOD_FEATURE_FILTER        = 1u << 7,
    BLOOD_FEATURE_DISTORTION    = 1u << 8,
    BLOOD_FEATURE_MODULATION    = 1u << 9,
    BLOOD_FEATURE_SPECTRAL      = 1u << 10,
    BLOOD_FEATURE_MONO          = 1u << 16,
    BLOOD_FEATURE_STEREO        = 1u << 17,
    BLOOD_FEATURE_SIDECHAIN     = 1u << 18,
    BLOOD_FEATURE_MULTI_OUT     = 1u << 19,
};

enum {
    BLOOD_BUS_IS_MAIN           = 1u << 0,
    BLOOD_BUS_IS_AUX            = 1u << 1, // Sidechain input or multi-out aux bus
    BLOOD_BUS_SUPPORTS_64BIT    = 1u << 2,
    BLOOD_BUS_IN_PLACE_OK       = 1u << 3,
};

enum {
    BLOOD_PARAM_AUTOMATABLE          = 1u << 0,
    BLOOD_PARAM_MODULATABLE          = 1u << 1,
    BLOOD_PARAM_MODULATABLE_PER_NOTE = 1u << 2,
    BLOOD_PARAM_MODULATABLE_PER_KEY  = 1u << 3,
    BLOOD_PARAM_MODULATABLE_PER_CH   = 1u << 4,
    BLOOD_PARAM_STEPPED              = 1u << 5,
    BLOOD_PARAM_ENUM                 = 1u << 6,
    BLOOD_PARAM_BOOL                 = 1u << 7,
    BLOOD_PARAM_PERIODIC             = 1u << 8,
    BLOOD_PARAM_HIDDEN               = 1u << 9,
    BLOOD_PARAM_READONLY             = 1u << 10,
    BLOOD_PARAM_IS_BYPASS            = 1u << 11, // 0=active, 1=bypassed (LV2 inverts to lv2:enabled)
    BLOOD_PARAM_IS_PROGRAM_CHANGE    = 1u << 12,
    BLOOD_PARAM_REQUIRES_RESTART     = 1u << 13,
};

typedef enum BloodParamCurveV1 {
    BLOOD_CURVE_LINEAR  = 0,
    BLOOD_CURVE_LOG     = 1,
    BLOOD_CURVE_SKEW    = 2, // normalized = ((plain - min) / (max - min)) ^ skew_factor
    BLOOD_CURVE_STEPPED = 3,
    BLOOD_CURVE_BOOL    = 4,
    BLOOD_CURVE_ENUM    = 5,
} BloodParamCurveV1;

typedef struct BloodAuLegacyIdV1 {
    char au_type[5]; // e.g. "aufx"
    char au_subt[5];
    char au_manu[5];
} BloodAuLegacyIdV1;

typedef struct BloodChannelPairConfigV1 {
    int16_t main_in;   // -1 = matches main_out, 0 = none, 1 = mono, 2 = stereo
    int16_t main_out;
    int16_t aux_in;    // e.g. 2 for stereo sidechain (4->2 total)
    int16_t aux_out;   // e.g. 10 for 10 mono/5 stereo aux outs (0->12 total)
} BloodChannelPairConfigV1;

typedef struct BloodBusDescV1 {
    uint32_t    id;             // Stable bus ID
    uint32_t    flags;          // BLOOD_BUS_*
    uint32_t    channel_count;  // Default channel count (1, 2, ...)
    uint32_t    in_place_pair;  // Partner bus ID or UINT32_MAX
    const char *name;           // UTF-8 display name (e.g. "Main", "Sidechain", "Kick Out")
    const char *lv2_symbol;     // Stable ASCII prefix for LV2 port symbols
    uint8_t     is_input;       // 1 = input, 0 = output
    uint8_t     is_note_port;   // 1 = MIDI/CLAP note port, 0 = audio bus
    uint8_t     _pad[6];
} BloodBusDescV1;

typedef struct BloodParamDescV1 {
    uint32_t    id;             // Immutable 31-bit ID (MUST be < 0x80000000 for FL Studio VST3!)
    uint32_t    flags;          // BLOOD_PARAM_*
    uint32_t    curve;          // BloodParamCurveV1
    uint32_t    step_count;     // 0 = continuous, 1 = bool, N-1 = stepped/enum
    uint32_t    au_order_rank;  // Monotonic release-version rank for AUv2 param ordering
    uint32_t    enum_count;     // Number of static enum label entries (0 if non-enum)
    double      min_value;      // Finite plain minimum
    double      max_value;      // Finite plain maximum
    double      default_value;  // Finite plain default in [min, max]
    double      skew_factor;    // Used when curve == BLOOD_CURVE_SKEW (1.0 otherwise)
    const char *symbol;         // Immutable ASCII identifier (LV2 lv2:symbol, preset key)
    const char *name;           // Display name ("Cutoff")
    const char *short_name;     // Compact name ("Cut")
    const char *module_path;    // Slash-delimited group ("Filter/Main") -> CLAP module & VST3 IUnitInfo
    const char *unit;           // Display unit ("Hz", "dB", "ms", "%", "")
    const char *const *enum_labels; // NULL or array of enum_count UTF-8 strings
} BloodParamDescV1;

enum {
    BLOOD_MIDI_PROTO_1_0        = 1u << 0, // Standard MIDI 1.0 Channel Voice + 14-bit CC + RPN/NRPN
    BLOOD_MIDI_PROTO_MPE        = 1u << 1, // MPE v1.0 dual-zone (RPN 00 06 MCM + Note-Off latching)
    BLOOD_MIDI_PROTO_MIDI2_UMP  = 1u << 2, // MIDI 2.0 UMP (MT=0x0..0xF, 16-bit vel, 32-bit CC/PB, Pitch 7.9/7.25)
    BLOOD_MIDI_PROTO_SYSEX_HOST = 1u << 3, // Accept/emit host-routed SysEx (soft synths: Dexed/Osirus style)
    BLOOD_MIDI_PROTO_SYSEX_HW   = 1u << 4, // Direct OS MIDI port via shims/midi_hw/ (Aura hardware editors)
};

typedef enum BloodHwTopologyV1 {
    BLOOD_HW_NONE               = 0, // Standard software plugin
    BLOOD_HW_MIDI_ONLY_0_0      = 1, // 0->0 MIDI controller (AU aumi)
    BLOOD_HW_INSTRUMENT_0_2     = 2, // 0->2 silent/preview Instrument track controller (AU aumu — Aura default!)
    BLOOD_HW_AUDIO_BRIDGE_2_2   = 3, // 2->2 (or N->N) External HW Audio+MIDI Bridge w/ PDC & 0xF8 clock (AU aumf)
} BloodHwTopologyV1;

typedef struct BloodPluginDescV1 {
    uint32_t    abi_version;        // BLOOD_DSP_ABI_VERSION
    uint32_t    struct_size;        // sizeof(BloodPluginDescV1)
    uint32_t    feature_flags;      // BLOOD_FEATURE_*
    uint32_t    version_u32;        // (major << 16) | (minor << 8) | patch (AUv2 version)
    uint32_t    state_schema_ver;   // Versioned state serializer epoch
    uint32_t    midi_channels;      // 1..16 (for VST3 IMidiMapping / clapwrapper)
    uint32_t    midi_protocols;     // BLOOD_MIDI_PROTO_* bitmask (MIDI 1.0 | MPE | MIDI 2.0 UMP | SysEx)
    uint32_t    supported_note_expr;// Bitmask matching CLAP note expressions (bits 0..6)
    uint32_t    lv2_atom_min_size;  // LV2 rsz:minimumSize (default 8192; up to 65536 for host-SysEx plugins)
    uint32_t    default_ui_width;   // Logical pixels (0 = headless)
    uint32_t    default_ui_height;
    uint32_t    min_ui_width;
    uint32_t    min_ui_height;
    uint32_t    max_ui_width;       // 0 = unbounded
    uint32_t    max_ui_height;
    uint8_t     ui_resizable;       // 0/1
    uint8_t     ui_preserve_aspect; // 0/1
    uint8_t     wants_worker;       // 1 = needs LV2 worker / background task executor
    uint8_t     has_hard_rt_req;    // 1 = hardware proxy / cannot run faster-than-RT
    uint8_t     default_mpe_mode;   // 0=off, 1=lower, 2=upper, 3=dual, 4=auto_mcm
    uint8_t     hw_topology;        // BloodHwTopologyV1 (0..3)
    uint8_t     vst3_cid[16];       // Canonical big-endian 16-byte VST3 Component CID
    char        au_type[5];         // "aufx" | "aumu" | "aumf" | "aumi" | "augn"
    char        au_subtype[5];      // 4-char product subtype
    char        au_manufacturer[5]; // 4-char manufacturer (>=1 uppercase letter!)
    uint8_t     _pad[3];
    const char *id;                 // Reverse-DNS CLAP ID ("com.helge.awakth")
    const char *lv2_uri;            // RFC 3986 URI ("https://helge.audio/plugins/awakth")
    const char *name;               // "Awakth"
    const char *vendor;             // "Helge"
    const char *url;
    const char *email;
    const char *version_str;        // "1.0.0"
    const char *description;
    const char *vst3_subcategories; // e.g. "Instrument|Synth", "Fx|Reverb", "Fx|Dynamics"
    const char *vst3_compat_json5;  // Optional JSON5 array for IPluginCompatibility / moduleinfo
    const BloodBusDescV1             *buses;
    uint32_t                          bus_count;
    const BloodChannelPairConfigV1   *supported_layouts;
    uint32_t                          supported_layout_count;
    const BloodParamDescV1           *params;
    uint32_t                          param_count;
    const BloodAuLegacyIdV1          *au_legacy_ids;
    uint32_t                          au_legacy_id_count;
    const uint8_t                   (*midi_ci_profiles)[5]; // Optional 5-byte MIDI-CI profile IDs (non-RT/Standalone)
    uint32_t                          midi_ci_profile_count;
} BloodPluginDescV1;
```

### 2.2 Unified Event, Buffer, Stream & Lifecycle Contracts

```c
typedef enum BloodEventKindV1 {
    BLOOD_EVT_NOTE_ON             = 0,
    BLOOD_EVT_NOTE_OFF            = 1,
    BLOOD_EVT_NOTE_CHOKE          = 2,
    BLOOD_EVT_NOTE_END            = 3, // Plugin -> Host voice termination
    BLOOD_EVT_NOTE_EXPR           = 4, // expression_id: 0=vol,1=pan,2=tuning,3=vib,4=expr,5=bright,6=press
    BLOOD_EVT_PARAM_VALUE         = 5, // Instant plain f64 value
    BLOOD_EVT_PARAM_MOD           = 6, // Non-destructive additive plain f64 delta (global or per-voice)
    BLOOD_EVT_PARAM_RAMP          = 7, // AUv2/AUv3 linear ramp (start_val -> end_val over ramp_frames)
    BLOOD_EVT_PARAM_GESTURE_BEGIN = 8,
    BLOOD_EVT_PARAM_GESTURE_END   = 9,
    BLOOD_EVT_MIDI1               = 10, // Raw 3-byte MIDI 1.0
    BLOOD_EVT_MIDI_SYSEX          = 11, // Pointer + len valid for process() / push() call only
    BLOOD_EVT_MIDI2_UMP           = 12, // 1..4 uint32 UMP words
    BLOOD_EVT_TRANSPORT           = 13, // Mid-block tempo/transport update
} BloodEventKindV1;

enum {
    BLOOD_EVT_FLAG_LIVE        = 1u << 0,
    BLOOD_EVT_FLAG_DONT_RECORD = 1u << 1, // e.g. MIDI-CC-driven param change
};

typedef struct BloodEventV1 {
    uint32_t kind;          // BloodEventKindV1
    uint32_t sample_offset; // Frame index within current block [0, frames_count)
    uint32_t flags;         // BLOOD_EVT_FLAG_*
    uint32_t target_id;     // param_id or expression_id
    int32_t  note_id;       // >= 0 or -1 wildcard (CLAP PCKN)
    int16_t  port_index;    // >= 0 or -1 wildcard
    int16_t  channel;       // 0..15 or -1 wildcard
    int16_t  key;           // 0..127 or -1 wildcard
    uint16_t sysex_size;    // Byte count for MIDI_SYSEX, or UMP word count (1..4)
    double   value;         // Plain param/mod/expr/velocity or ramp start
    double   value2;        // Ramp end value (for BLOOD_EVT_PARAM_RAMP)
    uint32_t ramp_frames;   // Ramp duration in samples (for BLOOD_EVT_PARAM_RAMP)
    uint8_t  midi_bytes[4]; // Raw MIDI1 bytes (data[0..2])
    uint32_t ump_words[4];  // MIDI 2.0 UMP words
    const uint8_t *sysex_ptr; // Borrowed for duration of process/push
} BloodEventV1;

typedef struct BloodTransportV1 {
    uint32_t flags;         // Bitmask matching CLAP_TRANSPORT_*
    double   tempo_bpm;
    double   tempo_inc_per_sample;
    double   song_pos_beats;
    double   song_pos_seconds;
    double   bar_start_beats;
    double   loop_start_beats;
    double   loop_end_beats;
    int32_t  bar_number;
    uint16_t tsig_num;
    uint16_t tsig_denom;
} BloodTransportV1;

typedef struct BloodAudioBusPtrsV1 {
    const float *const *in_f32;   // NULL for output bus; channel pointers may alias out_f32!
    float       *const *out_f32;  // NULL for input bus
    uint32_t            channel_count;
    uint32_t            _pad;
    uint64_t            constant_mask; // Bit i = channel i is constant/silent
} BloodAudioBusPtrsV1;

typedef struct BloodProcessV1 {
    int64_t                    steady_time;   // -1 if unavailable
    uint32_t                   frames_count;  // MUST tolerate 0, 1, or any value <= max_frames!
    uint32_t                   render_mode;   // 0 = realtime, 1 = offline
    const BloodTransportV1    *transport;     // NULL if free-running
    const BloodAudioBusPtrsV1 *audio_inputs;
    BloodAudioBusPtrsV1       *audio_outputs;
    uint32_t                   audio_input_count;
    uint32_t                   audio_output_count;
    const BloodEventV1        *in_events;     // Sample-sorted flat array prepared by format shim
    uint32_t                   in_event_count;
    uint32_t                   out_event_cap;
    BloodEventV1              *out_events;    // Pre-allocated shim buffer; Blood writes & sets out_event_count
    uint32_t                  *out_event_count;
} BloodProcessV1;

typedef struct BloodStreamV1 {
    void *ctx;
    int64_t (*read)(void *ctx, uint8_t *buf, uint64_t cap);         // >0 bytes, 0=EOF, -1=err
    int64_t (*write)(void *ctx, const uint8_t *buf, uint64_t len);  // >0 bytes, -1=err
} BloodStreamV1;

typedef struct BloodHostCallbacksV1 {
    void *ctx;
    void (*request_restart)(void *ctx);
    void (*request_process)(void *ctx);
    void (*request_flush)(void *ctx);
    void (*request_callback)(void *ctx);
    void (*mark_dirty)(void *ctx);
    void (*schedule_worker)(void *ctx, const uint8_t *data, uint32_t size);
    bool (*request_gui_resize)(void *ctx, uint32_t w, uint32_t h);
} BloodHostCallbacksV1;
```

### 2.3 Exact Exported Blood Functions (`blood_dsp_v1_*`)

Every compiled Blood plugin exposes these exact `@export` C functions (plus its unique `--rt-prefix <slug>_*` runtime hooks):

| Exported Symbol | Thread Class | Contract |
| :--- | :--- | :--- |
| `blood_dsp_v1_plugin_count() -> u32` | Discovery (`[thread-safe]`) | Number of plugins in binary (usually `1`; supports multi-plugin bundles like `PathogenFx` + `PathogenArp`). |
| `blood_dsp_v1_describe(index: u32) -> Ptr<BloodPluginDescV1>` | Discovery (`[thread-safe]`) | Returns pointer to immutable static/`.rodata` descriptor. Used by CLAP/VST3/AU/LV2 discovery **and** by `blood-dsp bundle` to auto-generate LV2 `.ttl`, VST3 `moduleinfo.json`, and AU `Info.plist`! |
| `blood_dsp_v1_create(index: u32, host: Ptr<BloodHostCallbacksV1>, out_handles: MutPtr<BloodInstanceHandlesV1>) -> i32` | Main / Instantiation | Allocates `{ shared_handle: u64, audio_handle: u64 }` in `std.hot` using `const BoxKey<T>`. Returns `0` on success. |
| `blood_dsp_v1_destroy(handles: BloodInstanceHandlesV1)` | Main (`[!active]`) | Retires both `std.hot` handles, freeing `Shared` and `Box<AudioState>`. |
| `blood_dsp_v1_activate(handles: BloodInstanceHandlesV1, sample_rate: f64, min_frames: u32, max_frames: u32, layout: Ptr<BloodChannelPairConfigV1>) -> i32` | Main (`[!active]`) | Allocates/resizes all delay lines, FFT plans, oversamplers, and voice scratch buffers; computes exact `latency_samples`. |
| `blood_dsp_v1_deactivate(handles: BloodInstanceHandlesV1)` | Main (`[active]`) | Stops audio activity without wiping parameter/preset state. |
| `blood_dsp_v1_reset(audio_handle: u64)` | Audio (`[active]`) | Zero-alloc DSP history clear (filters, delays, voices) while preserving parameter values. |
| `blood_dsp_v1_process(audio_handle: u64, proc: MutPtr<BloodProcessV1>) -> i32` | Audio (`[active]`) | **RT-pure** (`needs {}`, zero-alloc). Returns status (`0=error, 1=continue, 2=continue_if_not_quiet, 3=tail, 4=sleep`). Handles `frames_count == 0` (parameter flush + latency update) and `frames_count == 1` identically! |
| `blood_dsp_v1_flush(handles: BloodInstanceHandlesV1, is_active: u8, in_ev: Option<Ptr<BloodEventV1>>, in_n: u32, out_ev: Option<MutPtr<BloodEventV1>>, out_cap: u32, out_n: MutPtr<u32>)` | Active ? Audio : Main | Applies parameter changes & drains UI-initiated edits/gestures when transport is stopped. |
| `blood_dsp_v1_param_get(shared_handle: u64, param_id: u32, out_val: MutPtr<f64>) -> i32` | Main (`[thread-safe]`) | Lock-free atomic read from `Shared` handle (never touches `Audio` lease!). |
| `blood_dsp_v1_param_format(shared_handle: u64, param_id: u32, value: f64, buf: MutPtr<u8>, cap: u32) -> i32` | Main | Formats plain `f64` to UTF-8 string (`"2.40 kHz"`, `"-6.0 dB"`, enum name). |
| `blood_dsp_v1_param_parse(shared_handle: u64, param_id: u32, text: CStr, out_val: MutPtr<f64>) -> i32` | Main | Locale-independent parsing (`.` or `,`, unit suffixes `k`/`ms`/`dB`/`%`). |
| `blood_dsp_v1_latency_samples(shared_handle: u64) -> u32` | Main (`[being-activated \| active]`) | Atomic read of active DSP latency in samples. |
| `blood_dsp_v1_tail_samples(shared_handle: u64) -> u32` | Main / Audio (`[thread-safe]`) | Atomic read of dynamic tail in samples (`0xFFFF_FFFF` = infinite). |
| `blood_dsp_v1_state_save(shared_handle: u64, stream: Ptr<BloodStreamV1>, context: u32) -> i32` | Main (or LV2 concurrent-with-RT!) | Reads atomic param snapshot + versioned state header (`"BDSP"` magic + schema version + CRC32 + EOF sentinel), looping on partial `stream.write`. |
| `blood_dsp_v1_state_load(handles: BloodInstanceHandlesV1, stream: Ptr<BloodStreamV1>, context: u32) -> i32` | Main | Loops on partial `stream.read` until exact length/sentinel; strictly rejects truncated/corrupt streams without mutating live state! |
| `blood_dsp_v1_work(shared_handle: u64, data: Ptr<u8>, size: u32, out_resp: MutPtr<u8>, resp_cap: u32, out_resp_len: MutPtr<u32>) -> i32` | Worker (non-RT or LV2 sync offline) | Offloads non-RT tasks (IR load, wavetable build); `blood_dsp_v1_work_response` delivers result on Audio thread. |
| `blood_dsp_v1_on_main_thread(handles: BloodInstanceHandlesV1)` | Main | Processes pending async reclaims (`linear` asset reaper queue) and host notifications. |
| `blood_dsp_v1_ui_*` (`create`, `destroy`, `push_event`, `render_frame`, `get_size`, `adjust_size`, `set_size`) | Main | Drives decoupled `blood_dsp_ui` / `blood_dsp_ui_cpu` editor connected to `shims/platform_view/` (specified in `03-gui-tooling-and-testing.md`). |

---

## 3. Blood `0.0.25` FFI Boundary Implementation (`blood_dsp_cabi`)

### 3.1 Strict Capability Isolation in `package.blood`

Only `blood_dsp_cabi` declares `ffi: Ffi { ... }`. Pure DSP packages (`blood_dsp_core`, `blood_dsp_params`, `blood_dsp_synth`, `blood_dsp_plugin`, and every user plugin crate) declare `caps: []` and zero FFI authority.

```blood
// packages/blood_dsp_cabi/package.blood
Package {
    name: "blood_dsp_cabi"
    version: "0.1.0"
    caps: []
    ffi: Ffi {
        symbols: [
            "@indirect",
            "blood_dsp_v1_*",
            "blood_dsp_view_*",
            "blood_midi_hw_*",
        ]
    }
    deps: [
        Dep { name: "blood_dsp_plugin" }
        Dep { name: "blood_dsp_core" }
        Dep { name: "blood_dsp_params" }
        Dep { name: "blood_dsp_midi" }
        Dep { name: "blood_dsp_hw" }
        Dep { name: "blood_dsp_ui_cpu" }
    ]
}
```

### 3.2 Authentic Blood `0.0.25` Two-Handle `std.hot` Lease & In-Place Pointer Dispatch

The snippet below follows verified Blood `0.0.25` syntax (no `import`, no `let mut`, no `as`, no `dyn Trait`, `Option.Some`/`.None`, `std.hot.try_box_lease` with `const BoxKey<T>`, `@indirect` inside `extern service`, and raw `Ptr<f32>`/`MutPtr<f32>` overlap detection):

```blood
namespace blood_dsp_cabi

@repr(C) @derive(Copy, abi.C)
pub struct BloodInstanceHandlesV1 {
    pub shared_handle: u64
    pub audio_handle: u64
}

@repr(C) @derive(Copy, abi.C)
pub struct BloodAudioBusPtrsV1 {
    pub in_f32: u64          // const float *const * (0 for output bus)
    pub out_f32: u64         // float *const * (0 for input bus)
    pub channel_count: u32
    pub _pad: u32
    pub constant_mask: u64
}

/// Host callbacks invoked via @indirect (sealed priv ops, zero C glue required inside Blood).
extern service HostVtable {
    @indirect priv fn call_void(fp: u64, ctx: u64)
    @indirect priv fn call_stream_read(fp: u64, ctx: u64, buf: std.ffi.MutPtr<u8>, cap: u64) -> i64
    @indirect priv fn call_stream_write(fp: u64, ctx: u64, buf: std.ffi.Ptr<u8>, len: u64) -> i64
}

/// Cached 128-bit BoxKey avoids BLAKE3 recomputation on every audio callback.
/// Storing Box<AudioState> (8 bytes) avoids copying the DSP graph onto the RT stack!
priv const AUDIO_KEY: std.hot.BoxKey<Box<AudioBox>> = std.hot.box_key<Box<AudioBox>>()
priv const SHARED_KEY: std.hot.BoxKey<Box<SharedBox>> = std.hot.box_key<Box<SharedBox>>()

/// In-place safe channel dispatch: avoids Blood's @export slice overlap trap!
priv fn dispatch_channel_f32(
    in_raw: u64,
    out_raw: u64,
    ch_idx: u32,
) -> blood_dsp_core.buffers.ChannelAccess {
    if in_raw == out_raw {
        return .InPlace { ch_idx }
    }
    return .Disjoint { in_idx: ch_idx, out_idx: ch_idx }
}

@export("blood_dsp_v1_process")
pub fn cabi_process(
    audio_handle: u64,
    proc_ptr: std.ffi.MutPtr<BloodProcessV1>,
) -> i32 {
    // Match temporary directly (or `match move claim`) so the linear BoxLease is consumed once.
    match std.hot.try_box_lease(audio_handle, AUDIO_KEY) {
        .Claimed((lease, boxed)) => {
            let rc: i32 = provide { std.Unsafe } {
                // Zero-alloc process call into pure DSP core (needs {} inside!)
                run_audio_block(mut boxed, proc_ptr)
            }
            std.hot.box_restore(move lease, move boxed)
            return rc
        }
        .Invalid => 0
        .Busy => 0
    }
}
```

### 3.3 External C-Shim FTZ/DAZ Guard & Foreign Thread Slab Discipline

Every native shim (`shims/clap_entry`, `shims/lv2`, `shims/standalone`, Phase 2 `shims/vst3`/`shims/auv2`) includes one shared 35-line header (`shims/include/blood_rt_guard.h`):

```c
// shims/include/blood_rt_guard.h
#pragma once
#include <stdint.h>

typedef struct BloodFtzGuard { uint64_t saved; } BloodFtzGuard;

static inline BloodFtzGuard blood_ftz_enter(void) {
    BloodFtzGuard g = {0};
#if defined(__aarch64__) || defined(_M_ARM64)
    uint64_t fpcr;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(fpcr));
    g.saved = fpcr;
    __asm__ __volatile__("msr fpcr, %0" : : "r"(fpcr | (1ULL << 24))); // FPCR.FZ
#elif defined(__x86_64__) || defined(_M_X64)
    unsigned int mxcsr = __builtin_ia32_stmxcsr();
    g.saved = mxcsr;
    __builtin_ia32_ldmxcsr(mxcsr | 0x8040u); // FTZ (bit 15) + DAZ (bit 6)
#endif
    return g;
}

static inline void blood_ftz_leave(BloodFtzGuard g) {
#if defined(__aarch64__) || defined(_M_ARM64)
    __asm__ __volatile__("msr fpcr, %0" : : "r"(g.saved));
#elif defined(__x86_64__) || defined(_M_X64)
    __builtin_ia32_ldmxcsr((unsigned int)g.saved);
#endif
}
```

**Why this lives in C, never in Blood**:
- Prevents LLVM from sinking pure Blood `fmul` ops past `blood_ftz_leave()` across the opaque `@export` call boundary (`02-blood-language-capabilities.md` §5.4).
- **Foreign thread slab hygiene**: Non-RT entry points (`create`, `activate`, `state_save`, `state_load`, `work`, `ui_create`) call `<prefix>_thread_enter()` once per thread (or `<prefix>_thread_leave()` before destroying worker threads / `deinit`) so Blood's thread-local slab caches never leak on DAW thread teardown. Real-time `process()` performs **zero** heap allocations (`@budget(max_heap_allocs: 0)` verified in CI), so the audio thread never adopts a slab cache at all.
- **Trap firewall**: Keep default `setjmp` enabled on `@export` (`signal_safe` = false). A bug inside Blood DSP returns `0` (`CLAP_PROCESS_ERROR`) and populates `<prefix>_last_trap_code()`/`<prefix>_last_trap_msg()` instead of crashing the user's DAW session; the shim silences output buffers on `0` and logs the diagnostic on the main thread.

---

## 4. Phase 1 Format Adapters (`M0`–`M5`, + AUv3 `M6`)

### 4.1 Native CLAP `1.2.11` Adapter (`shims/clap_entry/` + `blood_dsp_cabi`)

Because Blood `0.0.25`'s `@export const` cannot emit a C linker data symbol (`const clap_plugin_entry_t clap_entry`), `shims/clap_entry/clap_entry_shim.c` (~250 LOC total including thin CLAP vtable dispatch and FTZ/DAZ wrapper) owns the exported `clap_entry` symbol and translates CLAP calls directly onto `blood_dsp_v1_*`:

```c
// shims/clap_entry/clap_entry_shim.c (essential entry + RT guard pattern)
#include <clap/clap.h>
#include <clapwrapper/vst3.h>
#include <clapwrapper/auv2.h>
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

// Idempotent, mutex-guarded ref-counted init/deinit (MANDATORY in CLAP 1.2.0+!)
static int32_t g_init_count = 0;
static bool CLAP_ABI shim_init(const char *plugin_path) {
    // Platform mutex lock (pthread_mutex / SRWLOCK)
    if (++g_init_count == 1) {
        return blood_dsp_v1_module_init(plugin_path) == 0;
    }
    return true;
}
static void CLAP_ABI shim_deinit(void) {
    if (--g_init_count == 0) {
        blood_dsp_v1_module_deinit();
    }
}
static const void *CLAP_ABI shim_get_factory(const char *factory_id) {
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0)                return &g_clap_factory;
    if (strcmp(factory_id, CLAP_PRESET_DISCOVERY_FACTORY_ID) == 0)      return &g_preset_factory;
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_INFO_VST3_V1) == 0)      return &g_vst3_factory_ext;
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_INFO_VST3) == 0)         return &g_vst3_factory_ext;
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_INFO_AUV2) == 0)         return &g_auv2_factory_ext;
    if (strcmp(factory_id, CLAP_PLUGIN_FACTORY_INFO_AUV2_LEGACY) == 0)  return &g_auv2_legacy_ext;
    return NULL;
}

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    .clap_version = CLAP_VERSION_INIT,
    .init         = shim_init,
    .deinit       = shim_deinit,
    .get_factory  = shim_get_factory,
};
```

**Implemented CLAP Extensions & Strict Contract Enforcement**:
- **Core (`clap_plugin_t`)**: Full state machine tracking `enum { CREATED, DEACTIVATED, BEING_ACTIVATED, ACTIVE, PROCESSING }` in the shim so **illegal host/plugin transitions are impossible**!
  - `process()` brackets `blood_dsp_v1_process()` inside `blood_ftz_enter()`/`blood_ftz_leave()`, flattens `in_events` into a pre-allocated stack/instance `BloodEventV1` scratch buffer (zero heap alloc!), copies `out_events` via `process->out_events->try_push()`, and handles `frames_count == 0` and `1`.
- **`clap.audio-ports` + `clap.audio-ports-config` / `clap.configurable-audio-ports`**: Exposes main + aux/sidechain/multi-out buses from `BloodBusDescV1[]` and negotiates `[1,1]` mono vs `[2,2]` stereo layouts (`BloodChannelPairConfigV1[]`) while `[!active]`, fixing DPF's fixed-stereo limitation!
- **`clap.note-ports` & All 4 Dialects + SysEx (`events.h`)**: Advertises **all 4 CLAP note dialects** (`CLAP_NOTE_DIALECT_CLAP | MIDI | MIDI_MPE | MIDI2`) simultaneously whenever `midi_protocols` enables them! Instruments (`Awakth`, `ThreeOhThree`, `NineOhNine`) set `preferred_dialect = CLAP_NOTE_DIALECT_CLAP` so Bitwig/REAPER deliver native `CLAP_EVENT_NOTE_ON` + `CLAP_EVENT_NOTE_EXPRESSION` + per-`note_id` `CLAP_EVENT_PARAM_MOD`, while seamlessly translating incoming `CLAP_EVENT_MIDI` (plain + MPE), `CLAP_EVENT_MIDI2` (`clap_event_midi2_t { uint32_t data[4] }` -> `BLOOD_EVT_MIDI2_UMP`), and `CLAP_EVENT_MIDI_SYSEX` (`BLOOD_EVT_MIDI_SYSEX` — **strictly copying payload bytes out during `process()` / `try_push()`**, never stashing the host pointer!) into `blood_dsp_midi.MidiNormalizer`. Outgoing events map cleanly back to `CLAP_EVENT_NOTE_END`, `CLAP_EVENT_MIDI`, `CLAP_EVENT_MIDI2`, or `CLAP_EVENT_MIDI_SYSEX`.
- **`clap.webview/3` (WCLAP GUI Hook, M6)**: Optional draft extension (`CLAP_EXT_WEBVIEW = "clap.webview/3"`) wired for `--format wclap` builds so `get_uri()` / `get_resource()` serve the bundled `ui/index.html` + `ui/ui.wasm` canvas shell and `receive()`/`send()` exchange binary `TelemetryBus` packets.
- **`clap.params`**: Plain `f64` values, `cookie = (void*)(uintptr_t)(index + 1)` O(1) lookup, full polyphonic flags (`CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID`, `PER_KEY`, `PER_CHANNEL`), `value_to_text` / `text_to_value` wired directly to `blood_dsp_v1_param_format`/`parse`, and `flush()` enforcing `[active ? audio-thread : main-thread]`.
- **`clap.state` & `clap.state-context/2`**: Strictly loops on `stream->read()` / `stream->write()` until full payload + explicit `"BDSP"` magic header + CRC32 + EOF terminator are read/verified — **guaranteed to pass `clap-validator`'s `state-buffered-streams` (1-byte chunked reads) and reject truncated/corrupt streams**.
- **`clap.latency`**: Strictly enforces CLAP's `[main-thread & being-activated]` rule: if latency changes while active (e.g., FFT size changed in `Spectral Afterimage`), Blood stores the pending latency and calls `host->request_restart()`; `host_latency->changed()` is called **exclusively inside `activate()`** while `state == BEING_ACTIVATED`!
- **`clap.tail`**: Calls `blood_dsp_v1_tail_samples()`, returning `UINT32_MAX` (`>= INT32_MAX`) for infinite tails (`Spectral Afterimage` freeze), and calls `host_tail->changed()` only from `[audio-thread]`.
- **`clap.gui` + `clap.timer-support` + `clap.posix-fd-support`**: Connects directly to `shims/platform_view/` (`cocoa`, `uikit`, `win32`, `x11`) with logical coordinates on Cocoa/UIKit and physical coordinates + `set_scale` on Win32/X11.
- **`clap.voice-info`**, **`clap.note-name`**, **`clap.render`** (`REALTIME` vs `OFFLINE` oversampling), **`clap.track-info/1`**, **`clap.preset-load/2`** + **`clap.preset-discovery-factory/2`**, **`clap.thread-check`** (asserted in debug builds).
- **`clap-wrapper` Metadata Extensions** (exposed natively from `BloodPluginDescV1`):
  - `clap.plugin-factory-info-as-vst3/1`: Deterministic `vst3_cid[16]` (converted to Windows mixed-endian `COMPONENT_ID` bytes via macro), `vst3_subcategories`, and `vst3_compat_json5` for `IPluginCompatibility`.
  - `clap.plugin-info-as-vst3/0`: `getNumMIDIChannels` (`1..16`, avoiding DPF's `cc == 130` bug and bloated 2080-param dumps on mono plugins) and `supportedNoteExpressions` bitmask (enabling VST3 MPE `INoteExpressionController` for `Awakth`!).
  - `clap.plugin-factory-info-as-auv2.draft0` & `clap.plugin-factory-info-as-auv2-legacy/0`: Exact FourCC `(type, subtype, manufacturer)` plus legacy identities for session preservation.
  - `clap.plugin-auv2-param-ordering/0`: Sorts AUv2 parameter indices stably by `(au_order_rank, id)` so adding parameters in future plugin releases never shifts Logic/GarageBand automation lanes!

### 4.2 `clap-wrapper` v0.14.0 Projection (`shims/clap_wrapper/` -> VST3, AUv2, AUv3, Standalone)

`shims/clap_wrapper/CMakeLists.txt` pins three 100% permissive upstream repos:
- `free-audio/clap-wrapper` `v0.14.0+` (**MIT**)
- `steinbergmedia/vst3sdk` **`v3.8.1_build_84+`** (**MIT** — mandatory `3.8.1+` pin for the cross-compiler `Midi2Controller` ABI fix in `IMidiMapping2`! Zero GPLv3, zero Steinberg legal agreement!)
- `apple/AudioUnitSDK` (**Apache-2.0**)

**How `clap-wrapper` Resolves Every Helge Portfolio & Hardware-Editor Archetype**:
- **Stereo / Mono-Stereo FX (`Reverberb`, `Spectral Afterimage`)**: `clap.configurable-audio-ports` + `clap.audio-ports-config` projects `[1,1]` and `[2,2]` to VST3 `setBusArrangements` and AUv2 `AUChannelInfo` (`{1,1}, {2,2}`), plus full `getTailSamples()` / `kAudioUnitProperty_TailTime` (including `kInfiniteTail`).
- **Sidechain FX (`PathogenFx`, `4->2`)**: Main stereo bus (port 0, `CLAP_AUDIO_PORT_IS_MAIN`) + Aux stereo input bus (port 1, `!IS_MAIN`) maps to VST3 `kMain` + `kAux` buses and AUv2 2-element input scope (`ElementCount = 2`) without DPF's `mNumberBuffers == max(in, out)` crash!
- **Multi-Out Drum Machine (`NineOhNine`, `0->12`)**: Main stereo output (port 0) + 10 individual mono/stereo aux outputs (ports 1..N) maps natively to **both** VST3 multi-bus outputs **and** AUv2 multi-element output scope (`ElementCount > 1`), eliminating DPF's stereo-only AU regression!
- **Pure MIDI Effect (`PathogenArp`, `0->0`)**: Tagged `CLAP_PLUGIN_FEATURE_NOTE_EFFECT` -> AUv2 `'aumi'` (`kAudioUnitType_MIDIProcessor`). For VST3 hosts like Ableton Live that reject 0-audio-bus VST3s, `blood_dsp_v1` allows an opt-in dummy passthrough stereo bus flag on VST3 while keeping CLAP/AUv2/LV2/Standalone pure `0->0`!
- **Hardware Synth Editors (`examples/virus_editor/`, `08-sysex-and-hardware-editors.md` §6.5–6.6)**:
  - Default **`BLOOD_HW_INSTRUMENT_0_2` (`0->2`, AU `aumu`)** mirrors AURA Plugins' verified architecture so hardware editors load cleanly on Instrument tracks in Logic Pro, Ableton Live, Cubase, and FL Studio while routing SysEx/bulk dumps via `shims/midi_hw/`.
  - Optional **`BLOOD_HW_AUDIO_BRIDGE_2_2` (`2->2` or `N->N`, AU `aumf`, VST3 `Instrument|Fx`)** streams live hardware audio return directly through the plugin with click-ping round-trip latency measurement reported via `latency_samples()` PDC plus sample-accurate `0xF8` hardware MIDI clock sync!
  - **Multitimbral Parameter Scalability Rule**: Never dump 10,000+ flat parameters into AU/VST3 (static analysis of *Access Virus Editor*'s 11,606 AU params measured **1,399.8 ms cold / 595.8 ms warm** `auval` open time vs. **10.7 ms** for 488 params!). Multitimbral editors expose the Active Part + Global/Multi mixer + 32–64 Assignable Macro Slots (~250–500 host parameters) for `<5 ms` open time!
- **macOS Bundle Hygiene**:
  - `clap-wrapper` generates clean AUv2 `Info.plist` with `<key>sandboxSafe</key><true/>` and **zero** spurious `resourceUsage` keys, plus `LSMinimumSystemVersion = 14.4` (matching Blood `0.0.25`'s floor).
  - Obj-C `AUCocoaUIBase` class names are uniquely suffixed per plugin bundle (`BloodAuView_<slug>_<hash>`) so multiple Blood DSP plugins never collide in Logic/GarageBand.
  - VST3 builds automatically run `moduleinfotool` to emit `Contents/Resources/moduleinfo.json` (valid JSON5, macOS codesign-compliant path).
- **AUv3 (macOS + iOS, M6)**:
  - Uses `clap-wrapper`'s `AUV3` target (`cmake -G Xcode -DCLAP_WRAPPER_BUILD_AUV3=ON`) with `STATICALLY_LINKED_CLAP_ENTRY=1` linking Blood's `--emit staticlib` (`--target ios-arm64` on iOS, `--target macos-arm64` on macOS).
  - Embeds `MyPlugin.appex` inside the standalone container `MyPlugin.app` (`Contents/PlugIns/` on macOS, `PlugIns/` on iOS), enforcing child bundle ID prefix (`com.helge.myplug.auv3`), App Groups entitlements, and `CLAP_WINDOW_API_UIKIT` on iOS.
- **Known `clap-wrapper` v0.14.0 Gaps Tracked for Phase 2**:
  1. `clap-wrapper` does not yet forward AUv2 `kAudioUnitProperty_OfflineRender` to `clap.render` (`03-plugin-frameworks-and-dsp-libs.md`).
  2. `clap-wrapper` v0.14.0 maps CLAP Note Expressions to VST3 `INoteExpressionController` and legacy `IMidiMapping`, **but does not yet wire VST3 `3.8.1` `IMidiMapping2` or AUv2 `kMusicDeviceMIDIEventListSelect` (`kMIDIProtocol_2_0`) to `CLAP_EVENT_MIDI2`** (`07-midi-mpe-and-midi2.md` §4.3). Native CLAP, AUv3/CoreMIDI Standalone, and Phase 2 direct `shims/vst3` & `shims/auv2` deliver 100% native MIDI 2.0 UMP end-to-end!

### 4.3 Direct LV2 `1.18.10` Adapter & Automatic `.ttl` Generator (`shims/lv2/`)

Because `free-audio/clap-wrapper` **does not support LV2**, Blood DSP ships a first-class, zero-C++ **Direct LV2 `1.18.10` Adapter** (ISC-compatible) over `blood_dsp_v1`.

#### Runtime Mapping (`shims/lv2/lv2_adapter.c`, ~700 LOC pure C99)
- **Exports**: `LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(uint32_t index)` and `LV2_SYMBOL_EXPORT const LV2UI_Descriptor *lv2ui_descriptor(uint32_t index)`.
- **Deterministic Port Layout (Shared by Runtime & `.ttl` Generator)**:
  Every plugin's LV2 port indices `0..P-1` are computed by one deterministic function `blood_lv2_port_layout(const BloodPluginDescV1 *)`:
  1. **Audio Input Ports**: Flattened channels of every input audio `BloodBusDescV1` (grouped via `pg:StereoGroup`/`pg:MonoGroup`; bus 0 tagged `pg:mainInput`, aux buses tagged `pg:sideChainOf`).
  2. **Audio Output Ports**: Flattened channels of every output audio `BloodBusDescV1` (bus 0 tagged `pg:mainOutput`, aux buses as named output groups — full `0->12` support!).
  3. **Control Atom Input Port** (`lv2:symbol "events_in"`, `atom:AtomPort`, `lv2:designation lv2:control`, **`rsz:minimumSize <lv2_atom_min_size>`**): Receives timestamped `midi:MidiEvent` (full MIDI 1.0 + 14-bit CC + RPN/NRPN + transparent 16-channel MPE + host SysEx), `time:Position` transport objects, and `patch:Set`/`patch:Get` messages.
     - **LV2 Bulk-Dump Cap & UMP Reality (`07` §4.5, `08` §4.1)**: `blood-dsp bundle --format lv2` emits `rsz:minimumSize` from `BloodPluginDescV1.lv2_atom_min_size` (default `8192` B for standard synths; up to `65536` B for host-SysEx soft synths; multi-bank dumps >64 KB MUST route via `shims/midi_hw/`). Confirmed no official `drobilla`-ratified LV2 UMP Atom extension exists yet (only experimental `atsushieno/lv2-midi2`), so LV2 receives MIDI 1.0 + MPE today with a trivial URID hook reserved for future official LV2 UMP.
  4. **Control Atom Output Port** (`lv2:symbol "events_out"`, `atom:AtomPort`, `rsz:minimumSize 65536`): Emits outgoing MIDI, `patch:Set` UI/host property updates, and lock-free UI telemetry frames (eliminating `lv2:instanceAccess` / `WANT_DIRECT_ACCESS` so Bitwig out-of-process sandboxing works!).
  5. **Latency Output Control Port** (`lv2:symbol "latency"`, `lv2:OutputPort`, `lv2:ControlPort`, `lv2:designation lv2:latency`, `lv2:portProperty lv2:integer, lv2:connectionOptional`): Updated on **every** `run(sample_count)` including `run(0)`! Uses LV2 1.18's non-deprecated `lv2:designation lv2:latency`.
  6. **Numeric Parameter Control Ports** (`lv2:InputPort`, `lv2:ControlPort`): One port per non-hidden parameter in `BloodParamDescV1[]` using its exact `symbol`. For the `BLOOD_PARAM_IS_BYPASS` parameter, emits `lv2:designation lv2:enabled` + `lv2:toggled` and **inverts polarity** (`bypass = (*port_ptr < 0.5f) ? 1.0 : 0.0`) on read!
- **Extensions Wired**:
  - `URID` (`urid:map` required; `urid:unmap` optional) — all URIDs mapped once in `instantiate()`, zero string work in `run()`.
  - `Options` & `Buf-size` (`bufsz:boundedBlockLength` required; reads `maxBlockLength`, `nominalBlockLength`, `sequenceSize`, and `ui:scaleFactor`).
  - `Worker` (`work:schedule` optional/required if `wants_worker == 1`): `run()` queues requests via `schedule_work()`, `work()` invokes `blood_dsp_v1_work()`, `work_response()` delivers results to `blood_dsp_v1_work_response()`. Handles synchronous free-wheeling execution cleanly.
  - `State` (`state:interface` + `state:threadSafeRestore` + `state:mapPath`/`makePath`/`freePath`): Serializes `blood_dsp_v1_state_save()` into a portable `atom:Chunk` property (`LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE`), plus maps any external sample/IR paths through `mapPath` and frees returned strings via `freePath`.
  - `UI` (`LV2UI_Descriptor`): Uses platform-native widget (`ui:CocoaUI`, `ui:WindowsUI`, `ui:X11UI`), `ui:parent`, `LV2UI_Idle_Interface` (drives Blood UI ticks), `LV2UI_Resize`, `LV2UI_Touch` (automation gesture begin/end), `LV2UI_Port_Map`, and `write_function` (control ports + `atom:eventTransfer` for Patch/UI commands). **Zero custom non-standard LV2 RDF vocabularies** (fixes DPF's `lv2_dpf_extensions.ttl` hack!).
- **RT Guard**: `lv2_run()` brackets `blood_dsp_v1_process()` with `blood_ftz_enter()`/`blood_ftz_leave()` and strictly handles `sample_count == 0` and `sample_count == 1`.

#### Automatic Build-Time `.ttl` Generator (`blood-dsp bundle --format lv2`)
Hand-written `.ttl` files are forbidden. During bundling, `tools/cli` (`blood-dsp`) loads the compiled plugin binary (`dlopen`/`LoadLibrary`), calls `blood_dsp_v1_plugin_count()` and `blood_dsp_v1_describe(i)`, runs the exact same `blood_lv2_port_layout()` rules, and deterministically generates:
1. `MyPlugin.lv2/manifest.ttl`: Plugin URI, `lv2:binary <MyPlugin.so|.dylib|.dll>`, `rdfs:seeAlso <MyPlugin.ttl>`, and platform-matched UI URI (`ui:X11UI` / `ui:CocoaUI` / `ui:WindowsUI`).
2. `MyPlugin.lv2/MyPlugin.ttl`: Full DOAP metadata, `lv2:optionalFeature lv2:hardRTCapable`, `lv2:requiredFeature urid:map, bufsz:boundedBlockLength`, `pg:InputGroup`/`pg:OutputGroup` (`pg:StereoGroup`, `pg:sideChainOf`), every port's exact `lv2:index`/`lv2:symbol`/`lv2:name`/`lv2:default`/`lv2:minimum`/`lv2:maximum`, `pprops:logarithmic`/`lv2:integer`/`lv2:toggled`/`lv2:enumeration` + `lv2:scalePoint` labels from `enum_labels[]`, and `ui:portNotification` for telemetry.
3. **Post-generation Gate**: `blood-dsp` immediately executes `sord_validate` (against standard LV2 ontologies only) and `lv2lint -Ewarn <URI>`, failing the build on any schema or binary/TTL mismatch.

### 4.4 Standalone Host (`shims/standalone/`)

Rather than inheriting DPF's buggy `RtAudio` shutdown path (`RtApiCore::stopStream()` unlocked-mutex `pthread_cond_wait` hang in `01-local-plugins-audit.md` #14), `shims/standalone/` drives `blood_dsp_v1` directly using:
- **Audio I/O**: `miniaudio` (MIT-0 / Public Domain single-header C99: CoreAudio on macOS, WASAPI on Windows, PipeWire/JACK/ALSA on Linux — clean teardown, zero C++).
- **Native MIDI 2.0 UMP + MIDI 1.0 I/O** (sharing `shims/midi_hw/` backends — `07-midi-mpe-and-midi2.md` §4.6):
  - **macOS (`>= 14.4`)**: **CoreMIDI UMP** (`MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)`, `MIDISourceCreateWithProtocol`, `MIDISendEventList`) — guaranteed on 100% of Blood `0.0.25` macOS targets!
  - **Windows 11 (`GA Feb 2026`)**: Dynamically probed **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2`)** for native UMP + multi-client ports, with automatic **WinMM** (`midiInOpen`/`midiOutOpen`) fallback on Windows 10.
  - **Linux (Kernel `>= 6.5`)**: **PipeWire `SPA_CONTROL_UMP`** -> **ALSA UMP Sequencer (`snd_seq_ump_event_t`)** -> legacy ALSA Sequencer (`snd_seq_event_t`) fallback.
- **Supported Modes** (from a single binary, zero duplicate targets!):
  - Interactive GUI mode (`shims/platform_view/` inside a native top-level window + toolbar for audio/MIDI device picker, BPM/transport, state persistence, and **built-in preview synth/signal generator** so `0->0` MIDI-only plugins like `PathogenArp` and effects like `Reverberb` audition standalone cleanly!).
  - Headless CLI offline render mode (`--render-wav`, `--midi`, `--block-size`, `--seed`) for golden audio & prime-block-size null tests.
  - Headless deterministic screenshot capture mode (`--screenshot out.png --scale 2.0 --preset ...`) driving `blood_dsp_ui_cpu` offscreen with zero display server needed!

---

## 5. Web / WebAssembly Target Adapters (`packages/blood_dsp_web/` + `shims/web/`)

Empirically verified on local Blood `0.0.25` (`06-web-audio-and-wasm.md` §2): compiling Blood DSP kernels with `blood build --release --target wasm32-unknown --emit cdylib` produces **zero-import**, SIMD128-accelerated binaries (**15 KB raw / 6.4 KB gzipped** for a 4-lane SIMD biquad + `std.hot` + `Box<DspState>` executing at **3.68 ns/sample** in V8 with **0 linear-memory growth** during `process()`). One pure-Blood plugin codebase targets all **three** web standards (`--format wasm`, `--format wam2`, `--format wclap`) with zero Emscripten or WASI-SDK dependency.

### 5.1 Blood `0.0.25` `wasm32-unknown` ABI Baseline & Safety Rules

- **Standardize Strictly on Bare `wasm32-unknown` (NOT `wasm32-wasip1`):** `wasm32-unknown` emits **0 WASM imports** and exports `memory`, `__wasm_call_ctors`, `blood_alloc`, `blood_free`, and `__blood_last_trap_ptr`, whereas `wasm32-wasip1` imports `wasi_snapshot_preview1.proc_exit` and omits those freestanding exports (`06-web-audio-and-wasm.md` §2.3 G8).
- **Keep-Alive Root Anchor:** Include a minimal `@export("blood_dsp_wasm_root")` anchor referencing all exported functions so `--emit cdylib` never dead-strips exports.
- **Hard WASM Safety Rule #1 — No `setjmp` Trap Firewall on `wasm32`:** Any Blood trap (including aliased `[f32]`/`mut [f32]` slices!) throws `WebAssembly.RuntimeError: unreachable`, writes `{ kind, exprId, fnPtr, fnLen }` to `__blood_last_trap_ptr()`, and **poisons the WASM instance**. All WASM audio entry points MUST pass raw `Ptr<f32>`/`MutPtr<f32>` pointers (never aliased slices!), and `worklet-core.js` wraps `bdsp_wasm_process()` in `try { ... } catch (err)` -> decodes `__blood_last_trap_ptr()`, flags the instance poisoned, outputs silence, and notifies the main thread (optionally cold-reinstantiating from cached state).
- **Hard WASM Safety Rule #2 — No Hardware FTZ/DAZ Register:** WebAssembly preserves IEEE-754 subnormals strictly. Algorithmic `DENORM_BIAS = 1.0e-18f32` / feedback flushing inside `blood_dsp_core` is mandatory so x86-64 browsers never suffer 10×–100× subnormal CPU spikes.
- **Single-Threaded WASM (`Tasks.width() == 1`):** `dsp.wasm` runs single-threaded inside `AudioWorkletGlobalScope`, while **Tier-1 `blood_dsp_ui_cpu` compiles to a separate lazy-loaded main-thread `ui.wasm`** (~40–90 KB gzipped, non-shared `WebAssembly.Memory` so `new ImageData(new Uint8ClampedArray(uiMem.buffer, ptr, len), w, h)` works zero-copy without throwing `TypeError` on `SharedArrayBuffer`!).

### 5.2 Exported `blood_dsp_wasm_v1` Surface (`--format wasm` & `--format wam2`)

| Export Symbol | WASM32 Signature | Purpose & Memory Contract |
| :--- | :--- | :--- |
| `memory` | `WebAssembly.Memory` | Exported linear memory (initial 17 pages = 1.06 MiB; `std.hot` grows +1 page on create; **0 growth during `process()`**). |
| `__wasm_call_ctors` | `() -> ()` | Invoked once immediately after `WebAssembly.instantiate(module, {})`. |
| `blood_alloc` / `blood_free` | `(u32, u32) -> u32` / `(u32, u32) -> ()` | Pre-allocates channel staging, event, state, and telemetry buffers on init (never called in `process()`). |
| `__blood_last_trap_ptr` | `() -> u32` | Points to 16-byte trap record if `WebAssembly.RuntimeError` fires. |
| `bdsp_wasm_describe` | `(out_ptr: u32, cap: u32) -> u32` | Emits JSON metadata (`PluginMeta`, `ParamSpec[]`, `BusLayout`, `WamIODescriptor`) for `blood-dsp` CLI (`plugin-meta.json` / `descriptor.json`) & runtime. |
| `bdsp_wasm_create` / `destroy` | `(sr: f32, max_block: u32) -> u64` / `(u64) -> i32` | Allocates/retires `Box<WasmPlugin>` via `std.hot` + `const BoxKey<T>`. |
| `bdsp_wasm_set_param` | `(handle: u64, param_id: u32, val: f64) -> i32` | Lock-free atomic param store write. |
| `bdsp_wasm_process` | `(handle: u64, io_ptr: u32, ev_ptr: u32, ev_n: u32, tr_ptr: u32, frames: u32) -> i32` | Handles dynamic quantum size (`128` or Web Audio 1.1 `renderSizeHint`), writes outgoing MIDI/automation & telemetry snapshot into pre-allocated linear buffers. |
| `bdsp_wasm_save_state` / `load_state` | `(handle: u64, ptr: u32, len: u32) -> i32` | Identical `"BDSP"`-framed `@derive(bind.Pack)` binary codec as CLAP/VST3/AU/LV2 — **100% binary preset compatibility between desktop DAWs and browsers!** |
| `bdsp_wasm_latency` / `tail` | `(handle: u64) -> u32` | Reports latency in samples (`WamNode.getCompensationDelay`) and tail samples (`0xFFFF_FFFF` = infinite). |

### 5.3 Three Web Target Adapters (`shims/web/`)

1. **`--format wasm` — Standalone `AudioWorklet` ESM (`shims/web/runtime/`, M3):**
   - **Zero-GC `AudioWorkletProcessor.process()`:** Caches `Float32Array` channel views into `dsp.wasm`'s `memory.buffer` once at init, guarding against `memory.grow` detachment with a single pointer comparison (`if (buf !== this._cachedBuffer) this._refreshViews(buf)`). Reads `frames = outputs[0][0].length` dynamically (supporting both `128` and Web Audio 1.1 `renderSizeHint`).
   - **Dual-Transport Main <-> Worklet Bridge:** Auto-selects **`SabRingTransport`** (`SharedArrayBuffer` + `Atomics` 64 KiB SPSC event ring + `TripleBuffer` telemetry slot -> zero GC in `process()`) whenever `globalThis.crossOriginIsolated && typeof SharedArrayBuffer === 'function'`; transparently falls back to **`MessagePortTransport`** (coalesced batched main->audio messages + 2-buffer pre-allocated transferable `ArrayBuffer` ping-pong pool for 30/60 Hz telemetry) when COOP/COEP headers are absent or on **Safari** (which lacks `COEP: credentialless`!).
   - **Cross-Browser Boot & MIDI:** Main thread runs `WebAssembly.compileStreaming(fetch(wasmUrl))` (with `arrayBuffer` fallback), loads a **self-contained single-file `worklet.js`** (zero relative imports so Safari never throws `AbortError`), passes the pre-compiled `WebAssembly.Module` via `processorOptions`, handles `AudioContext.resume()` on first user gesture, and pairs optional WebMIDI with a built-in QWERTY/on-screen keyboard fallback (since **Safari has no native WebMIDI**).
   - **Browser GUI (`shims/web/runtime/canvas-ui.js`):** Default `--web-ui cpu-canvas` mounts `ui.wasm` (`blood_dsp_ui_cpu`) inside a **Shadow DOM** `<canvas>` using dirty-rect `putImageData`, `ResizeObserver` HiDPI scaling, and pointer-captured knob drags; optional `--web-ui blood-web` (`pkg/ui/web` WebGPU+Canvas2D+A11y) and `--web-ui dom` (`<blood-dsp-controls>` Web Component).
2. **`--format wam2` — WAM 2.0 Plugin (`shims/web/wam2/`, M5):**
   - Implements `@webaudiomodules/api` v2 (`2.0.0`, MIT) directly over the exact same `dsp.wasm` + `ui.wasm` — **bypassing `@webaudiomodules/sdk`'s per-quantum JS allocations and `@webaudiomodules/sdk-parammgr`!**
   - `BloodWamProcessor` registers with `globalThis.webAudioModules` (`WamEnv`), translates all 7 `WamEvent` types (`wam-automation`, `wam-midi`, `wam-mpe`, `wam-sysex`, `wam-transport`, `wam-osc`, `wam-info`) into pre-allocated WASM linear-memory `BloodEventV1` records, and routes inter-WAM MIDI/automation events (`PathogenArp` -> synth) synchronously on the audio thread via `WamGroup.emitEvents()`!
   - `WebAudioModule` ESM default export + auto-generated `descriptor.json` (all 12 `WamIODescriptor` booleans from `BloodPluginDescV1`) + Shadow DOM `createGui()`/`destroyGui()`. `getCompensationDelay()` returns integer samples matching standard WAM2 hosts (`sequencer.party`, `wam-studio`, Amped Studio).
3. **`--format wclap` — WCLAP32 (`shims/web/wclap/`, M5/M6):**
   - **Empirically Verified Zero-Emscripten Build (`06-web-audio-and-wasm.md` Probe 3 & 5):** Reuses `blood_dsp_cabi` + `shims/clap_entry/clap_entry_shim.c` compiled via `blood build --release --target wasm32-unknown --emit cdylib` with a 2-line `BLOOD_WASM_LD` wrapper appending `--export=clap_entry --export=malloc --export-table --growable-table` (leveraging Blood's built-in freestanding `malloc`!).
   - Emits a **0-import** `MyPlugin.wclap.wasm` (or `MyPlugin.wclap/{module.wasm,ui/index.html,ui/ui.wasm}` + `MyPlugin.wclap.tar.gz`) exporting `memory`, `clap_entry` (`i32` global address), `malloc`, and growable `__indirect_function_table` (verified with Blood `@indirect` invoking dynamically grown host trampoline slots via `table.grow(1)`!).
   - Runs identically in browser `AudioWorklet` WCLAP hosts (`WebCLAP/browser-test-host`, `openDAW`) **and** sandboxed native desktop DAWs via `WebCLAP/wclap-bridge` (Wasmtime)!

---

## 6. Cross-Format MIDI 1.0 / MPE / MIDI 2.0 UMP & SysEx Transport (`shims/midi_hw/`)

### 6.1 Unified Cross-Format MIDI & SysEx Routing Matrix

| Format / Stack | MIDI 1.0 + MPE In/Out | Native MIDI 2.0 UMP | Host SysEx API & Traps | Direct OS MIDI (`shims/midi_hw/`) |
| :--- | :--- | :--- | :--- | :--- |
| **CLAP `1.2.11`** | `CLAP_EVENT_MIDI` + `NOTE_*` + `NOTE_EXPR` + `PARAM_MOD` | **YES (`[u32; 4]`)**: `CLAP_EVENT_MIDI2` + `CLAP_NOTE_DIALECT_MIDI2` | `CLAP_EVENT_MIDI_SYSEX` (must copy `buffer` during `process()`/`try_push()`) | Primary for HW editors (`BLOOD_HW_*`); host SysEx opt-in |
| **VST3 `3.8.1+`** | `IEventList` + `INoteExpressionController` + `IMidiMapping` + `kLegacyMIDICCOutEvent` | **Mapped (`3.8.1+`)**: `IMidiMapping2` (`Midi2Controller` ABI fixed in 3.8.1!) + `IMidiLearn2` *(Phase 2 direct)* | `Event::kDataEvent` / `DataEvent::kMidiSysEx` (stripped by Ableton, filtered by default in Cubase!) | **Mandatory** for Ableton/Cubase/FL HW editors |
| **AUv2 (`macOS 26.2`)** | `kMusicDeviceMIDIEventSelect` (`0x0101`) + Logic MIDI Mono Mode | **YES (Native UMP!)**: `kMusicDeviceMIDIEventListSelect` (`0x0107`) + `AudioUnitMIDIProtocol` (`64`) = `kMIDIProtocol_2_0` + `HostMIDIProtocol` (`65`) + `MIDIOutputEventListCallback` (`63`) + `MIDIOutputBufferSizeHint` (`66`) *(Phase 2 direct)* | `kMusicDeviceSysExSelect` (`0x0102`, no sample offset!); **Logic ignores `MIDIOutputCallback` on `aumu`!** | **Mandatory** inside `aumu` (`0->2`) & `aumf` (`2->2`) |
| **AUv3 (`macOS/iOS`)** | `AURenderEventMIDI` (`8`) + `MIDIOutputEventBlock` | **YES (Native UMP!)**: `AURenderEventMIDIEventList` (`10`) + `MIDIOutputEventListBlock` + `AudioUnitMIDIProtocol` | `AURenderEventMIDISysEx` (`9`) / `MIDIEventList` | CoreMIDI XPC client (entitlements permitting) |
| **LV2 `1.18.10`** | `midi:MidiEvent` in `atom:Sequence` (full MIDI 1.0 + 16-ch MPE) | No official `drobilla` standard yet (experimental `atsushieno/lv2-midi2` only) | `midi:MidiEvent` capped by **`rsz:minimumSize`** (configured via `lv2_atom_min_size`; bulk >64 KB drops!) | **Mandatory** for multi-bank HW dumps |
| **Standalone** | CoreMIDI / WinMM / ALSA Seq | **YES**: CoreMIDI UMP, **Windows MIDI Services (`GA Feb 2026`)**, Linux PipeWire `SPA_CONTROL_UMP` / ALSA `snd_seq_ump` | Direct OS MIDI (full SysEx7/SysEx8/MDS) | Native primary path |
| **Web (`wasm`/`wam2`/`wclap`)** | WebMIDI + `wam-midi`/`wam-mpe` + QWERTY fallback | W3C WebMIDI 2.0 pending (WCLAP carries `CLAP_EVENT_MIDI2`!) | `requestMIDIAccess({ sysex: true })` / `wam-sysex` (**Safari lacks WebMIDI** -> `.syx`/`.mid` offline fallback) | `shims/midi_hw/web_midi_hw.js` |

### 6.2 Direct OS MIDI Port Transport Architecture (`shims/midi_hw/`)

`shims/midi_hw/` implements the C-ABI backing `packages/blood_dsp_hw`'s `service MidiHardware` (`08-sysex-and-hardware-editors.md` §5–6). It executes **strictly on a dedicated non-RT hardware MIDI worker thread** — never called by `AudioProcessor` (compile-enforced by `needs {}`) and completely swappable with `layer MidiHardware.FakeSynth(...)` in `blood test`!

- **Exact C-ABI Contract (`shims/include/blood_midi_hw_v1.h`)**:
  - `blood_midi_hw_enumerate(out_ports, cap) -> u32`: Returns persistent **3-tier endpoint fingerprints** (`os_unique_id`, normalized `endpoint_name` + `manufacturer`, `supports_ump`, `is_input`) — **never** persisting volatile port indices across USB re-plugs or Mac↔Windows project transfers!
  - `blood_midi_hw_open(fingerprint, rx_callback, rx_ctx, out_handle) -> i32` / `blood_midi_hw_close(handle)`: Reference-counted **process-local port multiplexer** so multiple DAW track instances editing Parts 1–16 of one multitimbral synth share a single OS endpoint cleanly (eliminating Windows WinMM single-client conflicts!).
  - `blood_midi_hw_send_bytes(handle, data, len, is_ump) -> i32`: Sends pre-paced messages from `blood_dsp_hw`'s Token-Bucket TX Pacer (`3,125 B/s` DIN default, 3 priority lanes, 30–60 Hz Drag Coalescer, 2-layer Echo Suppressor).
  - **Ironclad 6-Byte Chunk Alignment Rule**: Every mid-message SysEx chunk boundary passed to OS MIDI APIs MUST be a **multiple of 6 bytes** (e.g., `240` or `252` B — **NEVER `256` B**, since `256 % 3 == 1` triggers CoreMIDI/USB-MIDI `CIN 0x4..0x7` trailing-byte drops and breaks UMP SysEx7 6-byte packet alignment!).
- **Platform Backends (`shims/midi_hw/`)**:
  - **`mac_midi_hw.m` (macOS `14.4+`)**: CoreMIDI UMP (`MIDIClientCreateWithBlock` for `kMIDIMsgObjectAdded`/`Removed` hot-plug, `MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)`, `MIDISendEventList`, macOS 14.0+ **`MIDISendUMPSysex` & `MIDISendUMPSysex8`**, virtual `MIDISourceCreateWithProtocol`/`MIDIDestinationCreateWithProtocol`; native multi-client).
  - **`win_midi_hw.cpp` (Windows 10/11)**: Runtime-probed **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2`, multi-client UMP, SysEx7/SysEx8/MDS)** with automatic **WinMM** fallback (`8–16` pre-allocated `MIDIHDR` RX ring buffers re-queued on the worker thread, never directly inside `midiInProc`, plus `midiOutLongMsg`).
  - **`linux_midi_hw.c` (Linux)**: PipeWire `SPA_CONTROL_UMP` / **ALSA UMP Sequencer (`snd_seq_ump_event_t`, kernel `>= 6.5`, expanded `snd_seq_set_output_buffer_size`)** -> legacy `snd_seq_event_t` fallback (multi-client; never exclusive RawMIDI!).
  - **`web_midi_hw.js` (Browser)**: `navigator.requestMIDIAccess({ sysex: true })` with timestamp-scheduled `output.send(bytes, futureTimestamp)` pacing + graceful `NotAllowedError`/Safari fallback to `.syx`/`.mid` offline file import/export.

---

## 7. Phase 2 Optional Direct Zero-C++ Adapters (`M6`)

Because `blood_dsp_v1` is completely decoupled from `clap-wrapper`, Phase 2 can optionally replace `clap-wrapper` with direct C99/Obj-C shims per format without modifying a single line of user plugin code:

1. **Direct VST3 C99 Adapter (`shims/vst3/vst3_adapter.c`)**:
   - Uses `steinbergmedia/vst3_c_api.h` (**BSD-3-Clause**, generated from **VST3 SDK `v3.8.1+`**!) — zero C++ compiler, zero `vst3_public_sdk` bloat (~150–300 KB total plugin binary!).
   - Implements a `SingleComponentEffect`-equivalent C struct embedding secondary COM vtable subobjects (`IComponent`, `IAudioProcessor`, `IEditController`, `IUnitInfo`, `IMidiMapping`, **SDK `3.8.1+` `IMidiMapping2` (`Midi2Controller` ABI fixed!) & `IMidiLearn2`**, `IProcessContextRequirements`, `INoteExpressionController`, `Event::kDataEvent` SysEx, `IPlugView`, `IPlugViewContentScaleSupport`, Linux `IRunLoop`, and SDK 3.8.0 `IWaylandFrame` preview) with exact `offsetof` container-of thunks, Win32 `__stdcall` (`SMTG_STDMETHODCALLTYPE`), platform-conditional `SMTG_INLINE_UID` byte order, and exact Win32 vs Unix `tresult` codes.
   - Sample-accurate `IParamValueQueue` event sorting merged directly into `BloodEventV1[]` (handling 0-sample flush and 1-sample blocks); `blood-dsp bundle` emits `Contents/Resources/moduleinfo.json` directly from `BloodPluginDescV1` without invoking C++ `moduleinfotool`.
   - Strict COM `addRef`/`release` refcount unit tests ensuring zero shutdown leak warnings in `pluginval` / `vst-host`.
2. **Direct AUv2 C99 + Minimal Obj-C Adapter (`shims/auv2/auv2_adapter.c`)**:
   - Modeled on `CPLUG`'s pure-C `AudioComponentPlugInInterface` dispatch table (`Open`/`Close`/`Lookup`) + runtime `objc_allocateClassPair` `AUCocoaUIBase` view factory (zero C++ `AudioUnitSDK` dependency!).
   - Full `kAudioUnitProperty_ElementCount` multi-bus support (sidechain `4->2`, multi-out `0->12`, hybrid `aumu`/`aumf`), exact `AUChannelInfo` negotiation, `AudioUnitParameterEvent` immediate + linear ramp forwarding (`BLOOD_EVT_PARAM_RAMP`), **full native MIDI 2.0 UMP via `kMusicDeviceMIDIEventListSelect` (`0x0107`) + `kAudioUnitProperty_AudioUnitMIDIProtocol` (`64`, `kMIDIProtocol_2_0`) + `HostMIDIProtocol` (`65`) + `MIDIOutputEventListCallback` (`63`) + `MIDIOutputBufferSizeHint` (`66`)** (with exact `sampleOffset = inOffsetSampleFrame + packet.timeStamp`), **`kAudioUnitProperty_OfflineRender` (`37`)** forwarding (closing `clap-wrapper`'s AUv2 offline gap!), and clean `auval -strict -stress -real-time-safety` compliance.

---

## 8. OS Packaging, Blood `0.0.25` Linkage & Distribution Matrix

Blood `0.0.25`'s verified target matrix (`02-blood-language-capabilities.md` §1.4 & §7.2; `06-web-audio-and-wasm.md` §2) dictates exact per-target linkage rules:

### 8.1 Blood `0.0.25` Linkage Strategy per Target

| Target Triple | `--emit staticlib` | `--emit cdylib` | Exact Packaging Linkage Strategy (Today in `0.0.25`) | Compiler Env Flags |
| :--- | :--- | :--- | :--- | :--- |
| **`macos-arm64`** | **Supported** | **Supported** (~132 KB) | **Single-binary static link** (`libblood.a` linked directly into `clap_shim` / `clap-wrapper` / `lv2_adapter`), OR unified sibling-`cdylib` when producing Universal2 desktop bundles. | `MACOSX_DEPLOYMENT_TARGET=14.4`, `--rt-prefix <slug>` |
| **`macos-x64`** | **Refused** | **Supported** (~122 KB) | **Sibling `cdylib` inside bundle**: `lipo` creates Universal2 `Contents/MacOS/lib<slug>_core.dylib` (~260 KB) + Universal2 thin C/C++ entry binary linking `@loader_path/lib<slug>_core.dylib`! Works identically across `.clap`, `.vst3`, `.component`, `.lv2`, and `.app`! | `MACOSX_DEPLOYMENT_TARGET=14.4`, `BLOOD_CPU=generic`, `--rt-prefix <slug>` |
| **`ios-arm64`** | **Supported** | N/A | **Mandatory static link** (`STATICALLY_LINKED_CLAP_ENTRY=1`) into AUv3 `.appex` inside `.app` (iOS forbids `dlopen` of unsigned/external dylibs). | `BLOOD_IOS_SDK`, `--rt-prefix <slug>` |
| **`linux-x64` / `linux-arm64`** | **Supported** | **Supported** | **Single-binary static link** into `.clap` (single `.so`), `.vst3/Contents/<arch>-linux/*.so`, `.lv2/*.so`, and Standalone! | `BLOOD_CPU=generic` (on x64), `--rt-prefix <slug>` |
| **`windows-x64`** *(experimental)* | **Refused** | **Supported** | **Directory bundles (`.vst3`, `.lv2`, Standalone)**: place `<slug>_core.dll` beside the thin C/C++ entry binary inside `Contents/x86_64-win/` (or `.lv2/`), loaded via `LoadLibraryW` relative to `GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)` (never relying on `%PATH%`!). **Windows `.clap`**: place `<slug>.clap` + `<slug>_core.dll` in `%COMMONPROGRAMFILES%\CLAP\<Vendor>\<Plugin>\` (CLAP spec mandates recursive directory scanning of `CLAP_PATH`!) and load `<slug>_core.dll` by module-relative path in `clap_entry.init(plugin_path)` — switches seamlessly to single-file `.clap` once upstream Blood lands `windows-x64` `staticlib`! | `BLOOD_CPU=generic`, MSVC toolchain (zero MinGW-w64!), `--rt-prefix <slug>` |
| **`wasm32-unknown`** *(bare, NOT `wasip1`)* | Refused *(not needed!)* | **Verified** (~15 KB raw / 6.4 KB gz, **0 imports**) | **`--format wasm` / `--format wam2`**: zero-import `dsp.wasm` + lazy main-thread `ui.wasm` (`blood_dsp_ui_cpu`) + self-contained single-file `worklet.js` + `index.js` (+ `descriptor.json` for WAM2). **`--format wclap`**: `--emit cdylib` compiles `clap_entry_shim.c` directly into `module.wasm` via `BLOOD_WASM_LD` (`--export=clap_entry --export=malloc --export-table --growable-table`). | `BLOOD_CC` (LLVM clang) + `BLOOD_WASM_LD` (`wasm-ld`; on macOS via Homebrew `llvm`+`lld`); SIMD128 default (opt-out: `BLOOD_CPU=-mno-simd128`) |

### 8.2 Canonical Bundle Directory Trees & Install Paths

```text
# macOS Universal2 (arm64 + x86_64, LSMinimumSystemVersion = 14.4)
MyPlugin.clap/
  Contents/Info.plist                       # CFBundlePackageType = BNDL
  Contents/MacOS/MyPlugin                   # Universal2 clap_entry_shim (links @loader_path/libmyplugin_core.dylib)
  Contents/MacOS/libmyplugin_core.dylib     # Universal2 Blood cdylib (~260 KB)

MyPlugin.vst3/
  Contents/Info.plist
  Contents/MacOS/MyPlugin                   # Universal2 clap-wrapper VST3 (or Phase 2 C99 VST3)
  Contents/MacOS/libmyplugin_core.dylib     # Universal2 Blood cdylib
  Contents/Resources/moduleinfo.json        # JSON5 (valid macOS codesign location, SDK 3.7.8+)

MyPlugin.component/                         # AUv2
  Contents/Info.plist                       # AudioComponents[0] {type,subt,manu,sandboxSafe=true} (NO resourceUsage!)
  Contents/MacOS/MyPlugin                   # Universal2 clap-wrapper AUv2 (or Phase 2 C99 AUv2)
  Contents/MacOS/libmyplugin_core.dylib

MyPlugin.lv2/
  manifest.ttl                              # Auto-generated by `blood-dsp bundle`
  MyPlugin.ttl                              # Auto-generated + verified by sord_validate & lv2lint
  MyPlugin.dylib                            # Universal2 LV2 C shim
  libmyplugin_core.dylib                    # Universal2 Blood cdylib

MyPlugin.app/                               # Standalone + AUv3 Container (M6)
  Contents/MacOS/MyPlugin
  Contents/PlugIns/MyPluginAUv3.appex/      # Static arm64 (+ x64 when staticlib lands), child bundle ID + App Group

# Windows x64 (MSVC native — zero MinGW-w64)
MyPlugin.vst3/Contents/x86_64-win/{MyPlugin.vst3, myplugin_core.dll}
MyPlugin.vst3/Contents/Resources/moduleinfo.json
MyPlugin.lv2/{manifest.ttl, MyPlugin.ttl, MyPlugin.dll, myplugin_core.dll}
<Vendor>/MyPlugin/{MyPlugin.clap, myplugin_core.dll}   # Loaded via plugin_path in clap_entry.init()

# Linux x64 / arm64 (single-binary staticlib!)
MyPlugin.clap                               # Single ELF .so
MyPlugin.vst3/Contents/x86_64-linux/MyPlugin.so + Contents/Resources/moduleinfo.json
MyPlugin.lv2/{manifest.ttl, MyPlugin.ttl, MyPlugin.so}

# Web / WebAssembly (wasm32-unknown, 0 imports, SIMD128)
output/<plugin>/wasm/                       # --format wasm (Standalone AudioWorklet ESM / NPM)
  index.js, index.d.ts, worklet.js, dsp.wasm, ui.wasm, plugin-meta.json
output/<plugin>/wam2/                       # --format wam2 (WAM 2.0 CDN / Web DAW bundle)
  descriptor.json, index.js, worklet.js, dsp.wasm, ui.wasm, thumbnail.png
output/<plugin>/wclap/                      # --format wclap (WCLAP32 browser + wclap-bridge DAW bundle)
  MyPlugin.wclap/{module.wasm, ui/index.html, ui/ui.wasm} + MyPlugin.wclap.tar.gz
```

- **Code Signing & Notarization (macOS)**: Sign inner `lib<slug>_core.dylib` first with `--options runtime --timestamp`, then outer `.clap`/`.vst3`/`.component`/`.lv2`/`.app`, verify with `codesign --verify --deep --strict`, notarize via `xcrun notarytool submit --wait`, and staple. Never place `moduleinfo.json` directly in `Contents/` (always `Contents/Resources/`).

---

## 9. Complete Resolution Matrix: All 15 Empirical DPF Bugs Eliminated

Every single empirical bug documented across Helge's 6 production plugins in `docs/research/01-local-plugins-audit.md` §8.1 is structurally resolved by Blood DSP's ABI and adapter architecture:

| # | Empirical DPF Failure (`01-local-plugins-audit.md` §8.1) | Structural Fix in Blood DSP | Owner Layer | Automated Validation Gate |
| :--- | :--- | :--- | :--- | :--- |
| **1** | **VST3 Automation**: drops mid-block offsets, drops `nframes == 0` flush, controller overwrites processor cache, 7-bit pitchbend `step_count=127` / `/16384` scaling error | Sample-sorted `BloodEventV1[]` event queue processed per sub-block inside `blood_dsp_v1_process()`; explicit `frames_count == 0` flush path; single canonical atomic param store (no split cache overwrite); full 14-bit / floating-point pitchbend (`IMidiMapping` + CLAP `NOTE_EXPRESSION_TUNING`) handled cleanly by `clap-wrapper` (Phase 1) & direct `vst3_adapter.c` (Phase 2). | `blood_dsp_cabi` + `shims/clap_wrapper` (P1) / `shims/vst3` (P2) | `pluginval --strictness-level 10`, `../vst-host` automation ramp test |
| **2** | **VST3 Param Text/Units**: no `valueToString` / `stringToValue` / physical plain conversion; JUCE `pedalboard` snapping | `blood_dsp_v1_param_format()` & `blood_dsp_v1_param_parse()` backed by `blood_dsp_params` bijective curves + unit formatting wired directly to CLAP `value_to_text`/`text_to_value` (forwarded by `clap-wrapper` to VST3 `IEditController::getParamStringByValue`/`getParamValueByString`/`normalizedParamToPlain`). | `blood_dsp_params` + `shims/clap_entry` | `clap-validator`, `vst3 validator`, `host_check.py` / `../vst-host` |
| **3** | **VST3 & AU Tail**: hardcoded `getTailSamples() { return 0; }`, no dynamic or infinite tail API | First-class `blood_dsp_v1_tail_samples() -> u32` (`UINT32_MAX` = infinite) wired to `clap.tail` -> `clap-wrapper` VST3 `getTailSamples()` (`kInfiniteTail`) & AUv2 `kAudioUnitProperty_TailTime` (`DBL_MAX` / finite seconds). | `blood_dsp_plugin` + `shims/clap_entry` | `clap-validator`, `vst3 validator`, `auval -strict` |
| **4** | **VST3 MIDI Program Change**: asserts on `cc == 130` query in `getMidiControllerAssignment` | `clap-wrapper` & Phase 2 `vst3_adapter.c` handle `kCountCtrlNumber` (`0..129`) bounds explicitly and return `kResultFalse` gracefully for out-of-range controller numbers (never asserting!). | `shims/clap_wrapper` (P1) / `shims/vst3` (P2) | `vst3 validator`, `pluginval` level 10 |
| **5** | **VST3 Shutdown Leak Warnings**: unreleased processor/controller refs until module unload | Clean COM refcount lifecycle in `clap-wrapper` (`SingleComponentEffect`) and Phase 2 `vst3_adapter.c` + strict `blood_dsp_v1_destroy()` retiring both `std.hot` handles (`box_retire`) verified leak-free. | `blood_dsp_cabi` + `shims/clap_wrapper` | `pluginval --strictness-level 10`, `../vst-host` leak check, `--asan` |
| **6** | **CLAP Latency Threading**: calls `clap_host_latency::changed` from `deactivate()` / `on_main_thread()` / inactive flush | Explicit lifecycle state machine in `shims/clap_entry` forbids calling `host_latency->changed()` outside `state == BEING_ACTIVATED`; runtime latency changes trigger `host->request_restart()` and commit inside `activate()`. | `shims/clap_entry` | `clap-validator` (all latency & thread-check tests) |
| **7** | **CLAP State Deserialization**: reads past chunk boundary on small reads; accepts truncated/corrupt streams | `blood_dsp_v1_state_save/load` frames every payload with `"BDSP"` magic + schema version + exact byte length + CRC32 + EOF marker, strictly looping on partial `stream.read()`/`write()` returns (`>0`, `0=EOF`, `-1=err`) and rejecting corrupt/truncated inputs atomically. | `blood_dsp_cabi` + `blood_dsp_plugin` | `clap-validator` `state-buffered-streams` & corrupt-state fuzz tests |
| **8** | **Single-Frame Audio Blocks**: `DISTRHO_SAFE_ASSERT(bufferSize >= 2)` crashes on 1-frame blocks | Zero minimum block-size assumption anywhere in `blood_dsp_v1` or `blood_dsp_core`; `frames_count == 0`, `1`, `7`, `13`, `64`, `512`, `4096` are all first-class valid calls with scalar tail loop after SIMD4 chunks. | `blood_dsp_core` + `blood_dsp_cabi` | Prime/1-frame null test (`frames = 0, 1, 3, 13, 64, 513`) |
| **9** | **AUv2 Asymmetric I/O**: `auRender()` asserts `mNumberBuffers == max(in, out)`, breaking `4->2` sidechain with `kAudio_ParamError (-50)` | Independent per-bus input/output buffer arrays (`BloodAudioBusPtrsV1`) + proper multi-element AUv2 bus mapping (`ElementCount = 2` on input scope, `1` on output scope) in `clap-wrapper` / Phase 2 `auv2_adapter.c`. | `blood_dsp_v1` + `shims/clap_wrapper` / `shims/auv2` | `auval -v aufx ... -strict` on `4->2` sidechain fixture (`M3`) |
| **10** | **AUv2 Single Output Bus**: DPF AU only exposes 1 output bus, forcing `NineOhNine` from `0->12` down to stereo `0->2` | Multi-output bus arrays (`BloodBusDescV1[]` with `BLOOD_BUS_IS_AUX`) project directly to AUv2 multi-element output buses (`ElementCount = 6` stereo / `11` buses) in `clap-wrapper` & Phase 2 `auv2_adapter.c`. | `blood_dsp_v1` + `shims/clap_wrapper` / `shims/auv2` | `auval -v aumu ... -strict` on `0->12` multi-out fixture (`M4`) |
| **11** | **AUv2 Over-Broad Plist Permissions**: DPF injects broad network/file `resourceUsage` requiring `plutil -remove` | `Info.plist` template emits `<key>sandboxSafe</key><true/>` and **omits** `resourceUsage` completely (per Apple `AudioComponent.h`: sandbox-safe components must not include `resourceUsage`). | `shims/clap_wrapper` + `tools/cli` bundler | Automated `plutil` assertion in `blood-dsp validate` |
| **12** | **Fixed Stereo Bus on VST3/CLAP/LV2**: `EXTRA_IO` only worked on AUv2, blocking mono `[1,1]` negotiation | `BloodChannelPairConfigV1[]` drives `clap.configurable-audio-ports` + `clap.audio-ports-config` -> VST3 `setBusArrangements` + AUv2 `AUChannelInfo` + LV2 `lv2:connectionOptional` mono/stereo layouts across **all** formats. | `blood_dsp_v1` + all format adapters | `clap-validator`, `pluginval`, `auval`, `lv2lint` on `[1,1]` & `[2,2]` |
| **13** | **macOS Mixed-DPI / Pugl / GL Stencil / Swallowed First Click**: OpenGL/Pugl DPI & stencil bugs | Completely replaces OpenGL/Pugl with `blood_dsp_ui_cpu` (pure-Blood SIMD rasterizer over `pkg/ui` `FrameBuffers`, zero GL stencil!) hosted in `shims/platform_view/` (`NSView` with `isFlipped=YES`, `acceptsFirstMouse=YES`, `viewDidChangeBackingProperties`, `CAMetalLayer`, `CADisplayLink` — detailed in `03-gui-tooling-and-testing.md`). | `blood_dsp_ui_cpu` + `shims/platform_view/` | Headless deterministic PNG screenshot diff at `1x`/`2x` DPI |
| **14** | **macOS Obj-C Class Collisions & RtAudio Hang**: `DISTRHO_MACOS_NAMESPACE_TIME` collisions; `RtApiCore::stopStream` unlocked mutex deadlock | Runtime dynamic `objc_allocateClassPair` with UUID/plugin-slug suffix in `shims/platform_view/` (zero global class collisions); `--rt-prefix <slug>` eliminates Blood runtime symbol collisions; `shims/standalone/` replaces RtAudio with `miniaudio`. | `shims/platform_view/` + `blood_dsp_cabi` + `shims/standalone/` | Multi-plugin simultaneous load test in Logic/REAPER/`../vst-host` + standalone open/close stress test |
| **15** | **Build Ecosystem Friction**: CMake DPF OpenGL bug, MinGW-w64 forced on Windows, standalone rejects 0-audio MIDI plugins, custom `lv2_dpf_extensions.ttl`, `WANT_DIRECT_ACCESS` breaks OOP UIs | Single `blood-dsp` CLI orchestrating builds/bundles/validators; native Windows MSVC (`blood build --target windows-x64`, zero OpenGL/MinGW); standalone supports `0->0` MIDI-only plugins + built-in preview synth; LV2 uses 100% standard ontologies (auto-generated `.ttl` passing `sord_validate` + `lv2lint`); Audio↔UI uses lock-free `TelemetryBus`/`CommandChannel` + LV2 Atom ports (zero direct-pointer hacks). | `tools/cli` + `shims/lv2` + `shims/standalone` + `blood_dsp_ui` | Full CI matrix (macOS Universal2, Linux x64, Windows MSVC) + Bitwig OOP test |

---

## 10. Milestone Deliverables & Validation Gates (`M0`–`M6`)

| Milestone | ABI, Format, Web/WASM & Direct-MIDI Deliverables | Mandatory Automated Validation Gates |
| :--- | :--- | :--- |
| **`M0`** *(Foundation Spike)* | Define `blood_dsp_v1.h`, build `blood_dsp_cabi` (2-handle `std.hot` + `Ptr`/`MutPtr` aliasing dispatch + `--rt-prefix`), `blood_rt_guard.h` (external FTZ/DAZ), `shims/clap_entry/clap_entry_shim.c`, and minimal Gain plugin compiled to `.clap` (macOS Universal2 + Linux). | `clap-validator validate Gain.clap` passes 100% (including `state-buffered-streams` and 0/1-frame blocks); `blood test --asan --tsan` + `@budget(max_heap_allocs: 0)` pass; `nm -gU` verifies clean prefixed exports. |
| **`M1`** *(Core Model + All 4 Formats + WASM CI Guardrail)* | Wire `clapwrapper/{vst3,auv2}.h` extensions; integrate `shims/clap_wrapper/` (VST3 `3.8.1+` + AUv2 + `moduleinfo.json`); implement direct `shims/lv2/` + `blood-dsp bundle --format lv2` auto-`.ttl` generator; implement `shims/standalone/` (`miniaudio` + CoreMIDI/WinMIDI2/ALSA UMP + CLI offline runner); integrate `blood_dsp_midi` core parser/normalizer; **add `wasm32-unknown` compile + Node v22 golden parity CI guardrail**. | `clap-validator`, Steinberg `validator`, `pluginval --strictness-level 10`, `auval -v aufx ... -strict -stress 60 -real-time-safety`, `sord_validate`, `lv2lint -Ewarn`, `../vst-host`, and Node v22 WASM 0-import / 0-growth parity check all green on macOS + Linux + Windows MSVC CI. |
| **`M2`** *(`Reverberb` & `ThreeOhThree`)* | Validate stereo FX (`2->2` + finite/dynamic tail + `-ffp-contract=off` reproducibility) and mono synth (`0->2` + MIDI + BBT transport) across all 4 formats + `shims/platform_view/` GUI embedding (`clap.gui`, VST3 `IPlugView`, AUv2 `AUCocoaUIBase`, LV2 `ui:*UI`). | All M1 validators + multi-plugin simultaneous load test (`Reverberb` + `ThreeOhThree` in one host verifying zero Obj-C or `--rt-prefix` collisions). |
| **`M3`** *(`PathogenFx`, `PathogenArp` & `--format wasm`)* | Validate `4->2` sidechain + fixed-rate resampling latency (`request_restart` -> `activate` -> `host_latency->changed`) and `0->0` MIDI-only note-effect (`aumi`, CLAP all 4 dialects + MIDI 1.0/UMP output, `blood_dsp_midi.sysex` codecs & host SysEx plumbing, LV2 MIDI Atom, Ableton-safe VST3 option, standalone preview synth); **ship `--format wasm` (Standalone `AudioWorklet` ESM + dual SAB/`MessagePort` bridge + split `ui.wasm` canvas) + `blood-dsp preview --web`**. | `auval -strict` on `4->2` (`aufx`) and `0->0` (`aumi`); `clap-validator` latency & note-port suites; GarageBand unconnected-sidechain check; Playwright Chromium/WebKit `AudioWorklet` + Safari `MessagePort`/QWERTY smoke tests. |
| **`M4`** *(`NineOhNine`, `Spectral Afterimage` & `shims/midi_hw/`)* | Validate `0->12` multi-out drum machine across CLAP, VST3, LV2, **and AUv2** (closing DPF bug #10!) + `SmfWriter` `.mid` drag-out; validate `[1,1]`/`[2,2]` negotiation + N=2048..8192 latency + infinite tail + SPSC UI commands + 160-band out-of-process-safe telemetry; **land full MPE + MIDI 2.0 UMP normalizer integration & `shims/midi_hw/` direct OS MIDI transport foundation** (CoreMIDI UMP / Win MIDI Services + WinMM / ALSA-PipeWire UMP / 6-byte chunk alignment). | `auval -strict` on `0->12` (`aumu`) and `[1,1]`/`[2,2]` (`aufx`); `lv2lint -Ewarn` on multi-out `pg:OutputGroup` + `rsz:minimumSize` + Atom telemetry; Bitwig OOP UI check; `MidiHardware.FakeSynth` pacing & echo-suppression tests. |
| **`M5`** *(`Awakth`, `examples/virus_editor/`, `--format wam2` & `--format wclap`)* | Validate 189-param polyphonic synth (`Awakth`: CLAP per-`note_id` poly-mod + `NOTE_END` + `voice-info` + MPE + MIDI 2.0 UMP, VST3 `INoteExpressionController`, AUv2 `clap.plugin-auv2-param-ordering/0`, `preset-discovery-factory/2`); **ship flagship hardware editor `examples/virus_editor/`** (`BLOOD_HW_INSTRUMENT_0_2` `aumu` + `BLOOD_HW_AUDIO_BRIDGE_2_2` `aumf`, `blood_dsp_hw` + `pkg/bsqlite` WAL librarian + tiered parameter exposure `<5 ms` open); **ship `--format wam2` (WAM 2.0 `BloodWamProcessor` + `descriptor.json`) and `--format wclap` (WCLAP32 via `BLOOD_WASM_LD`)**. | `clap-validator fuzz -j4 -d10m`; `pluginval` level 10; `../vst-host` MPE/automation regression; `auval` warm open `<15 ms` on `virus_editor`; `MidiHardware.FakeVirus` CI + real hardware / `Osirus` smoke test; WAM2 (`sequencer.party`/`wam-studio`) & WCLAP32 (`browser-test-host`/`wclap-bridge`) validation. |
| **`M6`** *(AUv3, `clap.webview/3` & Phase 2 Direct Adapters)* | Ship `clap-wrapper` AUv3 (`.app` + `.appex`, macOS + iOS `arm64` staticlib + `CLAP_WINDOW_API_UIKIT`); add `clap.webview/3` WCLAP GUI bundle; implement optional Phase 2 zero-C++ direct `shims/vst3/` (`vst3_c_api.h` + **VST3 `3.8.1+` `IMidiMapping2`/`IMidiLearn2`** + Wayland preview) and direct `shims/auv2/` (`AudioComponentPlugInInterface` + **`kMusicDeviceMIDIEventListSelect` UMP** + `OfflineRender`). | `auval -oop -strict` on AUv3; iOS Simulator/device AUv3 GarageBand/AUM load; Phase 2 direct VST3/AUv2 pass identical M1–M5 validator suites + native MIDI 2.0 UMP tests at `< 300 KB` universal2 footprint. |
