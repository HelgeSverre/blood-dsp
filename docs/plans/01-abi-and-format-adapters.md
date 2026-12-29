# Plan 01: `blood_dsp_v1` C-ABI, Format Adapters & Packaging Architecture

> **Status**: Wave 6 Architecture Specification — **`blood_dsp_v1` C-ABI is PROVISIONAL through `M0`** (locks only after the M0 gain experiment passes full-path 0-alloc/0-free RT verification, trap-unstrand-destroy-recreate cycles, `wasm32` layout parity, and VST3 3-point automation preservation; incorporates all pre-M0 architecture-audit findings empirically verified against local Blood `0.0.26`). Aligned with `docs/plans/00-blood-dsp-master-plan.md`, `02-dsp-stdlib-and-rt-safety.md`, `03-gui-tooling-and-testing.md`, and research reports `01`–`08`.
> **Toolchain Target**: Anomaly Blood `0.0.26` (`#26b18274`, store vintage `#33f2e756` — verified native & `wasm32-unknown` ground truth in `02-blood-language-capabilities.md` and `06-web-audio-and-wasm.md`; upstream `pkg/audio` is now strictly `caps: []` on both native and `wasm32-unknown`!).
> **Target Formats**: **CLAP `1.2.11`**, **VST3 `3.8.1+`** (MIT), **AUv2** (macOS `26.2` SDK / Apache-2.0 `AudioUnitSDK`), **AUv3** (macOS + iOS `.appex`), **LV2 `1.18.10`** (ISC), **Standalone**, **Web/WASM (`AudioWorklet` ESM, WAM 2.0, WCLAP32)**, and **Opt-In Pro Tools AAX** (bring-your-own-SDK via `clap-wrapper`) — plus **`shims/midi_hw/`** Direct OS MIDI Port Transport for Aura-class hardware synth editors.

---

## 1. System Boundary & Adapter Layering

Every Blood DSP plugin is authored **once** in pure, capability-free Blood (`caps: []`, `needs {}` on DSP) against `blood_dsp_plugin`, `blood_dsp_core` (directly depending on upstream `pkg/audio` with `caps: []` in Blood `0.0.26`), `blood_dsp_params`, `blood_dsp_midi`, `blood_dsp_synth`, `blood_dsp_ui` (`caps: []`), and optionally `blood_dsp_hw` (`caps: []`, `service MidiHardware`, strictly off the RT audio thread; desktop SQLite/filesystem patch librarian isolated in `blood_dsp_hw_librarian` with `caps: [.Clock, .Env, .Fs, .Stdio]`). All format-specific ABI plumbing, C/Obj-C/JS shims, external native FTZ/DAZ guards, in-place pointer dispatch, and OS MIDI port handles live strictly below the `blood_dsp_cabi` / `blood_dsp_web` boundary.

```mermaid
flowchart TD
    User["User Plugin Crate (caps: [])\nblood_dsp_plugin + blood_dsp_core (pkg/audio, caps: [])\n+ blood_dsp_params + blood_dsp_midi + blood_dsp_synth\n+ blood_dsp_ui (+ blood_dsp_hw)"]
    CABI["blood_dsp_cabi + target/entry (FFI quarantine)\nblood_dsp_v1 C-ABI (provisional M0) + try_with_box_mut\n(--rt-prefix plugin_slug)"]
    WebABI["packages/blood_dsp_web (wasm32-unknown, 0 imports)\nExports blood_dsp_wasm_v1 + split ui.wasm"]

    User --> CABI
    User --> WebABI

    subgraph Phase1["Phase 1: Native Desktop & Mobile Formats (M0–M6)"]
        ClapShim["shims/clap_entry/\nC clap_entry + FTZ/DAZ + fault-latch\n(+ optional shims/mts_esp/)"]
        ClapOut["Native .clap (CLAP 1.2.11, all 4 note dialects)\n+ clapwrapper/{vst3,auv2}.h exts"]
        ClapWrap["shims/clap_wrapper/\nfree-audio/clap-wrapper v0.14.0 (MIT)"]
        Vst3P1[".vst3 Bundle\n(MIT VST3 SDK 3.8.1+ + moduleinfo.json)"]
        Au2P1[".component Bundle (AUv2)\n(Apache-2.0 AudioUnitSDK)"]
        Au3P1[".app + .appex (AUv3, M6)\n(macOS + iOS staticlib)"]
        AaxOpt[".aaxplugin (Opt-in BYO-SDK, M6)\n(BLOOD_AAX_SDK_DIR + PageTable XML)"]
        Lv2Shim["shims/lv2/ + Direct LV2 Adapter\n(Pure C LV2 1.18.10 + FTZ/DAZ guard)"]
        Lv2Out[".lv2 Bundle\n+ blood-dsp auto-generated manifest.ttl / plugin.ttl"]
        StShim["shims/standalone/\nminiaudio + os_workgroup + UMP MIDI + preview/CLI"]
        HwShim["shims/midi_hw/ (Off RT Thread!)\nCoreMIDI UMP / Win MIDI Services / ALSA-PW / WebMIDI\n(+ desktop blood_dsp_hw_librarian)"]
    end

    subgraph WebTargets["Web / WebAssembly Targets (shims/web/, M1/M3/M5/M6)"]
        WasmEsm["--formats wasm (Standalone AudioWorklet ESM)\nDual SAB + MessagePort + Shadow DOM ui.wasm"]
        Wam2["--formats wam2 (WAM 2.0)\nZero-GC BloodWamProcessor + descriptor.json"]
        Wclap["--formats wclap (WCLAP32 via BLOOD_WASM_LD)\n0-import .wclap.wasm + optional clap.webview/3"]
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
    ClapWrap -. "opt-in BYO-SDK" .-> AaxOpt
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

### Non-Negotiable Design Invariants (From Blood `0.0.26` Verification)

1. **Zero Format Leaks & Generated FFI Entry Package (`target/entry/package.blood`)**: User plugin crates never import CLAP, VST3, AU, LV2, CoreMIDI, or Web Audio headers, hold `caps: []` with **zero `ffi` block**, and **never declare `@export(...)`** (declaring `@export` in an FFI-free package passes `blood check` but fails `blood build --emit cdylib`!). Instead, `blood-dsp bundle` generates a tiny FFI entry package (`target/entry/package.blood` declaring `ffi: Ffi { symbols: ["blood_dsp_v1_*"] }` + depending on the pure user plugin crate and `blood_dsp_cabi`) that wires concrete plugin types to `blood_dsp_v1_*`. In Blood `0.0.26`, upstream `pkg/audio` dropped `caps: [.Fs]` -> **`caps: []`**, so `blood_dsp_core` depends directly on `pkg/audio` across native and `wasm32-unknown`; `blood_dsp_hw` and `blood_dsp_ui` stay `caps: []`, while desktop SQLite/filesystem patch indexing is isolated to `packages/blood_dsp_hw_librarian` (`caps: [.Clock, .Env, .Fs, .Stdio]`).
2. **CLAP-Superset Internal Model (`blood_dsp_v1`, Provisional through M0)**: `blood_dsp_v1` models plain `f64` parameters with explicit scaling curves, 31-bit immutable IDs (`< 0x8000_0000`) plus LV2 ASCII symbols, arbitrary bus topologies (`0->2`, `0->12`, `4->2`, `1->1`, `2->2`, `0->0`, plus hybrid hardware `aumu`/`aumf`), `f32`-primary + optional `f64` negotiated audio buffers, sample-accurate events across **MIDI 1.0, MPE v1.0, MIDI 2.0 UMP, CLAP Note Expressions, mid-block transport, AU ramps, and 32-bit-length SysEx**, non-destructive polyphonic modulation, versioned binary state (bit-compatible between native DAWs and WASM!), and out-of-process-safe telemetry.
3. **Dual Denormal Protection — External Native FTZ/DAZ + Mandatory Algorithmic `DENORM_BIAS`**: On native CPUs, LLVM sinks pure `fmul` instructions past inline C `fpcr`/`mxcsr` calls inside Blood functions (`02-blood-language-capabilities.md` §5.4), so **every** native format shim brackets Blood `process()` externally with `blood_ftz_enter()` / `blood_ftz_leave()` (`MXCSR |= 0x8040` on x86_64; `FPCR |= (1ULL << 24)` on ARM64). On **WebAssembly**, there is **no hardware FTZ/DAZ register at all** (`06-web-audio-and-wasm.md` §1.4), so algorithmic `DENORM_BIAS` / feedback flushing inside `blood_dsp_core` is simultaneously mandatory.
4. **Target-Width Raw Pointers & Full Pairwise Alias Detection (Native & WASM)**: Because Blood `@export` slice pairs `(in: [f32], mut out: [f32])` trap (`assertion_failed` natively; `WebAssembly.RuntimeError: unreachable` on `wasm32`) when pointers overlap, both `blood_dsp_v1` and `blood_dsp_wasm_v1` pass target-width `@repr(C)` pointer wrappers (`BloodInF32ChanV1` / `BloodOutF32ChanV1` — **never `u64` for C pointers**, which diverges on `wasm32`!). Furthermore, because LV2 hosts legally connect **cross-channel** aliases (`out[0] == in[1]`, `out[1] == in[0]`, or sidechain sharing an output), the adapter checks **every live input/output channel pair** across all buses and stages endangered inputs into pre-allocated scratch buffers (or advertises `lv2:inPlaceBroken`).
5. **Two-Handle `std.hot` Instance Split with Scoped `std.hot.try_with_box_mut` & Zero-`_free` RT Discipline**: Store `Shared` (atomic params, telemetry rings, read-only metadata) and compact **`linear struct AudioState`** directly in **separate** `std.hot` handles (do **NOT** wrap `linear` states in `Box.new`, which requires `Discard`!). Real-time `process()` uses **scoped `std.hot.try_with_box_mut`** (verified on `Blood 0.0.26`: `0` allocs, `0` `_free`, `101.6 ns/call`, LLVM constant-folds `hot_box_tag<T>()`, and links a 40-byte stack `HotLeaseUnwindNode` so a caught `@export` trap transitions `BUSY -> TAKEN` instead of stranding `BUSY` forever!). **Never** call `std.hot.box_retire` on the audio thread (calls `_free`!); swap displaced `linear` assets into pre-allocated reusable return slots via `try_box_ticket` → `box_open` → `box_restore` and seal `reclaim_*` behind module-private `blood_dsp_core.rt_sync.ReaperCap`. (If manual `try_box_lease` is ever used off the trap-unwound path, destructure `.Claimed(pair) => { let (lease, val) = move pair; ... }` — **never** nested `.Claimed((lease, val))`, which allocates `2×/call` in `0.0.26`; `try_box_ticket` yields `.Claimed(ticket)` first, then `let (lease, val) = std.hot.box_open(move ticket)` and `std.hot.box_restore(move lease, move val)`!)
6. **Per-Plugin `--rt-prefix <slug>` & Non-Zero Success Status**: Every native plugin compiles with a unique `--rt-prefix` (e.g., `--rt-prefix blood_awakth`) so multiple Blood DSP plugins loaded simultaneously into one DAW process never collide on Blood's 5 exported runtime hooks. Because a caught Blood `@export` trap ALWAYS returns `0`, **`0` MUST NEVER indicate success** on any fallible `blood_dsp_v1_*` export (`BLOOD_OK = 1`, `BLOOD_TRAP_OR_FAULT = 0`, `< 0` explicit error); every C shim checks `<prefix>_last_trap_code() != 0` immediately on the calling thread!
7. **Direct OS MIDI Quarantine (`service MidiHardware` Strictly Off RT Thread)**: Because real DAWs strip or filter host-routed SysEx (Ableton Live strips SysEx on tracks, Logic ignores `MIDIOutputCallback` on `aumu`, Cubase filters SysEx by default, LV2's `rsz:minimumSize` is a lower bound on the entire sequence+headers port buffer), hardware synth editors route bulk dumps and paced edits via `shims/midi_hw/` on a dedicated worker thread — never from `AudioProcessor` (`needs {}` statically rejects `MidiHardware`).

---

## 2. Canonical Internal C-ABI Specification (`blood_dsp_v1`, Provisional through M0)

`blood_dsp_v1` is a pure C11 ABI (`shims/include/blood_dsp_v1.h`, **provisional until M0 exit gates pass**) mirrored 1:1 by `@repr(C) @derive(Copy, abi.C)` types in `blood_dsp_cabi`. Every struct `sizeof`, `alignof`, and field `offsetof` is verified at build time by `_Static_assert` checks against `blood build --emit-header` on **both** 64-bit native targets AND 32-bit `wasm32-unknown`.

### 2.1 Versioning, Status Codes, Flags & Static Descriptor Types (C11 Contract)

```c
// shims/include/blood_dsp_v1.h (C11, ABI v1.0 — PROVISIONAL THROUGH M0)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BLOOD_DSP_ABI_VERSION 0x00010000u

// Non-zero success contract: a caught Blood @export trap ALWAYS returns 0!
// Callers MUST check <prefix>_last_trap_code() != 0 immediately on the calling thread!
typedef enum BloodStatusV1 {
    BLOOD_ERR_OVERFLOW    = -4, // Event queue or SysEx arena capacity exceeded
    BLOOD_ERR_CORRUPT     = -3, // Corrupt/truncated state or unrecognized format
    BLOOD_ERR_INVALID_ARG = -2, // Invalid handle, parameter ID, or bus layout
    BLOOD_ERR_FAILED      = -1, // Explicit non-trap failure
    BLOOD_TRAP_OR_FAULT   =  0, // Caught Blood @export trap (never used for success!)
    BLOOD_OK              =  1, // Explicit non-zero success
    BLOOD_OK_DECLINED     =  2, // Non-fatal decline (e.g. hard-RT HW editor declined offline mode)
} BloodStatusV1;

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
    BLOOD_BUS_SUPPORTS_64BIT    = 1u << 2, // Opt-in ONLY when typed in_f64/out_f64 path is implemented & tested!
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

typedef struct BloodRemoteControlPageV1 {
    uint32_t    page_id;        // Stable page ID
    const char *section_name;   // e.g. "Filter", "Oscillators"
    const char *page_name;      // e.g. "Main", "Macros"
    uint32_t    param_ids[8];   // 8 knob/encoder slots (UINT32_MAX = empty slot)
} BloodRemoteControlPageV1;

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
    const BloodRemoteControlPageV1   *remote_pages;         // 8-knob controller pages -> clap.remote-controls/2 & AAX PageTable
    uint32_t                          remote_page_count;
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
    uint32_t target_id;     // param_id, expression_id, or index into BloodProcessV1.event_transports[] for BLOOD_EVT_TRANSPORT!
    int32_t  note_id;       // >= 0 or -1 wildcard (CLAP PCKN)
    int16_t  port_index;    // >= 0 or -1 wildcard
    int16_t  channel;       // 0..15 or -1 wildcard
    int16_t  key;           // 0..127 or -1 wildcard
    uint16_t ump_word_count;// UMP word count (1..4) for BLOOD_EVT_MIDI2_UMP
    uint32_t sysex_size;    // 32-bit byte count matching CLAP clap_event_midi_sysex_t::size!
    uint32_t ramp_frames;   // Ramp duration in samples (for BLOOD_EVT_PARAM_RAMP -> AudioEventKind.ParamRamp)
    double   value;         // Plain param/mod/expr/velocity or ramp start
    double   value2;        // Ramp end value (for BLOOD_EVT_PARAM_RAMP)
    uint8_t  midi_bytes[4]; // Raw MIDI1 bytes (data[0..2])
    uint32_t ump_words[4];  // MIDI 2.0 UMP words
    const uint8_t *sysex_ptr; // Input: borrowed for process() call; Output: points into pre-allocated BloodProcessV1.out_sysex_arena (valid until shim finishes host try_push()!)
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

// Target-width channel pointer wrappers: binary-identical to C `const float *` / `float *`
// on BOTH 64-bit native (8 B) AND 32-bit wasm32 (4 B) — verified via Blood 0.0.26 --emit-header!
typedef struct BloodInF32ChanV1  { const float  *ptr; } BloodInF32ChanV1;
typedef struct BloodOutF32ChanV1 { float        *ptr; } BloodOutF32ChanV1;
typedef struct BloodInF64ChanV1  { const double *ptr; } BloodInF64ChanV1;
typedef struct BloodOutF64ChanV1 { double       *ptr; } BloodOutF64ChanV1;

typedef struct BloodAudioBusPtrsV1 {
    const BloodInF32ChanV1  *in_f32;   // NULL for output bus or f64 mode; channels MAY alias ANY output channel!
    const BloodOutF32ChanV1 *out_f32;  // NULL for input bus or f64 mode
    const BloodInF64ChanV1  *in_f64;   // NULL unless sample_bits == 64 (opt-in f64 negotiated!)
    const BloodOutF64ChanV1 *out_f64;  // NULL unless sample_bits == 64
    uint32_t                 channel_count;
    uint8_t                  sample_bits;   // 32 (primary) or 64 (only when BLOOD_BUS_SUPPORTS_64BIT negotiated)
    uint8_t                  _pad0;
    uint16_t                 _pad1;
    uint64_t                 constant_mask; // Bit i = channel i is constant/silent
} BloodAudioBusPtrsV1;
// Verified layouts: 64-bit native sizeof == 48 (align 8); wasm32 sizeof == 32 (align 8).

enum {
    BLOOD_PROCESS_OFFLINE       = 1u << 0, // Faster-than-RT bounce / offline render (high-quality oversampling)
};

enum {
    BLOOD_PARAM_RESCAN_VALUES   = 1u << 0, // Parameter values changed programmatically
    BLOOD_PARAM_RESCAN_TEXT     = 1u << 1, // Formatted value text changed
    BLOOD_PARAM_RESCAN_INFO     = 1u << 2, // Dynamic titles/names changed (e.g. "Part 3: Cutoff" macro rebinding)
    BLOOD_PARAM_RESCAN_ALL      = 1u << 3, // Full parameter metadata rescan (requires [!active] in CLAP)
};

typedef struct BloodProcessV1 {
    int64_t                    steady_time;           // -1 if unavailable
    uint32_t                   frames_count;          // MUST tolerate 0, 1, or any value <= max_frames!
    uint32_t                   process_flags;         // Bitmask: BLOOD_PROCESS_OFFLINE (0 = realtime, 1 = offline)
    const BloodTransportV1    *transport;             // Initial block transport (NULL if free-running)
    const BloodTransportV1    *event_transports;      // Pre-allocated payload array for mid-block BLOOD_EVT_TRANSPORT events (indexed by target_id)
    uint32_t                   event_transport_count;
    uint32_t                   audio_input_count;
    uint32_t                   audio_output_count;
    uint32_t                   _pad0;
    const BloodAudioBusPtrsV1 *audio_inputs;
    BloodAudioBusPtrsV1       *audio_outputs;
    const BloodEventV1        *in_events;             // Sample-sorted batch prepared by format shim
    uint32_t                   in_event_count;
    uint32_t                   out_event_cap;
    BloodEventV1              *out_events;            // Pre-allocated shim buffer; Blood writes & sets out_event_count
    uint32_t                  *out_event_count;
    uint8_t                   *out_sysex_arena;       // Instance-owned RT scratch for outgoing SysEx (valid until shim finishes host try_push()!)
    uint32_t                   out_sysex_cap;
    uint32_t                  *out_sysex_used;
    uint32_t                  *out_dropped_events;    // Non-zero flags overflow/oversize into RtDiagRing (never silently ignored!)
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
    void (*rescan_params)(void *ctx, uint32_t flags);               // BLOOD_PARAM_RESCAN_* -> clap.params::rescan / VST3 restartComponent
    void (*schedule_worker)(void *ctx, const uint8_t *data, uint32_t size);
    bool (*request_gui_resize)(void *ctx, uint32_t w, uint32_t h);
    bool (*popup_context_menu)(void *ctx, uint32_t param_id, int32_t x, int32_t y); // clap.context-menu/1 / VST3 IComponentHandler3
    bool (*request_thread_pool_exec)(void *ctx, uint32_t num_tasks);                // clap.thread-pool fork-join (false => run sequentially)
} BloodHostCallbacksV1;
```

### 2.3 Exact Exported Blood Functions (`blood_dsp_v1_*`, Provisional through M0)

Every compiled Blood plugin exposes these exact `@export` C functions via the generated FFI entry package (`target/entry/package.blood`), plus its unique `--rt-prefix <slug>_*` runtime hooks. **Non-Zero Success Rule:** Every fallible `-> i32` function returns **`BLOOD_OK (1)`** on success, **`0`** ONLY on a caught `@export` trap, and **`< 0`** (`BloodStatusV1`) on explicit non-trap errors. Callers MUST check `<prefix>_last_trap_code() != 0` immediately on the calling thread before interpreting any return value!

| Exported Symbol | Thread Class | Contract |
| :--- | :--- | :--- |
| `blood_dsp_v1_module_init(plugin_path: CStr) -> i32` / `module_deinit()` | Main (mutex-guarded) | Initializes module state; returns `BLOOD_OK (1)` on success (`<= 0` on error/trap). Shim increments `g_init_count` ONLY after verified `rc == BLOOD_OK && last_trap_code() == 0`! |
| `blood_dsp_v1_plugin_count() -> u32` | Discovery (`[thread-safe]`) | Number of plugins in binary (usually `1`; supports multi-plugin bundles like `PathogenFx` + `PathogenArp`). |
| `blood_dsp_v1_describe(index: u32) -> Ptr<BloodPluginDescV1>` | Discovery (`[thread-safe]`) | Returns pointer to immutable static/`.rodata` descriptor. Used by CLAP/VST3/AU/LV2 discovery **and** by `blood-dsp bundle` to auto-generate LV2 `.ttl`, VST3 `moduleinfo.json`, and AU `Info.plist`! |
| `blood_dsp_v1_create(index: u32, host: Ptr<BloodHostCallbacksV1>, out_handles: MutPtr<BloodInstanceHandlesV1>) -> i32` | Main / Instantiation | Allocates `{ shared_handle: u64, audio_handle: u64 }` in `std.hot` storing compact `linear struct AudioState` directly (no `Box.new(linear)`!). Publishes handles to `*out_handles` and returns **`BLOOD_OK (1)`** ONLY on verified success. |
| `blood_dsp_v1_destroy(handles: BloodInstanceHandlesV1) -> i32` | Main (`[!active]`) | Retires/drops both `std.hot` handles (`try_box_drop` / `try_box_into_inner`) on the main thread, freeing slot cells cleanly — including after a trap when `unstrand_after_trap` transitioned `TAKEN -> IDLE`! Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_activate(handles: BloodInstanceHandlesV1, sample_rate: f64, min_frames: u32, max_frames: u32, layout: Ptr<BloodChannelPairConfigV1>) -> i32` | Main (`[!active]`) | Allocates/resizes all delay lines, FFT plans, oversamplers, pre-allocated aliasing scratch buffers, and voice buffers for `sample_rate` and active render mode; preserves live parameters, patterns, loaded `linear` assets, and open `MidiHardware` leases; computes exact `latency_samples`. Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_deactivate(handles: BloodInstanceHandlesV1)` | Main (`[active]`) | Stops audio activity and releases SR-dependent scratch plans without wiping parameter/preset state, sequencer patterns, loaded `linear` assets, or open `MidiHardware` ports. |
| `blood_dsp_v1_set_render_mode(handles: BloodInstanceHandlesV1, mode: u32) -> i32` | Main (`[!active]` or triggers restart) | Switches between realtime (`0`) and offline (`1`) quality profiles (`is_offline()`). Returns **`BLOOD_OK (1)`** on success or **`BLOOD_OK_DECLINED (2)`** if `has_hard_rt_req == 1` and offline mode is declined. If oversampling/latency changes (e.g., RT `2×` -> Offline `8×`), updates pending latency and triggers `request_restart()` so the new latency commits inside `activate()`. |
| `blood_dsp_v1_reset(audio_handle: u64) -> i32` | Audio (`[active]`) | Zero-alloc / zero-`_free` DSP history clear (filters, delays, voices) while preserving parameter values. Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_process(audio_handle: u64, proc: MutPtr<BloodProcessV1>) -> i32` | Audio (`[active]`) | **RT-pure** (`needs {}`, `0` heap allocs & `0` `_free`, scoped `std.hot.try_with_box_mut`). Returns `0=trap/error, 1=continue, 2=continue_if_not_quiet, 3=tail, 4=sleep` (`<0` explicit error). Handles `frames_count == 0` (parameter flush + latency update), `1`, and `BLOOD_PROCESS_OFFLINE`; checks pairwise cross-channel aliasing across all live buses! |
| `blood_dsp_v1_unstrand_after_trap(audio_handle: u64) -> i32` | Audio (`[same trapping thread!]`) | **Verified `0` heap allocs & `0` `_free` on Blood `0.0.26`!** Invoked by the C shim immediately on the trapping audio thread when `<prefix>_last_trap_code() != 0`; calls `std.hot.try_box_put(audio_handle, AudioState.empty_sentinel())` to transition the unwound `std.hot` slot `TAKEN -> IDLE` so main-thread `destroy()` succeeds without stranding a slot! Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_thread_pool_exec(audio_handle: u64, task_index: u32)` | Host Thread-Pool Worker (`[audio-thread]`) | Cooperative fork-join task callback invoked by host `clap.thread-pool` workers while `blood_dsp_v1_process()` waits inside `request_thread_pool_exec(num_tasks)`. Must touch only disjoint per-`task_index` voice/band slices (`needs {}`, zero-alloc, zero-`_free`). |
| `blood_dsp_v1_tuning_update(shared_handle: u64, key_freqs_hz: Ptr<f64>, count: u32) -> i32` | Main (`[thread-safe]`) | Publishes a retuning table snapshot (from `clap.tuning/2`, `shims/mts_esp/`, or Scala `.scl`/`.kbm`) into `blood_dsp_synth.tuning` via zero-`_free` `LinearAssetPipe` reusable return slots. Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_flush(handles: BloodInstanceHandlesV1, is_active: u8, in_ev: Option<Ptr<BloodEventV1>>, in_n: u32, out_ev: Option<MutPtr<BloodEventV1>>, out_cap: u32, out_n: MutPtr<u32>)` | Active ? Audio : Main | Applies parameter changes & drains UI-initiated edits/gestures when transport is stopped. |
| `blood_dsp_v1_param_get(shared_handle: u64, param_id: u32, out_val: MutPtr<f64>) -> i32` | Main (`[thread-safe]`) | Lock-free atomic read from `Shared` handle (never touches `Audio` handle!). Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_param_format(shared_handle: u64, param_id: u32, value: f64, buf: MutPtr<u8>, cap: u32) -> i32` | Main | Formats plain `f64` to UTF-8 string (`"2.40 kHz"`, `"-6.0 dB"`, enum name). Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_param_parse(shared_handle: u64, param_id: u32, text: CStr, out_val: MutPtr<f64>) -> i32` | Main | Locale-independent parsing (`.` or `,`, unit suffixes `k`/`ms`/`dB`/`%`). Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_latency_samples(shared_handle: u64) -> u32` | Main (`[being-activated \| active]`) | Atomic read of active DSP latency in samples. |
| `blood_dsp_v1_tail_samples(shared_handle: u64) -> u32` | Main / Audio (`[thread-safe]`) | Atomic read of dynamic tail in samples (`0xFFFF_FFFF` = infinite). |
| `blood_dsp_v1_state_save(shared_handle: u64, stream: Ptr<BloodStreamV1>, context: u32) -> i32` | Main | Captures a **coherent single-generation parameter/preset snapshot** (never tearing half of two presets!) + versioned `"BDSP"` header + schema version + CRC32 + EOF sentinel, looping on partial `stream.write`. Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_state_load(handles: BloodInstanceHandlesV1, stream: Ptr<BloodStreamV1>, context: u32) -> i32` | Main | Loops on partial `stream.read` until exact length/sentinel. If the product opts into **compatible legacy DPF replacement**, sniffs the pre-`"BDSP"` header and dispatches to its frozen legacy DPF state decoder before rejecting non-`"BDSP"` magic; strictly rejects corrupt/truncated streams (`BLOOD_ERR_CORRUPT`) without mutating live state! Stages validated state as one atomic generation before returning `BLOOD_OK (1)`. |
| `blood_dsp_v1_work(shared_handle: u64, data: Ptr<u8>, size: u32, out_resp: MutPtr<u8>, resp_cap: u32, out_resp_len: MutPtr<u32>) -> i32` | Worker (non-RT or LV2 sync offline) | Offloads non-RT tasks (IR load, wavetable build, `ReaperCap`-gated `linear` asset reclamation); `blood_dsp_v1_work_response` delivers result on Audio thread. Returns `BLOOD_OK (1)`. |
| `blood_dsp_v1_on_main_thread(handles: BloodInstanceHandlesV1)` | Main | Processes pending async reclaims (`ReaperCap`-gated `linear` asset return slots) and host notifications. |
| `blood_dsp_v1_ui_*` (`create`, `destroy`, `push_event`, `render_frame`, `get_size`, `adjust_size`, `set_size`) | Main | Drives decoupled `blood_dsp_ui` / `blood_dsp_ui_cpu` editor connected to `shims/platform_view/` (specified in `03-gui-tooling-and-testing.md`). |

#### Mandatory Lifecycle, Event-Overflow & Legacy-Migration Sub-Contracts

- **Offline Render Quality Switching (`BLOOD_PROCESS_OFFLINE` + `blood_dsp_v1_set_render_mode`)**:
  - **CLAP**: `clap.render::set(CLAP_RENDER_REALTIME | CLAP_RENDER_OFFLINE)` calls `blood_dsp_v1_set_render_mode(0 | 1)` and sets `BLOOD_PROCESS_OFFLINE` on `BloodProcessV1.process_flags`. Plugins with `has_hard_rt_req == 1` (hardware editors) return `true` from `clap.render::has_hard_realtime_requirement()`.
  - **VST3**: `IAudioProcessor::setupProcessing(ProcessSetup)` forwards `setup.processMode == kOffline` -> `blood_dsp_v1_set_render_mode(1)` and sets `BLOOD_PROCESS_OFFLINE` in `process()`.
  - **AUv2 / AUv3**: `kAudioUnitProperty_OfflineRender` (`37`) forwards directly to `blood_dsp_v1_set_render_mode()` in AUv3 and Phase 2 direct `shims/auv2/` (tracked gap in `clap-wrapper` v0.14.0).
  - **LV2**: Optional `lv2:freeWheeling` input control port (`>= 0.5f`) sets `BLOOD_PROCESS_OFFLINE` per block and runs `work()` synchronously before returning from `run()`.
  - **Latency-Change Restart Rule**: If switching from realtime (e.g., `2×` oversampling) to offline bounce (`8×` oversampling) changes filter latency, `set_render_mode()` records the pending mode/latency and triggers `request_restart()` (CLAP) / `restartComponent(kLatencyChanged)` (VST3) / `PropertyChanged(kAudioUnitProperty_Latency)` (AUv2) so the new latency commits cleanly inside `activate()` (`BEING_ACTIVATED`) and host PDC stays sample-accurate.
- **Mid-Session Sample-Rate Migration (`deactivate()` -> `activate(new_sr, ...)`)**:
  - Calling `deactivate()` followed by `activate(new_sr, min_f, max_f, layout)` **MUST preserve** all live parameter values, sequencer/arpeggiator patterns, loaded `linear` assets (wavetables, IRs — rebuilt/re-resampled for `new_sr` during `activate()`), and open `MidiHardware` port leases with zero resource leaks.
  - **Out-of-Range Sample-Rate Safety**: If a host activates at an unsupported sample rate (e.g., outside `32..192 kHz` for `Spectral Afterimage`), `activate()` does **not** fail catastrophically or crash host playback; it enters a safe degraded **dry-passthrough** mode (`latency_samples() == 0`) and flags a warning bit in telemetry for the UI banner.
  - **LV2 Sample-Rate Semantics**: Because LV2 binds `sample_rate` immutably at `instantiate()`, hosts perform SR changes via `state::save()` -> `deactivate()` -> `cleanup()` -> `instantiate(new_sr)` -> `state::restore()` -> `activate()`. Our versioned `"BDSP"` state codec guarantees lossless preservation across LV2 teardown/re-instantiation.
- **Bounded Event Batching, Output `try_push` Refusal & SysEx Arena Overflow**:
  - **Input (>2,048 events/block):** Rather than silently dropping event #2,049 (which could drop a `NoteOff` and cause stuck notes!), the shim consumes ordered input events in **ordered batches** (draining equal-time bursts or splitting the audio block on batch boundaries) so zero `NoteOff`, `NoteChoke`, `NoteEnd`, or `ParamGestureEnd` events are ever discarded.
  - **Output & `try_push() == false`:** `out_events` reserves a dedicated tail slice for termination events (`BLOOD_EVT_NOTE_END`, `BLOOD_EVT_NOTE_OFF`, `BLOOD_EVT_PARAM_GESTURE_END`). If a host's `out_events->try_push()` refuses an event (queue full), the shim never allocates: it pushes un-delivered termination events into a bounded pre-allocated retry ring drained at the top of the next block (preventing stuck notes / unclosed gestures) and logs an overflow code to `RtDiagRing`.
  - **SysEx Ownership & Oversize:** Incoming `sysex_ptr` is copied before returning from `process()`; outgoing `sysex_ptr` points into the pre-allocated instance-owned `out_sysex_arena` (remaining valid until the shim finishes copying all outgoing events into the host after `blood_dsp_v1_process()` returns!). Any message exceeding `out_sysex_cap` returns `BLOOD_ERR_OVERFLOW` and increments `*out_dropped_events` without truncating half-framed bytes onto the wire.
- **Explicit Legacy DPF Migration Decision (Per Product)**:
  - Each ported plugin makes an explicit choice before release: **(A) Side-by-side new identity** (new AU FourCC, VST3 CID, CLAP ID, LV2 URI — zero risk of clobbering existing DAW sessions) OR **(B) Compatible in-place replacement** (freezing original FourCC/CID/URI, normalized parameter curves, and LV2 port symbols, and implementing a pre-`"BDSP"` legacy DPF state decoder in `blood_dsp_v1_state_load` verified against frozen fixture projects — e.g., reopening a `NineOhNine` project with non-default patterns, mutes, and automation, saving, and reopening again while leaving the session intact if conversion fails).

---

## 3. Blood `0.0.26` FFI Boundary Implementation (`blood_dsp_cabi`)

### 3.1 Strict Capability Isolation & Generated FFI Entry Package (`target/entry/package.blood`)

Pure DSP packages (`blood_dsp_core`, `blood_dsp_params`, `blood_dsp_synth`, `blood_dsp_plugin`) **and every user plugin crate** declare `caps: []`, **zero `ffi` block**, and **zero `@export(...)` attributes** (Blood `0.0.26` rejects `@export` during `blood build --emit cdylib` in any package lacking FFI symbol authority). Only `blood_dsp_cabi` and the tiny bundler-generated FFI entry package (`target/entry/package.blood`) hold `ffi: Ffi { ... }`:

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
        Dep { name: "abi", source: .Blood }
        Dep { name: "blood_dsp_plugin" }
        Dep { name: "blood_dsp_core" }
        Dep { name: "blood_dsp_params" }
        Dep { name: "blood_dsp_midi" }
        Dep { name: "blood_dsp_hw" }
        Dep { name: "blood_dsp_ui_cpu" }
    ]
}

// target/entry/package.blood (auto-generated by `blood-dsp bundle` for a plugin or --suite)
Package {
    name: "plugin_entry"
    version: "0.1.0"
    caps: []
    ffi: Ffi {
        symbols: ["blood_dsp_v1_*"]
    }
    deps: [
        Dep { name: "abi", source: .Blood }
        Dep { name: "blood_dsp_cabi" }
        Dep { name: "my_pure_plugin" }   // caps: [], zero ffi, zero @export!
    ]
}
```

### 3.2 Authentic Blood `0.0.26` Target-Width Mirrors, Scoped `try_with_box_mut`, Pairwise Aliasing & Same-Thread Trap Unstrand

The snippet below is **compile-verified on local Blood `0.0.26` (`#26b18274`) on both `macos-arm64` and `wasm32-unknown`** (`sizeof(BloodAudioBusPtrsV1) == 48` on 64-bit native and `32` on `wasm32`; `BloodInF32ChanV1` is `8 B` on 64-bit and `4 B` on `wasm32`, verified live reading C `const float *ch[2]` arrays in Node v22!):

```blood
namespace blood_dsp_cabi

@repr(C) @derive(Copy, abi.C)
pub struct BloodInstanceHandlesV1 {
    pub shared_handle: u64
    pub audio_handle: u64
}

/// Target-width channel pointer wrappers: identical to C `const float *` / `float *`
/// on BOTH 64-bit native (8 B) AND 32-bit wasm32 (4 B)! Never use `u64` for C pointers!
@repr(C) @derive(Copy, abi.C)
pub struct BloodInF32ChanV1  { pub ptr: std.ffi.Ptr<f32> }
@repr(C) @derive(Copy, abi.C)
pub struct BloodOutF32ChanV1 { pub ptr: std.ffi.MutPtr<f32> }
@repr(C) @derive(Copy, abi.C)
pub struct BloodInF64ChanV1  { pub ptr: std.ffi.Ptr<f64> }
@repr(C) @derive(Copy, abi.C)
pub struct BloodOutF64ChanV1 { pub ptr: std.ffi.MutPtr<f64> }

@repr(C) @derive(Copy, abi.C)
pub struct BloodAudioBusPtrsV1 {
    pub in_f32: std.ffi.Ptr<BloodInF32ChanV1>
    pub out_f32: std.ffi.Ptr<BloodOutF32ChanV1>
    pub in_f64: std.ffi.Ptr<BloodInF64ChanV1>
    pub out_f64: std.ffi.Ptr<BloodOutF64ChanV1>
    pub channel_count: u32
    pub sample_bits: u8
    pub _pad0: u8
    pub _pad1: u16
    pub constant_mask: u64
}

/// Host callbacks invoked via @indirect (sealed priv ops, zero C glue required inside Blood).
extern service HostVtable {
    @indirect priv fn call_void(fp: u64, ctx: u64)
    @indirect priv fn call_stream_read(fp: u64, ctx: u64, buf: std.ffi.MutPtr<u8>, cap: u64) -> i64
    @indirect priv fn call_stream_write(fp: u64, ctx: u64, buf: std.ffi.Ptr<u8>, len: u64) -> i64
}

/// Full pairwise cross-channel aliasing check across ALL live input & output channels!
/// Catches legal LV2 cross-channel aliasing (`out[0] == in[1]`, `out[1] == in[0]`,
/// partial overlaps such as `in[0] == out[0]` WITH `out[1]` overlapping `in[0]`, or
/// sidechain sharing an output) for BOTH `f32` (`sample_bytes = 4`) and `f64` (`sample_bytes = 8`).
/// Scans EVERY output before accepting `.InPlace`; any other overlap forces `.StagedScratch`.
priv fn check_any_cross_alias(
    in_ch_addr: u64,
    in_idx: u32,
    all_out_addrs: [u64],
    frames: u64,
    sample_bytes: u64,
) -> blood_dsp_core.buffers.ChannelAccess {
    let byte_span: u64 = frames * sample_bytes
    if in_ch_addr == 0u64 || byte_span == 0u64 {
        return .Disjoint { in_idx, out_idx: in_idx }
    }
    let matched_same_idx: bool = false
    let j: u64 = 0u64
    while j < all_out_addrs.len() {
        let out_addr = all_out_addrs[j]
        if out_addr != 0u64 {
            let overlaps = (in_ch_addr < out_addr + byte_span) && (out_addr < in_ch_addr + byte_span)
            if overlaps {
                if j == in_idx.to_u64() && in_ch_addr == out_addr {
                    matched_same_idx = true
                } else {
                    return .StagedScratch { in_idx }
                }
            }
        }
        j = j + 1u64
    }
    if matched_same_idx {
        return .InPlace { ch_idx: in_idx }
    }
    return .Disjoint { in_idx, out_idx: in_idx }
}

/// Pairwise output-to-output overlap check (LV2 `connect_port` allows shared output buffers!).
/// Must run BEFORE lending independent mutable output views: if any two live outputs overlap
/// (`a < b`), the adapter stages outputs into pre-allocated scratch (copying back in channel order
/// after `process()`) or rejects unsupported overlapping-output connections cleanly.
priv fn has_overlapping_outputs(
    all_out_addrs: [u64],
    frames: u64,
    sample_bytes: u64,
) -> bool {
    let byte_span: u64 = frames * sample_bytes
    if byte_span == 0u64 { return false }
    let a: u64 = 0u64
    while a < all_out_addrs.len() {
        let addr_a = all_out_addrs[a]
        if addr_a != 0u64 {
            let b: u64 = a + 1u64
            while b < all_out_addrs.len() {
                let addr_b = all_out_addrs[b]
                if addr_b != 0u64 {
                    if (addr_a < addr_b + byte_span) && (addr_b < addr_a + byte_span) {
                        return true
                    }
                }
                b = b + 1u64
            }
        }
        a = a + 1u64
    }
    return false
}

/// Compact `linear struct AudioState` stored DIRECTLY in `std.hot` (never `Box.new(linear)`!).
/// Scoped `std.hot.try_with_box_mut` links a 40-byte stack HotLeaseUnwindNode:
///   - 0 heap allocs & 0 _free per call (101.6 ns/call on Blood 0.0.26, BLAKE3 constant-folded)
///   - On a caught @export trap, @__blood_hot_unwind transitions BUSY -> TAKEN (owned by audio_tid)
///     so the C shim can immediately unstrand it on the same thread!
@export("blood_dsp_v1_process")
pub fn cabi_process(
    audio_handle: u64,
    proc_ptr: std.ffi.MutPtr<BloodProcessV1>,
) -> i32 {
    match std.hot.try_with_box_mut<AudioState, i32>(audio_handle, { mut st =>
        provide { std.Unsafe } {
            // Zero-alloc / zero-_free process call into pure DSP core (needs {} inside!)
            run_audio_block(mut st, proc_ptr)
        }
    }) {
        .Some(rc) => rc
        .None => -2i32 // BLOOD_ERR_INVALID_ARG (slot invalid/busy — never returns 0!)
    }
}

/// Same-thread zero-alloc / zero-_free unstrand invoked by the C shim immediately after
/// detecting `<prefix>_last_trap_code() != 0` on the trapping audio thread!
/// Transitions the unwound slot `TAKEN (owner=audio_tid) -> IDLE` so main-thread `destroy()`
/// cleanly frees the slot cell without stranding any `std.hot` table entry.
/// Note: Any `Shared<Atomic<...>>` fields on `AudioState` MUST be `Option<...>` so
/// `empty_sentinel()` sets `.None` and never calls `Shared.new()` on the audio thread!
@export("blood_dsp_v1_unstrand_after_trap")
pub fn cabi_unstrand_after_trap(audio_handle: u64) -> i32 {
    match std.hot.try_box_put(audio_handle, AudioState.empty_sentinel()) {
        .None => 1i32 // BLOOD_OK: slot accepted sentinel -> IDLE!
        .Some(unconsumed) => {
            drop_empty_sentinel(move unconsumed)
            -1i32
        }
    }
}
```

> [!NOTE]
> **Manual `try_box_lease` vs. `try_box_ticket` API Rules (`0.0.26` Verified):**
> - For **`try_box_ticket`** (used by `LinearAssetPipe` / `TripleBuffer` reusable slots): match `.Claimed(ticket) => { let (lease, val) = std.hot.box_open(move ticket); ...; std.hot.box_restore(move lease, move displaced) }` (`0` OS `malloc`s, `0` OS `free`s!).
> - For **`try_box_lease`** (if ever used off the trap-unwound path): its `.Claimed` payload is a tuple — you **MUST** match `.Claimed(pair) => { let (lease, val) = move pair; ... }`, **NEVER** nested `.Claimed((lease, val))`, which allocates **2× per call** on Blood `0.0.26`!

### 3.3 External C-Shim FTZ/DAZ Guard, Zero-`_free` Discipline & Trap Unstrand Pipeline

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
- **Foreign thread slab hygiene & Zero-`_free` RT Rule**: Non-RT entry points (`create`, `activate`, `state_save`, `state_load`, `work`, `ui_create`) call `<prefix>_thread_enter()` once per thread (or `<prefix>_thread_leave()` before destroying worker threads / `deinit`) so Blood's thread-local slab caches never leak on DAW thread teardown. Real-time `process()` performs **zero** heap allocations AND **zero `_free` calls** (`@budget(max_heap_allocs: 0)` wrapping the **entire exported FFI path** + `malloc`/`free` interposition + LLVM `RTSan` verified in CI). Specifically, `std.hot.box_retire` calls `_free` and MUST NEVER execute on the audio thread; displaced `linear` assets swap into pre-allocated reusable return slots and are destroyed off-RT via module-private `ReaperCap`.
- **Native Trap Fault-Latch & Verified Same-Thread Unstrand Pipeline (`Blood 0.0.26` Verified)**: Keep default `setjmp` enabled on `@export` (`signal_safe` = false). A bug inside Blood DSP returns `0` (`BLOOD_TRAP_OR_FAULT` / `CLAP_PROCESS_ERROR`) instead of crashing the user's DAW session, and the shim executes a strict 4-step protocol verified across 20/20 trap -> unstrand -> cross-thread destroy -> recreate cycles while a second instance kept rendering at `0` allocs:
  1. **Immediate Same-Thread Trap Check & Unstrand**: Immediately after `blood_dsp_v1_process()` returns, check `<prefix>_last_trap_code() != 0` on the **same trapping audio thread** (before any subsequent call can clear the thread-local trap record!). On trap, atomically latch `fault_latched = 1`, capture `(code, msg)` into a pre-allocated fixed-size diagnostic buffer (zero heap alloc!), zero all output audio buffers, AND immediately call **`blood_dsp_v1_unstrand_after_trap(audio_handle)`** (`std.hot.try_box_put` — verified **`0` allocs & `0` `_free`** on `0.0.26`), transitioning the unwound `std.hot` slot from `TAKEN (owner=audio_tid)` -> `IDLE`!
  2. **Silence & Quarantine**: While `fault_latched == 1`, subsequent `process()` calls short-circuit immediately to silence — preventing repeated trap storms, CPU spikes, or silent indefinite deadlocks.
  3. **Clean Cross-Thread Teardown**: When the host destroys the quarantined instance on the main thread, `blood_dsp_v1_destroy()` invokes `std.hot.try_box_drop` / `try_box_into_inner`, which now **succeeds (`1`)** on the `IDLE` slot — freeing the `std.hot` handle cell and bumping generation with **0 stranded slots**. *(Honest caveat: inner heap `Vec` buffers of the moved-out state on the unwound `_longjmp` stack frame leak once on that catastrophic bug trap; the slot table never leaks and sibling plugin instances continue rendering unaffected.)*
  4. **Main-Thread Recovery Banner**: `request_callback()` wakes the main thread where `blood_dsp_ui` renders a non-modal fault banner (*"DSP fault caught safely — DAW unaffected `[Reset DSP]` `[Export Bug Bundle]`"*, `03-gui-tooling-and-testing.md` §3.3), combining the captured trap record with the off-RT rotating `std.Log` + RT-safe 8-byte numeric diagnostic ring (`02-dsp-stdlib-and-rt-safety.md` §2). Clicking **`[Reset DSP]`** rebuilds/resets the quarantined processor cleanly on the main thread (`deactivate` -> `activate` -> clear `fault_latched`).

---

## 4. Phase 1 Format Adapters (`M0`–`M5`, + AUv3 `M6`)

### 4.1 Native CLAP `1.2.11` Adapter (`shims/clap_entry/` + `blood_dsp_cabi`)

Because Blood `0.0.26`'s `@export const` cannot emit a C linker data symbol (`const clap_plugin_entry_t clap_entry`), `shims/clap_entry/clap_entry_shim.c` (~320 LOC total including thin CLAP vtable dispatch, FTZ/DAZ wrapper, and atomic fault-latch) owns the exported `clap_entry` symbol and translates CLAP calls directly onto `blood_dsp_v1_*`:

```c
// shims/clap_entry/clap_entry_shim.c (essential entry + RT guard pattern)
#include <clap/clap.h>
#include <clapwrapper/vst3.h>
#include <clapwrapper/auv2.h>
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

// Idempotent, mutex-guarded ref-counted init/deinit (MANDATORY in CLAP 1.2.0+!)
// CRITICAL: Increment g_init_count ONLY AFTER verified non-trap success (CLAP entry.h L83-95
// forbids calling deinit() after a failed init(), and a caught trap returns 0!).
static int32_t g_init_count = 0;
static bool CLAP_ABI shim_init(const char *plugin_path) {
    // Platform mutex lock (pthread_mutex / SRWLOCK)
    if (g_init_count == 0) {
        int32_t rc = blood_dsp_v1_module_init(plugin_path);
        if (BLOOD_RT_LAST_TRAP_CODE() != 0 || rc != BLOOD_OK) {
            // Unlock mutex; g_init_count remains 0 so retry after failed init works cleanly!
            return false;
        }
    }
    ++g_init_count;
    // Unlock mutex
    return true;
}
static void CLAP_ABI shim_deinit(void) {
    // Platform mutex lock
    if (g_init_count > 0 && --g_init_count == 0) {
        blood_dsp_v1_module_deinit();
    }
    // Unlock mutex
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
  - `process()` brackets `blood_dsp_v1_process()` inside `blood_ftz_enter()`/`blood_ftz_leave()`, checks `<prefix>_last_trap_code() != 0` immediately on the audio thread (invoking `blood_dsp_v1_unstrand_after_trap()` + latching `fault_latched = 1` on trap!), consumes >2,048 incoming events in ordered batches (never dropping `NoteOff`/`NoteEnd`/`GestureEnd`!), drains outgoing events (including `out_sysex_arena` bytes valid through `try_push()`) with bounded retry on `try_push() == false`, and handles `frames_count == 0` and `1`.
- **`clap.audio-ports` + `clap.audio-ports-config` / `clap.configurable-audio-ports`**: Exposes main + aux/sidechain/multi-out buses from `BloodBusDescV1[]` and negotiates `[1,1]` mono vs `[2,2]` stereo layouts (`BloodChannelPairConfigV1[]`) while `[!active]`, fixing DPF's fixed-stereo limitation!
- **`clap.note-ports` & All 4 Dialects + SysEx (`events.h`)**: Advertises **all 4 CLAP note dialects** (`CLAP_NOTE_DIALECT_CLAP | MIDI | MIDI_MPE | MIDI2`) simultaneously whenever `midi_protocols` enables them! Instruments (`Awakth`, `ThreeOhThree`, `NineOhNine`) set `preferred_dialect = CLAP_NOTE_DIALECT_CLAP` so Bitwig/REAPER deliver native `CLAP_EVENT_NOTE_ON` + `CLAP_EVENT_NOTE_EXPRESSION` + per-`note_id` `CLAP_EVENT_PARAM_MOD`, while seamlessly translating incoming `CLAP_EVENT_MIDI` (plain + MPE), `CLAP_EVENT_MIDI2` (`clap_event_midi2_t { uint32_t data[4] }` -> `BLOOD_EVT_MIDI2_UMP`), and `CLAP_EVENT_MIDI_SYSEX` (`BLOOD_EVT_MIDI_SYSEX` — **strictly copying payload bytes out during `process()` / `try_push()`**, never stashing the host pointer!) into `blood_dsp_midi.MidiNormalizer`. Outgoing events map cleanly back to `CLAP_EVENT_NOTE_END`, `CLAP_EVENT_MIDI`, `CLAP_EVENT_MIDI2`, or `CLAP_EVENT_MIDI_SYSEX`.
- **`clap.webview/3` (WCLAP GUI Hook, M6)**: Optional draft extension (`CLAP_EXT_WEBVIEW = "clap.webview/3"`) wired for `--formats wclap` builds so `get_uri()` / `get_resource()` serve the bundled `ui/index.html` + `ui/ui.wasm` canvas shell and `receive()`/`send()` exchange binary `TelemetryBus` packets.
- **`clap.params`**: Plain `f64` values, `cookie = (void*)(uintptr_t)(index + 1)` O(1) lookup, full polyphonic flags (`CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID`, `PER_KEY`, `PER_CHANNEL`), `value_to_text` / `text_to_value` wired directly to `blood_dsp_v1_param_format`/`parse`, `flush()` enforcing `[active ? audio-thread : main-thread]`, and `BloodHostCallbacksV1.rescan_params(flags)` -> `host_params->rescan(flags)` so dynamic macro-slot rebinding (e.g., `"Part 3: Cutoff"` in `examples/virus_editor/`) updates DAW parameter titles live via `CLAP_PARAM_RESCAN_INFO | CLAP_PARAM_RESCAN_TEXT`!
- **`clap.state` & `clap.state-context/2`**: Strictly loops on `stream->read()` / `stream->write()` until full payload + explicit `"BDSP"` magic header + CRC32 + EOF terminator are read/verified, and calls `host_params->rescan(host, CLAP_PARAM_RESCAN_VALUES)` after successful `load()` — **verified against `clap-validator`'s `state-reproducibility-*` (incl. prime-sized buffered reads) and `state-invalid-*` suites**.
- **`clap.latency`**: Strictly enforces CLAP's `[main-thread & being-activated]` rule: if latency changes while active (e.g., FFT size changed in `Spectral Afterimage` or RT `2×` -> Offline `8×` oversampling switch), Blood stores the pending latency and calls `host->request_restart()`; `host_latency->changed()` is called **exclusively inside `activate()`** while `state == BEING_ACTIVATED`!
- **`clap.tail`**: Calls `blood_dsp_v1_tail_samples()`, returning `UINT32_MAX` (`>= INT32_MAX`) for infinite tails (`Spectral Afterimage` freeze), and calls `host_tail->changed()` only from `[audio-thread]`.
- **`clap.gui` + `clap.timer-support` + `clap.posix-fd-support`**: Connects directly to `shims/platform_view/` (`cocoa`, `uikit`, `win32`, `x11`) with logical coordinates on Cocoa/UIKit and physical coordinates + `set_scale` on Win32/X11.
- **`clap.context-menu/1` & `clap.remote-controls/2`**:
  - `clap.context-menu/1`: Wires `BloodHostCallbacksV1.popup_context_menu(param_id, x, y)` to `clap_host_context_menu_t::popup()`, delivering native right-click automation / MIDI-learn menus in Bitwig, REAPER, and Studio One (and bridged to VST3 `IComponentHandler3` in Phase 2 `shims/vst3/`).
  - `clap.remote-controls/2`: Exposes `BloodPluginDescV1.remote_pages[]` (8-knob `RemoteControlPage` banks) for Bitwig, Ableton Push, and NI Maschine hardware controllers.
- **`clap.thread-pool`**: Wires `clap_plugin_thread_pool_t::exec(plugin, task_index)` -> `blood_dsp_v1_thread_pool_exec()` and `BloodHostCallbacksV1.request_thread_pool_exec(num_tasks)` -> `host_thread_pool->request_exec()`, enabling cooperative host-scheduled voice/spectral fork-join inside `process()` with automatic sequential fallback whenever a host lacks `clap.thread-pool`.
- **`clap.tuning/2` + Optional `shims/mts_esp/` (`ODDSound/MTS-ESP`, 0-BSD)**:
  - `shims/clap_entry` implements `clap.tuning/2` (`clap_plugin_tuning_t::changed` + querying `clap_host_tuning_t::get_relative`) and optionally loads `shims/mts_esp/` (`MTS_RegisterClient` / `MTS_DeregisterClient` / `MTS_NoteToFrequency`, dynamically probed with zero hard dependency).
  - Both feed `blood_dsp_v1_tuning_update()` -> `blood_dsp_synth.tuning` (`LinearAssetPipe` snapshot swap, alongside pure-Blood Scala `.scl`/`.kbm` files), enforcing one unified pitch precedence across all synths:
    `MIDI 2.0 Pitch 7.25 > MIDI 2.0 Pitch 7.9 > MTS-ESP / clap.tuning/2 / Scala .scl+.kbm > 12-TET + expr_tuning + master_pb_st`.
- **`clap.preset-discovery-factory/2` & Cross-Format Preset Exchange**:
  - `g_preset_factory` exposes a zero-instantiation scan-time indexer (`clap_preset_discovery_factory_t`) enumerating bundled factory presets and standardized cross-OS user preset directories (macOS `~/Library/Audio/Presets/<Vendor>/<Plugin>/`, Windows `%APPDATA%\<Vendor>\<Plugin>\Presets\`, Linux `~/.local/share/<Vendor>/<Plugin>/presets/`) directly into Bitwig and REAPER preset browsers without instantiating DSP!
  - All native and Web targets share one canonical portable **`.bdsp-preset`** format (`"BDSP"` payload + JSON metadata header), supplemented by `.vstpreset`, `.aupreset`, and LV2 `pset:Preset` import/export plus **Clipboard Copy/Paste** (Base64/JSON preset strings, matching `awakth/plugin/Editor.cpp`).
- **`clap.voice-info`**, **`clap.note-name`**, **`clap.render`** (`CLAP_RENDER_REALTIME` vs `CLAP_RENDER_OFFLINE` -> `blood_dsp_v1_set_render_mode()`), **`clap.track-info/1`**, **`clap.preset-load/2`**, **`clap.thread-check`** (asserted in debug builds).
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
  - **Multitimbral Parameter Scalability Rule**: Never dump 10,000+ flat parameters into AU/VST3 (static analysis of *Access Virus Editor*'s 11,606 AU params measured **1,399.8 ms cold / 595.8 ms warm** `auval` open time vs. **10.7 ms** for 488 params!). Multitimbral editors expose the Active Part + Global/Multi mixer + 32–64 Assignable Macro Slots (~250–500 host parameters) targeting **`<5 ms` warm open time (`<15 ms` CI gate, `<50 ms` hard fail)**, updating macro titles dynamically via `BloodHostCallbacksV1.rescan_params(BLOOD_PARAM_RESCAN_INFO | BLOOD_PARAM_RESCAN_TEXT)`!
- **Multi-Plugin Suites in One Binary (`PathogenFx` + `PathogenArp`, `blood-dsp bundle --suite`)**:
  - When `blood_dsp_v1_plugin_count() > 1` (registered via multi-plugin `export.blood` table in `00-blood-dsp-master-plan.md` §4.3), one shared Blood binary serves all `N` plugins cleanly across every desktop format:
    - **CLAP**: `clap_plugin_factory::get_plugin_count()` returns `N` natively inside one `.clap`.
    - **VST3**: `clap-wrapper` (and Phase 2 `shims/vst3/`) registers `N` distinct `PClassInfo2`/`PClassInfoW` classes (each with its own `vst3_cid[16]`), and `Contents/Resources/moduleinfo.json` emits all `N` entries in `"Classes": [...]` inside one `.vst3` bundle.
    - **AUv2**: `Info.plist` emits `AudioComponents[0..N-1]` entries (each with unique `(type, subtype, manufacturer)` FourCC and `"Vendor: PluginName"` colon display name), bound to `clap-wrapper`'s per-index exported `AudioComponentFactoryFunction` entry points (`CLAP_WRAPPER_AUV2_MAX_PLUGINS` cap validated by `blood-dsp bundle --suite`) so `PathogenFx` (`aufx`) and `PathogenArp` (`aumi`) coexist cleanly inside one `PathogenSuite.component`.
- **macOS Bundle Hygiene**:
  - `clap-wrapper` generates clean AUv2 `Info.plist` with `<key>sandboxSafe</key><true/>` and **zero** spurious `resourceUsage` keys, plus `LSMinimumSystemVersion = 14.4` (matching Blood `0.0.26`'s floor).
  - Obj-C `AUCocoaUIBase` class names are uniquely suffixed per plugin bundle (`BloodAuView_<slug>_<hash>`) so multiple Blood DSP plugins never collide in Logic/GarageBand.
  - VST3 builds automatically run `moduleinfotool` to emit `Contents/Resources/moduleinfo.json` (valid JSON5, macOS codesign-compliant path).
- **AUv3 (macOS + iOS, M6)**:
  - Uses `clap-wrapper`'s `AUV3` target (`cmake -G Xcode -DCLAP_WRAPPER_BUILD_AUV3=ON`) with `STATICALLY_LINKED_CLAP_ENTRY=1` linking Blood's `--emit staticlib` (`--target ios-arm64` on iOS, `--target macos-arm64` on macOS).
  - Embeds `MyPlugin.appex` inside the standalone container `MyPlugin.app` (`Contents/PlugIns/` on macOS, `PlugIns/` on iOS), enforcing child bundle ID prefix (`com.helge.myplug.auv3`), App Groups entitlements, and `CLAP_WINDOW_API_UIKIT` on iOS.
- **Opt-In Pro Tools AAX (Bring-Your-Own-SDK, M6)**:
  - Blood DSP's MIT repository **never** bundles Avid's NDA-restricted AAX SDK. Developers holding an Avid AAX license set `BLOOD_AAX_SDK_DIR=/path/to/AAX_SDK` and invoke `blood-dsp bundle --formats aax --release` to build `.aaxplugin` bundles via `clap-wrapper`'s AAX target (PACE Eden signing stays outside open-source CI).
  - `blood-dsp bundle --formats aax` auto-generates Pro Tools **`PageTable` XML** directly from `BloodPluginDescV1.remote_pages[]` (`RemoteControlPage`s) for Avid S1/S4/S6 control surfaces.
- **Mandatory Tracked `clap-wrapper` v0.14.0 Patches (`shims/clap_wrapper/patches/`, Verified Against Upstream Source)**:
  Direct source inspection of pinned `clap-wrapper v0.14.0` uncovered **4 real upstream gaps** that MUST be patched in `shims/clap_wrapper/patches/` (or pinned to fixed upstream commits) before their respective milestone gates:
  1. **VST3 Intermediate Automation Loss (MUST patch before `M1`!):** `clap-wrapper v0.14.0` (`src/detail/vst3/process.cpp:275-353`) reads only `getPoint(nums - 1, ...)` once per `IParamValueQueue`, discarding all earlier mid-block automation points (a `1.0 -> 0.0 -> 1.0` dip in one block disappears!). Patch iterates **every** point `0..nums-1` per Steinberg's `IParamValueQueue` contract (tracking the previous block's final value) — gated in `M1` by porting `../awakth/tests/vst3_host.cpp` (frames `0, 64, 128` dip + simultaneous note test) through the **packaged `.vst3`**!
  2. **VST3 32-Note Dynamic `std::vector` Allocation (MUST patch before `M1`!):** `clap-wrapper v0.14.0` (`src/detail/vst3/process.cpp:101-109, 766-781`) reserves only 32 active note slots and dynamically grows the vector on the 33rd simultaneous note inside `process()`. Patch replaces it with a fixed-capacity `>= 256`-slot ring (zero RT heap allocations), gated by a 33-note RT stress test.
  3. **VST3 & AUv2 Wrapper MIDI Output / SysEx / Timestamp Gaps (MUST patch before `M3`!):**
     - `clap-wrapper v0.14.0` VST3 output (`src/detail/vst3/process.cpp:756-764`) returns `true` for raw MIDI, SysEx, and MIDI2 without forwarding them -> patch VST3 `Event::kLegacyMIDICCOutEvent` and `Event::kDataEvent` (`kMidiSysEx`) forwarding before `M3` (`PathogenArp`).
     - `clap-wrapper v0.14.0` AUv2 incoming SysEx (`auv2_base_classes.h:290-293`) returns success without consuming data; outgoing notes/MIDI (`auv2_base_classes.h:167-200`) hardcode timestamp `0`; outgoing SysEx & MIDI2 (`auv2/process.cpp:385-388`) are acknowledged without delivery -> patch AUv2 SysEx input & sample-accurate outgoing MIDI timestamps before `M3` (or route `PathogenArp` AUv2 via Phase 2 direct `shims/auv2/`).
  4. **Tracked for Phase 2 (`M6`)**:
     - Forwarding AUv2 `kAudioUnitProperty_OfflineRender` (`37`) to `clap.render`.
     - Wiring VST3 `3.8.1+` **Mapped MIDI 2.0** (`IMidiMapping2`/`IMidiLearn2` — controller-to-parameter mapping only; VST3 `Event` has **no** general raw UMP carrier!) and AUv2 native UMP (`kMusicDeviceMIDIEventListSelect` / `kMIDIProtocol_2_0`). Native CLAP, AUv3, Standalone, and Phase 2 direct `shims/auv2/` carry raw MIDI 2.0 UMP end-to-end!

### 4.3 Direct LV2 `1.18.10` Adapter & Automatic `.ttl` Generator (`shims/lv2/`)

Because `free-audio/clap-wrapper` **does not support LV2**, Blood DSP ships a first-class, zero-C++ **Direct LV2 `1.18.10` Adapter** (ISC-compatible) over `blood_dsp_v1`.

#### Runtime Mapping (`shims/lv2/lv2_adapter.c`, ~700 LOC pure C99)
- **Exports**: `LV2_SYMBOL_EXPORT const LV2_Descriptor *lv2_descriptor(uint32_t index)` and `LV2_SYMBOL_EXPORT const LV2UI_Descriptor *lv2ui_descriptor(uint32_t index)`.
- **Deterministic Port Layout (Shared by Runtime & `.ttl` Generator)**:
  Every plugin's LV2 port indices `0..P-1` are computed by one deterministic function `blood_lv2_port_layout(const BloodPluginDescV1 *)`:
  1. **Audio Input Ports**: Flattened channels of every input audio `BloodBusDescV1` (grouped via `pg:StereoGroup`/`pg:MonoGroup`; bus 0 tagged `pg:mainInput`, aux buses tagged `pg:sideChainOf`).
  2. **Audio Output Ports**: Flattened channels of every output audio `BloodBusDescV1` (bus 0 tagged `pg:mainOutput`, aux buses as named output groups — full `0->12` support!).
  3. **Control Atom Input Port** (`lv2:symbol "events_in"`, `atom:AtomPort`, `lv2:designation lv2:control`, **`rsz:minimumSize <lv2_atom_min_size>`**): Receives timestamped `midi:MidiEvent` (full MIDI 1.0 + 14-bit CC + RPN/NRPN + transparent 16-channel MPE + host SysEx), `time:Position` transport objects, and `patch:Set`/`patch:Get` messages.
     - **LV2 `rsz:minimumSize` Framing Budget & UMP Reality (`07` §4.5, `08` §4.1)**: `rsz:minimumSize` is a **lower bound on the total port buffer size** — it is neither a maximum cap nor a raw payload allowance! `blood-dsp bundle --formats lv2` emits `rsz:minimumSize` from `BloodPluginDescV1.lv2_atom_min_size` (default `8192` B; up to `65536` B for host-SysEx soft synths), and `lv2_adapter.c` explicitly accounts for the `LV2_Atom_Sequence` header (16 B), per-event `LV2_Atom_Event` headers (16 B), 8-byte alignment padding, and co-resident MIDI/time/patch events before every forge append (checking remaining capacity on every write; multi-bank dumps >64 KB MUST route via `shims/midi_hw/`). Confirmed no official `drobilla`-ratified LV2 UMP Atom extension exists yet (only experimental `atsushieno/lv2-midi2`), so LV2 receives MIDI 1.0 + MPE today with a trivial URID hook reserved for future official LV2 UMP.
  4. **Control Atom Output Port** (`lv2:symbol "events_out"`, `atom:AtomPort`, `rsz:minimumSize 65536`): Emits outgoing MIDI, `patch:Set` UI/host property updates, and lock-free UI telemetry frames (eliminating `lv2:instanceAccess` / `WANT_DIRECT_ACCESS` so Bitwig out-of-process sandboxing works!).
  5. **Latency Output Control Port** (`lv2:symbol "latency"`, `lv2:OutputPort`, `lv2:ControlPort`, `lv2:designation lv2:latency`, `lv2:portProperty lv2:integer, lv2:connectionOptional`): Updated on **every** `run(sample_count)` including `run(0)`! Uses LV2 1.18's non-deprecated `lv2:designation lv2:latency`.
  6. **Numeric Parameter Control Ports** (`lv2:InputPort`, `lv2:ControlPort`): One port per non-hidden parameter in `BloodParamDescV1[]` using its exact `symbol`. For the `BLOOD_PARAM_IS_BYPASS` parameter, emits `lv2:designation lv2:enabled` + `lv2:toggled` and **inverts polarity** (`bypass = (*port_ptr < 0.5f) ? 1.0 : 0.0`) on read!
- **Extensions Wired**:
  - `URID` (`urid:map` required; `urid:unmap` optional) — all URIDs mapped once in `instantiate()`, zero string work in `run()`.
  - `Options` & `Buf-size` (`bufsz:boundedBlockLength` required; reads `maxBlockLength`, `nominalBlockLength`, `sequenceSize`, and `ui:scaleFactor`).
  - `Worker` (`work:schedule` optional/required if `wants_worker == 1`): `run()` queues requests via `schedule_work()`, `work()` invokes `blood_dsp_v1_work()`, `work_response()` delivers results to `blood_dsp_v1_work_response()`. When `lv2:freeWheeling` is active (`>= 0.5f`), `lv2_run()` sets `BLOOD_PROCESS_OFFLINE` and handles synchronous offline worker execution cleanly.
  - `State` (`state:interface` + `state:mapPath`/`makePath`/`freePath`; **`state:threadSafeRestore` DEFERRED**): Serializes a coherent single-generation `blood_dsp_v1_state_save()` snapshot into a portable `atom:Chunk` property (`LV2_STATE_IS_POD | LV2_STATE_IS_PORTABLE`), plus maps any external sample/IR paths through `mapPath` and frees returned strings via `freePath`. **Do NOT advertise `state:threadSafeRestore` in `.ttl`** until worker-mediated concurrent restore and audio-thread snapshot swap are proven race-free under `--tsan`. Bundled presets are also importable/exportable as standard LV2 `pset:Preset` bundles alongside `.bdsp-preset`.
  - `UI` (`LV2UI_Descriptor`): Uses platform-native widget (`ui:CocoaUI`, `ui:WindowsUI`, `ui:X11UI`), `ui:parent`, `LV2UI_Idle_Interface` (drives Blood UI ticks), `LV2UI_Resize`, `LV2UI_Touch` (automation gesture begin/end), `LV2UI_Port_Map`, and `write_function` (control ports + `atom:eventTransfer` for Patch/UI commands). **Zero custom non-standard LV2 RDF vocabularies** (fixes DPF's `lv2_dpf_extensions.ttl` hack!).
- **RT Guard & Pairwise Cross-Channel Alias Safety**: `lv2_run()` brackets `blood_dsp_v1_process()` with `blood_ftz_enter()`/`blood_ftz_leave()`, strictly handles `sample_count == 0` and `sample_count == 1`, and performs **pairwise aliasing detection across ALL live input & output port pointers** (catching legal LV2 swapped channels `out[0] == in[1]` / `out[1] == in[0]` and sidechains sharing an output!). Endangered input channels are staged into pre-allocated scratch buffers before calling `blood_dsp_v1_process()` (verified by swapped-channel & aliased-sidechain reference null tests; alternatively, plugins opting out emit `lv2:optionalFeature lv2:inPlaceBroken`).

#### Automatic Build-Time `.ttl` Generator (`blood-dsp bundle --formats lv2 [--suite]`)
Hand-written `.ttl` files are forbidden. During bundling, `tools/cli` (`blood-dsp`) loads the compiled plugin binary (`dlopen`/`LoadLibrary`), calls `blood_dsp_v1_plugin_count()` and `blood_dsp_v1_describe(i)` for `i = 0..N-1`, runs the exact same `blood_lv2_port_layout()` rules, and deterministically generates:
1. `MyPlugin.lv2/manifest.ttl`: Declares all `N` plugin URIs (`N = 1` for single plugins; `N > 1` for `--suite` bundles like `PathogenFx` + `PathogenArp`), each referencing the shared `lv2:binary <Suite.so|.dylib|.dll>`, `rdfs:seeAlso <Plugin_i.ttl>`, and platform-matched UI URI (`ui:X11UI` / `ui:CocoaUI` / `ui:WindowsUI`).
2. `MyPlugin.lv2/<Plugin_i>.ttl` (one per plugin `0..N-1`): Full DOAP metadata, `lv2:optionalFeature lv2:hardRTCapable`, `lv2:requiredFeature urid:map, bufsz:boundedBlockLength`, `pg:InputGroup`/`pg:OutputGroup` (`pg:StereoGroup`, `pg:sideChainOf`), optional `lv2:freeWheeling` input designation, every port's exact `lv2:index`/`lv2:symbol`/`lv2:name`/`lv2:default`/`lv2:minimum`/`lv2:maximum`, `pprops:logarithmic`/`lv2:integer`/`lv2:toggled`/`lv2:enumeration` + `lv2:scalePoint` labels from `enum_labels[]`, and `ui:portNotification` for telemetry.
3. **Post-generation Gate**: `blood-dsp` immediately executes `sord_validate` (against standard LV2 ontologies only) and `lv2lint -Ewarn <URI>` for every plugin URI `0..N-1`, failing the build on any schema or binary/TTL mismatch.

### 4.4 Standalone Host (`shims/standalone/`)

Rather than inheriting DPF's buggy `RtAudio` shutdown path (`RtApiCore::stopStream()` unlocked-mutex `pthread_cond_wait` hang in `01-local-plugins-audit.md` #14), `shims/standalone/` drives `blood_dsp_v1` directly using:
- **Audio I/O & Apple Silicon Audio Workgroups (`os_workgroup_t`)**: `miniaudio` (MIT-0 / Public Domain single-header C99: CoreAudio on macOS, WASAPI on Windows, PipeWire/JACK/ALSA on Linux — clean teardown, zero C++). On macOS (`>= 14.4`), `shims/standalone/` queries `kAudioDevicePropertyIOThreadOSWorkgroup` on the active CoreAudio device and joins any auxiliary DSP worker threads via **`os_workgroup_join` / `os_workgroup_leave`** (`AudioWorkgroups`), preventing Apple Silicon macOS schedulers from demoting audio-cooperative threads onto E-cores (directly fixing the M2 Max 64-sample deadline misses observed in `Spectral Afterimage`, `01-local-plugins-audit.md` §5.3).
- **Native MIDI 2.0 UMP + MIDI 1.0 I/O** (sharing `shims/midi_hw/` backends — `07-midi-mpe-and-midi2.md` §4.6):
  - **macOS (`>= 14.4`)**: **CoreMIDI UMP** (`MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)`, `MIDISourceCreateWithProtocol`, `MIDISendEventList`) — guaranteed on 100% of Blood `0.0.26` macOS targets!
  - **Windows 11 (`GA Feb 2026`)**: Dynamically probed **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2`)** for native UMP + multi-client ports, with automatic **WinMM** (`midiInOpen`/`midiOutOpen`) fallback on Windows 10.
  - **Linux (Kernel `>= 6.5`)**: **PipeWire `SPA_CONTROL_UMP`** -> **ALSA UMP Sequencer (`snd_seq_ump_event_t`)** -> legacy ALSA Sequencer (`snd_seq_event_t`) fallback.
- **Supported Modes** (from a single binary, zero duplicate targets!):
  - Interactive GUI mode (`shims/platform_view/` inside a native top-level window + toolbar for audio/MIDI device picker, BPM/transport, state persistence, and **built-in preview synth/signal generator** so `0->0` MIDI-only plugins like `PathogenArp` and effects like `Reverberb` audition standalone cleanly!).
  - Headless CLI offline render mode (`--render-wav`, `--midi`, `--block-size`, `--seed`) for golden audio & prime-block-size null tests.
  - Headless deterministic screenshot capture mode (`--screenshot out.png --scale 2.0 --preset ...`) driving `blood_dsp_ui_cpu` offscreen with zero display server needed!

---

## 5. Web / WebAssembly Target Adapters (`packages/blood_dsp_web/` + `shims/web/`)

Empirically verified on local **Blood `0.0.26`** (`#26b18274`, `06-web-audio-and-wasm.md` §2): upstream `pkg/audio` is now strictly `caps: []` on `wasm32-unknown`, compiling pure-Blood DSP kernels with `blood build --release --target wasm32-unknown --emit cdylib` into **zero-import**, SIMD128-accelerated binaries (**7,737 B** raw / `0` imports for `pkg/audio` `CytomicSvf` + `DENORM_BIAS` + `@derive(Copy, std.SoA)`; **3,401 B** / `0` imports for WCLAP32 w/ `pkg/audio`; and **15 KB raw / 6.4 KB gzipped** for a 4-lane SIMD biquad + `std.hot` + `Box<DspState>` executing at **3.68 ns/sample** in V8 with **0 linear-memory growth** during `process()`). One pure-Blood plugin codebase targets all **three** web standards (`--formats wasm`, `--formats wam2`, `--formats wclap`; singular `--format` is accepted by `blood-dsp` as a CLI alias) with zero Emscripten or WASI-SDK dependency.

### 5.1 Blood `0.0.26` `wasm32-unknown` ABI Baseline & Safety Rules

- **Standardize Strictly on Bare `wasm32-unknown` (NOT `wasm32-wasip1`):** `wasm32-unknown` emits **0 WASM imports** and exports `memory`, `__wasm_call_ctors`, `blood_alloc`, `blood_free`, and `__blood_last_trap_ptr`, whereas `wasm32-wasip1` imports `wasi_snapshot_preview1.proc_exit` and omits those freestanding exports (`06-web-audio-and-wasm.md` §2.3 G8).
- **Keep-Alive Root Anchor:** Include a minimal `@export("blood_dsp_wasm_root")` anchor referencing all exported functions so `--emit cdylib` never dead-strips exports.
- **Hard WASM Safety Rule #1 — No `setjmp` Trap Firewall on `wasm32`:** Any Blood trap (including aliased `[f32]`/`mut [f32]` slices!) throws `WebAssembly.RuntimeError: unreachable`, writes `{ kind, exprId, fnPtr, fnLen }` to `__blood_last_trap_ptr()`, and **poisons the WASM instance**. All WASM audio entry points MUST pass raw `Ptr<f32>`/`MutPtr<f32>` pointers (never aliased slices!), and `worklet-core.js` wraps `bdsp_wasm_process()` in `try { ... } catch (err)` -> decodes `__blood_last_trap_ptr()`, flags the instance poisoned, outputs silence, and notifies the main thread (optionally cold-reinstantiating from cached state).
- **Hard WASM Safety Rule #2 — No Hardware FTZ/DAZ Register:** WebAssembly preserves IEEE-754 subnormals strictly. Algorithmic `DENORM_BIAS = 1.0e-18f32` / feedback flushing inside `blood_dsp_core` is mandatory so x86-64 browsers never suffer 10×–100× subnormal CPU spikes.
- **Single-Threaded WASM (`Tasks.width() == 1`):** `dsp.wasm` runs single-threaded inside `AudioWorkletGlobalScope`, while **Tier-1 `blood_dsp_ui_cpu` compiles to a separate lazy-loaded main-thread `ui.wasm`** (~40–90 KB gzipped, non-shared `WebAssembly.Memory` so `new ImageData(new Uint8ClampedArray(uiMem.buffer, ptr, len), w, h)` works zero-copy without throwing `TypeError` on `SharedArrayBuffer`!).

### 5.2 Exported `blood_dsp_wasm_v1` Surface (`--formats wasm` & `--formats wam2`)

| Export Symbol | WASM32 Signature | Purpose & Memory Contract |
| :--- | :--- | :--- |
| `memory` | `WebAssembly.Memory` | Exported linear memory (initial 17 pages = 1.06 MiB; `std.hot` grows +1 page on create; **0 growth during `process()`**). |
| `__wasm_call_ctors` | `() -> ()` | Invoked once immediately after `WebAssembly.instantiate(module, {})`. |
| `blood_alloc` / `blood_free` | `(u32, u32) -> u32` / `(u32, u32) -> ()` | Pre-allocates channel staging, event, state, and telemetry buffers on init (never called in `process()`). |
| `__blood_last_trap_ptr` | `() -> u32` | Points to 16-byte trap record if `WebAssembly.RuntimeError` fires. |
| `bdsp_wasm_describe` | `(out_ptr: u32, cap: u32) -> u32` | Emits JSON metadata (`PluginMeta`, `ParamSpec[]`, `BusLayout`, `WamIODescriptor`) for `blood-dsp` CLI (`plugin-meta.json` / `descriptor.json`) & runtime. |
| `bdsp_wasm_create` / `destroy` | `(sr: f32, max_block: u32) -> u64` / `(u64) -> i32` | Allocates/drops compact `linear struct WasmPlugin` directly in `std.hot` (borrowed via scoped `std.hot.try_with_box_mut`; `0` allocs & `0` `_free` during `process()`). |
| `bdsp_wasm_set_param` | `(handle: u64, param_id: u32, val: f64) -> i32` | Lock-free atomic param store write. |
| `bdsp_wasm_process` | `(handle: u64, io_ptr: u32, ev_ptr: u32, ev_n: u32, tr_ptr: u32, frames: u32) -> i32` | Handles dynamic quantum size (`128` or Web Audio 1.1 `renderSizeHint`), writes outgoing MIDI/automation & telemetry snapshot into pre-allocated linear buffers. |
| `bdsp_wasm_save_state` / `load_state` | `(handle: u64, ptr: u32, len: u32) -> i32` | Identical `"BDSP"`-framed `@derive(bind.Pack)` binary codec as CLAP/VST3/AU/LV2 — **100% binary preset compatibility between desktop DAWs and browsers!** |
| `bdsp_wasm_latency` / `tail` | `(handle: u64) -> u32` | Reports latency in samples (`WamNode.getCompensationDelay`) and tail samples (`0xFFFF_FFFF` = infinite). |

### 5.3 Three Web Target Adapters (`shims/web/`)

1. **`--formats wasm` — Standalone `AudioWorklet` ESM (`shims/web/runtime/`, M3):**
   - **Zero-GC `AudioWorkletProcessor.process()` & MIDI-Only Audio Clock (`PathogenArp`, `0->0`):** Caches `Float32Array` channel views into `dsp.wasm`'s `memory.buffer` once at init, guarding against `memory.grow` detachment with a single pointer comparison (`if (buf !== this._cachedBuffer) this._refreshViews(buf)`). Reads `frames = outputs[0][0].length` dynamically (supporting both `128` and Web Audio 1.1 `renderSizeHint`). **Mandatory Web Audio `0->0` Rule:** Because the Web Audio 1.0 spec throws `NotSupportedError` for an `AudioWorkletNode` with `numberOfInputs: 0` AND `numberOfOutputs: 0` (and an outputless node cannot read `outputs[0][0].length`), `shims/web/` ALWAYS instantiates `0->0` MIDI-only plugins (`PathogenArp`) with a **connected silent dummy output (`numberOfOutputs: 1, outputChannelCount: [1]`)** wired to `AudioContext.destination` (or a muted `GainNode(0)` when preview synth is disabled) while preserving **0 logical DSP audio buses** inside Blood! Tested with preview disabled in both SAB and `MessagePort` modes asserting regular timestamped MIDI output and silent audio.
   - **Dual-Transport Main <-> Worklet Bridge:** Auto-selects **`SabRingTransport`** (`SharedArrayBuffer` + `Atomics` 64 KiB SPSC event ring + `TripleBuffer` telemetry slot -> zero GC in `process()`) whenever `globalThis.crossOriginIsolated && typeof SharedArrayBuffer === 'function'`; transparently falls back to **`MessagePortTransport`** (coalesced batched main->audio messages + 2-buffer pre-allocated transferable `ArrayBuffer` ping-pong pool for 30/60 Hz telemetry) when COOP/COEP headers are absent or on **Safari** (which lacks `COEP: credentialless`!).
   - **Cross-Browser Boot & WebMIDI Permission Discipline:** Main thread runs `WebAssembly.compileStreaming(fetch(wasmUrl))` (with `arrayBuffer` fallback), loads a **self-contained single-file `worklet.js`** (zero relative imports so Safari never throws `AbortError`), passes the pre-compiled `WebAssembly.Module` via `processorOptions`, handles `AudioContext.resume()` on first user gesture, and pairs optional WebMIDI with a built-in QWERTY/on-screen keyboard fallback (since **Safari has no native WebMIDI**). **Permission rule (`08` §4.1):** Standard synths and effects ALWAYS request `navigator.requestMIDIAccess({ sysex: false })` first so Chromium 124+ never triggers its elevated SysEx warning; `{ sysex: true }` is requested **strictly** when `BloodPluginDescV1.midi_protocols` enables `BLOOD_MIDI_PROTO_SYSEX_HOST` or `BLOOD_MIDI_PROTO_SYSEX_HW` (falling back cleanly to `.syx`/`.mid` file import/export on denial).
   - **Browser GUI (`shims/web/runtime/canvas-ui.js`):** Default `--web-ui cpu-canvas` mounts `ui.wasm` (`blood_dsp_ui_cpu`) inside a **Shadow DOM** `<canvas>` using dirty-rect `putImageData`, `ResizeObserver` HiDPI scaling, and pointer-captured knob drags; optional `--web-ui blood-web` (`pkg/ui/web` WebGPU+Canvas2D+A11y) and `--web-ui dom` (`<blood-dsp-controls>` Web Component).
2. **`--formats wam2` — WAM 2.0 Plugin (`shims/web/wam2/`, M5):**
   - Implements `@webaudiomodules/api` v2 (`2.0.0`, MIT) directly over the exact same `dsp.wasm` + `ui.wasm` — **bypassing `@webaudiomodules/sdk`'s per-quantum JS allocations and `@webaudiomodules/sdk-parammgr`!**
   - **`WamParameterInfo` Curve, Exponent & Choices Projection:** `bdsp_wasm_describe()` projects every `BloodParamDescV1` / `BloodParamCurveV1` faithfully onto `WamParameterConfiguration` (`WamParameterInfo`), delegating `normalize(plain)`, `denormalize(norm)`, and `valueString(val)` to the exact shared `blood_dsp_params` curve math:
     - `BLOOD_CURVE_LINEAR` -> `{ type: 'float', exponent: 1, minValue, maxValue, defaultValue, units }`
     - `BLOOD_CURVE_LOG` -> `{ type: 'float', exponent: log_fit(min, max), minValue, maxValue, defaultValue, units }` + exact log `normalize`/`denormalize`/`valueString`
     - `BLOOD_CURVE_SKEW` -> `{ type: 'float', exponent: skew_factor, minValue, maxValue, defaultValue, units }` + exact skew `normalize`/`denormalize`/`valueString`
     - `BLOOD_CURVE_STEPPED` -> `{ type: 'int', discreteStep: (max - min) / step_count, minValue, maxValue, defaultValue, units }`
     - `BLOOD_CURVE_BOOL` -> `{ type: 'boolean', minValue: 0, maxValue: 1, defaultValue }`
     - `BLOOD_CURVE_ENUM` -> `{ type: 'choice', choices: enum_labels[], minValue: 0, maxValue: enum_count - 1, defaultValue }`
   - `BloodWamProcessor` registers with `globalThis.webAudioModules` (`WamEnv`), translates all 7 `WamEvent` types (`wam-automation`, `wam-midi`, `wam-mpe`, `wam-sysex`, `wam-transport`, `wam-osc`, `wam-info`) into pre-allocated WASM linear-memory `BloodEventV1` records, and routes inter-WAM MIDI/automation events (`PathogenArp` -> synth) synchronously on the audio thread via `WamGroup.emitEvents()`!
   - `WebAudioModule` ESM default export + auto-generated `descriptor.json` (all 12 `WamIODescriptor` booleans from `BloodPluginDescV1`) + Shadow DOM `createGui()`/`destroyGui()`. `getCompensationDelay()` returns integer samples matching standard WAM2 hosts (`sequencer.party`, `wam-studio`, Amped Studio).
3. **`--formats wclap` — WCLAP32 (`shims/web/wclap/`, M5/M6):**
   - **Empirically Verified Zero-Emscripten Build (`06-web-audio-and-wasm.md` Probe 3 & 5, re-verified on Blood `0.0.26` at `3,401 B` / `0` imports w/ `pkg/audio`):** Reuses `blood_dsp_cabi` + `shims/clap_entry/clap_entry_shim.c` compiled via `blood build --release --target wasm32-unknown --emit cdylib` with a 2-line `BLOOD_WASM_LD` wrapper appending `--export=clap_entry --export=malloc --export-table --growable-table` (leveraging Blood's built-in freestanding `malloc`!) plus optional **`--max-memory=<bytes>`** (e.g., `--max-memory=268435456` = **256 MiB** for iOS Safari / mobile WebKit memory ceilings vs. 2 GiB desktop default, honored by `wclap-host-js`'s `maximumMemoryPages`). Build-time `_Static_assert(sizeof/offsetof)` checks against `blood build --target wasm32-unknown --emit-header` enforce exact 32-bit pointer layout parity for `BloodAudioBusPtrsV1` (`32 B` on `wasm32` vs `48 B` on 64-bit native), `BloodEventV1`, and `BloodProcessV1` — gated by a Node v22 WCLAP `process()` fixture passing two adjacent buses and nonzero `constant_mask`!
   - Emits a **0-import** `MyPlugin.wclap.wasm` (or `MyPlugin.wclap/{module.wasm,ui/index.html,ui/ui.wasm}` + `MyPlugin.wclap.tar.gz`) exporting `memory`, `clap_entry` (`i32` global address), `malloc`, and growable `__indirect_function_table` (verified with Blood `@indirect` invoking dynamically grown host trampoline slots via `table.grow(1)`!).
   - Runs identically in browser `AudioWorklet` WCLAP hosts (`WebCLAP/browser-test-host`, `openDAW`) **and** sandboxed native desktop DAWs via `WebCLAP/wclap-bridge` (Wasmtime)!

---

## 6. Cross-Format MIDI 1.0 / MPE / MIDI 2.0 UMP & SysEx Transport (`shims/midi_hw/`)

### 6.1 Unified Cross-Format MIDI & SysEx Routing Matrix (Per Direction & Wrapper Revision)

| Format / Stack | MIDI 1.0 + MPE **In** | MIDI 1.0 + MPE **Out** | MIDI 2.0 UMP / Mapped | Host SysEx API & Wrapper Status | Direct OS MIDI (`shims/midi_hw/`) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **CLAP `1.2.11`** *(Direct)* | `CLAP_EVENT_MIDI` + `NOTE_*` + `NOTE_EXPR` + `PARAM_MOD` | `CLAP_EVENT_NOTE_END` + `CLAP_EVENT_MIDI` (sample-accurate) | **Raw UMP In/Out (`[u32; 4]`)**: `CLAP_EVENT_MIDI2` + `CLAP_NOTE_DIALECT_MIDI2` | `CLAP_EVENT_MIDI_SYSEX` In/Out (`uint32_t size`; copied out / `out_sysex_arena`) | Primary for HW editors (`BLOOD_HW_*`); host SysEx opt-in |
| **VST3 `3.8.1+` Phase 1** *(`clap-wrapper` v0.14.0 + patches)* | `IEventList` + `INoteExpressionController` + `IMidiMapping` | **v0.14.0 gap:** returns `true` for raw MIDI/SysEx/MIDI2 without forwarding -> **MUST patch in `shims/clap_wrapper/patches/` before M3!** | Legacy `IMidiMapping` only in v0.14.0 | `Event::kDataEvent` (`kMidiSysEx`) — stripped by Ableton, filtered by default in Cubase! | **Mandatory** for Ableton/Cubase/FL HW editors |
| **VST3 `3.8.1+` Phase 2** *(Direct `shims/vst3/`)* | `IEventList` + `INoteExpressionController` + `IMidiMapping` | `IEventList` (`kNoteOn/Off`, `kLegacyMIDICCOutEvent`, `kDataEvent` sample-accurate) | **Mapped MIDI 2.0 ONLY (`3.8.1+`)**: `IMidiMapping2` (`Midi2Controller` ABI fixed in 3.8.1!) + `IMidiLearn2` *(VST3 `Event` has NO raw UMP carrier!)* | `Event::kDataEvent` (`kMidiSysEx`) In/Out (same Ableton/Cubase host caveats) | **Mandatory** for Ableton/Cubase/FL HW editors |
| **AUv2 Phase 1** *(`clap-wrapper` v0.14.0 + patches)* | `kMusicDeviceMIDIEventSelect` (`0x0101`) + Logic MIDI Mono Mode | **v0.14.0 gap:** outputs notes/MIDI with timestamp `0`, acks SysEx/MIDI2 without delivery -> **MUST patch before M3!** | Not wired in v0.14.0 | **v0.14.0 gap:** incoming SysEx acks without consuming data; **Logic ignores `MIDIOutputCallback` on `aumu`!** | **Mandatory** inside `aumu` (`0->2`) & `aumf` (`2->2`) |
| **AUv2 Phase 2** *(Direct `shims/auv2/`)* | `kMusicDeviceMIDIEventSelect` + `kMusicDeviceMIDIEventListSelect` (`0x0107`) | Sample-accurate `MIDIOutputEventListCallback` (`63`, `sampleOffset = inOffsetSampleFrame + packet.timeStamp`) | **Raw UMP In/Out**: `AudioUnitMIDIProtocol` (`64` = `kMIDIProtocol_2_0`), `HostMIDIProtocol` (`65`), `MIDIOutputBufferSizeHint` (`66`) | `kMusicDeviceSysExSelect` (`0x0102`, no sample offset) + UMP SysEx7/8; **Logic still ignores `aumu` MIDI out!** | **Mandatory** inside `aumu` (`0->2`) & `aumf` (`2->2`) |
| **AUv3 (`macOS/iOS`)** | `AURenderEventMIDI` (`8`) + `AURenderEventMIDIEventList` (`10`) | `MIDIOutputEventBlock` + `MIDIOutputEventListBlock` | **Raw UMP In/Out**: `AURenderEventMIDIEventList` + `AudioUnitMIDIProtocol` | `AURenderEventMIDISysEx` (`9`) / `MIDIEventList` | CoreMIDI XPC client (entitlements permitting) |
| **LV2 `1.18.10`** *(Direct)* | `midi:MidiEvent` in `atom:Sequence` (full MIDI 1.0 + 16-ch MPE) | `midi:MidiEvent` in `atom:Sequence` (sample-accurate frames) | No official `drobilla` standard yet (experimental `atsushieno/lv2-midi2` only) | `midi:MidiEvent` bounded by `rsz:minimumSize` port buffer (must subtract sequence + event headers + padding!) | **Mandatory** for multi-bank HW dumps |
| **Standalone** *(Direct)* | CoreMIDI / Win MIDI Services / WinMM / PipeWire-ALSA | Sample-offset -> monotonic host timestamp scheduled out | **Raw UMP In/Out**: CoreMIDI UMP, **Windows MIDI Services (`GA Feb 2026`)**, PipeWire `SPA_CONTROL_UMP` / ALSA `snd_seq_ump` | Direct OS MIDI (full SysEx7/SysEx8/MDS) | Native primary path |
| **Web (`wasm`/`wam2`/`wclap`)** | WebMIDI (`{ sysex: false }` default!) + `wam-midi`/`wam-mpe` + QWERTY fallback | WebMIDI `output.send()` + `WamGroup.emitEvents()` + WCLAP | W3C WebMIDI 2.0 pending (WCLAP carries `CLAP_EVENT_MIDI2`!) | `requestMIDIAccess({ sysex: true })` ONLY when `SYSEX_HOST`/`SYSEX_HW` enabled; `wam-sysex` (**Safari lacks WebMIDI** -> `.syx`/`.mid` offline fallback) | `shims/midi_hw/web_midi_hw.js` |

#### `SysExRoutingDefaults` 4-Flag Anti-Loop Matrix

To prevent double-triggered notes and DAW↔Hardware SysEx feedback loops (`08-sysex-and-hardware-editors.md` §4 & §6), `blood_dsp_cabi` and `blood_dsp_hw` initialize every plugin instance with an explicit 4-flag default routing profile (`SysExRoutingDefaults`, user-overridable in settings and persisted in `"BDSP"` state):

| Plugin Archetype | `host_sysex` (`mididawse`) | `hw_sysex` (`midihwse`) | `host_notes_cc` (`mididawnc`) | `hw_notes_cc` (`midihwnc`) | Anti-Loop Rationale |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **Hardware Synth Editor** (`BLOOD_HW_INSTRUMENT_0_2` / `AUDIO_BRIDGE_2_2`, e.g. `virus_editor`) | **`false`** | **`true`** | **`true`** | **`false`** | Direct OS MIDI (`shims/midi_hw/`) owns bulk/parameter SysEx; disabling host SysEx prevents DAW↔Hardware SysEx echo loops, while disabling direct HW note-echo prevents double-triggered notes alongside the DAW MIDI track. |
| **Host-SysEx Software Synth** (`BLOOD_MIDI_PROTO_SYSEX_HOST`, e.g. Dexed/Osirus-class) | **`true`** | **`false`** | **`true`** | **`false`** | Accepts and emits `.syx` patches over DAW host MIDI routing with zero OS hardware port contention. |
| **Standard Synth / FX / Drum** (`BLOOD_HW_NONE`) | **`false`** | **`false`** | **`true`** | **`false`** | Pure host note/CC/MPE/UMP transport; Web builds request `requestMIDIAccess({ sysex: false })` without triggering Chrome 124+'s SysEx warning. |

### 6.2 Direct OS MIDI Port Transport Architecture (`shims/midi_hw/`)

`shims/midi_hw/` implements the C-ABI backing `packages/blood_dsp_hw`'s `service MidiHardware` (`caps: []`, WASM-clean; desktop SQLite/filesystem patch library lives separately in `packages/blood_dsp_hw_librarian` with `caps: [.Clock, .Env, .Fs, .Stdio]` — `08-sysex-and-hardware-editors.md` §5–6). It executes **strictly on a dedicated non-RT hardware MIDI worker thread** — never called by `AudioProcessor` (compile-enforced by `needs {}`) and completely swappable with `layer MidiHardware.FakeSynth(...)` in `blood test`!

- **Exact C-ABI Contract (`shims/include/blood_midi_hw_v1.h`)**:
  - `blood_midi_hw_enumerate(out_ports, cap) -> u32`: Returns persistent **3-tier endpoint fingerprints** (`os_unique_id`, normalized `endpoint_name` + `manufacturer`, `supports_ump`, `is_input`) — **never** persisting volatile port indices across USB re-plugs or Mac↔Windows project transfers!
  - `blood_midi_hw_open(fingerprint, rx_callback, rx_ctx, out_handle) -> i32` / `blood_midi_hw_close(handle)`: Reference-counted **process-local port multiplexer** so multiple DAW track instances editing Parts 1–16 of one multitimbral synth share a single OS endpoint cleanly (eliminating Windows WinMM single-client conflicts!).
  - `blood_midi_hw_send_bytes(handle, data, len, flags, host_time_ns: u64) -> i32`: Dispatches pre-paced **complete messages** from `blood_dsp_hw`'s Token-Bucket TX Pacer (`3,125 B/s` DIN default, 30–60 Hz Drag Coalescer, coherent atomic 2-layer Echo Suppressor) tagged with an explicit monotonic host-clock deadline (`host_time_ns`, mapped to `MIDITimeStamp` / `performance.now()` / ALSA seq tick; `0` = immediate). Diagnostics report **measured OS output jitter separately from the sample offset computed in DSP**!
  - **Endpoint-Atomic Complete-Message Wire Discipline**:
    - Schedule **complete MIDI messages per endpoint** — **NEVER** interleave a Note On, Pitch Bend, or CC message between `0xF0` and `0xF7` on a MIDI 1.0 stream (which immediately aborts the in-flight SysEx dump!).
    - Only MIDI 1.0 **System Real-Time single-byte messages (`0xF8..0xFF`, e.g. `0xF8` Clock)** may legally interleave mid-SysEx on a DIN stream!
    - **Backend-Specific Framing & Fragmentation**:
      - **CoreMIDI / WinMM / ALSA DIN Pacing**: Chunk long SysEx dumps strictly on **6-byte boundaries** (`240` or `252` B — never `256` B, since `256 % 3 == 1` triggers USB-MIDI `CIN 0x4..0x7` trailing-byte drops!) with Real-Time-only (`0xF8..0xFF`) interleaving permitted between chunks.
      - **UMP SysEx7 (`MT=0x3`)**: Backend strips `0xF0`/`0xF7` framing bytes and packs up to 6 payload bytes per 64-bit UMP packet (`status = 0x0/0x1/0x2/0x3`).
      - **WebMIDI (`web_midi_hw.js`)**: Web MIDI requires **complete `0xF0..0xF7` messages** per `output.send(bytes, futureTimestamp)` call (never split fragments!).
  - **Local-Installation Write Authorization & Safe Project Recall**:
    - Hardware write permissions are stored **locally per installation + endpoint fingerprint** — NEVER blindly honoring an imported project's `AutoSendToHardware` flag on an unfamiliar/duplicate-named device (preventing accidental flash overwrites on devices like JT-4000!).
    - Before dispatch, `blood_dsp_hw` validates both target identity and decoded command bytes: automatic project recall is permitted **only** for locally authorized, verified **volatile edit-buffer writes**; persistent flash/slot writes ALWAYS require explicit user confirmation!
- **Platform Backends (`shims/midi_hw/`)**:
  - **`mac_midi_hw.m` (macOS `14.4+`)**: CoreMIDI UMP (`MIDIClientCreateWithBlock` for `kMIDIMsgObjectAdded`/`Removed` hot-plug, `MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)`, `MIDISendEventList`, macOS 14.0+ **`MIDISendUMPSysex` & `MIDISendUMPSysex8`**, virtual `MIDISourceCreateWithProtocol`/`MIDIDestinationCreateWithProtocol`; native multi-client).
  - **`win_midi_hw.cpp` (Windows 10/11)**: Runtime-probed **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2`, multi-client UMP, SysEx7/SysEx8/MDS)** with automatic **WinMM** fallback (`8–16` pre-allocated `MIDIHDR` RX ring buffers re-queued on the worker thread, never directly inside `midiInProc`, plus `midiOutLongMsg`).
  - **`linux_midi_hw.c` (Linux)**: PipeWire `SPA_CONTROL_UMP` / **ALSA UMP Sequencer (`snd_seq_ump_event_t`, kernel `>= 6.5`, expanded `snd_seq_set_output_buffer_size`)** -> legacy `snd_seq_event_t` fallback (multi-client; never exclusive RawMIDI!).
  - **`web_midi_hw.js` (Browser)**: Requests `navigator.requestMIDIAccess({ sysex: false })` by default for standard plugins and `{ sysex: true }` **only** when `BLOOD_MIDI_PROTO_SYSEX_HOST` or `BLOOD_MIDI_PROTO_SYSEX_HW` is enabled, with timestamp-scheduled `output.send(bytes, futureTimestamp)` pacing + graceful `NotAllowedError`/Safari fallback to `.syx`/`.mid` offline file import/export.

---

## 7. Phase 2 Optional Direct Zero-C++ Adapters (`M6`)

Because `blood_dsp_v1` is completely decoupled from `clap-wrapper`, Phase 2 can optionally replace `clap-wrapper` with direct C99/Obj-C shims per format without modifying a single line of user plugin code:

1. **Direct VST3 C99 Adapter (`shims/vst3/vst3_adapter.c`)**:
   - Uses `steinbergmedia/vst3_c_api.h` (**BSD-3-Clause**, generated from **VST3 SDK `v3.8.1+`**!) — zero C++ compiler, zero `vst3_public_sdk` bloat (~150–300 KB total plugin binary!).
   - Implements a `SingleComponentEffect`-equivalent C struct (explicitly reporting `!kDistributable` and `getControllerClassId() == kNotImplemented` for Cubase/Nuendo compliance!) embedding secondary COM vtable subobjects (`IComponent`, `IAudioProcessor`, `IEditController`, `IUnitInfo`, `IMidiMapping`, **SDK `3.8.1+` Mapped MIDI 2.0 `IMidiMapping2` (`Midi2Controller` ABI fixed!) & `IMidiLearn2`** — note: controller-to-parameter mapping only, as VST3 `Event` has no raw general UMP carrier!, `IProcessContextRequirements`, `INoteExpressionController`, `Event::kDataEvent` SysEx, `IPlugView`, `IPlugViewContentScaleSupport`, `IComponentHandler3` right-click host context menus via `popup_context_menu`, `IComponentHandler::restartComponent(kParamTitlesChanged | kLatencyChanged)` via `rescan_params`, Linux `IRunLoop`, and SDK 3.8.0 `IWaylandFrame` preview) with exact `offsetof` container-of thunks, Win32 `__stdcall` (`SMTG_STDMETHODCALLTYPE`), platform-conditional `SMTG_INLINE_UID` byte order, and exact Win32 vs Unix `tresult` codes.
   - Wires `ProcessSetup.processMode == kOffline` -> `blood_dsp_v1_set_render_mode(1)` + `BLOOD_PROCESS_OFFLINE`; replicates Studio One's multi-out `kMain` bus-type quirk so all aux outputs of `NineOhNine` appear in Studio One's mixer; handles multi-plugin `--suite` (`Classes[0..N-1]` in `moduleinfo.json`) directly from `BloodPluginDescV1` without invoking C++ `moduleinfotool`.
   - Sample-accurate `IParamValueQueue` event sorting merged directly into `BloodEventV1[]` (handling 0-sample flush and 1-sample blocks); strict COM `addRef`/`release` refcount unit tests ensuring zero shutdown leak warnings in `pluginval` / `vst-host`.
2. **Direct AUv2 C99 + Minimal Obj-C Adapter (`shims/auv2/auv2_adapter.c`)**:
   - Modeled on `CPLUG`'s pure-C `AudioComponentPlugInInterface` dispatch table (`Open`/`Close`/`Lookup`, emitting indexed factory entry points `0..N-1` for multi-plugin `--suite` bundles) + runtime `objc_allocateClassPair` `AUCocoaUIBase` view factory (zero C++ `AudioUnitSDK` dependency!).
   - Full `kAudioUnitProperty_ElementCount` multi-bus support (sidechain `4->2`, multi-out `0->12`, hybrid `aumu`/`aumf`), exact `AUChannelInfo` negotiation, `AudioUnitParameterEvent` immediate + linear ramp forwarding (`BLOOD_EVT_PARAM_RAMP`), **full native MIDI 2.0 UMP via `kMusicDeviceMIDIEventListSelect` (`0x0107`) + `kAudioUnitProperty_AudioUnitMIDIProtocol` (`64`, `kMIDIProtocol_2_0`) + `HostMIDIProtocol` (`65`) + `MIDIOutputEventListCallback` (`63`) + `MIDIOutputBufferSizeHint` (`66`)** (with exact `sampleOffset = inOffsetSampleFrame + packet.timeStamp`), **`kAudioUnitProperty_OfflineRender` (`37`)** -> `blood_dsp_v1_set_render_mode()` + `BLOOD_PROCESS_OFFLINE` forwarding (closing `clap-wrapper`'s AUv2 offline gap!), and clean `auval -strict -stress -real-time-safety` compliance.

---

## 8. OS Packaging, Blood `0.0.26` Linkage & Distribution Matrix

Blood `0.0.26`'s (`#26b18274`) verified target matrix (`02-blood-language-capabilities.md` §1.4 & §7.2; `06-web-audio-and-wasm.md` §2) dictates exact per-target linkage rules:

> [!WARNING]
> **Blood `0.0.26` `BLOOD_CC` Compiler Pin (Clang `23.1.1` Miscompile Warning):** Blood `0.0.26` explicitly warns against **Clang `23.1.1`** due to an LLVM loop-vectorization miscompile affecting compiled DSP loops. All local developer environments and CI pipelines MUST pin **`BLOOD_CC`** to **Clang 22** (e.g., `/opt/homebrew/opt/llvm@22/bin/clang` on macOS) or **Clang `23.1.8+`** for both native C shims and `wasm32-unknown` builds.

### 8.1 Blood `0.0.26` Linkage Strategy per Target

| Target Triple | `--emit staticlib` | `--emit cdylib` | Exact Packaging Linkage Strategy (Today in `0.0.26`) | Compiler Env Flags |
| :--- | :--- | :--- | :--- | :--- |
| **`macos-arm64`** | **Supported** | **Supported** (~132 KB) | **Single-binary static link** (`libblood.a` linked directly into `clap_shim` / `clap-wrapper` / `lv2_adapter`), OR unified sibling-`cdylib` when producing Universal2 desktop bundles. | `MACOSX_DEPLOYMENT_TARGET=14.4`, `BLOOD_CC=<clang-22\|23.1.8+>`, `--rt-prefix <slug>` |
| **`macos-x64`** | **Refused** | **Supported** (~122 KB) | **Sibling `cdylib` inside bundle**: `lipo` creates Universal2 `Contents/MacOS/lib<slug>_core.dylib` (~260 KB) + Universal2 thin C/C++ entry binary linking `@loader_path/lib<slug>_core.dylib`! Works identically across `.clap`, `.vst3`, `.component`, `.lv2`, and `.app`! | `MACOSX_DEPLOYMENT_TARGET=14.4`, `BLOOD_CC=<clang-22\|23.1.8+>`, `BLOOD_CPU=generic`, `--rt-prefix <slug>` |
| **`ios-arm64`** | **Supported** | N/A | **Mandatory static link** (`STATICALLY_LINKED_CLAP_ENTRY=1`) into AUv3 `.appex` inside `.app` (iOS forbids `dlopen` of unsigned/external dylibs). | `BLOOD_IOS_SDK`, `BLOOD_CC=<clang-22\|23.1.8+>`, `--rt-prefix <slug>` |
| **`linux-x64` / `linux-arm64`** | **Supported** | **Supported** | **Single-binary static link** into `.clap` (single `.so`), `.vst3/Contents/<arch>-linux/*.so`, `.lv2/*.so`, and Standalone! | `BLOOD_CC=<clang-22\|23.1.8+>`, `BLOOD_CPU=generic` (on x64), `--rt-prefix <slug>` |
| **`windows-x64`** *(experimental)* | **Refused** | **Supported** | **Directory bundles (`.vst3`, `.lv2`, Standalone)**: place `<slug>_core.dll` beside the thin C/C++ entry binary inside `Contents/x86_64-win/` (or `.lv2/`), loaded via `LoadLibraryW` relative to `GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS)` (never relying on `%PATH%`!). **Windows `.clap`**: place `<slug>.clap` + `<slug>_core.dll` in `%COMMONPROGRAMFILES%\CLAP\<Vendor>\<Plugin>\` (CLAP spec mandates recursive directory scanning of `CLAP_PATH`!) and load `<slug>_core.dll` by module-relative path in `clap_entry.init(plugin_path)` — switches seamlessly to single-file `.clap` once upstream Blood lands `windows-x64` `staticlib`! | `BLOOD_CPU=generic`, MSVC toolchain (zero MinGW-w64!), `--rt-prefix <slug>` |
| **`wasm32-unknown`** *(bare, NOT `wasip1`)* | Refused *(not needed!)* | **Verified** (`7,737 B` w/ `pkg/audio` `caps: []`; `3,401 B` WCLAP32; **0 imports**) | **`--formats wasm` / `--formats wam2`**: zero-import `dsp.wasm` + lazy main-thread `ui.wasm` (`blood_dsp_ui_cpu`) + self-contained single-file `worklet.js` + `index.js` (+ `descriptor.json` for WAM2). **`--formats wclap`**: `--emit cdylib` compiles `clap_entry_shim.c` directly into `module.wasm` via `BLOOD_WASM_LD` (`--export=clap_entry --export=malloc --export-table --growable-table [--max-memory=268435456]`). | `BLOOD_CC` (Clang 22 / 23.1.8+, e.g. `/opt/homebrew/opt/llvm@22/bin/clang`) + `BLOOD_WASM_LD` (`wasm-ld`); SIMD128 default (opt-out: `BLOOD_CPU=-mno-simd128`) |

### 8.2 Canonical Bundle Directory Trees & Install Paths

```text
# macOS Universal2 (arm64 + x86_64, LSMinimumSystemVersion = 14.4, staging dir: output/)
MyPlugin.clap/
  Contents/Info.plist                       # CFBundlePackageType = BNDL
  Contents/MacOS/MyPlugin                   # Universal2 clap_entry_shim (links @loader_path/libmyplugin_core.dylib)
  Contents/MacOS/libmyplugin_core.dylib     # Universal2 Blood cdylib (~260 KB)

MyPlugin.vst3/
  Contents/Info.plist
  Contents/MacOS/MyPlugin                   # Universal2 clap-wrapper VST3 (or Phase 2 C99 VST3)
  Contents/MacOS/libmyplugin_core.dylib     # Universal2 Blood cdylib
  Contents/Resources/moduleinfo.json        # JSON5: Classes[0..N-1] (multi-plugin --suite; valid codesign path)

MyPlugin.component/                         # AUv2
  Contents/Info.plist                       # AudioComponents[0..N-1] {Vendor: Name, type, subt, manu, sandboxSafe=true} (NO resourceUsage!)
  Contents/MacOS/MyPlugin                   # Universal2 clap-wrapper AUv2 (or Phase 2 C99 AUv2)
  Contents/MacOS/libmyplugin_core.dylib

MyPlugin.lv2/
  manifest.ttl                              # Auto-generated by `blood-dsp bundle --formats lv2 [--suite]`
  MyPlugin.ttl                              # (or Plugin0.ttl .. PluginN-1.ttl for --suite) verified by sord_validate & lv2lint
  MyPlugin.dylib                            # Universal2 LV2 C shim
  libmyplugin_core.dylib                    # Universal2 Blood cdylib

MyPlugin.app/                               # Standalone + AUv3 Container (M6)
  Contents/MacOS/MyPlugin
  Contents/PlugIns/MyPluginAUv3.appex/      # Static arm64 (+ x64 when staticlib lands), child bundle ID + App Group

# Windows x64 (MSVC native — zero MinGW-w64)
MyPlugin.vst3/Contents/x86_64-win/{MyPlugin.vst3, myplugin_core.dll}
MyPlugin.vst3/Contents/Resources/moduleinfo.json       # Classes[0..N-1] for --suite
MyPlugin.lv2/{manifest.ttl, MyPlugin.ttl, MyPlugin.dll, myplugin_core.dll}
<Vendor>/MyPlugin/{MyPlugin.clap, myplugin_core.dll}   # Loaded via plugin_path in clap_entry.init()

# Linux x64 / arm64 (single-binary staticlib!)
MyPlugin.clap                               # Single ELF .so
MyPlugin.vst3/Contents/x86_64-linux/MyPlugin.so + Contents/Resources/moduleinfo.json
MyPlugin.lv2/{manifest.ttl, MyPlugin.ttl, MyPlugin.so}

# Web / WebAssembly (wasm32-unknown, 0 imports, SIMD128)
output/<plugin>/wasm/                       # --formats wasm (Standalone AudioWorklet ESM / NPM)
  index.js, index.d.ts, worklet.js, dsp.wasm, ui.wasm, plugin-meta.json
output/<plugin>/wam2/                       # --formats wam2 (WAM 2.0 CDN / Web DAW bundle)
  descriptor.json, index.js, worklet.js, dsp.wasm, ui.wasm, thumbnail.png
output/<plugin>/wclap/                      # --formats wclap (WCLAP32 browser + wclap-bridge DAW bundle)
  MyPlugin.wclap/{module.wasm, ui/index.html, ui/ui.wasm} + MyPlugin.wclap.tar.gz
```

- **Code Signing & Notarization (macOS)**: Sign inner `lib<slug>_core.dylib` first with `--options runtime --timestamp`, then outer `.clap`/`.vst3`/`.component`/`.lv2`/`.app`, verify with `codesign --verify --deep --strict`, notarize via `xcrun notarytool submit --wait`, and staple. Never place `moduleinfo.json` directly in `Contents/` (always `Contents/Resources/`).
- **Release Distribution Installers (`blood-dsp package --installer pkg|dmg|inno|msi|deb|rpm|tarball`)**: Staged bundles in `output/` feed end-user release packaging across all three desktop OSes — macOS per-format selectable `.pkg` (`pkgbuild` + `productbuild` + `productsign`) & `.dmg`, Windows Inno Setup / WiX `.msi` with Authenticode signing of DLLs/bundles/installer, and Linux `.deb` / `.rpm` / `.tar.zst` with SHA-256 checksums & SBOM (full CLI specification and tag-verified GitHub Actions release template in `03-gui-tooling-and-testing.md` §8.1 & §9.3).

---

## 9. Empirical DPF Bug Resolution & Consolidated DAW Quirk Matrices

### 9.1 Target Architectural Fixes & Acceptance Gates: All 15 Empirical DPF Bugs

Every empirical bug documented across Helge's 6 production plugins in `docs/research/01-local-plugins-audit.md` §8.1 maps below to its **planned structural fix and mandatory automated acceptance gate** (treated as acceptance criteria verified progressively across `M0`–`M5` with preserved in-repo fixtures, not pre-claimed passes!):

| # | Empirical DPF Failure (`01-local-plugins-audit.md` §8.1) | Target Structural Fix in Blood DSP | Owner Layer | Mandatory Automated Acceptance Gate |
| :--- | :--- | :--- | :--- | :--- |
| **1** | **VST3 Automation**: drops mid-block offsets, drops `nframes == 0` flush, controller overwrites processor cache, 7-bit pitchbend `step_count=127` / `/16384` scaling error | Sample-sorted `BloodEventV1[]` event queue processed per sub-block inside `blood_dsp_v1_process()`; explicit `frames_count == 0` flush path; single canonical atomic param store (no split cache overwrite); full 14-bit / floating-point pitchbend (`IMidiMapping` + CLAP `NOTE_EXPRESSION_TUNING`); **tracked patch in `shims/clap_wrapper/patches/` fixing `clap-wrapper` v0.14.0's `getPoint(nums - 1)` truncation bug so every intermediate `IParamValueQueue` point is preserved!** | `blood_dsp_cabi` + `shims/clap_wrapper/patches/` (P1) / `shims/vst3` (P2) | `pluginval --strictness-level 10`, ported `../awakth/tests/vst3_host.cpp` (frames `0, 64, 128` dip + simultaneous note test on packaged `.vst3` in `M1`!) |
| **2** | **VST3 Param Text/Units**: no `valueToString` / `stringToValue` / physical plain conversion; JUCE `pedalboard` snapping | `blood_dsp_v1_param_format()` & `blood_dsp_v1_param_parse()` backed by `blood_dsp_params` bijective curves + unit formatting wired directly to CLAP `value_to_text`/`text_to_value` (forwarded by `clap-wrapper` to VST3 `IEditController::getParamStringByValue`/`getParamValueByString`/`normalizedParamToPlain`). | `blood_dsp_params` + `shims/clap_entry` | `clap-validator`, `vst3 validator`, `host_check.py` / `../vst-host` |
| **3** | **VST3 & AU Tail**: hardcoded `getTailSamples() { return 0; }`, no dynamic or infinite tail API | First-class `blood_dsp_v1_tail_samples() -> u32` (`UINT32_MAX` = infinite) wired to `clap.tail` -> `clap-wrapper` VST3 `getTailSamples()` (`kInfiniteTail`) & AUv2 `kAudioUnitProperty_TailTime` (`DBL_MAX` / finite seconds). | `blood_dsp_plugin` + `shims/clap_entry` | `clap-validator`, `vst3 validator`, `auval -strict` |
| **4** | **VST3 MIDI Program Change**: asserts on `cc == 130` query in `getMidiControllerAssignment` | `clap-wrapper` & Phase 2 `vst3_adapter.c` handle `kCountCtrlNumber` (`0..129`) bounds explicitly and return `kResultFalse` gracefully for out-of-range controller numbers (never asserting!). | `shims/clap_wrapper` (P1) / `shims/vst3` (P2) | `vst3 validator`, `pluginval` level 10 |
| **5** | **VST3 Shutdown Leak Warnings**: unreleased processor/controller refs until module unload | Clean COM refcount lifecycle in `clap-wrapper` (`SingleComponentEffect`) and Phase 2 `vst3_adapter.c` + strict main-thread `blood_dsp_v1_destroy()` (`try_box_drop` / `try_box_into_inner`, plus same-thread `unstrand_after_trap` recovery after traps) verified leak-free. | `blood_dsp_cabi` + `shims/clap_wrapper` | `pluginval --strictness-level 10`, `../vst-host` leak check, separate `blood test --asan` + 20-cycle trap/destroy/recreate stress test |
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

### 9.2 Consolidated DAW Quirk Matrix

| DAW | Empirical Host Quirks & Traps | Blood DSP Structural Mitigation | Owner Layer |
| :--- | :--- | :--- | :--- |
| **Ableton Live** | Auto-exposes only the **first 128 parameters** in Device View; emits ~8-sample automation bursts; **strips SysEx** on MIDI tracks; **rejects 0-audio-bus VST3** plugins (`0->0` MIDI FX). | Order the top 128 primary musical parameters first in `BloodParamDescV1[]`; sample-accurate sub-block splitting + per-param smoothing handles 8-sample bursts; HW editors bypass host via `shims/midi_hw/` (`SysExRoutingDefaults`); opt-in dummy passthrough stereo bus for VST3 `0->0` plugins. | `blood_dsp_params` + `shims/midi_hw/` + `shims/clap_wrapper` |
| **Logic Pro / GarageBand** | Requires `"Vendor: PluginName"` colon convention in `Info.plist`; aggressive `AudioComponentRegistrar` caching; AUv2 automation lanes break if parameter indices shift; severe open-time scaling wall above ~1,000 AU params (`11,606` -> `596 ms` warm); **`aumu` ignores `MIDIOutputCallback`**; **GarageBand strips unconnected sidechain aux buses**. | Bundler enforces `"Vendor: Name"` plist format; `blood-dsp install` flushes `AudioComponentRegistrar`; `clap.plugin-auv2-param-ordering/0` sorts stably by `(au_order_rank, id)`; tiered ~250–500 host params (**`<5 ms` target, `<15 ms` CI gate, `<50 ms` hard fail**); `shims/midi_hw/` inside `aumu`/`aumf`; null/unconnected aux input treated as silence. | `tools/cli` + `shims/clap_entry` + `shims/midi_hw/` |
| **Cubase / Nuendo** | Strict `process(numSamples == 0)` parameter flush calls; `SingleComponentEffect` requires **`!kDistributable`** and **`getControllerClassId() == kNotImplemented`**; default Preferences filter out SysEx; expects native `IComponentHandler3` right-click automation context menus. | Explicit `frames_count == 0` flush path in `blood_dsp_v1_process()` / `flush()`; `SingleComponentEffect` flags enforced in `clap-wrapper` & Phase 2 `shims/vst3/`; HW SysEx routes via `shims/midi_hw/`; `BloodHostCallbacksV1.popup_context_menu` wired to `IComponentHandler3` (M6). | `blood_dsp_cabi` + `shims/clap_wrapper` / `shims/vst3/` |
| **FL Studio** | **Signed 32-bit `ParamID` bug** (`id >= 0x80000000` corrupts automation/MIDI linking!); sends **variable non-power-of-2 block sizes** (`1, 7, 31, 93, 187`, changing every callback!). | `BloodParamDescV1.id` strictly enforced `< 0x8000_0000` (31-bit invariant checked at bundle time); zero power-of-2 or min-block assumptions across `blood_dsp_core` (scalar tail loop after SIMD4 chunks + prime-block null CI tests). | `blood_dsp_params` + `blood_dsp_core` + `tools/cli` |
| **Studio One** | Strict thread-affinity checks on parameter/UI callbacks; **multi-out VST3 `kMain` bus-type quirk** (hides aux output buses declared `kAux` on some multi-out instruments unless exposed as `kMain`). | Two-handle `std.hot` split + CLAP/VST3 thread-check assertions; host-aware/configurable multi-out bus type (`kMain`) replicated in `clap-wrapper` and Phase 2 `shims/vst3/` so all 12 outputs of `NineOhNine` appear cleanly. | `blood_dsp_cabi` + `shims/clap_wrapper` / `shims/vst3/` |
| **Bitwig Studio** | **Out-of-process plugin sandboxing** breaks any direct Audio↔UI shared pointer (e.g. LV2 `instanceAccess` / `WANT_DIRECT_ACCESS`); exercises full native CLAP surface (poly-mod, `context-menu/1`, `remote-controls/2`, `preset-discovery-factory/2`, `tuning/2`, `thread-pool`). | Zero direct-pointer shortcuts anywhere (all Audio↔UI telemetry flows over `TelemetryBus` / LV2 Atom ports); full native CLAP `1.2.11` extension suite wired directly in `shims/clap_entry/`. | `shims/clap_entry/` + `shims/lv2/` + `blood_dsp_ui` |
| **REAPER** | Extremely permissive host (accepts out-of-spec thread calls, relaxed state/latency transitions, arbitrary block sizes) -> **never treat REAPER success as proof of spec compliance**; supports `clap.preset-discovery-factory/2`, `clap.tuning/2`, and optional `IReaperUIEmbedInterface` inline mixer-strip UIs. | Always gate CI on strict validators (`clap-validator`, `pluginval --strictness-level 10`, `auval -strict`, `lv2lint -Ewarn`) rather than REAPER alone; optional `IReaperUIEmbedInterface` hook reserved for Phase 2 UI mini-view embedding. | `tools/cli` CI + `shims/clap_entry/` |

---

## 10. Milestone Deliverables & Validation Gates (`M0`–`M6`)

| Milestone | ABI, Format, Web/WASM & Direct-MIDI Deliverables | Mandatory Automated Validation Gates |
| :--- | :--- | :--- |
| **`M0`** *(Foundation Spike — Locks `blood_dsp_v1`)* | Finalize **provisional `blood_dsp_v1.h`** (non-zero `BLOOD_OK = 1` contract, target-width `BloodIn/Out{F32,F64}ChanV1`, `event_transports[]`, `sysex_size: u32` + `out_sysex_arena`, `unstrand_after_trap`); build `blood_dsp_cabi` + generated FFI entry package (`target/entry/package.blood`) using scoped `std.hot.try_with_box_mut` on compact `linear struct AudioState`, pairwise cross-channel aliasing, and `--rt-prefix`; build `blood_rt_guard.h` (external FTZ/DAZ + fault-latch) & `shims/clap_entry/clap_entry_shim.c` (post-success `g_init_count`); compile minimal heap-backed Gain plugin (`16,384`-elem `Vec<f32>`) on **Blood `0.0.26`** (Clang `22` / `23.1.8+` `BLOOD_CC`) to `.clap` (macOS Universal2 + Linux). | `clap-validator validate Gain.clap` passes 100% (incl. `state-buffered-streams`, 0/1-frame blocks); **full-path** `@budget(max_heap_allocs: 0)` + `0` `_free` (`malloc`/`free` interposition + `RTSan`) across lease+events+process+restore; **20/20 trap -> unstrand -> cross-thread destroy -> recreate** + failed-init retry + trapped-create tests with 2nd instance rendering; `_Static_assert(sizeof/offsetof)` verified on 64-bit & `wasm32`; separate `blood test --asan`, `--tsan`, `--ubsan` (never combined!) + `blood test --fuzz 5s`; `nm -gU` verifies clean prefixed exports. |
| **`M1`** *(Core Model + All 4 Formats + Wrapper Patches + WASM Guardrail)* | Wire `clapwrapper/{vst3,auv2}.h` extensions; integrate `shims/clap_wrapper/` (VST3 `3.8.1+` + AUv2 + `moduleinfo.json`) **with mandatory `shims/clap_wrapper/patches/`** (all VST3 `IParamValueQueue` points preserved + fixed `>= 256` active-note ring); implement direct `shims/lv2/` (pairwise cross-channel alias staging, accurate `rsz:minimumSize` framing budget, `state:threadSafeRestore` deferred) + `blood-dsp bundle --formats lv2` auto-`.ttl` generator; implement `shims/standalone/` (`miniaudio` + Apple `os_workgroup_join` + CoreMIDI/WinMIDI2/ALSA UMP + CLI offline runner); wire `blood_dsp_v1_set_render_mode()` (`BLOOD_PROCESS_OFFLINE`) & mid-session SR migration contract; integrate `blood_dsp_midi`; **add `Blood 0.0.26` `wasm32-unknown` (`pkg/audio` `caps: []`) compile + Node v22 golden parity CI guardrail**. | `clap-validator`, Steinberg `validator`, `pluginval --strictness-level 10`, **ported `../awakth/tests/vst3_host.cpp` (frames `0, 64, 128` automation dip + simultaneous note test on packaged `.vst3`!)**, `auval -v aufx ... -strict -stress 60 -real-time-safety`, `sord_validate`, `lv2lint -Ewarn`, 33-note & 2,049-event overflow stress test (0 allocs, 0 stuck notes), swapped-channel (`out[0]==in[1]`) & aliased-sidechain LV2 null test, mid-block frame-37 transport test, `65,535`/`65,536`/oversize SysEx test, SR-migration + offline-render tests, and Node v22 WASM 0-import / 0-growth parity check all green on macOS + Linux + Windows MSVC CI. |
| **`M2`** *(`Reverberb` & `ThreeOhThree`)* | Validate stereo FX (`2->2` + finite/dynamic tail + `-ffp-contract=off` reproducibility) and mono synth (`0->2` + MIDI + BBT transport) across all 4 formats + `shims/platform_view/` GUI embedding (`clap.gui`, VST3 `IPlugView`, AUv2 `AUCocoaUIBase`, LV2 `ui:*UI`), `clap.context-menu/1`, `clap.remote-controls/2`, Native Trap Fault-Latch -> non-modal UI fault banner recovery, and explicit per-product legacy DPF migration decision (side-by-side vs compatible replacement w/ pre-`BDSP` decoder). | All M1 validators + multi-plugin simultaneous load test (`Reverberb` + `ThreeOhThree` in one host verifying zero Obj-C or `--rt-prefix` collisions) + fault-latch silence/quarantine/reset verification + coherent preset-save snapshot test. |
| **`M3`** *(`PathogenFx`, `PathogenArp`, `--suite` & `--formats wasm`)* | Land **`shims/clap_wrapper/patches/` MIDI output / AUv2 SysEx / outgoing timestamp fixes** (or Phase 2 AUv2 for `PathogenArp`); validate `4->2` sidechain + fixed-rate resampling latency (`request_restart` -> `activate` -> `host_latency->changed`) and `0->0` MIDI-only note-effect (`aumi`, CLAP all 4 dialects + MIDI 1.0/UMP output, `blood_dsp_midi.sysex` codecs & host SysEx plumbing, LV2 MIDI Atom, Ableton-safe VST3 option, standalone preview synth); **validate Multi-Plugin Suite packaging (`blood-dsp bundle --suite` for `PathogenFx` + `PathogenArp` across CLAP/VST3/AUv2/LV2)**; **ship `--formats wasm` (Standalone `AudioWorklet` ESM + connected silent dummy output `numberOfOutputs: 1, outputChannelCount: [1]` for `0->0` MIDI-only plugins + dual SAB/`MessagePort` bridge + split `ui.wasm` canvas + WebMIDI `{ sysex: false }` default) + `blood-dsp preview --web`**. | `auval -strict` on `4->2` (`aufx`), `0->0` (`aumi`), and multi-component `--suite`; `clap-validator` latency & note-port suites; host-observed VST3/AUv2 MIDI output bytes & dual-timestamp test within one block; GarageBand unconnected-sidechain check; Playwright Chromium/WebKit `AudioWorklet` (`PathogenArp` preview-disabled in SAB & `MessagePort` modes verifying timestamped MIDI + silent audio) + Safari QWERTY smoke tests. |
| **`M4`** *(`NineOhNine`, `Spectral Afterimage` & `shims/midi_hw/`)* | Validate `0->12` multi-out drum machine across CLAP, VST3, LV2, **and AUv2** (closing DPF bug #10!) + `SmfWriter` `.mid` drag-out + legacy NineOhNine reopen/save/reopen fixture (if compatible replacement chosen); validate `[1,1]`/`[2,2]` negotiation + N=2048..8192 latency + infinite tail + out-of-range SR dry passthrough + `clap.thread-pool` cooperative fork-join (w/ sequential fallback) + SPSC UI commands + 160-band out-of-process-safe telemetry; **land full MPE + MIDI 2.0 UMP normalizer integration & `shims/midi_hw/` direct OS MIDI transport foundation** (CoreMIDI UMP / Win MIDI Services + WinMM / ALSA-PipeWire UMP / endpoint-atomic complete-message scheduling w/ Real-Time-only mid-SysEx interleaving / `host_time_ns` deadline + jitter reporting / `SysExRoutingDefaults` 4-flag anti-loop matrix). | `auval -strict` on `0->12` (`aumu`) and `[1,1]`/`[2,2]` (`aufx`); `lv2lint -Ewarn` on multi-out `pg:OutputGroup` + `rsz:minimumSize` + Atom telemetry; Bitwig OOP UI check; M2 Max 64-sample `os_workgroup_join` deadline test; `MidiHardware.FakeSynth` long-SysEx-with-Clock/Note/PitchBend byte-integrity & anti-loop tests + measured jitter report. |
| **`M5`** *(`Awakth`, `examples/virus_editor/`, `--formats wam2` & `--formats wclap`)* | Validate 189-param polyphonic synth (`Awakth`: CLAP per-`note_id` poly-mod w/ independent presence bit + `NOTE_END` on final unison subvoice only + `voice-info` + MPE + MIDI 2.0 UMP, VST3 `INoteExpressionController`, AUv2 `clap.plugin-auv2-param-ordering/0`, **`clap.tuning/2` + optional `shims/mts_esp/`**, **`clap.preset-discovery-factory/2`** + `.bdsp-preset`/clipboard exchange); **ship flagship hardware editor `examples/virus_editor/`** (`BLOOD_HW_INSTRUMENT_0_2` `aumu` + `BLOOD_HW_AUDIO_BRIDGE_2_2` `aumf`, `blood_dsp_hw` `caps: []` + desktop **`blood_dsp_hw_librarian`** `pkg/bsqlite` WAL librarian + local-installation write authorization + tiered parameter exposure w/ `rescan_params` dynamic macro titles at **`<5 ms` target**); **ship `--formats wam2` (WAM 2.0 `BloodWamProcessor` + `WamParameterInfo` curve/choices + `descriptor.json`) and `--formats wclap` (WCLAP32 via `BLOOD_WASM_LD` + iOS Safari `--max-memory` option)**. | `clap-validator fuzz -j4 -d10m`; `pluginval` level 10; `../vst-host` MPE/automation regression; `auval` warm open **`<15 ms` CI gate (`<5 ms` target, `<50 ms` hard fail)** on `virus_editor`; `MidiHardware.FakeVirus` imported-project / duplicate-name / hot-plug / headless-restore **zero-unexpected-write** test + real hardware / `Osirus` smoke test; WAM2 (`sequencer.party`/`wam-studio`) & Node v22 WCLAP32 two-bus nonzero-`constant_mask` `process()` + `browser-test-host`/`wclap-bridge` validation. |
| **`M6`** *(AUv3, Opt-In AAX, Installers, `clap.webview/3` & Phase 2 Direct Adapters)* | Ship `clap-wrapper` AUv3 (`.app` + `.appex`, macOS + iOS `arm64` staticlib + `CLAP_WINDOW_API_UIKIT`); ship **Opt-In Pro Tools AAX** (`BLOOD_AAX_SDK_DIR` BYO-SDK + `PageTable` XML) and **`blood-dsp package --installer pkg\|dmg\|inno\|msi\|deb\|rpm\|tarball`**; add `clap.webview/3` WCLAP GUI bundle; implement optional Phase 2 zero-C++ direct `shims/vst3/` (`vst3_c_api.h` + **VST3 `3.8.1+` Mapped MIDI 2.0 `IMidiMapping2`/`IMidiLearn2`** + `IComponentHandler3` + Studio One `kMain` multi-out + Wayland preview) and direct `shims/auv2/` (`AudioComponentPlugInInterface` + **native raw UMP via `kMusicDeviceMIDIEventListSelect`** + `OfflineRender`). | `auval -oop -strict` on AUv3; iOS Simulator/device AUv3 GarageBand/AUM load; signed/notarized `.pkg`/`.dmg` + `.msi`/`.deb` installer smoke tests; Phase 2 direct VST3 (mapped MIDI 2.0) & direct AUv2 (raw UMP) pass identical M1–M5 validator suites at `< 300 KB` universal2 footprint. |
