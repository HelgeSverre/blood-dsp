<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/blood-dsp-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/blood-dsp-light.svg">
  <img alt="Blood DSP" src="docs/assets/blood-dsp-light.svg" width="520">
</picture>

<br>

**Write an audio plugin once in Blood. Ship CLAP, VST3, AUv2/AUv3, LV2, Standalone, WAM 2.0, and WCLAP32 — with zero C++, zero OpenGL, and compile-checked real-time safety.**

<p>
  <a href="docs/plans/00-blood-dsp-master-plan.md"><img src="https://img.shields.io/badge/status-active%20development-16a34a?style=flat" alt="Status: Active Development"></a>
  <a href="https://github.com/anomalyco/blood"><img src="https://img.shields.io/badge/Blood-0.0.26-dc1f3a?style=flat" alt="Blood 0.0.26"></a>
  <a href="#license"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat" alt="License: MIT"></a>
  <br>
  <img src="https://img.shields.io/badge/CLAP-1.2-1f2937?style=flat" alt="CLAP 1.2">
  <img src="https://img.shields.io/badge/VST3-3.8.1%2B-1f2937?style=flat" alt="VST3 3.8.1+">
  <img src="https://img.shields.io/badge/Audio%20Unit-AUv2%20%7C%20AUv3-1f2937?style=flat" alt="AUv2 / AUv3">
  <img src="https://img.shields.io/badge/LV2-1.18%20(auto%20.ttl)-1f2937?style=flat" alt="LV2 1.18">
  <img src="https://img.shields.io/badge/Web-AudioWorklet%20%7C%20WAM%202.0%20%7C%20WCLAP32-1f2937?style=flat" alt="Web AudioWorklet / WAM 2.0 / WCLAP32">
  <img src="https://img.shields.io/badge/MIDI-1.0%20%7C%20MPE%20%7C%202.0%20UMP%20%7C%20SysEx-dc1f3a?style=flat" alt="MIDI 1.0, MPE, MIDI 2.0 UMP, SysEx">
</p>

[Quick Start](#quick-start) · [Formats](#supported-formats--targets) · [Real-Time Safety](#4-layer-real-time-safety) · [DSP Stdlib](#dsp-standard-library) · [MIDI 2.0 & SysEx](#midi-10-mpe-midi-20--sysex-hardware-editors) · [Web & WASM](#web-audio--webassembly) · [GUI & CLI](#native--browser-gui) · [Comparisons](#framework-comparison) · [Plans & Research](#architecture-plans--research)

</div>

> [!NOTE]
> **Working Implementation (Blood `0.0.26`):** Blood DSP ships **12 pure-Blood framework packages** (incl. `blood_dsp_ui_gpu` & `blood_dsp_ui.a11y`) and **9 multi-format reference bundles (10 plugins total)** with **9 full 2× Retina `Canvas2D` GUIs** (`Bloody` w/ `BLD2` state recall & coalesced `Cmd+Z` Undo/Redo, 38-module `Rack` modular sandbox w/ 8 KB `rt-blob` live web telemetry, 100%-parity `Awakth`, `JT-4000 Micro`, `Reverberb`, `NineOhNine`, `PathogenFx`, `PathogenArp`, and `SpectralAfterimage`), compiling to **CLAP (`CLAP_EXT_CONTEXT_MENU`, `CLAP_EXT_TUNING`, `CLAP_EXT_THREAD_POOL`), VST3, AUv2, out-of-process macOS AUv3 (`auval -oop -strict`) & real iOS/iPadOS `arm64` AUv3 (`iPhoneOS26.2.sdk` + UIKit `AUViewController` + touch/Retina Canvas2D view), LV2 (with pure out-of-process `ui:CocoaUI`), macOS Standalone, WAM 2.0, and zero-import WCLAP32**, with **live hardware-accelerated macOS Metal GPU rendering by default** (`CAMetalLayer` w/ automatic CoreGraphics fallback via `BLOOD_UI_BACKEND=cg`; `1` draw call, `1.12–3.35 ms` @ 2× Retina across `Awakth`, `Bloody`, and 4,411-instance `Rack` — `16×–37×` faster than CoreGraphics), **native macOS `NSAccessibility` + WCAG 2.1 AA palettes + Web Semantic ARIA mirror**, **bidirectional `UI → DAW` automation gestures**, **proportional `0.6×–1.6×` GUI zoom**, **Ubuntu 24.04 Docker-verified Linux X11/Cairo/Pango** & **Windows Direct2D/DirectWrite** native GUI backends, **zero-FFI `blood-dsp new` + auto-entry `blood-dsp bundle` + `blood-dsp bench` + `blood-dsp auv3 --ios` + `blood-dsp doctor` (14/14 PASS)** + verified macOS `.tar.gz`/`.pkg`/`.dmg` release installers (36 bundles each), and **Phase-2 zero-C++ Direct C11 VST3 3.8.1+ (`moduleinfo.json`, multi-bus, multi-plugin factory, outgoing MIDI, `IPlugView` + `beginEdit/performEdit/endEdit` + zoom, `IMidiMapping2`, `pluginval` L10) & AUv2 (`aumu`/`aufx` UMP + SysEx + native `AUCocoaUIBase` + `AUEventListener` gestures, `auval -strict`) shims** — backed by **580 passing workspace tests** (`--release`, ASan, TSan, UBSan, 199k VM fuzz cases), **0 RT-safety lint violations across all 18 pure packages**, **10/10 passing audio quality / ITU-R BS.1770-4 LUFS / True-Peak / CPU benchmarks** ([docs/reports/audio-benchmark.md](docs/reports/audio-benchmark.md)), strict validator passes (`clap-validator`, `pluginval` L10, `auval -strict`, `sord_validate`, `lv2lint -Ewarn`), 9-tab Chromium Playwright verification (`just web-demo`), and **live Metal GPU + `NSAccessibility` DAW verification in Bitwig Studio, Ableton Live 12, and FL Studio 2026**.

---

## Why Blood DSP?

Building cross-format audio plugins usually forces a painful trade-off: **C++ frameworks** with copyleft/paid licenses, slow builds, OpenGL driver crashes, and silent memory bugs — or **Rust frameworks** fighting lifetime/aliasing friction without native AUv2/LV2/Web targets.

**Blood DSP** is a batteries-included, 100% permissively licensed audio plugin framework and DSP standard library built natively in Anomaly's **[Blood](https://github.com/anomalyco/blood)** programming language:

- **One codebase, 9 shipping targets (plus multi-plugin suites):** Compile a single pure-Blood (`caps: []`) plugin — or multi-plugin suite like `PathogenFx` + `PathogenArp` in one factory — into **CLAP**, **VST3**, **AUv2**, **AUv3** (macOS & iOS), **LV2** (with auto-generated `manifest.ttl` / `<plugin>.ttl`), **Standalone** (Live, Preview, Offscreen Capture, CLI), **AudioWorklet ESM**, **WAM 2.0**, and **WCLAP32** (plus opt-in Pro Tools **AAX** via `BLOOD_AAX_SDK_DIR`) — with zero per-format boilerplate.
- **4-layer real-time safety:** Blood's typed effects (`needs {}`) statically ban file I/O, syscalls, clocks, tasks, `Unsafe`, and hardware MIDI from `process()`. Blood's **`linear` (`?Discard`) types** make accidentally dropping/freeing heap assets on the audio thread a **compile error** (`linear_not_consumed`). Deterministic `@budget(max_heap_allocs: 0)` tests, `blood profile --alloc`, LLVM `RTSan`, and outer C-shim hardware FTZ/DAZ (`MXCSR 0x8040` / `FPCR.FZ`) close every remaining hole.
- **Tiny binaries & blistering SIMD:** Native LLVM `-O3` compiles 4-lane `simd<f32, 4>` DSP to zero-bounds-check 2×-unrolled ARM64 NEON (**1.07 ns/sample**) in **~260 KB Universal2** libraries. Bare `--target wasm32-unknown` compiles the same SIMD128 DSP to **6.4 KB gzipped** with **0 WASM imports** (**3.68 ns/sample** in V8) and **1.4 KB gzipped WCLAP32** — zero Emscripten or WASI-SDK required.
- **Full MIDI 1.0, MPE v1.0 & MIDI 2.0 (UMP) out of the box:** Every synth and MIDI processor gets Running Status, 14-bit CCs, RPN/NRPN, SMF `.mid` export, MPE dual-zone MCM & Note-Off latching, and 64-bit UMP `MT=0x4` (16-bit velocity, Pitch 7.9/7.25, 32-bit Per-Note Controllers & Per-Note Pitch Bend, `Detach`/`Reset`, exact `M2-115-U` Appendix-D scaling) unified into one sample-accurate event stream.
- **Built for Hardware Synth Editors & Librarians too:** Direct OS MIDI port transport (`service MidiHardware` over CoreMIDI UMP, Windows MIDI Services/WinMM, ALSA/PipeWire UMP, WebMIDI) bypasses DAW SysEx stripping, pairs with 6-byte-aligned DIN pacing, 30–60 Hz drag coalescing, 2-layer echo suppression, a first-party **`pkg/bsqlite` WAL + `pkg/fuzzy` Patch Librarian** (zero external `libsqlite.dylib`), and **100% cable-free CI testing** via `provide { MidiHardware.FakeSynth(...) }`.
- **Zero OpenGL, zero mandatory WebView bloat:** A pluggable `Editor<S>` trait defaults to a **Pure-Blood SIMD 2D software rasterizer** over decoupled `pkg/ui` `FrameBuffers` — opening in **<5 ms**, compiling natively with **MSVC** on Windows, isolating every multi-instance view with dynamic Objective-C/Win32 classes, rendering **bit-exact headless PNG screenshots** in CI, and compiling to a lazy-loaded browser **`ui.wasm`** for 100% pixel-identical desktop and web UIs.
- **Out-of-process-safe by design:** Lock-free `@align(128)` Apple-Silicon-safe SPSC rings, wait-free `TripleBuffer<T>` snapshots, and `AtomicF32` peak-hold meters work identically in-process, in Bitwig/AUv3 sandboxes, and across browser `AudioWorklet` boundaries (`SharedArrayBuffer` with automatic `MessagePort` fallback).
- **100% permissive licensing:** Licensed under the **MIT License**, built exclusively on MIT CLAP, MIT Steinberg VST3 SDK `3.8.1+`, Apache-2.0 Apple `AudioUnitSDK`, ISC LV2, MIT `clap-wrapper`, MIT WAM 2.0 / WCLAP, and clean-room/MIT DSP algorithms.

---

## Supported Formats & Targets

Every bus topology — stereo effects (`2→2`), flexible mono/stereo (`1→1`/`2→2`), sidechain (`4→2`), stereo synths (`0→2`), multi-out drum machines (`0→12`), MIDI-only processors (`0→0`), and hybrid hardware synth editors (`0→2` `aumu` / `2→2` `aumf` Audio+MIDI bridge) — works consistently across all targets:

| Target | CLI Flag | Platforms | Bundle / Artifact | MIDI / MPE / UMP / SysEx | GUI Backend | Automated Validator |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **CLAP 1.2.11** | `--formats clap` | macOS (Universal2), Linux (`x64`/`arm64`), Windows (`x64` MSVC) | `.clap` (bundle on macOS; DSO on Linux/Win) | Full CLAP + MIDI 1.0 + MPE + UMP `MIDI2` + SysEx + Poly-Mod | Native child view (`NSView`/`HWND`/`X11`) | `clap-validator` (multi-proc + fuzz) |
| **VST3 3.8.1+** | `--formats vst3` | macOS (Universal2), Linux, Windows (MSVC) | `.vst3` bundle + auto `moduleinfo.json` | Full Notes + `INoteExpression` + `IMidiMapping` (`IMidiMapping2` in Phase 2) + SysEx | Native child view | `pluginval` (L10), `validator`, `vst-host` |
| **Audio Unit v2** | `--formats auv2` | macOS (`arm64` / Universal2, macOS 14.4+) | `.component` + clean `sandboxSafe` `Info.plist` | Full MIDI 1.0 + MPE + UMP `MIDIEventList` + SysEx; full multi-out (`0→12`) & sidechain (`4→2`) | Dynamic `objc_allocateClassPair` `NSView` | `auval -strict -real-time-safety`, `pluginval` |
| **Audio Unit v3** | `--formats auv3` | macOS & iOS/iPadOS (`ios-arm64` staticlib) | `.app` + embedded `.appex` | Full `AURenderEventMIDIEventList` UMP + MPE + SysEx | `AUViewController` (AppKit / UIKit) | `auval -oop`, Xcode / Logic / GarageBand |
| **LV2 1.18.10** | `--formats lv2` | macOS, Linux, Windows | `.lv2/` + auto-generated `manifest.ttl` & `<plugin>.ttl` | Full `midi:MidiEvent` + MPE + SysEx (`rsz:minimumSize`) + Atom telemetry | `CocoaUI` / `WindowsUI` / `X11UI` + `idle` | `sord_validate`, `lv2lint -Ewarn`, `jalv` |
| **Standalone** | `--formats standalone` | macOS, Linux, Windows | `.app` / native binary (`Live`, `Preview`, `Capture`, `CLI`) | CoreMIDI UMP, Windows MIDI Services + WinMM, ALSA/PipeWire UMP, SMF `.mid` | Native top-level window + headless PNG | Offline golden WAV + PNG diff suite |
| **AudioWorklet ESM** | `--formats wasm` | Chrome, Firefox, Safari, Edge | `dsp.wasm` + lazy `ui.wasm` + `<8 KB` zero-GC JS | WebMIDI (MIDI 1.0 / MPE / SysEx) + Safari QWERTY fallback | Split `ui.wasm` → Shadow DOM `<canvas>` | Node v22 parity + Playwright (SAB + Port) |
| **WAM 2.0** | `--formats wam2` | WAM 2.0 hosts (`sequencer.party`, `wam-studio`, Amped) | Zero-GC `BloodWamProcessor` + auto `descriptor.json` | `wam-automation`, `wam-midi`, `wam-mpe`, `wam-sysex`, `wam-transport` | Shadow DOM `<canvas>` Web Component | WAM 2.0 host test + Playwright |
| **WCLAP32** | `--formats wclap` | Web (`openDAW`, `browser-test-host`) & Desktop (`wclap-bridge`) | `.wclap.wasm` / `.wclap.tar.gz` (0 imports!) | Full CLAP 4-dialect + Poly-Mod + UMP + SysEx | Optional `clap.webview/3` Canvas GUI | `wclap-bridge` + `clap-validator` |

---

## Quick Start

### 1. Build, Test & Launch Locally

```sh
# List all recipes (requires Blood 0.0.26 + Clang 22 via BLOOD_CC)
just

# Static RT-safety lint, workspace typecheck, and release + @budget(0) tests
just lint && just check && just test

# Build all plugins (CLAP, VST3, AUv2, LV2 + CocoaUI, Standalone) + Web (WAM 2.0 & WCLAP32)
just build && just build-web

# Install all bundles (CLAP, VST3, AUv2, LV2) into ~/Library/Audio/Plug-Ins/ for DAWs
just install

# Launch any of the interactive 2× Retina standalone apps
just bloody        # Bloody (B — Circulation Concept) 51-param Synth + Animated Angiogram
just rack          # Rack 38-module / 204-param Modular Synthesizer Sandbox
just jt4000        # Behringer JT-4000 / JT-4000M Micro Editor & Patch Librarian
just awakth        # Awakth 189-param Dual-Layer Supersaw Poly-Synth
just reverberb     # Reverberb Pop-Art KA-DOOOOM Morphing Plate Reverb
just nineohnine    # NineOhNine TR-909 Rhythm Composer + 48-pattern Sequencer
just pathogen-fx   # Pathogen | FX 7-unit 46.875 kHz Multi-FX
just pathogen-arp  # Pathogen | ARP 64-pattern MIDI Arpeggiator
just spectral      # Spectral Afterimage STFT Freeze/Warp Waterfall

# Or launch all 9 zero-import WASM GUIs live in your browser (WebAudio SAB + WebMIDI + ARIA + .syx)
just web-demo

# Run the portfolio LUFS / True-Peak / DC / CPU audio benchmark suite
python3 tools/blood_dsp_cli.py bench --markdown docs/reports/audio-benchmark.md

# Cross-compile a real iOS/iPadOS arm64 AUv3 (.appex + host .app)
python3 tools/blood_dsp_cli.py auv3 --ios --name Bloody --slug bloody --rt-prefix bloodbdy --manifest examples/bloody/plugin.json --subtype Bldy

# Check your toolchain & validators
python3 tools/blood_dsp_cli.py doctor

# Scaffold a zero-FFI pure-Blood (`caps: []`) plugin & bundle all 7 formats automatically
python3 tools/blood_dsp_cli.py new blood-plate --archetype fx --dir /tmp/my-plugins
python3 tools/blood_dsp_cli.py bundle /tmp/my-plugins/blood_plate --formats direct-vst3,direct-auv2,lv2,wasm,wam2,wclap,standalone --out-dir /tmp/out
```

### 2. Write Your Plugin Once in Blood

Blood DSP splits every plugin into three explicit domains — **`PluginShared`** (thread-safe metadata/atomics), **`AudioProcessor<S>`** (exclusive audio-thread DSP with `needs {}`), and **`MainThread<S, P: ?Discard>`** (lifecycle, state, presets) — plus an optional **`Editor<S>`**:

```blood
namespace example.blood_plate

const PARAM_MIX: u32     = 0
const PARAM_DECAY: u32   = 1
const PARAM_DAMPING: u32 = 2
const PARAM_BYPASS: u32  = 3

// 1. Thread-safe shared state (atomic params + lock-free peak meters)
pub struct PlateShared {
    pub params: blood_dsp_params.ParamStore
    pub peak_l: blood_dsp_core.rt_sync.AtomicF32
    pub peak_r: blood_dsp_core.rt_sync.AtomicF32
}

impl blood_dsp_plugin.PluginShared for PlateShared {
    fn meta() -> blood_dsp_plugin.PluginMeta {
        blood_dsp_plugin.PluginMeta {
            id: "dev.blooddsp.example.plate",
            name: "BloodPlate",
            vendor: "Blood DSP",
            version: "1.0.0",
            vst3_cid: b"BLDPLT0000000001",
            au_type: b"aufx", au_subtype: b"BPlt", au_manufacturer: b"Blds",
            lv2_uri: "https://blood-dsp.dev/plugins/blood-plate",
            category: .AudioEffect,
        }
    }

    fn bus_layout() -> blood_dsp_plugin.BusLayout {
        blood_dsp_plugin.BusLayout {
            inputs:  [blood_dsp_plugin.BusSpec { name: "Main In",  channels: 2, role: .Main }],
            outputs: [blood_dsp_plugin.BusSpec { name: "Main Out", channels: 2, role: .Main }],
            extra_layouts: [(1u32, 1u32)], // Flexible mono & stereo across ALL formats
            midi_in: false, midi_out: false, supports_in_place: true,
        }
    }

    fn param_specs() -> Vec<blood_dsp_params.ParamSpec> {
        [
            blood_dsp_params.ParamSpec { id: PARAM_MIX,     symbol: "mix",     name: "Mix",     group: "Output", min: 0.0,   max: 1.0,     default_plain: 0.35,   scale: .Linear,      unit: .Percent, scope: .Sound,   modulatable: true },
            blood_dsp_params.ParamSpec { id: PARAM_DECAY,   symbol: "decay",   name: "Decay",   group: "Tank",   min: 0.1,   max: 12.0,    default_plain: 2.4,    scale: .Logarithmic, unit: .Seconds, scope: .Sound,   modulatable: true },
            blood_dsp_params.ParamSpec { id: PARAM_DAMPING, symbol: "damping", name: "Damping", group: "Tank",   min: 400.0, max: 18000.0, default_plain: 6500.0, scale: .Logarithmic, unit: .Hertz,   scope: .Sound,   modulatable: true },
            blood_dsp_params.ParamSpec { id: PARAM_BYPASS,  symbol: "bypass",  name: "Bypass",  group: "Output", min: 0.0,   max: 1.0,     default_plain: 0.0,    scale: .Toggle,      unit: .None,    scope: .Routing, is_bypass: true },
        ]
    }
}

// 2. Linear heap asset: statically IMPOSSIBLE to drop or free on the audio thread!
// Destruction is gated behind module-private `ReaperCap`, constructible only off-RT.
pub linear struct PlateTankAsset { pub delay_mem: Vec<f32> }

pub fn reclaim_tank(_cap: blood_dsp_core.rt_sync.ReaperCap, move asset: PlateTankAsset) {
    let PlateTankAsset { delay_mem } = move asset
    let _ = move delay_mem // Freed safely off-RT on the MainThread / Worker Reaper
}

// 3. Exclusive audio-thread DSP (empty `needs {}`, empty `fails {}`)
pub struct PlateAudio {
    pub sample_rate: f64
    pub mix_smooth:  blood_dsp_params.Smoother
    pub bypass:      blood_dsp_core.SoftBypass
    pub plate:       blood_dsp_core.DattorroPlate
    pub tank:        PlateTankAsset
    pub incoming:    blood_dsp_core.rt_sync.SpscRx<PlateTankAsset>
    pub reaper:      blood_dsp_core.rt_sync.SpscTx<PlateTankAsset>
}

impl blood_dsp_plugin.AudioProcessor<PlateShared> for PlateAudio {
    fn prepare(mut proc: Self, cfg: blood_dsp_plugin.ProcessConfig) {
        proc.sample_rate = cfg.sample_rate
        proc.mix_smooth.prepare(cfg.sample_rate, 20.0f32)
        proc.bypass.prepare(cfg.sample_rate, 0u32)
        proc.plate.prepare(cfg.sample_rate)
    }

    fn reset(mut proc: Self)              { proc.plate.reset(); proc.mix_smooth.snap(0.35f32) }
    fn latency_samples(proc: Self) -> u32 { let _ = proc; 0u32 }
    fn tail_samples(proc: Self) -> u32    { (proc.sample_rate * 12.0).to_u32_sat() }

    fn process(
        mut proc: Self,
        shared: PlateShared,
        mut io: blood_dsp_core.AudioIo,
        events: [blood_dsp_core.Event],
        transport: blood_dsp_core.Transport,
    ) -> blood_dsp_plugin.ProcessStatus {
        let _ = transport

        // Wait-free linear hot-swap: omitting `reaper.commit(...)` is a compile error!
        if proc.reaper.has_space() {
            if proc.incoming.try_pop() is .Some(next_tank) {
                let old_tank = std.mem.replace(mut proc.tank, move next_tank)
                proc.reaper.commit(move old_tank)
            }
        }

        // O(1) dirty-bitmask check (skips scanning all parameters when idle)
        if shared.params.take_dirty_mask(0u64) != 0u64 {
            proc.mix_smooth.set_target(shared.params.get_f32(PARAM_MIX))
            proc.plate.set_decay(shared.params.get_f32(PARAM_DECAY))
            proc.plate.set_damping(shared.params.get_f32(PARAM_DAMPING))
            proc.bypass.set_bypassed(shared.params.get_bool(PARAM_BYPASS))
        }

        // Sample-accurate event-sliced rendering in <= 64-sample sub-blocks
        let peak_l = 0.0f32
        let peak_r = 0.0f32
        let cursor: u32 = 0
        let total = io.frames()
        for ev in events {
            let stop = std.num.min(ev.sample_offset, total)
            if stop > cursor {
                let (pl, pr) = proc.plate.process_slice(mut io, cursor, stop, mut proc.mix_smooth, mut proc.bypass)
                peak_l = std.f32.max(peak_l, pl)
                peak_r = std.f32.max(peak_r, pr)
                cursor = stop
            }
            if ev.param_id == PARAM_MIX { proc.mix_smooth.set_target(ev.value.to_f32()) }
        }
        if cursor < total {
            let (pl, pr) = proc.plate.process_slice(mut io, cursor, total, mut proc.mix_smooth, mut proc.bypass)
            peak_l = std.f32.max(peak_l, pl)
            peak_r = std.f32.max(peak_r, pr)
        }

        shared.peak_l.update_peak(peak_l)
        shared.peak_r.update_peak(peak_r)
        .Tail
    }
}

// 4. Pure plugin manifest registration — zero FFI in your `caps: []` plugin crate!
// `blood-dsp bundle` synthesizes the thin FFI entry crate wiring `blood_dsp_v1_*` automatically.
pub fn plugin_entry(mut reg: blood_dsp_plugin.PluginRegistry) {
    reg.register<PlateShared, PlateMain, PlateAudio, PlateEditor>()
}
```

### 3. Build, Preview, Validate & Ship Everything

```sh
# Run unit, DSP null, UI geometry, sanitizer, RT-lint, and zero-alloc @budget tests
blood-dsp test && blood-dsp lint-rt

# Bundle CLAP, VST3, AUv2, LV2 (with auto .ttl), Standalone, AudioWorklet ESM, WAM 2.0 & WCLAP32
blood-dsp bundle --formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap --release

# Launch interactive desktop preview (built-in test synth/noise) OR browser dev server
blood-dsp preview --signal impulse-chord
blood-dsp preview --web --port 8080

# Capture deterministic bit-exact offscreen UI screenshots at 1x & 2x scales
blood-dsp screenshots --scales 1.0,2.0 --diff docs/screenshots/

# Run every industry validator in one command (clap-validator, pluginval L10, auval, lv2lint, vst-host, Node WASM)
blood-dsp validate output/ --web

# Install locally, build distribution installers, or Developer-ID sign & notarize
blood-dsp install
blood-dsp sign --identity "Developer ID Application: ..."
blood-dsp notarize --profile "notary-profile"
blood-dsp package --installer pkg,dmg,inno,deb
```

---

## Architecture

Blood DSP cleanly separates pure, capability-restricted Blood packages (`caps: []`) from a quarantined C-ABI / WASM export boundary and minimal native/browser shims:

```mermaid
flowchart LR
    subgraph Pure["Pure Blood Core (caps: [], Zero Unsafe, Zero FFI)"]
        Plugin["Your Plugin\nPluginShared + MainThread\nAudioProcessor + Editor"]
        Stdlib["blood_dsp_core (incl. pkg/audio) · blood_dsp_params\nblood_dsp_midi · blood_dsp_synth\nblood_dsp_hw · blood_dsp_ui · blood_dsp_ui_cpu · blood_dsp_ui_gpu"]
        Plugin --> Stdlib
    end

    subgraph DesktopStorage["Off-RT Desktop Storage"]
        Lib["blood_dsp_hw_librarian\n(pkg/bsqlite WAL + pkg/watch)"]
    end

    Pure --> Lib

    subgraph Quarantine["ABI & Export Quarantine"]
        Cabi["blood_dsp_cabi\nblood_dsp_v1 (@export, Box std.hot,\nChannelPair, --rt-prefix slug)"]
        Web["blood_dsp_web\n0-import bare wasm32-unknown\ndsp.wasm + lazy ui.wasm"]
    end

    Pure --> Cabi
    Pure --> Web

    subgraph Targets["Thin Shims & Auto-Generated Metadata"]
        Native["CLAP · VST3 (3.8.1+) · AUv2 · AUv3\nLV2 (+ auto .ttl) · Standalone\n+ shims/platform_view (~600 LOC)\n+ shims/midi_hw (Direct OS MIDI)"]
        Browser["AudioWorklet ESM (SAB + MessagePort)\nWAM 2.0 (+ auto descriptor.json)\nWCLAP32 (2.6 KB raw, 0 imports)\nShadow DOM canvas ui.wasm"]
    end

    Cabi --> Native
    Web --> Browser
```

### Workspace Packages

| Package | Capabilities | Responsibility |
| :--- | :--- | :--- |
| **`blood_dsp_core`** | `caps: []` | Directly reuses & extends Blood `0.0.26`'s `caps: []` `pkg/audio`; deinterleaved multi-bus `AudioIo`, aliasing-safe `ChannelPair`, sample-accurate `EventSlice`, `SoftBypass`, wait-free `@align(128)` `rt_sync` (`SpscU64Ring`, `LinearAssetPipe<T>`, `TripleBuffer<T>`, `AtomicF32`), `WrapIndex`, filters, oscillators, delays, reverbs, ADAA, HIIR/FIR oversampling, SIMD FFT/STFT |
| **`blood_dsp_midi`** | `caps: []` | RT-safe MIDI 1.0 parser (Running Status + mid-SysEx `0xF8..0xFF`), MPE v1.0 dual-zone MCM & Note-Off latching, MIDI 2.0 UMP `MT=0x0..0xF` + `M2-115-U` scaling, unified `MidiNormalizer`, `MidiOutputEncoder`, `SmfWriter` (`.mid`), and `blood_dsp_midi.sysex` (MIDI 1.0 + UMP `SysEx7`/`SysEx8`/`MDS`, checksums, 7↔8-bit packing) |
| **`blood_dsp_params`** | `caps: []` | Declarative `ParamSpec` (9 scaling curves, `group` hierarchy, `< 0x8000_0000` IDs, `version_added` for Logic AUv2 ordering, `RemoteControlPage`), zero-alloc locale-independent unit formatting/parsing, dirty-bitmask `ParamStore` (scales effortlessly past 189+ params), `Smoother` (incl. `OversamplingAware`), `UndoStack` gesture/preset transactions, CRC-framed `StateCodec`, `.bdsp-preset` / clipboard exchange & `ParamScope` partial presets |
| **`blood_dsp_synth`** | `caps: []` | `@derive(std.SoA)` 4-lane cross-voice SIMD `VoiceManager` (Poly/Mono/Legato, unison, retiring kill-ramp slots, CLAP poly-mod + MPE + UMP Pitch 7.9/7.25 & `Detach`), microtuning (`blood_dsp_synth.tuning`: Scala `.scl`/`.kbm`, MTS-ESP, `clap.tuning/2`), two-pass non-recursive `ModMatrix`, BBT `TransportTracker` (0.5-tick drift hysteresis), 48 PPQN `SequencerClock` & `ArpEngine` |
| **`blood_dsp_plugin`** | `caps: []` | `PluginMeta`, `BusLayout` (incl. `HardwareTopology`), `PluginShared`, `AudioProcessor<S>`, `MainThread<S, P: ?Discard>`, `Editor<S>`, `linear struct EditorHandle`, `BackgroundTask` executor |
| **`blood_dsp_hw`** | `caps: []` (`service MidiHardware`) | Pure off-RT hardware synth editor logic (WASM-clean & mockable via `FakeSynth`!): declarative `SysExParamBinding`, 6-byte-aligned DIN TX Pacer, 30–60 Hz Drag Coalescer, 2-layer Echo Suppressor, `BulkTransferFsm`, `pkg/fuzzy` search, Safe Randomizer/Morph, `TotalRecallChunk`, tiered parameter exposure |
| **`blood_dsp_hw_librarian`** | `caps: [.Clock, .Env, .Fs, .Stdio]` | Desktop persistent Patch Librarian over first-party **`pkg/bsqlite` (WAL) + `pkg/watch`** (zero external `libsqlite.dylib`, isolated from `caps: []` & `wasm32`) |
| **`blood_dsp_ui`** | `caps: []` | Headless-testable `UiModel`, pure zero-FFI `Canvas2D` (`BloodDrawCmdV1` opcodes `0..19` incl. transforms, group opacity, patterns & custom font slots), `A11yTree` + WCAG 2.1 AA color-blind palettes (`a11y.blood`), embedded OFL fonts, Audio & Hardware-Editor Widget Kit, out-of-process-safe `TelemetryBus` & `CommandChannel` |
| **`blood_dsp_ui_cpu`** | `caps: []` | Tier-1 default Pure-Blood SIMD 2D software rasterizer with 32×32 dirty-tile culling, analytical SDF shapes, bit-exact headless PNG capture, and lazy main-thread browser `ui.wasm` target |
| **`blood_dsp_ui_gpu`** | `caps: []` | Tier-2 GPU display-list compiler (`128`-byte `@repr(C)` `GpuInstance` batching across all 20 `Canvas2D` opcodes, Z-ordered draw runs, glyph/path atlas manifests) paired with the analytical SDF macOS Metal renderer (`shims/ui_native/blood_ui_metal.{h,m}` + `blood_ui_shaders.metal`) |
| **`blood_dsp_cabi`** & **`blood_dsp_web`** | FFI / WASM Quarantine | Canonical `blood_dsp_v1` native C-ABI (`--rt-prefix <slug>`, `Box<T>` `std.hot` leases, `@indirect` host vtables) and bare zero-import `wasm32-unknown` exports (`dsp.wasm`, `ui.wasm`, `wclap.wasm`) |
| **`blood_dsp_test`** & **`blood-dsp` CLI** | Dev / CI | 6-tier DSP/UI/MIDI/WASM verification library, `MidiHardware.FakeSynth` CI harness, and unified `blood-dsp` CLI bundler & validator |

---

## 4-Layer Real-Time Safety

Rather than relying on developer discipline alone, Blood DSP layers compile-time language guarantees with deterministic runtime and hardware guards across both native and WebAssembly targets:

| Layer | Mechanism | What It Catches / Guarantees | Enforcement |
| :--- | :--- | :--- | :--- |
| **Layer 1: Typed Effects** | `process()` declares empty `needs {}` and empty `fails {}` | Statically forbids filesystem (`Fs`), network (`Net`), stdio, clocks (`Clock`), task spawns (`Tasks`), `Libc`, `Mem.Arena`, `Unsafe`, C FFI, and hardware MIDI (`MidiHardware`) | **Compile-time** (`blood check`) |
| **Layer 2: Linear Asset Reclamation** | Hot-swappable heap assets (`WavetableAsset`, `ImpulseBank`, `PresetTable`) are **`linear` (`?Discard`) structs** whose `reclaim_*` destructor requires a module-private **`ReaperCap`** token | Statically forbids dropping or calling `reclaim_*` on the audio thread (`linear_not_consumed` / `privacy_violation`), forcing swap into pre-allocated reusable return slots (zero `malloc` AND zero `_free`!) | **Compile-time** (`blood check`) |
| **Layer 3: Zero-Alloc/Zero-Free Budgets & Sanitizers** | Full-path FFI test wrappers with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)`, `blood profile --alloc --compare`, separate `blood test --asan`, `--tsan`, `--ubsan` runs, `blood test --fuzz 5s`, `@overflow(wrap)` | Traps on any accidental `Vec` growth, `Box.new`, or silent clone with exact file/line stack traces; verifies zero allocs AND zero `_free`s across lease + event conversion + swap; removes integer overflow traps on hot phase/ring math | **Test / CI** (`blood-dsp test`) |
| **Layer 4: Static Lint, RTSan & Denormal Guards** | CI AST lint banning `std.sync.Mutex`/`Channel`/`Barrier` in `dsp/`; binary LLVM `RTSan` / `malloc` interposition; **outer C-shim `MXCSR` (`0x8040` FTZ+DAZ) / `FPCR.FZ` (`1<<24`)**; mandatory algorithmic **`DENORM_BIAS`** for WASM; raw `Ptr`/`MutPtr` → `ChannelPair` in-place dispatch | Defeats priority inversion, subnormal CPU microcode spikes (on native AND WASM), LLVM pure-`fmul` sinking past inner guards, and in-place `in == out` buffer aliasing traps | **CI + Runtime** |

---

## DSP Standard Library

Built for zero-heap, SIMD-accelerated musical DSP across 32 kHz–192 kHz sample rates, with optional `-ffp-contract=off` deterministic floating-point reproducibility for recursive feedback topologies:

| Domain | Included Primitives | Highlights |
| :--- | :--- | :--- |
| **Oscillators & Noise** | `PolyBlepOsc`, `MinBlepOsc`, `UnisonSupersaw` (1–9 lanes), `MipmappedWavetable`, `NoiseGen` (white, pink, 31-bit LFSR) | `@overflow(wrap)` phase accumulators, hard-sync MinBLEP, Szabo detune/pan alternation, Nyquist fadeout guard |
| **Filters & EQ** | `CytomicSvf` (9 modes, scalar + 4-lane SIMD), `TptLadder4`, `DiodeLadder4`, `VicanekBiquad`, `DcBlocker`, `LinkwitzRileyCrossover` | Unconditionally stable under audio-rate cutoff modulation; Vicanek matched-Z avoids Nyquist cramping; `f64` low-frequency state option |
| **Delays & Reverbs** | `DelayLine` (`WrapIndex<N>` bitmask + arbitrary), `AllpassDiffuser`, `DattorroPlate`, `HouseholderFdnReverb`, `HadamardFdnReverb` | Linear, cubic Hermite, Lagrange-3, Thiran allpass, and `NearestSnap` lossless freeze interpolation |
| **Nonlinear & Oversampling** | `SoftClipTanh`, `HardClip`, `Wavefolder`, `Adaa1<F>`, `Adaa2<F>`, `HiirOversampler<2..16>`, `FirOversampler<2..16>`, `VariableOversampling`, `SincResampler` | Current-`k` ADAA glitch guard; separate RT vs. offline oversampling factors (`CLAP_RENDER_OFFLINE`); 95-tap 64-phase arbitrary-rate resampling (e.g., fixed 46,875 Hz vintage hardware models) |
| **Spectral & Convolution** | `RealFftF32`, `RealFftF64`, `StftProcessor` (OLA / WOLA), `Window` (Hann, Blackman-Harris, Kaiser), `PartitionedConvolver` | Pre-planned in `prepare()`, SIMD butterflies, periodic Hann COLA compliance, exact hop-latency reporting |
| **Dynamics & Utility** | `EnvelopeFollower` (branched & decoupled), `Compressor`, `LookaheadLimiter`, `SidechainDucker`, `SoftBypass` | Giannoulis-Massberg-Reiss (JAES 2012) detector; latency-compensated wet/dry bypass crossfade |
| **Polyphony, Tuning & Timing** | `@derive(std.SoA)` 4-lane SIMD `VoiceManager`, `blood_dsp_synth.tuning` (`.scl`/`.kbm` + MTS-ESP + `clap.tuning/2`), two-pass `ModMatrix`, `f64` `AdsrEnv`, `TempoLfo`, `TransportTracker`, `SequencerClock` (48 PPQN), `ArpEngine` | Retiring kill-ramp voice slots, choke groups, unison group stealing, microtuning precedence, non-recursive route-depth modulation, 0.5-tick BBT drift hysteresis, `clap.thread-pool` parallel hook |

---

## MIDI 1.0, MPE, MIDI 2.0 & SysEx Hardware Editors

### Unified MIDI 1.0 + MPE v1.0 + MIDI 2.0 (UMP) Engine (`blood_dsp_midi`)

Every Blood DSP instrument and MIDI effect speaks **all four modern note dialects** out of the box through a single zero-allocation `MidiNormalizer` (`caps: []`, `needs {}`):

- **MIDI 1.0 & SMF (`M1-100-UM`, `RP-001`, `RP-015`):** Byte-stream parser with Running Status, transparent System Real-Time (`0xF8..0xFF`) interleaving mid-SysEx, velocity-0 Note Off, 14-bit CC pairs (`0..31`/`32..63`), 4-CC RPN/NRPN + Null RPN, `RP-015` Reset All Controllers, and zero-dependency Standard MIDI File (`SmfWriter`) `.mid` generation for drag-out sequencers.
- **MPE v1.0 (`M2-102-UM`):** Full Lower & Upper dual-zone configuration via RPN `00 06` (`MCM`) with automatic collision arbitration, additive Master (`±2 st`) + Member (`±48 st`) Pitch Bend, per-note CC 74 (Slide/Timbre) & Channel Pressure, Master Sustain CC 64, and mandatory **Note-Off member-expression latching** so releasing notes never swoop when channels recycle.
- **MIDI 2.0 UMP (`M2-104-UM` v1.1.2, `M2-115-U`):** Full 16-Group (256-channel) UMP `MT=0x0..0xF` decode/encode; 16-bit velocity (`0x0000` is valid Note On, never Note Off), **Pitch 7.9** note-on microtonal tuning, 32-bit CCs/Pitch Bend/Pressure, atomic Program Change + Bank, atomic RPN/NRPN, **128 Registered (`#3` Pitch 7.25) & 128 Assignable Per-Note Controllers**, **Per-Note Pitch Bend** (`RC 00 07`), **Per-Note Management** (`Detach` / `Reset`), and exact `M2-115-U` Min-Center-Max bit-repeat scaling (`7↔16↔32`, `14↔32`) with the Appendix D.2 Note-On velocity guard.

### Hardware Synth Editors & Librarians (`blood_dsp_hw` & `blood_dsp_hw_librarian`)

DAWs routinely strip, throttle, or cap host-routed SysEx (Ableton strips SysEx on tracks, Logic ignores AU `aumu` MIDI output callbacks, Cubase filters SysEx by default, LV2 caps `Atom_Sequence` via `rsz:minimumSize`). Blood DSP solves hardware synth editing cleanly with a dedicated off-RT stack:

- **Direct OS MIDI Port Transport (`service MidiHardware` + `shims/midi_hw/`):** Native CoreMIDI UMP (including macOS 14+ `MIDISendUMPSysex`/`SysEx8`), Windows MIDI Services (multi-client UMP + WinMM fallback with process-local port multiplexing), ALSA Seq/UMP + PipeWire, and WebMIDI — with 3-tier persistent port fingerprinting and hot-plug events.
- **Vintage DIN-MIDI, USB-MIDI & Hardware Recall Safety:** Endpoint-atomic complete-message scheduling (never interleaving Notes/PB inside an open `F0..F7` SysEx dump — only System Real-Time `0xF8..0xFF` is legal mid-SysEx!), token-bucket TX pacing tuned for 31.25 kbps DIN UARTs (3,125 B/s), backend-specific fragmentation (6-byte-aligned chunks on USB-MIDI, complete messages on WebMIDI, framing-stripped `SysEx7` on UMP), **30–60 Hz latest-value-wins Drag Coalescing**, **2-layer coherent Echo-Loop Suppression**, and **local installation+endpoint write authorization** (untrusted DAW projects can never blindly overwrite hardware flash/RAM without explicit opt-in!).
- **Declarative SysEx Codecs & First-Party WAL Librarian:** Declarative `SysExParamBinding` (bitfields, 4-bit nibbles, 7↔8-bit MSB packing in both Sequential/Korg and Elektron bit orders, Roland/Virus/Yamaha/Waldorf/XOR/Elektron checksums, OS version migrations, unknown-byte base preservation, `is_destructive` SafeMode), async `BulkTransferFsm`, **`blood_dsp_hw_librarian` (`pkg/bsqlite` WAL + `pkg/fuzzy` + `pkg/watch`, zero external `libsqlite.dylib`!)**, Safe Randomizer / `ParamScope` Section Presets / 30 Hz Patch Morph, safe opt-in `TotalRecallChunk`, and **tiered Active-Part + Macro-Slot parameter exposure** (opening AU/VST3 in **<5 ms target / <15 ms CI gate** instead of the 1.4 s lag caused by flat 10,000+ parameter dumps).
- **100% Cable-Free Hardware CI:** Because `MidiHardware` is a Blood typed capability service, entire hardware synth editors test deterministically in CI against an in-memory virtual synth:

```blood
test "Virus editor identity probe & cutoff edit without physical hardware" {
    let synth = blood_dsp_hw.make_virtual_virus(0x00u8)
    defer std.sync.Shared.release_mutex(move synth)
    provide { blood_dsp_hw.MidiHardware.FakeVirus(synth) } {
        let port = blood_dsp_hw.MidiPortId { id: 1u64 }
        assert blood_dsp_hw.probe_device_identity(port)?.is_some()
        let cutoff_msg: [u8; 11] = [0xF0u8, 0x00u8, 0x20u8, 0x33u8, 0x01u8, 0x00u8, 0x70u8, 0x40u8, 40u8, 99u8, 0xF7u8]
        blood_dsp_hw.MidiHardware.send_sysex(port, cutoff_msg)?
    }
    assert std.sync.Shared.with_mutex(synth) { s => s.edit_buf[40u64] } == 99u8
}
```

---

## Web Audio & WebAssembly

Blood DSP compiles directly to bare **`--target wasm32-unknown --emit cdylib`** — **zero Emscripten, zero WASI-SDK, zero WASM host imports** — producing ultra-compact SIMD128 binaries from the exact same Blood codebase:

- **Tiny, Zero-Import SIMD128 DSP:** Empirical Blood `0.0.26` probes compile `pkg/audio` `CytomicSvf` + `DENORM_BIAS` + `@derive(Copy, std.SoA)` with `caps: []` to **7.7 KB raw (0 imports)**, a 4-lane `simd<f32, 4>` biquad with `std.hot` to **15 KB raw / 6.4 KB gzipped** (**0 imports**, 87 `v128` SIMD128 ops, **3.68 ns/sample** in V8), and a complete **WCLAP32** module to **2.6–3.4 KB raw / 1.4 KB gzipped** (**0 imports**).
- **Zero-Config Dual Transport:** Automatically selects lock-free `SharedArrayBuffer` + `Atomics` SPSC rings when `crossOriginIsolated` (`COOP`/`COEP`) is active, and degrades transparently to ping-pong `MessagePort` buffers on static hosts, iframes, and Safari (which lacks `COEP: credentialless`).
- **Split 2-WASM Browser GUI:** `dsp.wasm` runs strictly inside the `AudioWorklet` thread (zero GC in JS glue, `memory.buffer` detachment check, `try/catch` trap silence-and-recover guard, dynamic `128` / `renderSizeHint` quantum), while a lazy-loaded main-thread **`ui.wasm`** (~40–90 KB gzipped, non-shared memory) runs Tier-1 `blood_dsp_ui_cpu` and blits dirty rects directly via `ImageData` onto a Shadow DOM `<canvas>` for **100% pixel-identical desktop/browser parity** (with `--web-ui blood-web` for `pkg/ui/web` WebGPU/Canvas2D + DOM A11y and `--web-ui dom` auto-GUI as opt-ins).

---

## Native & Browser GUI

Every plugin separates pure-logic layout and hit-testing (`UiModel`, unit-tested headlessly) from a pluggable **`Editor<S>`** returning a **`linear struct EditorHandle`** (statically preventing leaked host views):

- **Tier-1 Default (`blood_dsp_ui_cpu` + ~600 LOC `shims/platform_view/`):** Decoupled `pkg/ui` `Scene` / `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `GlyphInst`, `ImageInst`, `ClipRect`) rasterized by Pure-Blood SIMD with 32×32 dirty-tile culling:
  - **macOS (`NSView*`):** Per-view dynamic `objc_allocateClassPair` + `objc_disposeClassPair` (zero cross-plugin Obj-C class collisions), `isFlipped`, `acceptsFirstMouse`, polite responder chain (never steals `Space` / `Cmd+Z`), `CAMetalLayer` blit, unconditional **`CADisplayLink`** (60/120 Hz ProMotion).
  - **Windows (`HWND`):** Native **MSVC** (zero MinGW `GL/glext.h` hacks), UUID-suffixed `WNDCLASSW` + `UnregisterClassW`, `WS_CHILD`, scoped Per-Monitor V2 `SetThreadDpiAwarenessContext`, `WM_DPICHANGED_AFTERPARENT`, `CreateDIBSection` + `BitBlt`, `DwmFlush` pacing.
  - **Linux (`X11` / XWayland):** Per-instance `Display*`, 32-bit safe `colormap`/`border_pixel`, `_XEMBED_INFO`, `MIT-SHM` `XShmPutImage`, `posix-fd` / `IRunLoop` + 16 ms host timer (ready for Wayland `xdg-foreign-v2` behind `PlatformSurface`).
  - **Web (`<canvas>`):** Lazy `ui.wasm` dirty-rect `putImageData` inside Shadow DOM.
- **Audio, Accessibility & Hardware-Editor UX (`blood_dsp_ui`):** Embedded OFL fonts + UTF-8/CJK glyph fallback, `RotaryKnob` (vertical/horizontal drag, Shift fine, double-click reset, `ScrollAccumulator`), unit-parsing `NumericTextEntry`, `DropdownMenu` / `ContextMenu` (+ native host right-click via `clap.context-menu/1` / VST3 `IComponentHandler3`), `StepGrid`, `ResponsePlot`, `SpectrumWaterfall` / `Oscilloscope`, `PeakMeter`, `PianoKeybed`, `SpriteLayer`, Hardware Editor widgets (`MidiPortPicker`, `MidiActivityLeds`, `BulkTransferBar`, `PatchBrowser`, `HwControlToolbar`, `ActivePartStrip`), **Undo/Redo** transaction arbitration, **non-modal DSP fault banner & bug-bundle export** (surfacing caught `blood_last_trap_code()`/`msg()` without crashing the DAW), and **Native + Web Accessibility** (`UiModel` `A11yNode` tree -> `NSAccessibilityElement` / Windows UIA / hidden semantic ARIA DOM + full `Tab` keyboard navigation & WCAG AA / color-blind palettes).
- **Tier-2 Native Retina Vector Canvas (`blood_dsp_ui.canvas` + `shims/ui_native/` + `shims/web/runtime/blood-canvas2d.js`):** Pure-Blood (`caps: []`) `BloodDrawCmdV1` vector command stream (all 20 opcodes `0..19` incl. transforms, opacity layers, tiled patterns, per-plugin font slots, multi-rect dirty diffing, and `PTR_LEAVE`) with embedded SIL OFL TrueType fonts (`Inter`, `Audiowide`, `Chakra Petch`, `JetBrains Mono`, `VT323`), shadows/glows, and dashed strokes (**0.05–0.15 ms** Blood build, **<1 ms** 2× Retina drag), rendered natively via **macOS CoreGraphics + CoreText**, **iOS/iPadOS UIKit + CoreGraphics/CoreText (`shims/auv3/BloodAuv3View_iOS.mm`)**, **Windows Direct2D + DirectWrite**, **Linux X11 + Cairo/Pango**, and **HTML5 Canvas2D** + **Web Semantic ARIA (`blood-a11y.js`)** in the browser (`just web-demo`) — embedded into standalone apps, DAW bundles (`CLAP_EXT_GUI` across CLAP/VST3/AUv2 with live **bidirectional `UI → DAW` parameter automation gestures**, **native macOS `NSAccessibility` (`blood_clap_a11y_macos.h`)**, anti-feedback echo guards, and **proportional `0.6×–1.6×` aspect-locked GUI zoom**), LV2 (`ui:CocoaUI`), Direct C11 VST3 (`IPlugView`), and macOS/iOS AUv3 view controllers (`shims/auv3/`).
- **Tier-2 Hardware-Accelerated Metal GPU (`blood_dsp_ui_gpu` + `shims/ui_native/blood_ui_metal.{h,m}` + `blood_ui_shaders.metal`):** Default live macOS renderer across all DAW plugins (`blood_clap_gui_macos.m`) and standalone hosts (`blood_standalone_gui_macos.m`) with automatic CoreGraphics fallback (`BLOOD_UI_BACKEND=cg` or nil Metal device). Uses analytical SDF instanced shaders, a 2048×2048 CoreText glyph atlas, a 4096×4096 128-row best-fit shelf-packed hash-cached Bezier path atlas, nested transformed rounded-rect SDF clips, Gaussian shadows/glows, offscreen opacity layers, and zero-copy `CAMetalLayer` presentation — rendering `Awakth` (`2400×1488`) in **`1.12–1.99 ms`**, `Bloody` (`2560×1520`) in **`1.90–2.81 ms`**, and 4,411-instance `Rack` (`2880×1720`) in **`3.35 ms`** (`1` draw call, **`16×–37×`** faster than CoreGraphics, `PSNR > 33.8–36.5 dB` vs CoreGraphics). *(D3D11/Vulkan GPU backends and optional WebView remain opt-in future tiers.)*

---

## Framework Comparison

### Audio Plugin Frameworks Comparison

| Feature / Dimension | **Blood DSP** | **JUCE 9** | **DPF** | **iPlug2** | **CPLUG** | **NIH-plug** | **Clack** | **Cmajor** |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Language** | **Blood** | C++17 | C++11/17 | C++17 | C99 | Rust | Rust | Cmajor DSL |
| **License** | **MIT** | AGPLv3 or Paid ($800–$3.5k+) | ISC | zlib-like | MIT / PD | ISC *(upstream VST3 GPLv3)* | MIT / Apache-2.0 | GPLv3 or Paid |
| **CLAP / VST3 / AUv2 / AUv3 / LV2** | **All 5** (incl. auto LV2 `.ttl`) | VST3, AUv2, AUv3, LV2 *(no official CLAP)* | CLAP, VST3, AUv2 *(limited)*, LV2 | CLAP, VST3, AUv2, AUv3 *(no LV2)* | CLAP, VST3, AUv2 *(no LV2/AUv3)* | CLAP, VST3 *(AUv2 via external crate; no LV2)* | CLAP only *(needs wrapper)* | CLAP, VST3, AU *(no LV2)* |
| **Web Targets (AudioWorklet / WAM 2.0 / WCLAP32)** | **All 3** (0-import bare WASM, 6.4 KB gz) | Experimental / heavy Emscripten | Experimental Emscripten | WAM v1 (Emscripten) | No | No | No | AudioWorklet (WebView UI) |
| **RT Safety Enforcement** | **4-Layer:** `needs {}` + `linear` zero-drop + `@budget(0)` + RTSan/FTZ | Manual C++ discipline (APVTS thread traps) | Manual C++ discipline | Manual C++ discipline | Manual C99 discipline | Runtime `assert_no_alloc` + FTZ | 3-way type split (`Shared`/`Main`/`Audio`) | Structural compiler RT safety |
| **MIDI 1.0 / MPE / MIDI 2.0 UMP** | **All 3 built-in** (+ SMF `.mid` export) | MIDI 1.0 + MPE + partial UMP | MIDI 1.0 only | MIDI 1.0 + MPE | MIDI 1.0 + partial expressions | MIDI 1.0 + CLAP poly-mod | CLAP raw dialects | MIDI 1.0 + MPE |
| **SysEx & Hardware Editor Toolkit** | **Built-in** (`MidiHardware`, DIN pacer, coalescer, WAL librarian, CI mocks) | Raw MIDI I/O only | No direct OS MIDI | Raw MIDI only | No | No | No | No |
| **Default GUI Stack** | **Pure-Blood SIMD CPU** (`pkg/ui` `FrameBuffers`, 0 OpenGL, MSVC-native, Web parity) | Retained `Component` + WebView | OpenGL / NanoVG (forces MinGW on Win) | NanoVG / Skia / WebView / SwiftUI | BYO windowing | `baseview` + `egui`/`VIZIA`/`iced` (GL) | BYO | HTML/JS WebView |
| **Typical Native Plugin Size** | **~260 KB–1.5 MB** (Phase 2: ~260 KB Universal2) | 4–15+ MB | 400 KB–2 MB | 1.5–6 MB | ~150–400 KB | 1.5–5 MB | ~300 KB–1 MB | 2–8 MB (JIT/WebView) |
| **Out-of-Process UI Telemetry** | **First-class** (`TelemetryBus` + `CommandChannel`) | Manual / `ValueTree` | Broken w/ `WANT_DIRECT_ACCESS` | Delegate queues | Manual | Manual atomics | Manual | WebView IPC |

### Web Audio / WASM Packaging Comparison

| Dimension | **Blood DSP `--formats wasm`** | **Blood DSP `--formats wam2`** | **Blood DSP `--formats wclap`** | **FAUST `faustwasm`** | **Cmajor WASM** | **iPlug2 WAM** |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Target Standard** | Standalone `AudioWorklet` ESM | **WAM 2.0** (`@webaudiomodules/api`) | **WCLAP32** (`WebCLAP/*`) | AudioWorklet + WAM 2.0 | Custom AudioWorklet | WAM v1 |
| **Toolchain** | Bare Blood `wasm32-unknown` (**0 Emscripten**) | Bare Blood `wasm32-unknown` (**0 Emscripten**) | Bare Blood `wasm32-unknown` + `wasm-ld` (**0 Emscripten**) | `faust` → C++/WASM | `cmaj` compiler | Emscripten C++ |
| **WASM Imports / Runtime** | **0 imports** | **0 imports** | **0 imports** | Minimal JS glue | JS host runtime | Emscripten JS glue |
| **Typical DSP WASM Size (gzip)** | **~6–40 KB** | **~6–40 KB** | **~1.4–40 KB** | ~15–60 KB | ~50–200 KB | ~200 KB–2 MB |
| **Zero-Config Hosting (No COOP/COEP)** | **Yes** (auto `MessagePort` fallback) | **Yes** (`WamGroup` + `MessagePort`) | Host-managed | Yes | Yes | Requires SAB/COOP-COEP on WAM1 |
| **Browser GUI Parity w/ Desktop** | **100% pixel-identical** (lazy `ui.wasm` `<canvas>`) | **100% pixel-identical** (Shadow DOM `<canvas>`) | Optional `clap.webview/3` Canvas | Auto HTML sliders | HTML/JS WebView | Emscripten Canvas/WebGL |
| **Runs in Native Desktop DAWs Too?** | Browser only | WAM 2.0 hosts | **Yes** (via `wclap-bridge`!) | Via separate native target | Via Cmajor host plugin | Separate native target |

---

## Testing & Validation

The `blood-dsp` CLI and `blood_dsp_test` package automate a **6-tier verification pipeline** across macOS, Linux, Windows (native MSVC), and Web:

1. **Tier 1 — Analytical & Logic Tests:** Impulse-response FFT transfer checks (`±0.1 dB`), headless `UiModel` geometry/hit-test proofs, `pkg/verify` SPSC/TripleBuffer linearizability, `blood_dsp_midi` Appendix-D/MPE/UMP/SMF tests, and `provide { MidiHardware.FakeSynth(...) }` hardware-editor CI tests.
2. **Tier 2 — Aliasing, THD+N & Property Fuzzing:** Sine sweeps measuring alias floors (`<-70 dBFS`) plus budgeted `blood test --fuzz 5s` shrinking over random MIDI 1.0 / MPE / UMP / SysEx byte streams.
3. **Tier 3 — Block-Size, SIMD & Cross-Platform Null Tests:** Adversarial block sizes `{0, 1, 17, 53, 127, 256, 4096}`, swapped cross-channel LV2 aliasing, scalar-vs-SIMD, latency-compensated dry bypass, and Native-vs-Node-v22-WASM null tests (`<-120 dBFS` residual).
4. **Tier 4 — Golden Audio & Pixel-Exact UI Snapshots:** Deterministic 32-bit float WAV regressions (BS.1770-4 LUFS, true peak, click detection) and bit-exact offscreen PNG screenshot diffs at `1×` and `2×` scales.
5. **Tier 5 — 4-Layer Real-Time Safety Gate:** Compile-time `needs {}` & `linear`/`ReaperCap` checks, full-path `@budget(max_heap_allocs: 0)` wrappers, separate `blood test --asan`, `--tsan`, and `--ubsan` runs, `blood profile --alloc --compare`, static `Mutex` lint, LLVM `RTSan` / `malloc`+`free` interposition (zero allocs AND zero `_free`s), denormal injection, trap/unstrand/destroy cycles, and WASM 0-import / 0-`memory.grow` checks.
6. **Tier 6 — Host & Format Compliance:** `clap-validator`, `pluginval` (strictness 10), `auval -strict -real-time-safety`, `sord_validate` + `lv2lint -Ewarn`, `vst-host` automation/timeline integration, 10-instance concurrent editor stress, `<5 ms` target / `<15 ms` CI gate (`<50 ms` hard-fail) warm `auval` open-time check, and Chromium/WebKit Playwright browser suites (both `SharedArrayBuffer` and `MessagePort` modes).

---

## Roadmap (`M0` → `M6`)

Milestones are validated progressively against real-world ports of **7 production plugins** plus a flagship **Behringer JT-4000 / JT-4000M Micro Hardware Synth Editor & Librarian**:

| Milestone | Scope | Acceptance Benchmarks |
| :--- | :--- | :--- |
| **M0** | Foundation spike (provisional `blood_dsp_v1` C-ABI): scoped `try_with_box_mut` + `unstrand_after_trap`, generated FFI entry pkg, `shims/clap_entry`, outer FTZ/DAZ guard, full pairwise `ChannelPair`, `--rt-prefix` | `examples/gain` (`.clap`) passing `clap-validator`, full-path `@budget(0)` + 0-`_free`, separate `--asan`/`--tsan`, trap/unstrand/destroy stress, NEON audit |
| **M1** | `blood_dsp_plugin`, `blood_dsp_params`, `blood_dsp_midi` core, patched `clap-wrapper` (preserving all VST3 automation points; VST3 `3.8.1+`/AUv2/Standalone), Direct LV2 + auto `.ttl`, `blood-dsp` CLI, 3-OS CI + `wasm32` C-layout parity guardrail | `examples/gain` green across CLAP, VST3 (incl. 3-point automation dip test), AUv2, LV2 (swapped channels), Standalone & Node v22 WASM parity |
| **M2** | `blood_dsp_core` DSP stdlib + Tier-1 `blood_dsp_ui` / `blood_dsp_ui_cpu` + `shims/platform_view/` (`NSView`/`HWND`/`X11`) + `screenshots` | **`Reverberb`** (2→2 plate, `-ffp-contract=off`), **`Bloody`** (circulation wavetable synth) & **`Rack`** (38-module modular sandbox) |
| **M3** | `4→2` sidechain, 95-tap `SincResampler`, `0→0` MIDI-only + preview synth, multi-plugin suites, `blood_dsp_midi.sysex`, **`--formats wasm`** + `preview --web` | **`PathogenFx`** (4→2), **`PathogenArp`** (0→0 MIDI/UMP/SysEx) & interactive browser demos |
| **M4** | `0→12` multi-out (incl. AUv2!), `1→1`/`2→2`, infinite tail, SIMD STFT, `TripleBuffer`, `SmfWriter`, full MPE/UMP `VoiceSlot`, Undo/Redo, `blood_dsp_hw` + `shims/midi_hw/` | **`NineOhNine`** (0→12 + `.mid` drag-out) & **`Spectral Afterimage`** (STFT + 160-band waterfall) |
| **M5** | `@derive(std.SoA)` 4-lane SIMD `VoiceManager` + CLAP poly-mod/MPE/UMP/microtuning + 2-pass `ModMatrix`, preset discovery, `blood_dsp_hw_librarian` (`pkg/bsqlite` WAL), **`--formats wam2`**, **`--formats wclap`** | **`Awakth`** (189-param poly-synth) & **`examples/jt4000_editor/`** (<15 ms CI `auval` open) + WAM 2.0 & WCLAP32 |
| **M6** | AUv3 (macOS + iOS `ios-arm64`), Tier-2 Metal/D3D11/Vulkan GPU, opt-in WebView + `clap.webview/3`, installers (`.pkg`/`.dmg`/Inno/`.msi`/`.deb`), opt-in AAX & `LicenseVerifier`, Phase-2 zero-C++ direct VST3 (mapped MIDI 2.0 `IMidiMapping2`) & AUv2 UMP shims | Full portfolio packaged, signed, notarized & shipping across Desktop, Web & iOS AUv3 |

---

## Architecture Plans & Research

Every architectural decision in Blood DSP is grounded in primary-source specifications, static analysis, and live empirical probes on Blood `0.0.26`:

### Architecture & Implementation Plans (`docs/plans/`)
- **[00 — Blood DSP Master Architecture & Implementation Plan](docs/plans/00-blood-dsp-master-plan.md)** — Vision, system diagrams, workspace layout, compile-verified Blood `0.0.26` authoring ergonomics, ADRs 1–8, risk register (`R1`–`R12`), and `M0`–`M6` roadmap.
- **[01 — C-ABI, Format Adapters & Packaging Plan](docs/plans/01-abi-and-format-adapters.md)** — Provisional `blood_dsp_v1` C-ABI, multi-plugin suites, Phase 1 (CLAP + patched `clap-wrapper` + Direct LV2/auto-`.ttl` + Web `wasm`/`wam2`/`wclap`) & Phase 2 (zero-C++ direct VST3/AUv2) adapters, `shims/midi_hw/`, DAW quirk matrix, OS packaging matrix, and 15-bug DPF resolution map.
- **[02 — DSP Standard Library & Real-Time Safety Plan](docs/plans/02-dsp-stdlib-and-rt-safety.md)** — 4-layer RT-safety contract (+ WASM addendum & `ReaperCap` zero-`_free` asset swaps), `caps: []` `pkg/audio` integration, pure wait-free concurrency (`rt_sync`), Undo/Redo, microtuning, and module specs for `blood_dsp_core`, `blood_dsp_params`, `blood_dsp_synth`, `blood_dsp_midi`, `blood_dsp_hw`, and `blood_dsp_hw_librarian`.
- **[03 — GUI Embedding, Tooling & Verification Plan](docs/plans/03-gui-tooling-and-testing.md)** — Pluggable `Editor<S>` + `linear struct EditorHandle`, Tier-1 SIMD CPU rasterizer + ~600 LOC native child-view shims, split `ui.wasm` browser canvas, Native+Web A11y, Audio & Hardware-Editor Widget Kit, `blood-dsp` CLI + installers, and 6-tier QA harness.

### Verification Reports (`docs/reports/`)
- **[Portfolio Audio Quality, Loudness (LUFS) & CPU Benchmark Report](docs/reports/audio-benchmark.md)** — Reproducible 48 kHz / 128-sample ITU-R BS.1770-4 LUFS, 4× Kaiser-Sinc True Peak (dBTP), DC offset, T60, unity null, MIDI timing, 16-voice CPU %, and FTZ/DAZ IEEE-754 safety audit across all 10 plugins (`tools/audio_bench.py`).

### Primary-Source Research Archive (`docs/research/`)
- **[Research Archive Index & Empirical Constraints Cheat Sheet](docs/research/README.md)**
- **[01 — Local Audio Plugin Portfolio Audit](docs/research/01-local-plugins-audit.md)** (10 sibling repos, 7 plugins, 15 DPF bugs)
- **[02 — Anomaly Blood (`0.0.26`) Language & Toolchain Capabilities](docs/research/02-blood-language-capabilities.md)** (live native C-ABI, NEON, effects, `caps: []` `pkg/audio` & `pkg/ui` probes + `0.0.26` verified delta)
- **[03 — Audio Plugin Frameworks & DSP Libraries](docs/research/03-plugin-frameworks-and-dsp-libs.md)** (JUCE 9, iPlug2, DPF, CPLUG, `clap-wrapper`, NIH-plug, Clack, Coupler, `rust-lv2`, Signalsmith, ChowDSP, SST, DaisySP, FAUST, Cmajor, FunDSP)
- **[04 — Audio Plugin Formats & C-ABI Specification](docs/research/04-plugin-formats-and-abi.md)** (CLAP 1.2.11, MIT VST3 3.8.1+, AUv2/AUv3 macOS 26.2, LV2 1.18.10, Standalone)
- **[05 — Cross-Format GUI Embedding, Real-Time Audio Safety & DSP Architecture](docs/research/05-gui-embedding-and-rt-dsp.md)** (`NSView`/`HWND`/`X11`/Wayland, multi-instance isolation, rendering tiers, lock-free telemetry, 4-layer RT safety)
- **[06 — Web Audio, WebAssembly (WASM), WAM 2.0 & WCLAP Packaging](docs/research/06-web-audio-and-wasm.md)** (live Blood `0.0.26` `wasm32-unknown` Node v22 probes, 0-import WCLAP32, WAM 2.0, `pkg/ui/web`)
- **[07 — MIDI 1.0, MPE v1.0 & MIDI 2.0 (UMP / MIDI-CI) Specification](docs/research/07-midi-mpe-and-midi2.md)** (wire specs, MPE MCM & latching, UMP `MT=0x0..0xF`, `M2-115-U` scaling, VST3 `3.8.1+` `IMidiMapping2`, compile-verified `blood_dsp_midi`)
- **[08 — SysEx & Hardware Synth Editor Plugin Architecture](docs/research/08-sysex-and-hardware-editors.md)** (read-only static analysis of AURA Plugins & peers, DAW SysEx bottlenecks, DIN 6-byte alignment, `blood_dsp_hw_librarian` WAL librarian, compile-verified `service MidiHardware`)
- **[09 — Behringer JT-4000 / JT-4000M Micro Protocol & Editor Architecture](docs/research/09-jt4000-hardware-editor.md)** (primary-source firmware `1.1.5`/`1.1.6` disassembly, 32 verified CCs, 64-byte preset layout, `00 01 38` SysEx framing, Roland 7-bit checksum, and Guided `SETTINGS → SYSEX RECEIVE` commit architecture)

---

## License

Blood DSP is licensed under the **[MIT License](LICENSE)**.

All upstream format headers and companion SDKs used by Blood DSP carry compatible permissive licenses (MIT, Apache-2.0, ISC, BSD-3-Clause).
