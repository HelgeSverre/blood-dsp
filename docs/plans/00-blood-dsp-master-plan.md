# Blood DSP — Master Architecture & Implementation Plan

> **Status:** Authoritative Architecture Specification (Wave 6 — Post-Audit Blood `0.0.26`; **`blood_dsp_v1` ABI Provisional Through M0 Spike**)  
> **Target Language & Toolchain:** Anomaly Blood `0.0.26` (`#26b18274`, pinned in `workspace.blood`)  
> **Target Plugin Formats:** CLAP `1.2.11`, VST3 `3.8.1+`, Audio Unit (AUv2 + AUv3), LV2 `1.18.10`, Standalone (macOS, Linux, Windows), **WebAssembly (`AudioWorklet` ESM, WAM 2.0, WCLAP32)**, plus optional bring-your-own-SDK Pro Tools AAX (`BLOOD_AAX_SDK_DIR`)  
> **Research & Audit Baseline:** [Research Archive `01`–`08` (`docs/research/README.md`)](../research/README.md) · [Independent Architecture Review (`docs/codex-astra-review.md`)](../codex-astra-review.md)

---

## 1. Executive Vision, Goals, Non-Goals & Licensing Model

### 1.1 Vision: Why Blood DSP Replaces C++17 + DPF Across the Entire Portfolio

Across Helge Sverre's six active plugin repositories (**7 shipping plugins**: `Awakth`, `NineOhNine`, `PathogenFx`, `PathogenArp`, `ThreeOhThree`, `Reverberb`, and `Spectral Afterimage`) — plus his hardware SysEx projects (`sysex-util`, `virooos`/`virus-c-web`, `virus-dump`) — a disciplined engineering craft already exists: framework-free DSP cores, headless-testable UI geometry models, zero WebViews, deterministic framebuffer screenshot captures, and multi-format validator gates (`pluginval`, `clap-validator`, `auval`, `lv2_validate`, and `../vst-host`). Yet every single repository currently pays a steep C++/DPF tax (empirically cataloged in [01-local-plugins-audit.md](../research/01-local-plugins-audit.md)):

- **15 mandatory patches against upstream DPF (`4238e1c7`)** copy-pasted across repos (missing VST3 sample-accurate automation, missing parameter string formatting/parsing, missing tail API, CLAP latency-threading & chunked-state failures, 1-frame buffer assertions, AUv2 asymmetric I/O & single-bus failures, spurious AU `resourceUsage` plists, macOS Pugl mixed-DPI/quarter-size/first-click bugs, stale NanoVG OpenGL stencil buffers, macOS Objective-C class collisions, RtAudio teardown deadlocks, and Windows MSVC incompatibility forcing MinGW-w64).
- **~8,000+ LOC of duplicated infrastructure** across the 6 repos (~1,500 LOC of DPF patch scripts, ~1,500 LOC of CMake/`justfile`/signing/CI boilerplate, ~2,000 LOC of parameter registries, ~3,000 LOC of NanoVG widgets, plus 4–5 separate copies of PolyBLEP oscillators, ZDF/TPT filters, delay lines, sequencers, and FTZ/DAZ guards).
- **Structural architectural walls:** `DISTRHO_PLUGIN_WANT_DIRECT_ACCESS` breaks out-of-process hosts (stopping `Spectral Afterimage`'s Capture/Clear buttons and 160-band waterfall completely), OpenGL creates multi-instance driver instability and blocks native Windows MSVC, AUv2 silently drops 10 individual drum outputs in `NineOhNine`, and C++/DPF offers no first-class path to **zero-import WebAssembly (`AudioWorklet` / WAM 2.0 / WCLAP32)**, **MIDI 2.0 UMP / MPE v1.0**, or **Aura-class SysEx Hardware Synth Editors & Librarians**.

**Blood DSP** eliminates these failure modes from first principles. By authoring **one** plugin codebase in Anomaly's **Blood `0.0.26`** — exploiting Blood's zero-RC ownership, `linear` (`?Discard`) resource types, typed capability effects (`needs {}` vs. mockable `needs { MidiHardware }` / `needs { LicenseVerifier }`), package-level capability isolation (`caps: []`), native LLVM `-O3` SIMD codegen (`1.07 ns/sample` ARM64 NEON; `3.68 ns/sample` WASM SIMD128 in **6.4 KB gzipped** with **0 imports**!), **`0.0.26`'s strictly `caps: []` first-party `pkg/audio`** (`7,737 B` raw / `0` imports on `wasm32-unknown`!) alongside `pkg/bsqlite` / `pkg/fuzzy` / `pkg/watch`, and zero-FFI `blood_dsp_ui` `FrameBuffers` — a single plugin (or multi-plugin suite) compiles cleanly into **CLAP, VST3, AUv2, AUv3, LV2 (with auto-generated `.ttl`), Standalone, and Web (`wasm` / `wam2` / `wclap`)** with zero per-format boilerplate, zero OpenGL, zero mandatory WebViews, zero Emscripten/WASI-SDK, and 100% permissive licensing.

### 1.2 Core Goals

1. **Single-Codebase Native + Web Multi-Format Authoring (Including Multi-Plugin Suites):** Define metadata, bus layouts, parameters (with `group` hierarchy & dynamic rescan), versioned state, undo/redo transactions, DSP, and optional UI once in Blood; emit spec-compliant CLAP, VST3, AUv2, AUv3, LV2 (+ auto-generated `manifest.ttl`/`<plugin>.ttl`), Standalone (live, preview synth, headless capture, offline CLI), and **WebAssembly (`--formats wasm,wam2,wclap`)** — including multi-plugin suites (`PathogenFx` + `PathogenArp` via `--suite`) and signed OS distribution installers (`blood-dsp package --installer pkg|dmg|inno|msi|deb|rpm|tarball`).
2. **Full Portfolio & Hardware-Editor Topology Parity (Zero Format Regressions):** Support `0→2` synths, `0→12` multi-out drum machines (including AUv2!), `4→2` stereo+sidechain effects, `0→0` MIDI-only processors, `1→1`/`2→2` flexible mono/stereo effects with finite or infinite tail, offline render quality switching (`BLOOD_PROCESS_OFFLINE`), mid-session sample-rate changes, dynamic latency, AND hybrid hardware-editor topologies (`0→0` `aumi`, `0→2` `aumu`, `2→2` `aumf` Audio+MIDI bridge with round-trip latency PDC & `0xF8` clock sync).
3. **4-Layer Real-Time Safety (Native & WASM) + Production Diagnostics:** Combine compile-time `needs {}` capability exclusion, compile-time `linear` (`?Discard`) asset retirement (preventing heap drops on the audio thread), deterministic `@budget(max_heap_allocs: 0)` / `blood profile --alloc` verification, external C-shim FTZ/DAZ + static `Mutex` lint (`blood-dsp lint-rt`) / LLVM `RTSan`, mandatory algorithmic `DENORM_BIAS` + JS `try/catch` trap guarding on `wasm32-unknown`, Apple CoreAudio Real-Time Workgroups (`os_workgroup_join`) / `clap.thread-pool`, and zero-alloc fault-latched crash/trap diagnostic reporting (`[Reset DSP]` / `[Export Bug Bundle]`).
4. **Full Out-of-the-Box MIDI 1.0, MPE v1.0, MIDI 2.0 UMP & Microtuning (`blood_dsp_midi` + `blood_dsp_synth.tuning`):** Unify MIDI 1.0 (Running Status, transparent `0xF8..0xFF` interleaving, 14-bit CCs, RPN/NRPN, SMF `.mid` export), MPE v1.0 (dual Lower/Upper zones, RPN `00 06` MCM collision arbitration, mandatory Note-Off member-expression latching), MIDI 2.0 UMP (`MT=0x0..0xF`, 16-bit velocity, Pitch 7.9/7.25, RPNC/APNC, Per-Note Pitch Bend, Per-Note Management `Detach`/`Reset`, exact `M2-115-U` Appendix-D scaling), and microtuning (`.scl`/`.kbm`, `clap.tuning/2`, opt-in 0-BSD `ODDSound/MTS-ESP`) into one canonical sample-accurate `NormalizedEvent` stream.
5. **First-Class SysEx & Hardware Synth Editor/Librarian Platform (`blood_dsp_hw` + `blood_dsp_hw_librarian` + `shims/midi_hw/`):** Pair zero-alloc MIDI 1.0/UMP `SysEx7`/`SysEx8`/`MDS` codecs with a mockable off-RT `service MidiHardware` (direct CoreMIDI UMP, Windows MIDI Services/WinMM, ALSA/PipeWire UMP, WebMIDI — bypassing DAW SysEx stripping), 6-byte-aligned DIN pacing, 30–60 Hz drag coalescing, 2-layer echo suppression, WASM-clean `blood_dsp_hw` (`caps: []` + `pkg/fuzzy`) + quarantined desktop `blood_dsp_hw_librarian` (`pkg/bsqlite` WAL + `pkg/watch`, zero external `libsqlite.dylib`), safe opt-in Total Recall, and tiered parameter exposure (`<5 ms` target / `<15 ms` CI gate / `<50 ms` hard fail warm AUv2 open, avoiding Aura Virus Editor's 11,606-param 1.4 s tax).
6. **Modern Accessible Native & Browser 2D GUI Without OpenGL or WebView Bloat:** Ship a pluggable `Editor` trait defaulting to Tier-1 Pure-Blood SIMD CPU rasterization over zero-FFI `blood_dsp_ui` `FrameBuffers` — with built-in native & web Accessibility (A11y: `NSAccessibilityElement` / Win32 UIA / ARIA DOM mirror), full keyboard navigation, WCAG AA / color-blind theme tokens, UTF-8/CJK glyph fallback, host context menus (`clap.context-menu/1` / VST3 `IComponentHandler3`), remote control pages (`clap.remote-controls/2`), and undo/redo coalescing — blitted via ~600 LOC native child-view shims on desktop (`CAMetalLayer` / `BitBlt` / `MIT-SHM`) AND lazy-loaded main-thread `ui.wasm` into a Shadow DOM `<canvas>` on the web.
7. **Out-of-Process-Safe Telemetry, Cross-Format Presets & Zero-Patch Validator Compliance:** Replace raw direct-access pointers with `@align(128)` Apple-Silicon-safe lock-free `TelemetryBus` / `CommandChannel` abstractions (and dual `SharedArrayBuffer` / `MessagePort` on web); support `.bdsp-preset` / `clap.preset-discovery-factory/2` / `.vstpreset` / `.aupreset` / LV2 `pset:Preset` + clipboard exchange; ship opt-in DRM-free `service LicenseVerifier`; and pass `clap-validator`, `pluginval` (strictness 10), `auval -strict -real-time-safety`, `sord_validate`, `lv2lint`, `../vst-host`, Node v22 WASM parity, and `MidiHardware.FakeVirus` CI gates automatically via `blood-dsp`.

### 1.3 Non-Goals

- **No VST2 support:** VST2 licensing closed in October 2018 and carries proprietary legal risk.
- **No OpenGL dependency:** Deprecated on macOS, source of AMD/NVIDIA mixed-DPI crashes on Windows, requires MinGW-w64 `GL/glext.h` hacks, and causes multi-instance context switching bugs.
- **No mandatory WebView runtime:** WebView is strictly an opt-in Tier-3 package (`M6`), never coupled to core plugins (0/6 of Helge's shipping plugins use WebViews; avoids 50–150 MB RAM overhead and Linux GTK3/4 symbol clashes).
- **No Emscripten or WASI-SDK dependency for Web/WASM:** Bare `blood build --target wasm32-unknown --emit cdylib` compiles zero-import DSP, UI, and WCLAP32 binaries natively using LLVM + `wasm-ld`.
- **No public coupling to `clap-wrapper` internals:** User plugins target `blood_dsp_plugin` traits and the canonical `blood_dsp_v1` ABI; format adapters remain swappable without changing plugin code.
- **No `typenum`-style compile-time audio-graph gymnastics as the primary API:** Lead with readable, zero-alloc imperative Blood structs with explicit `prepare` / `reset` / `process` lifecycles.
- **No bundled proprietary Pro Tools AAX SDK:** Core Blood DSP stays 100% permissive and zero-NDA; commercial users with an Avid NDA can opt into Pro Tools AAX via `clap-wrapper`'s AAX bridge by supplying `BLOOD_AAX_SDK_DIR` (never vendored in this repo).
- **No copyleft contamination:** Zero AGPLv3/GPLv3 dependencies in framework packages, format shims, or DSP standard library.

### 1.4 Licensing Model (100% Permissive Stack)

Every layer of Blood DSP is strictly permissive (**MIT / Apache-2.0 / ISC / BSD-3-Clause**), enabling unrestricted open-source and closed-source commercial plugin distribution with zero royalties or SDK contracts:

| Layer / Component | License | Primary-Source Verification |
|---|---|---|
| **Blood DSP Framework, DSP/MIDI/HW Stdlib, UI & Shims** | **MIT OR Apache-2.0** (dual-licensed) | First-party Blood & C/Obj-C/JS code in this repository |
| **CLAP `1.2.11` Headers (`free-audio/clap`)** | **MIT** | `free-audio/clap/LICENSE` |
| **`free-audio/clap-wrapper` `v0.14.0`** | **MIT** | `free-audio/clap-wrapper/LICENSE` |
| **Steinberg VST 3 SDK `3.8.1+`** *(pinned for `IMidiMapping2` ABI fix!)* | **MIT** *(re-licensed Oct 20, 2025)* | `steinbergmedia/vst3sdk/LICENSE.txt` & `README.md` §700 (VST logo optional) |
| **Steinberg `vst3_c_api` (Phase 2 direct VST3)** | **BSD-3-Clause** | `steinbergmedia/vst3_c_api/LICENSE.txt` |
| **Apple `AudioUnitSDK` & macOS SDK Frameworks** | **Apache-2.0** / Apple OS SDK | `apple/AudioUnitSDK/LICENSE.txt`; macOS `26.2` SDK |
| **LV2 `1.18.10` Core & Extension Headers** | **ISC** | `/opt/homebrew/include/lv2/**` (`SPDX-License-Identifier: ISC`) |
| **WAM 2.0 API (`@webaudiomodules/api`) & WCLAP (`WebCLAP/*`)** | **MIT** | `webaudiomodules/api/LICENSE`, `WebCLAP/*/LICENSE` |
| **Standalone Audio, Direct MIDI & Opt-In Microtuning (`miniaudio`, OS MIDI APIs, `pkg/bsqlite`, `ODDSound/MTS-ESP`)** | **MIT-0 / 0-BSD / MIT** | Zero Steinberg ASIO SDK; zero external `libsqlite.dylib`; optional `shims/mts_esp/` client is 0-BSD |
| **DSP Algorithm Clean-Room Rule** | **Original / MIT / BSD-3 / Public Domain** | Only MIT/BSD references (Signalsmith DSP, `CytomicSVF`, `sst-voicemanager`, DaisySP, Blood `pkg/audio`, published DAFx/JAES/MIDI specs); **never** port GPLv3 ChowDSP/SST modules |

---

## 2. System Architecture Overview

### 2.1 End-to-End Compilation & Multi-Format Bundling Pipeline

One Blood plugin codebase (`caps: []`) compiles once per target architecture into native binaries (`staticlib` on Apple `arm64` & Linux ELF; sibling `cdylib` on `macos-x64` & `windows-x64`) AND bare zero-import WebAssembly (`--target wasm32-unknown --emit cdylib` for `dsp.wasm`, lazy `ui.wasm`, and `wclap.wasm`) exposing the canonical `blood_dsp_v1` C-ABI via `blood_dsp_cabi` / `blood_dsp_web`. The `blood-dsp bundle` CLI links minimal native/web shims, generates static discovery metadata (`manifest.ttl`/`<plugin>.ttl`, `moduleinfo.json`, clean `Info.plist`, WAM 2.0 `descriptor.json`), and stages every desktop & browser target:

```mermaid
flowchart TD
    subgraph Author["Single Plugin Codebase (Pure Blood, caps: [])"]
        PCode["MyPlugin: PluginShared + MainThread + AudioProcessor + Editor\n(+ optional blood_dsp_hw DeviceProfile for Hardware Editors)"]
        CoreLibs["blood_dsp_plugin + blood_dsp_params + blood_dsp_core\n+ blood_dsp_midi + blood_dsp_synth + blood_dsp_ui + blood_dsp_ui_cpu"]
        PCode --> CoreLibs
    end

    subgraph Cabi["FFI & Web Export Quarantine Boundary (Generated Entry Package)"]
        Bridge["Generated target/entry + blood_dsp_cabi (@export blood_dsp_v1)\n--emit-header, --rt-prefix plugin_slug, scoped try_with_box_mut\n+ unstrand_after_trap, pairwise ChannelPair dispatch"]
        WebBridge["blood_dsp_web (blood_dsp_wasm_v1)\nSplit dsp.wasm + lazy ui.wasm + 0->0 Web silent out\n0-import wasm32-unknown + target-width ABI asserts"]
    end

    Author --> Bridge
    Author --> WebBridge

    subgraph Compile["blood build (BLOOD_CPU=generic, MACOSX_DEPLOYMENT_TARGET=14.4)"]
        Static["Native --emit staticlib (.a)\nApple arm64 (macOS/iOS) & Linux ELF"]
        Cdylib["Native --emit cdylib (.dylib/.dll)\nmacos-x64 & windows-x64 (+ lipo Universal2)"]
        WasmOut["Web --target wasm32-unknown --emit cdylib\ndsp.wasm (7.7-15 KB raw, 0 imports) + ui.wasm\nWCLAP32 via BLOOD_WASM_LD (2.6-3.4 KB raw, 0 imports)"]
    end

    Bridge --> Static
    Bridge --> Cdylib
    WebBridge --> WasmOut

    subgraph Shims["Minimal Native & Web Shims (FTZ/DAZ outside native process())"]
        ClapShim["shims/clap_entry (~25 LOC C)\nconst clap_plugin_entry_t clap_entry"]
        WrapShim["shims/clap_wrapper (Phase 1, MIT, Patched v0.14.0)\nCLAP -> VST3 (3.8.1+, all auto pts) / AUv2 / AUv3 / Standalone"]
        Lv2Shim["shims/lv2 (Direct C99)\nlv2_descriptor + lv2ui_descriptor"]
        ViewShim["shims/platform_view (~600 LOC)\nNSView/CAMetalLayer, WS_CHILD/BitBlt, X11/MIT-SHM"]
        MidiHwShim["shims/midi_hw (Direct OS MIDI, off-RT)\nCoreMIDI UMP / WinMIDI2+WinMM / ALSA-PW UMP / WebMIDI"]
        WebShim["shims/web (Zero-GC JS <8 KB)\nAudioWorklet SAB+MessagePort (silent out for 0->0),\nBloodWamProcessor, Shadow DOM canvas ui.wasm, WCLAP32"]
        DirectShim["Phase 2 Optional Direct Shims\nvst3_c_api.h (mapped MIDI 2.0 IMidiMapping2) + Direct AUv2 UMP C99"]
    end

    Static --> ClapShim
    Cdylib --> ClapShim
    Static --> Lv2Shim
    Cdylib --> Lv2Shim
    ClapShim --> WrapShim
    ViewShim --> ClapShim
    ViewShim --> Lv2Shim
    MidiHwShim -. "Optional HW Editors" .-> ClapShim
    MidiHwShim -. "Optional HW Editors" .-> Lv2Shim
    WasmOut --> WebShim
    Static -. "Phase 2" .-> DirectShim
    Cdylib -. "Phase 2" .-> DirectShim

    subgraph Bundler["blood-dsp bundle + package + Metadata Reflection (blood_dsp_describe)"]
        MetaGen["Auto-generate (single plugin or --suite):\n- LV2 manifest.ttl & N plugin.ttl (w/ rsz:minimumSize)\n- VST3 Contents/Resources/moduleinfo.json (multi-class)\n- Clean AUv2/AUv3 Info.plist (multi-entry AudioComponents)\n- WAM 2.0 descriptor.json & WCLAP32 .wclap.tar.gz\n- Ad-hoc/DevID sign, notarize & OS installers (pkg/dmg/inno/deb/rpm)"]
    end

    ClapShim --> Bundler
    WrapShim --> Bundler
    Lv2Shim --> Bundler
    WebShim --> Bundler

    subgraph Outputs["Shipping Artifacts (Validated by blood-dsp validate)"]
        OutClap["MyPlugin.clap\n(clap-validator)"]
        OutVst3["MyPlugin.vst3\n(pluginval L10 + vst-host)"]
        OutAu2["MyPlugin.component\n(auval -strict -real-time-safety)"]
        OutAu3["MyApp.app + MyPlugin.appex\n(macOS & iOS AUv3)"]
        OutLv2["MyPlugin.lv2/\n(sord_validate + lv2lint)"]
        OutStd["MyPlugin Standalone\n(Live / Preview / Capture / CLI)"]
        OutWeb["Web Targets\nAudioWorklet ESM (--formats wasm)\nWAM 2.0 (--formats wam2)\nWCLAP32 (--formats wclap)"]
    end

    Bundler --> OutClap
    Bundler --> OutVst3
    Bundler --> OutAu2
    Bundler --> OutAu3
    Bundler --> OutLv2
    Bundler --> OutStd
    Bundler --> OutWeb
```

### 2.2 Runtime Thread & Dataflow Architecture

Blood DSP enforces **five strictly separated runtime domains** — mirroring Clack's 3-domain ownership split (`Shared` / `MainThread` / `AudioProcessor`), plus a dedicated `BackgroundWorker / Reaper` (and optional `Hardware MIDI I/O Worker` for SysEx editors), and a decoupled `UI / Editor` layer (desktop child view or browser main-thread `ui.wasm`). Every boundary crossing the RT audio thread is strictly lock-free, `@align(128)` Apple-Silicon-padded (or `SharedArrayBuffer` / `MessagePort` on the web), and zero-allocation:

```mermaid
flowchart LR
    subgraph Main["MainThread Domain (Non-RT, Host UI/Main Thread)"]
        MState["MainThread S, P\ninit / activate / deactivate (SR change safe)\nVersioned State, .bdsp-preset & UndoStack\nOptional blood_dsp_hw_librarian (bsqlite WAL)\n& Opt-In LicenseVerifier / Fault Reporter"]
    end

    subgraph Shared["Shared Domain (Thread-Safe, @align(128) Lock-Free / Web SAB+Port)"]
        Params["ParamStore\nAtomic u32 array (f32 bitcast)\n+ Atomic u64 Dirty Bitmask\n+ ParamSource Tagging"]
        CmdQ["CommandChannel (SPSC)\nUI -> Audio (Capture, Clear, Audition)"]
        AssetIn["AssetIncoming (SPSC)\nWorker -> Audio (linear Asset / TuningTable)"]
        AssetOut["Pre-Allocated Reusable Return Slots\nAudio -> Worker (0 allocs, 0 _free; no box_retire!)"]
        HwRings["RT <-> HW SPSC Rings\n(Notes, CCs, 0xF8 Clock, Activity)"]
        TelRing["TelemetryBus + DiagRing\nSPSC Scope + TripleBuffer T FFT\n+ Bounded-CAS AtomicF32 Meters + 8B Fault Codes"]
    end

    subgraph Audio["AudioThread Domain (Hard RT: needs {}, fails {}, 0 allocs, 0 frees, 0 locks)"]
        Ftz["Outer C Shim (Native) / JS try-catch (WASM)\nMXCSR 0x8040 / FPCR.FZ + try_with_box_mut + unstrand_after_trap\n+ Pairwise Cross-Ch Alias Check + Offline Flag + DENORM_BIAS"]
        MidiNorm["blood_dsp_midi.MidiNormalizer\nMIDI 1.0 + MPE v1.0 + UMP MT=0x0..0xF\n+ TuningTable (7.25 > 7.9 > MTS-ESP/.scl)\n-> NormalizedEvent + EventSlice (32|64)"]
        Proc["AudioProcessor S (compact linear state in std.hot)\nExclusive mut self on AudioThread\nSmoothers + DSP + SoA VoiceManager\nLinear Slot Swap (zero drop, zero _free!)"]
        Ftz --> MidiNorm --> Proc
    end

    subgraph Worker["BackgroundWorker, Reaper & Optional HW MIDI Thread"]
        Loader["Async Asset Builder\n(IR FFT, Wavetables, .scl/.kbm, Disk Presets)\nLV2 Worker / PoolTasks / Diag Log Flusher"]
        Reaper["ReaperCap-Sealed Asset Reclaimer\nreclaim(cap, move old_asset)\nCompile-blocked from AudioThread!"]
        HwIo["blood_dsp_hw Worker\nneeds { MidiHardware, Clock }\nEndpoint-Atomic Msg Scheduler (0xF8-only mid-SysEx)\nDrag Coalescer + Coherent Echo Guard + Local-Auth Recall"]
    end

    subgraph UI["UI / Editor Domain (Main Thread, Pluggable Editor Trait)"]
        Pacer["Frame Pacer\nDesktop: CADisplayLink / DwmFlush / CLAP Timer\nWeb: requestAnimationFrame"]
        Scene["blood_dsp_ui (caps: [], zero WindowHost FFI)\nHeadless UiModel + A11yNode Tree + Undo/Redo\n-> FrameBuffers (32x32 Dirty Tiles)"]
        Raster["blood_dsp_ui_cpu (Tier-1 SIMD)\nDesktop Native OR Lazy Web ui.wasm\n(or Tier-2 GPU / Tier-3 WebView)"]
        Native["Native shims/platform_view (NSAccessibility/UIA) OR\nWeb Shadow DOM canvas + ARIA DOM Mirror"]
        Pacer --> Scene --> Raster --> Native
    end

    MState -- "activate() -> move P" --> Proc
    Proc -- "deactivate(move P)" --> MState
    MState -- "Save / Load / Preset" --> Params
    MState -- "Spawn async build" --> Loader
    MState <--> HwIo

    Params -- "Dirty-bitmask Relaxed load" --> Proc
    CmdQ -- "Wait-free try_pop" --> Proc
    AssetIn -- "Wait-free try_pop (linear)" --> Proc
    Proc -- "Mandatory linear move" --> AssetOut
    Proc <--> HwRings
    HwRings <--> HwIo
    HwIo <--> Params
    Proc -- "Wait-free push / swap / CAS max" --> TelRing

    Loader -- "Pre-faulted linear asset" --> AssetIn
    AssetOut -- "Drain & free off-RT" --> Reaper

    TelRing -- "Wait-free read at 60/120 Hz" --> Pacer
    Scene -- "Host Param Gesture + Atomic store" --> Params
    Scene -- "Non-blocking try_push" --> CmdQ
```

---

## 3. Workspace & Package Architecture

### 3.1 Canonical `workspace.blood` Layout

The repository is structured as a single Blood `0.0.26` workspace with strict capability boundaries separating pure DSP/UI packages (`caps: []`) from the quarantined FFI package (`blood_dsp_cabi`), off-RT desktop librarian (`blood_dsp_hw_librarian`), CLI bundler (`tools/cli`), and thin native C/C++/Obj-C shims (`shims/`):

```blood
// workspace.blood
Workspace {
    toolchain: "0.0.26"
    members: [
        "packages/blood_dsp_core",
        "packages/blood_dsp_midi",
        "packages/blood_dsp_params",
        "packages/blood_dsp_synth",
        "packages/blood_dsp_plugin",
        "packages/blood_dsp_hw",
        "packages/blood_dsp_hw_librarian",
        "packages/blood_dsp_ui",
        "packages/blood_dsp_ui_cpu",
        "packages/blood_dsp_cabi",
        "packages/blood_dsp_web",
        "packages/blood_dsp_test",
        "tools/cli",
        "examples/*",
    ]
}
```

```text
blood-dsp/
├── workspace.blood
├── packages/
│   ├── blood_dsp_core/        # caps: [] — Directly links Blood 0.0.26 `pkg/audio` (now strictly `caps: []`!); buffers, SIMD, filters, delays, FFT, oversampling, rt_sync (SpscU64Ring, LinearAssetPipe, TripleBuffer, DiagRing)
│   ├── blood_dsp_midi/        # caps: [] — RT-safe MIDI 1.0 wire parser, MPE v1.0 dual-zone MCM & latching, MIDI 2.0 UMP MT=0x0..0xF + M2-115-U scaling, MidiNormalizer, SmfWriter, blood_dsp_midi.sysex
│   ├── blood_dsp_params/      # caps: [] — Declarative ParamSpec (w/ group & version_added), curves, unit format/parse, ParamStore, Smoother, StateCodec, .bdsp-preset & UndoStack/Transaction
│   ├── blood_dsp_synth/       # caps: [] — @derive(std.SoA) 4-lane SIMD VoiceManager (detached/Pitch 7.9 & 7.25/MPE/CLAP poly-mod), ModMatrix, blood_dsp_synth.tuning (.scl/.kbm TuningTable), BBT TransportTracker, sequencers
│   ├── blood_dsp_plugin/      # caps: [] — PluginMeta, BusLayout (incl. HardwareTopology), PluginShared / MainThread / AudioProcessor / Editor traits, RemoteControlPage, opt-in LicenseVerifier service, state schema
│   ├── blood_dsp_hw/          # caps: [] — WASM-clean core hardware-editor logic over `service MidiHardware` (100% mockable!) + pkg/fuzzy (`caps: []`); SysExParamBinding, 6B-aligned TX Pacer, Drag Coalescer, Echo Guard, BulkTransferFsm, TotalRecallChunk
│   ├── blood_dsp_hw_librarian/# caps: [.Clock, .Env, .Fs, .Stdio] — Quarantined off-RT desktop patch librarian using first-party `pkg/bsqlite` WAL + `pkg/watch` (zero external libsqlite.dylib)
│   ├── blood_dsp_ui/          # caps: [] — Headless UiModel, A11yNode tree, WCAG AA/color-blind theme tokens, zero-FFI FrameBuffers/HostEvent mirror (no pkg/ui WindowHost FFI), Audio & Hardware-Editor Widget Kit, TelemetryBus
│   ├── blood_dsp_ui_cpu/      # caps: [] — Tier-1 Pure-Blood SIMD 2D software rasterizer (32x32 dirty tiles, UTF-8/CJK fallback) + offscreen PNG capture + lazy Web ui.wasm target
│   ├── blood_dsp_cabi/        # Native FFI quarantine — blood_dsp_v1 (provisional through M0) @export/@c_fn/@indirect ABI, scoped try_with_box_mut + unstrand_after_trap, compact linear state in std.hot, pairwise ChannelPair staging, fault-latch hooks, MidiHardware.Live & MTS-ESP bridges
│   ├── blood_dsp_web/         # Web/WASM export quarantine — bare wasm32-unknown blood_dsp_wasm_v1 (dsp.wasm) & ui_wasm_v1 (ui.wasm) keep-alive roots (target-width C-ABI static_asserts)
│   └── blood_dsp_test/        # Test/QA harness — full-path @budget zero-alloc & zero-_free wrappers, IR/FFT/THD/null tests, MIDI/MPE/SysEx/tuning fuzzers (--fuzz 5s), golden WAV/PNG comparator, RTSan & Node WASM runner
├── shims/
│   ├── include/               # Shared C99 ABI headers: blood_dsp_v1.h (target-width ptrs + _Static_asserts), blood_rt_guard.h (MXCSR 0x8040 / FPCR.FZ + fault-latch + unstrand outside process())
│   ├── clap_entry/            # ~25 LOC C99: CLAP_EXPORT const clap_plugin_entry_t clap_entry + CLAP 1.2.0+ ref-counted init/deinit (incremented ONLY after verified non-trap success; reused by WCLAP32!)
│   ├── clap_wrapper/          # Phase 1 CMake glue pinning free-audio/clap-wrapper v0.14.0 (MIT) + tracked patches/ (all VST3 automation pts, >=256 note pool, MIDI/SysEx out) + VST3 SDK 3.8.1+ (MIT) + AudioUnitSDK (Apache-2.0) (+ optional BLOOD_AAX_SDK_DIR)
│   ├── lv2/                   # Direct C99 LV2 1.18 adapter (lv2_descriptor, lv2ui_descriptor, Atom/Patch/Worker/State/Time, rsz:minimumSize) + multi-plugin TTL emitter bridge
│   ├── platform_view/         # ~600 LOC native child-view blit + A11y shim: blood_view.h, mac_view.m (NSAccessibility), win_view.c (UIA), x11_view.c (zero OpenGL, dynamic Obj-C/Win32 classes)
│   ├── midi_hw/               # Off-RT Direct OS MIDI port transport: CoreMIDI UMP (macOS 14+ MIDISendUMPSysex/SysEx8), Windows MIDI Services + WinMM, ALSA Seq/UMP + PipeWire, WebMIDI
│   ├── mts_esp/               # Optional 0-BSD ODDSound/MTS-ESP client bridge (pure .scl/.kbm & clap.tuning/2 work without it)
│   ├── web/                   # Zero-GC Web runtime (<8 KB): AudioWorklet ESM (SAB+MessagePort), WAM 2.0 BloodWamProcessor + descriptor.json, WCLAP32 BLOOD_WASM_LD wrapper, Shadow DOM <canvas> + ARIA mirror
│   └── standalone/            # Desktop/preview/capture runner (CoreAudio w/ os_workgroup_join / WASAPI / PipeWire via miniaudio + CoreMIDI/WinMIDI2/ALSA UMP)
├── tools/
│   └── cli/                   # `blood-dsp` CLI: new (--archetype), build (--formats), bundle (--suite), test, lint-rt, bench, preview (--signal|--web), screenshots, validate (--web), install, sign, notarize, package (--installer)
└── examples/
    ├── gain/                  # M0/M1 foundation spike (CLAP/VST3/AUv2/LV2/Standalone + M1 wasm32 CI guardrail)
    ├── reverberb/             # M2 morphing plate benchmark (+ M3 --formats wasm web demo)
    ├── threeohthree/          # M2 acid synth + step seq benchmark (+ M3 --formats wasm web demo)
    ├── pathogen_fx/           # M3 4->2 sidechain + 46.875 kHz resampler benchmark (bundled as suite w/ pathogen_arp!)
    ├── pathogen_arp/          # M3 0->0 MIDI-only + UMP/SysEx + preview benchmark (multi-plugin --suite target)
    ├── nineohnine/            # M4 0->12 multi-out drum machine + SmfWriter .mid drag-out benchmark
    ├── spectral_afterimage/   # M4 STFT + infinite tail + out-of-process spectrum benchmark
    ├── awakth/                # M5 189-param poly-synth + CLAP poly-mod + MPE + MIDI 2.0 UMP + microtuning flagship benchmark
    └── virus_editor/          # M5 flagship Hardware Synth Editor & SQLite WAL Librarian (tested w/ MidiHardware.FakeVirus!)
```

### 3.2 Package Dependency Graph & `caps: []` Security Boundary

Blood's manifest capability system (`package.blood`) lets Blood DSP enforce an **airtight compile-time boundary**: none of the pure RT DSP/MIDI/UI packages can ever touch the filesystem, network, clock, raw `std.os.Libc`, `std.Unsafe`, `MidiHardware`, or C FFI — and `blood check` enforces this on every build:

```mermaid
flowchart TD
    subgraph PureZone["Pure Safe Blood Zone — caps: [], NO FFI, NO std.Unsafe"]
        StdAudio["Blood 0.0.26 pkg/audio\n(.Blood, strictly caps: [], WASM-clean)"]
        StdFuzzy["Blood 0.0.26 pkg/fuzzy\n(.Blood, caps: [])"]

        Core["blood_dsp_core\n(caps: [], links pkg/audio directly)"]
        Midi["blood_dsp_midi\n(caps: [], MIDI 1.0 + MPE + UMP + SysEx + SMF)"]
        Params["blood_dsp_params\n(caps: [], ParamStore + StateCodec + UndoStack)"]
        Synth["blood_dsp_synth\n(caps: [], VoiceManager + ModMatrix + TuningTable)"]
        Plugin["blood_dsp_plugin\n(caps: [], 3-Domain Traits + LicenseVerifier)"]
        Hw["blood_dsp_hw\n(caps: [] core over service MidiHardware;\nWASM-clean!)"]
        Ui["blood_dsp_ui\n(caps: [], zero-FFI FrameBuffers/HostEvent mirror\n+ A11yNode tree; NO pkg/ui WindowHost FFI)"]
        UiCpu["blood_dsp_ui_cpu\n(caps: [], SIMD rasterizer + UTF-8/CJK fallback)"]

        Core --> StdAudio
        Params --> Core
        Synth --> Core
        Synth --> Midi
        Synth --> Params
        Plugin --> Core
        Plugin --> Midi
        Plugin --> Params
        Plugin --> Synth
        Hw --> Midi
        Hw --> Params
        Hw --> Plugin
        Hw --> StdFuzzy
        Ui --> Params
        Ui --> Plugin
        UiCpu --> Ui
    end

    subgraph Quarantine["FFI, Direct OS MIDI, Librarian & Web Export Quarantine Zone"]
        Cabi["blood_dsp_cabi\n(ffi: Ffi { symbols: ['@indirect', 'blood_dsp_v1_*', 'blood_dsp_view_*', 'blood_midi_hw_*', 'blood_mts_*'] })"]
        WebPkg["blood_dsp_web\n(wasm32-unknown dsp.wasm & ui.wasm exports)"]
        HwLib["blood_dsp_hw_librarian (Optional Desktop Off-RT)\n(caps: [.Clock, .Env, .Fs, .Stdio]; pkg/bsqlite + pkg/watch)"]
        Shims["shims/{include, clap_entry, clap_wrapper, lv2,\nplatform_view, midi_hw, mts_esp, web, standalone}"]
        Cabi --> Plugin
        Cabi --> Hw
        Cabi --> UiCpu
        HwLib --> Hw
        WebPkg --> Plugin
        WebPkg --> UiCpu
        Cabi -. "C-ABI blood_dsp_v1" .-> Shims
        WebPkg -. "wasm32 blood_dsp_wasm_v1" .-> Shims
    end

    subgraph Tooling["Dev, Test & Bundling Zone"]
        Test["blood_dsp_test\n(test_caps: [.Fs, .Stdio, .Clock] + pkg/verify)"]
        Cli["tools/cli (blood-dsp)\n(caps: [.Fs, .Process, .Env, .Stdio])"]
        Test --> Plugin
        Test --> Hw
        Test --> UiCpu
        Cli --> Cabi
        Cli --> WebPkg
    end
```

**Representative `package.blood` Manifests (Authentic Blood `0.0.26`):**

```blood
// packages/blood_dsp_core/package.blood — Strictly pure `caps: []`, zero FFI, 100% wasm32-unknown safe!
// Blood 0.0.26 dropped WAV file writers from `pkg/audio`, making it strictly `caps: []` natively & on WASM!
Package {
    name: "blood_dsp_core"
    version: "0.1.0"
    caps: []
    deps: [
        Dep { name: "audio", source: .Blood }
    ]
    test_deps: [
        Dep { name: "verify", source: .Blood }
    ]
}
```

```blood
// packages/blood_dsp_cabi/package.blood — Sole native FFI quarantine boundary
Package {
    name: "blood_dsp_cabi"
    version: "0.1.0"
    caps: []
    deps: [
        Dep { name: "blood_dsp_plugin" }
        Dep { name: "blood_dsp_core" }
        Dep { name: "blood_dsp_params" }
        Dep { name: "blood_dsp_midi" }
        Dep { name: "blood_dsp_hw" }
        Dep { name: "blood_dsp_ui_cpu" }
    ]
    ffi: Ffi {
        symbols: [
            "@indirect",
            "blood_dsp_v1_*",
            "blood_dsp_view_*",
            "blood_midi_hw_*",
            "blood_mts_*",
        ]
    }
}
```

> **Security & Supply-Chain Guarantee:** Because `caps: []` (and zero `ffi`) is explicitly declared on every pure workspace and plugin author package (remember `blood guide packages`: omitting `caps` permits all capabilities, whereas `caps: []` locks them out!), neither a DSP library module nor any plugin author's `process()` code can ever declare `@export` or accidentally pull in `std.sys.Fs`, `std.sys.Net`, `std.os.Libc`, `std.Unsafe`, or an `extern service`. All `@export("blood_dsp_v1_*")` symbols live exclusively inside the thin entry crate generated automatically by `blood-dsp bundle` (`target/entry/package.blood`).

---

## 4. Plugin Authoring Experience in Real Blood `0.0.26` Syntax

Every line of Blood `0.0.26` below obeys the verified language ground truth from [02-blood-language-capabilities.md](../research/02-blood-language-capabilities.md) (compile-checked with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)`):

- **NO `dyn Trait`**, **NO associated types on traits**, **NO generic trait methods** — the 3-domain split uses explicit parameterized traits (`PluginShared`, `AudioProcessor<S>`, `MainThread<S, P: ?Discard>`, `Editor`).
- **NO `+ - * /` operator overloading on user structs**, **NO `as` casts** (`.to_f32()`, `.to_u64()`), **NO `import` statements** (qualified paths + `@prelude`), **NO `let mut`** (`let` is mutable by default; `mut` is for params/call sites).
- **NO `Atomic<f32>`** (`AtomicF32` wraps `Atomic<u32>` with `f32.to_bits()` / `std.f32.from_bits()`).
- **Linear-safe lifecycle + `ReaperCap` seal:** Because `PlateAudio` owns a `linear struct PlateTankAsset`, `PlateAudio` itself becomes non-`Discard` and is stored directly as a compact `linear` state in `std.hot` (never `Box.new(linear)`, which requires `Discard`), accessed via scoped `std.hot.try_with_box_mut`. `MainThread<S, P: ?Discard>` statically forces `deactivate(move proc, reaper_cap)` to reclaim it, while a module-private `ReaperCap { priv _seal: u8 }` token statically blocks `AudioProcessor.process()` from invoking `reclaim_*` (`privacy_violation`) — making both audio-thread heap drops and direct RT reclamation **compile errors**.

### 4.1 Framework Trait Surface (`blood_dsp_plugin`)

```blood
namespace blood_dsp_plugin

/// Domain 1 (Thread-Safe): Metadata, bus topology, parameter schema, atomic params & telemetry.
pub trait PluginShared {
    fn meta() -> PluginMeta;
    fn bus_layout() -> BusLayout;
    fn param_specs() -> Vec<ParamSpec>;
}

/// Domain 2 (Audio-Thread Exclusive): Pure RT DSP (`needs {}`, empty `fails {}`).
/// Compiler statically rejects Fs, Clock, Tasks, Libc, Mem.Arena, Unsafe, and extern service.
pub trait AudioProcessor<S> {
    fn prepare(mut proc: Self, cfg: ProcessConfig);
    fn reset(mut proc: Self);
    fn latency_samples(proc: Self) -> u32;
    fn tail_samples(proc: Self) -> u32; // 0xFFFF_FFFFu32 = infinite tail
    fn process(
        mut proc: Self,
        shared: S,
        mut io: AudioIo,
        events: [Event],
        transport: Transport,
    ) -> ProcessStatus;
}

/// Domain 3 (Main-Thread Exclusive): Lifecycle, versioned state I/O, partial presets.
/// `P: ?Discard` allows compact `linear` AudioProcessor types stored directly in `std.hot`.
pub trait MainThread<S, P: ?Discard> {
    fn activate(mut main: Self, shared: S, cfg: ProcessConfig) -> P;
    fn deactivate(mut main: Self, move proc: P, cap: blood_dsp_core.rt_sync.ReaperCap);
    fn save_state(main: Self, shared: S, mut out: buf<u8>);
    fn load_state(mut main: Self, shared: S, bytes: [u8]) -> bool;
    fn apply_partial_preset(mut main: Self, shared: S, scope: ParamScope, bytes: [u8]) -> bool;
}

/// Optional Pluggable Editor (Main-Thread Exclusive): Linear handle prevents leaked host views.
/// Full 11-method contract (`adjust_size`, `set_scale_factor`, `set_size`, `set_visible`,
/// `on_param_changed`, `on_param_mod_changed`, `on_state_reloaded`) is specified in `03-gui-tooling-and-testing.md` §1.2.
pub trait Editor {
    fn initial_size(ed: Self) -> Size2;
    fn resize_hints(ed: Self) -> ResizeHints;
    fn spawn(mut ed: Self, parent: ParentWindow, ctx: GuiContext) -> Option<EditorHandle>;
    fn on_host_timer_tick(mut ed: Self, now_ns: u64);
}
```

### 4.2 Complete Authoring Example: `BloodPlate` (One Codebase -> All 4 Formats + Standalone)

```blood
namespace example.blood_plate

// 1. Stable 31-bit Parameter IDs (< 0x8000_0000 for FL Studio VST3 safety; immutable once shipped)
const PARAM_MIX: u32 = 0
const PARAM_DECAY: u32 = 1
const PARAM_DAMPING: u32 = 2
const PARAM_BYPASS: u32 = 3

// 2. Shared Domain: Immutable/Atomic state safely accessed by MainThread, AudioThread, and UI
pub struct PlateShared {
    pub params: blood_dsp_params.ParamStore        // Wraps [Atomic<u32>; N] + Atomic<u64> dirty mask
    pub peak_l: blood_dsp_core.rt_sync.AtomicF32   // Atomic<u32> bitcast helper (no Atomic<f32> in 0.0.26)
    pub peak_r: blood_dsp_core.rt_sync.AtomicF32
}

pub fn PlateShared.new() -> PlateShared {
    PlateShared {
        params: blood_dsp_params.ParamStore.from_specs(PlateShared.param_specs()),
        peak_l: blood_dsp_core.rt_sync.AtomicF32.new(0.0f32),
        peak_r: blood_dsp_core.rt_sync.AtomicF32.new(0.0f32),
    }
}

impl blood_dsp_plugin.PluginShared for PlateShared {
    fn meta() -> blood_dsp_plugin.PluginMeta {
        blood_dsp_plugin.PluginMeta {
            id: "dev.blooddsp.example.plate",
            name: "BloodPlate",
            vendor: "Blood DSP",
            version: "0.1.0",
            // Format metadata declared ONCE — consumed by CLAP, VST3, AUv2/AUv3, and auto-TTL LV2:
            vst3_cid: b"BLDPLT0000000001",
            au_type: b"aufx",
            au_subtype: b"BPlt",
            au_manufacturer: b"Blds",            // >=1 uppercase char (Apple FourCC rule)
            lv2_uri: "https://blood-dsp.dev/plugins/blood-plate",
            category: .AudioEffect,
        }
    }

    fn bus_layout() -> blood_dsp_plugin.BusLayout {
        // Flexible stereo + mono negotiation (1->1 and 2->2 across ALL 4 formats!).
        // Sidechain (4->2), Multi-Out (0->12), and MIDI-Only (0->0) are declared in this same struct.
        blood_dsp_plugin.BusLayout {
            inputs: [blood_dsp_plugin.BusSpec { name: "Main In", channels: 2, role: .Main }],
            outputs: [blood_dsp_plugin.BusSpec { name: "Main Out", channels: 2, role: .Main }],
            extra_layouts: [(1u32, 1u32)],
            midi_in: false,
            midi_out: false,
            supports_in_place: true,
        }
    }

    fn param_specs() -> Vec<blood_dsp_params.ParamSpec> {
        // Unified ParamSpec fields across 00, 02, and README:
        // id, symbol, name, group, min, max, default_plain, scale (.Linear/.Logarithmic/.Power/.Stepped/.Toggle/.Enum),
        // unit, scope, modulatable, is_bypass, version_added
        [
            blood_dsp_params.ParamSpec {
                id: PARAM_MIX, symbol: "mix", name: "Mix", group: "Output",
                min: 0.0, max: 1.0, default_plain: 0.35,
                scale: .Linear, unit: .Percent, scope: .Sound,
                modulatable: true, is_bypass: false, version_added: 1u32,
            },
            blood_dsp_params.ParamSpec {
                id: PARAM_DECAY, symbol: "decay", name: "Decay", group: "Tank",
                min: 0.1, max: 12.0, default_plain: 2.4,
                scale: .Logarithmic, unit: .Seconds, scope: .Sound,
                modulatable: true, is_bypass: false, version_added: 1u32,
            },
            blood_dsp_params.ParamSpec {
                id: PARAM_DAMPING, symbol: "damping", name: "Damping", group: "Tank",
                min: 400.0, max: 18000.0, default_plain: 6500.0,
                scale: .Logarithmic, unit: .Hertz, scope: .Sound,
                modulatable: true, is_bypass: false, version_added: 1u32,
            },
            blood_dsp_params.ParamSpec {
                id: PARAM_BYPASS, symbol: "bypass", name: "Bypass", group: "Routing",
                min: 0.0, max: 1.0, default_plain: 0.0,
                scale: .Toggle, unit: .None, scope: .Routing,
                modulatable: false, is_bypass: true, version_added: 1u32,
            },
        ]
    }
}

// 3. Linear Heap Asset + ReaperCap Seal: Statically IMPOSSIBLE to drop OR free on the audio thread!
pub linear struct PlateTankAsset {
    pub delay_mem: Vec<f32>
}

// `ReaperCap { priv _seal: u8 }` is constructible ONLY inside the off-RT worker/main runtime.
// Calling `reclaim_tank` inside `AudioProcessor.process()` fails to compile (`privacy_violation`)!
pub fn reclaim_tank(_cap: blood_dsp_core.rt_sync.ReaperCap, move asset: PlateTankAsset) {
    let PlateTankAsset { delay_mem } = move asset
    let _ = move delay_mem // Freed safely on MainThread / Background Reaper
}

// 4. AudioProcessor Domain: Compact `linear` state stored directly in `std.hot` (no `Box.new`),
// accessed via scoped `std.hot.try_with_box_mut` (0 allocs, unwindable on trap).
pub struct PlateAudio {
    pub sample_rate: f64
    pub mix_smooth: blood_dsp_params.Smoother
    pub bypass: blood_dsp_core.SoftBypass
    pub plate: blood_dsp_core.DattorroPlate
    pub tank: PlateTankAsset
    // Pre-allocated reusable `std.hot` slot pipe — ZERO `box_retire` / `_free` calls on AudioThread!
    pub tank_pipe: blood_dsp_core.rt_sync.LinearAssetRtEnd<PlateTankAsset>
}

impl blood_dsp_plugin.AudioProcessor<PlateShared> for PlateAudio {
    fn prepare(mut proc: Self, cfg: blood_dsp_plugin.ProcessConfig) {
        proc.sample_rate = cfg.sample_rate
        proc.mix_smooth.prepare(cfg.sample_rate, 20.0f32)
        proc.bypass.prepare(cfg.sample_rate, 0u32)
        proc.plate.prepare(cfg.sample_rate)
    }

    fn reset(mut proc: Self) {
        proc.plate.reset()
        proc.mix_smooth.snap(0.35f32)
    }

    fn latency_samples(proc: Self) -> u32 {
        let _ = proc
        0u32
    }

    fn tail_samples(proc: Self) -> u32 {
        (proc.sample_rate * 12.0).to_u32_sat()
    }

    // Empty `needs {}` & empty `fails {}`:
    //   - Compiler statically rejects Fs, Clock, Tasks, Libc, Arena, Unsafe, extern service.
    //   - Compiler statically rejects dropping `old_tank` (`linear_not_consumed`).
    //   - Outer C shim brackets hardware FTZ/DAZ (MXCSR 0x8040 / FPCR.FZ) and in==out dispatch.
    fn process(
        mut proc: Self,
        shared: PlateShared,
        mut io: blood_dsp_core.AudioIo,
        events: [blood_dsp_core.Event],
        transport: blood_dsp_core.Transport,
    ) -> blood_dsp_plugin.ProcessStatus {
        let _ = transport

        // Layer-2 RT Safety: Swap into pre-allocated reusable return slot (0 allocs AND 0 `_free`!).
        // Dropping `old_tank` fails `linear_not_consumed`; calling `reclaim_tank` fails `privacy_violation`!
        if proc.tank_pipe.try_take_incoming() is .Some(next_tank) {
            let old_tank = std.mem.replace(mut proc.tank, move next_tank)
            proc.tank_pipe.return_to_reaper(move old_tank)
        }

        // Fast-path dirty-bitmask check (O(1) single Atomic<u64> load when idle)
        if shared.params.take_dirty_mask(0u64) != 0u64 {
            proc.mix_smooth.set_target(shared.params.get_f32(PARAM_MIX))
            proc.plate.set_decay(shared.params.get_f32(PARAM_DECAY))
            proc.plate.set_damping(shared.params.get_f32(PARAM_DAMPING))
            proc.bypass.set_bypassed(shared.params.get_bool(PARAM_BYPASS))
        }

        // Sample-accurate event-sliced processing in <= 64-sample sub-blocks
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
            if ev.param_id == PARAM_MIX {
                proc.mix_smooth.set_target(ev.value.to_f32())
            }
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

// 5. Versioned Binary State & Partial Presets via Blood's built-in `@derive(bind.Pack)`
@derive(bind.Pack)
pub struct PlateStateV1 {
    pub schema_version: u32 = 1
    pub mix: f32 = 0.35f32
    pub decay_s: f32 = 2.4f32
    pub damping_hz: f32 = 6500.0f32
    pub bypass: bool = false
}

pub struct PlateMain {
    pub editor: Option<blood_dsp_plugin.editor.EditorHandle>
    pub tank_worker: Option<blood_dsp_core.rt_sync.LinearAssetWorkerEnd<PlateTankAsset>>
}

impl blood_dsp_plugin.MainThread<PlateShared, PlateAudio> for PlateMain {
    fn activate(mut main: Self, shared: PlateShared, cfg: blood_dsp_plugin.ProcessConfig) -> PlateAudio {
        let (worker_end, rt_end) = blood_dsp_core.rt_sync.linear_asset_pipe<PlateTankAsset>(4u64)
        // Store non-RT worker end on PlateMain (reusable `std.hot` slot pool pre-allocated here!)
        main.tank_worker = .Some(move worker_end)
        let audio = PlateAudio {
            sample_rate: cfg.sample_rate,
            mix_smooth: blood_dsp_params.Smoother.linear(20.0f32, shared.params.get_f32(PARAM_MIX)),
            bypass: blood_dsp_core.SoftBypass.new(),
            plate: blood_dsp_core.DattorroPlate.new(),
            tank: PlateTankAsset { delay_mem: Vec.filled<f32>(16384, 0.0f32) },
            tank_pipe: move rt_end,
        }
        audio.prepare(cfg)
        audio
    }

    fn deactivate(mut main: Self, move proc: PlateAudio, cap: blood_dsp_core.rt_sync.ReaperCap) {
        let PlateAudio { tank, tank_pipe, .. } = move proc
        reclaim_tank(cap, move tank)
        tank_pipe.drain_reclaim(cap) { c, move a => reclaim_tank(c, move a) }
        if main.tank_worker is .Some(worker) {
            worker.drain_reclaim(cap) { c, move a => reclaim_tank(c, move a) }
            main.tank_worker = .None
        }
    }

    fn save_state(main: Self, shared: PlateShared, mut out: buf<u8>) {
        let _ = main
        let st = PlateStateV1 {
            schema_version: 1,
            mix: shared.params.get_f32(PARAM_MIX),
            decay_s: shared.params.get_f32(PARAM_DECAY),
            damping_hz: shared.params.get_f32(PARAM_DAMPING),
            bypass: shared.params.get_bool(PARAM_BYPASS),
        }
        st.pack(mut out)
    }

    fn load_state(mut main: Self, shared: PlateShared, bytes: [u8]) -> bool {
        let _ = main
        try {
            let r = bind.reader(bytes)?
            let st: PlateStateV1 = bind.Pack.unpack(bytes, mut r)?
            bind.finished(bytes, r)?
            if st.schema_version != 1 { return false }
            shared.params.set_f32(PARAM_MIX, st.mix)
            shared.params.set_f32(PARAM_DECAY, st.decay_s)
            shared.params.set_f32(PARAM_DAMPING, st.damping_hz)
            shared.params.set_bool(PARAM_BYPASS, st.bypass)
            true
        } catch {
            std.Malformed { .. } => false,
            bind.TooLarge { .. } => false,
        }
    }

    fn apply_partial_preset(mut main: Self, shared: PlateShared, scope: blood_dsp_params.ParamScope, bytes: [u8]) -> bool {
        // Partial presets (e.g. NineOhNine kits or Spectral Afterimage timbre presets):
        // update only parameters belonging to `scope` (leave `.Routing` / `.Sequencer` intact!)
        let _ = main
        try {
            let r = bind.reader(bytes)?
            let st: PlateStateV1 = bind.Pack.unpack(bytes, mut r)?
            bind.finished(bytes, r)?
            if scope == .Sound {
                shared.params.set_f32(PARAM_MIX, st.mix)
                shared.params.set_f32(PARAM_DECAY, st.decay_s)
                shared.params.set_f32(PARAM_DAMPING, st.damping_hz)
            }
            true
        } catch {
            std.Malformed { .. } => false,
            bind.TooLarge { .. } => false,
        }
    }
}

// 6. Optional Editor: Headless UiModel + Tier-1 Pure-Blood SIMD CPU Canvas (or HeadlessEditor)
// Holds a `Shared<PlateShared>` reference; implements the canonical 11-method `Editor` trait (`03` §1.2).
pub struct PlateEditor {
    pub shared: std.sync.Shared<PlateShared>
    pub canvas: blood_dsp_ui_cpu.CpuCanvas
}

impl blood_dsp_plugin.editor.Editor for PlateEditor {
    fn initial_size(ed: Self) -> blood_dsp_plugin.editor.Size2 {
        let _ = ed
        blood_dsp_plugin.editor.Size2 { w: 720u32, h: 420u32 }
    }
    fn resize_hints(ed: Self) -> blood_dsp_plugin.editor.ResizeHints {
        let _ = ed
        blood_dsp_plugin.editor.ResizeHints {
            mode: .AspectLocked,
            min: blood_dsp_plugin.editor.Size2 { w: 480u32, h: 280u32 },
            aspect_num: 12u32,
            aspect_den: 7u32,
        }
    }
    fn spawn(
        mut ed: Self,
        parent: blood_dsp_plugin.editor.ParentWindow,
        ctx: blood_dsp_plugin.editor.GuiContext,
    ) -> Option<blood_dsp_plugin.editor.EditorHandle> {
        let snap = std.sync.Shared.with(ed.shared) { s => s.params.snapshot() }
        .Some(ed.canvas.attach(parent, ctx, snap))
    }
    fn on_host_timer_tick(mut ed: Self, now_ns: u64) {
        let _ = now_ns
        let (pl, pr) = std.sync.Shared.with(ed.shared) { s => (s.peak_l.take_peak(), s.peak_r.take_peak()) }
        ed.canvas.render_dirty(pl, pr)
    }
}

// 7. Layer-3 Zero-Allocation RT Test Wrapper (private test wrapper — never put @budget on hot leaves!)
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
priv fn rt_process_checked(
    mut proc: PlateAudio,
    shared: PlateShared,
    mut io: blood_dsp_core.AudioIo,
    events: [blood_dsp_core.Event],
    transport: blood_dsp_core.Transport,
) -> blood_dsp_plugin.ProcessStatus {
    proc.process(shared, mut io, events, transport)
}
```

### 4.3 Zero Per-Format Boilerplate: Generated FFI Entry Package, Multi-Plugin Suites, Web & Hardware Editors

To ship `BloodPlate` across **CLAP, VST3, AUv2, AUv3, LV2, Standalone, Standalone `AudioWorklet` ESM (`wasm`), WAM 2.0 (`wam2`), and WCLAP32 (`wclap`)**, the plugin author writes **zero** format-specific C/C++/Obj-C/Turtle/JS code AND **zero** `@export` / `ffi` declarations inside their pure `caps: []` plugin package! Because Blood `0.0.26` forbids `@export(...)` in packages without `ffi` authority (`blood build --emit cdylib` rejects it), the author declares a pure Blood registration helper (or lists concrete types in `blood-dsp.toml`), and **`blood-dsp bundle` automatically generates a tiny FFI entry package (`target/entry/package.blood`)** declaring `ffi: Ffi { symbols: ["blood_dsp_v1_*"] }` that links the pure plugin + `blood_dsp_cabi` — and shipping a **multi-plugin suite** (`PathogenFx` + `PathogenArp` in one shared binary) simply registers N plugins in the same generated entry crate:

```blood
// Pure plugin author package (caps: [], ZERO ffi, ZERO @export!) — examples/blood_plate/entry.blood
namespace example.blood_plate.entry

pub fn register(mut reg: blood_dsp_plugin.PluginRegistry) -> i32 {
    blood_dsp_plugin.register_plugin<PlateShared, PlateMain, PlateAudio, PlateEditor>(mut reg)
}
```

```blood
// Multi-plugin suite (pure caps: [], ZERO @export!) — examples/pathogen/entry.blood
namespace example.pathogen.suite

pub fn register(mut reg: blood_dsp_plugin.PluginRegistry) -> i32 {
    let rc0 = blood_dsp_plugin.register_plugin<FxShared, FxMain, FxAudio, FxEditor>(mut reg)
    if rc0 != 1i32 { return rc0 } // Non-zero `1` = success (never `0`, which signals a caught trap!)
    blood_dsp_plugin.register_plugin<ArpShared, ArpMain, ArpAudio, ArpEditor>(mut reg)
}
```

```blood
// Auto-generated by `blood-dsp bundle` -> target/entry/package.blood + main.blood
// (Sole FFI export unit; binds pure plugin + blood_dsp_cabi -> blood_dsp_v1_* C-ABI)
Package {
    name: "blood_plate_entry"
    version: "0.1.0"
    caps: []
    deps: [
        Dep { name: "blood_plate", path: "../../examples/blood_plate" }
        Dep { name: "blood_dsp_cabi" }
    ]
    ffi: Ffi { symbols: ["blood_dsp_v1_*"] }
}
```

```sh
# Build, bundle, lint RT safety, validate & package installers (--format accepted as an alias for --formats):
blood-dsp new my_synth --archetype synth          # fx | synth | drum | midi-fx | spectral | hw-editor
blood-dsp lint-rt examples/blood_plate            # Static AST/dep check banning Mutex/Channel/Barrier in dsp/
blood-dsp bundle examples/blood_plate --formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap --release
blood-dsp bundle examples/pathogen --suite --formats clap,vst3,auv2,lv2,standalone --release
blood-dsp preview examples/blood_plate --signal impulse-chord       # sine|noise|chord|impulse-chord|drums|file.wav
blood-dsp preview examples/blood_plate --web --port 8080            # COOP/COEP dev host w/ WebMIDI + QWERTY
blood-dsp validate output/blood_plate/ --web                        # clap-validator, pluginval L10, auval, lv2lint, Node WASM
blood-dsp screenshots examples/blood_plate --scales 1.0,2.0
blood-dsp sign output/blood_plate/ --identity "Developer ID Application: ..."
blood-dsp notarize output/blood_plate/ --profile blood-dsp-notary
blood-dsp package output/blood_plate/ --installer pkg               # pkg | dmg | inno | msi | deb | rpm | tarball
```

**Hardware Synth Editors (`blood_dsp_hw`) — Hardware-Free CI via Typed `service MidiHardware`:**
Hardware editors reuse the exact same `PluginShared`/`MainThread`/`AudioProcessor`/`Editor` architecture while isolating direct OS MIDI port I/O strictly off the audio thread behind a mockable Blood `service` (compile- and test-verified in [08-sysex-and-hardware-editors.md](../research/08-sysex-and-hardware-editors.md) §6.2):

```blood
// AudioProcessor.process() has `needs {}` -> statically FORBIDDEN from calling MidiHardware!
// Off-RT hardware transport runs under `needs { blood_dsp_hw.MidiHardware }` and tests deterministically in CI:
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

## 5. Architectural Decisions Summary (ADRs)

Each ADR below captures the binding system-level decision, trade-off rationale, and pointer to its full implementation specification.

### ADR-1: CLAP-Superset Internal ABI (`blood_dsp_v1`, Provisional Through M0) + Phased Adapters (Patched `clap-wrapper` + Direct LV2 → Phase 2 Direct VST3/AUv2)
- **Decision:** Model Blood DSP's internal plugin traits and C-ABI (`blood_dsp_v1`, kept **explicitly provisional through the M0 spike** until full-path 0-alloc/0-free lease, trap unstranding, and packaged VST3 automation gates pass) as a **CLAP 1.2.11 superset** (plain `f64` params + curve/unit/`group` `module_path` metadata, 31-bit `< 0x80000000` stable IDs + LV2 symbols + AUv2 `au_order_rank`, dynamic parameter rescan via `BloodHostCallbacksV1.rescan_params`, declarative multi-bus layouts incl. `HardwareTopology`, explicit `f32`-primary + optional `f64` sample-format negotiation, full `BLOOD_EVT_TRANSPORT` / AU ramp / `u32` SysEx payloads with instance-owned output storage, non-destructive polyphonic modulation w/ independent presence bits, offline render switching `BLOOD_PROCESS_OFFLINE` + `blood_dsp_v1_set_render_mode()`, mid-session sample-rate lifecycle `deactivate()->activate(new_sr)`, versioned state, host context menus `clap.context-menu/1` / `IComponentHandler3`, `clap.remote-controls/2`, `clap.preset-discovery-factory/2`, `clap.tuning/2`, `clap.thread-pool`, and multi-plugin suites via N calls to `register_plugin`). In **Phase 1**, export native CLAP (via ~25-LOC C `shims/clap_entry`, incrementing `g_init_count` ONLY after verified non-trap success; also reused by WCLAP32!), project CLAP to **VST3 (MIT SDK `3.8.1+`, pinned for the `IMidiMapping2` `Midi2Controller` ABI fix), AUv2 (Apache-2.0 `AudioUnitSDK`), AUv3 (macOS/iOS), Standalone (w/ CoreAudio `os_workgroup_join`), and opt-in Pro Tools AAX (bring-your-own Avid NDA `BLOOD_AAX_SDK_DIR`)** via `free-audio/clap-wrapper` v0.14.0 (MIT) **plus tracked patches in `shims/clap_wrapper/patches/`** (preserving every VST3 automation point instead of `getPoint(nums - 1)`, fixing the growing 32-note vector to fixed `>=256`, and fixing VST3/AUv2 MIDI/SysEx/MIDI2 output drops & AUv2 timestamp-0 bugs before M1/M3), and ship a **Direct C99 LV2 1.18 adapter + build-time auto-generated `.ttl`** (accounting for full sequence framing in `rsz:minimumSize` & deferring `state:threadSafeRestore` until proven). In **Phase 2**, optionally swap in direct zero-C++ VST3 (`vst3_c_api.h` + **mapped MIDI 2.0 via `IMidiMapping2`** — NOT raw UMP, since VST3 events have no general UMP carrier — + `moduleinfo.json`) and direct AUv2 C-shim (`kMusicDeviceMIDIEventListSelect` native UMP + `OfflineRender`) behind the exact same `blood_dsp_v1` ABI.
- **Rationale:** Bolting CLAP onto a lowest-common-denominator API (like JUCE) leaks abstractions, whereas projecting CLAP downward is clean. Tracked patches on `clap-wrapper` close its verified v0.14.0 automation/MIDI gaps before M1/M3 while still saving 6,000+ LOC of initial DAW quirk engineering (`01` §9.2); meanwhile LV2 is absent from `clap-wrapper` and must be built directly with auto-`.ttl`. Keeping `blood_dsp_v1` provisional through M0 and wrapper-agnostic makes Phase 2 a zero-user-code swap.
- **Deep Dive:** [01-abi-and-format-adapters.md](./01-abi-and-format-adapters.md)

### ADR-2: 4-Layer Real-Time Safety Contract (+ `0.0.26` Unstrand, Zero-`_free` & WASM Addenda)
- **Decision:** Enforce RT safety across four complementary layers grounded in Blood `0.0.26`'s verified semantics (`#46` & [codex-astra-review.md](../codex-astra-review.md)):
  - **Layer 1 (Compile-Time Effects):** `process()` declares empty `needs {}` and empty `fails {}`, statically rejecting `Fs`, `Clock`, `Tasks`, `Libc`, `Mem.Arena`, `Unsafe`, `extern service`, and off-RT capability services such as `MidiHardware` or `LicenseVerifier`.
  - **Layer 2 (Compile-Time Linear Reclamation + `ReaperCap` Seal — Zero Drops AND Zero `_free`):** Wrap hot-swappable heap assets (`WavetableAsset`, `ImpulseBank`, `PresetTable`, `TuningTable`) in **`linear` (`?Discard`) structs**, store compact `linear` audio states directly in `std.hot` (never `Box.new(linear)`), NEVER call `std.hot.box_retire` on the audio thread (calls `_free`!), instead swap displaced assets into **pre-allocated reusable `std.hot` return slots** (`0` allocs & `0` `_free` in `otool -tv`), and seal all `reclaim_*` functions behind a module-private **`pub struct ReaperCap { priv _seal: u8 }`** constructible ONLY in the off-RT worker/main module (`privacy_violation` if called from `process()`).
  - **Layer 3 (Full-Path Zero-Alloc + Zero-`_free` Budget & Separate Sanitizer Gates):** Wrap the **entire exported FFI path** (lease + event conversion + process + restore) with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` on heap-backed state (16,384-elem `Vec<f32>`), run `blood test --asan`, `blood test --tsan`, and `blood test --ubsan` **separately** (never combined `--asan --tsan`), run `blood test --fuzz 5s` (always with an explicit budget), run `blood profile --alloc --compare`, and assert **zero `_free` calls** under steady-state swaps, stalled reaper, and full-queue shutdown via `malloc`/`free` interposition + LLVM `RTSan`.
  - **Layer 4 (Static Lint, Scoped Unwindable Lease, RT Workgroups, Pairwise Aliasing & External FTZ/DAZ):** CI AST/dependency lint (`blood-dsp lint-rt`) banning `std.sync.Mutex`/`Channel`/`Barrier` in `dsp/`; Apple CoreAudio Real-Time Workgroups (`os_workgroup_join` in `shims/standalone/` & `blood-dsp bench`) + `clap.thread-pool`; **outer C-shim `MXCSR` (`0x8040` FTZ+DAZ) / `FPCR.FZ` (`1 << 24`)** bracketing outside Blood `process()`; **pairwise cross-channel range checking** across all live inputs/outputs (catching swapped LV2 ports `out[0] == in[1]` & aliased sidechains -> preallocated scratch staging or `lv2:inPlaceBroken`); and **scoped `std.hot.try_with_box_mut`** (never manual `try_box_lease`, which strands `BUSY` on trap, and never nested `.Claimed((lease, boxed))`, which allocates 2×/call).
  - **Trap Unstranding, Non-Zero Error Contract & WASM Addenda:** Never use `0` as success for `create`/module init (trapped `@export` returns `0`). On a caught native `@export` trap in `process()`, the outer C shim immediately checks `<prefix>_last_trap_code() != 0` on the **same trapping audio thread**, latches `fault_latched = 1` + `(code, msg)`, and calls **`blood_dsp_v1_unstrand_after_trap(handle)`** (`std.hot.try_box_put` of a zero-alloc sentinel -> `0` allocs, `0` `_free`, transitioning `TAKEN -> IDLE` so main-thread `destroy()` cleanly frees the slot while sibling instances keep rendering and UI shows `[Reset DSP]`/`[Export Bug Bundle]`). An 8-byte RT-safe `DiagRing` flushes numeric diagnostics to off-RT rotating `std.Log`. On `wasm32-unknown` (no FTZ/DAZ register, no `setjmp`), all DSP kernels apply algorithmic `DENORM_BIAS` (`1.0e-18f32`) and run inside a zero-GC JS `try/catch (WebAssembly.RuntimeError)` silence-and-recover guard.
- **Rationale:** Empirically verified on local `Blood 0.0.26` (`#46`) in direct response to [codex-astra-review.md](../codex-astra-review.md) Findings #1–#3, #10, and CLI verification checks.
- **Deep Dive:** [02-dsp-stdlib-and-rt-safety.md](./02-dsp-stdlib-and-rt-safety.md)

### ADR-3: Pluggable `Editor` Trait + Tier-1 Pure-Blood SIMD CPU GUI Over Zero-FFI `blood_dsp_ui` `FrameBuffers`
- **Decision:** Never couple plugin cores to a GUI framework or pull top-level `pkg/ui`'s non-embeddable `WindowHost` `ffi` into core packages (and never depend on `ui.inbox`, removed in Blood `0.0.26` — use pure lock-free `SpscU64Ring` + platform wake callback). Define a pluggable `Editor` trait returning a `linear struct EditorHandle` driven by out-of-process-safe `TelemetryBus` / `CommandChannel`. Ship **Tier-1 `blood_dsp_ui_cpu`** as the primary default: headless `UiModel` + zero-FFI `blood_dsp_ui` `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `TextRun`, `ClipRect`) & `HostEvent` mirror (keeping top-level `pkg/ui` and `pkg/ui/web` isolated to opt-in adapters, leveraging `0.0.26` `a11y_node_rect`, `on_right_click`, `describe_label`, `display_hz`) + Audio & Hardware-Editor Widget Kit + **Native/Web Accessibility (`A11yNode` -> `NSAccessibilityElement` / Win32 `WM_GETOBJECT` UIA / hidden ARIA DOM mirror, full keyboard nav `Tab`/`Home`/`End`/`PageUp`/`PageDown`, WCAG AA & color-blind theme tokens)** + **UTF-8/CJK glyph fallback** + **host context menus (`GuiContext.popup_host_context_menu`)** rasterized by Pure-Blood `std.simd` with 32×32 dirty-tile tracking — blitted through ~600 LOC multi-instance-safe `shims/platform_view/` on desktop (`blood_view.h`; macOS dynamic `objc_allocateClassPair` `NSView` + `CAMetalLayer` + `CADisplayLink`; Windows UUID `WNDCLASSW` `WS_CHILD` + scoped PMv2 `SetThreadDpiAwarenessContext` + `CreateDIBSection`/`BitBlt`; Linux X11/XWayland + `MIT-SHM` + `posix-fd`/`IRunLoop`) AND compiled into a lazy-loaded main-thread `ui.wasm` blitting to a Shadow DOM `<canvas>` on the web. Reserve **Tier-2 GPU** (`blood_dsp_ui_gpu`, thin Metal/D3D11/Vulkan instanced backend consuming the exact same `FrameBuffers`) and **Tier-3 WebView** (`blood_dsp_ui_webview`) as opt-in `M6` packages.
- **Rationale:** Eliminates all OpenGL driver crashes, NanoVG stencil bugs, and Windows MinGW-w64 `GL/glext.h` hacks; avoids WebView's 50–150 MB RAM footprint, white startup flash, and Linux GTK3/4 collisions; delivers 100% pixel-identical desktop/browser parity with full screen-reader/keyboard accessibility; opens in <5 ms; and guarantees bit-exact headless PNG screenshot testing matching Helge's existing `*Capture` craft.
- **Deep Dive:** [03-gui-tooling-and-testing.md](./03-gui-tooling-and-testing.md)

### ADR-4: Universal2 Sibling-`cdylib` vs `staticlib` Packaging Under Blood `0.0.26`
- **Decision:** Match Blood `0.0.26`'s verified target matrix cleanly per platform:
  - **Apple `arm64` (macOS single-arch & iOS AUv3 `.appex`) & Linux ELF (`x64`/`arm64`):** Compile Blood with `--emit staticlib --rt-prefix <plugin_slug>` and link into a single self-contained plugin binary (`STATICALLY_LINKED_CLAP_ENTRY=1`, satisfying iOS App Store's ban on `dlopen`).
  - **macOS Universal2 Desktop (`.clap`/`.vst3`/`.component`/`.lv2`) & Windows `x64`:** Because Blood `0.0.26` still refuses `--emit staticlib` on `macos-x64` and `windows-x64`, compile Blood with `--emit cdylib --rt-prefix <plugin_slug>` (`lipo` into a ~260 KB Universal2 `lib<plugin>_core.dylib` on macOS) and load it as a co-bundled sibling via `@loader_path/lib<plugin>_core.dylib` inside macOS `Contents/MacOS/` and as a sibling DLL inside Windows `.vst3/Contents/x86_64-win/`, `.lv2/`, and `.clap` subfolder layouts (using `BLOOD_CPU=generic` for x86-64 release builds and **Clang 22 or Clang 23.1.8+** for `BLOOD_CC`). Once upstream Blood adds `staticlib` for `macos-x64` and `windows-x64`, flip `blood-dsp bundle` to single-file static linkage across all platforms with zero plugin code changes.
  - **WebAssembly (`wasm32-unknown`):** Always compile with `--target wasm32-unknown --emit cdylib` (`staticlib` is neither supported nor needed on WASM because `cdylib` natively compiles and links `Ffi.common.c_sources` into one self-contained `.wasm`).
- **Rationale:** Unblocks full 3-OS Universal2 + Web shipping on Blood `0.0.26` today while keeping unique `--rt-prefix <plugin_slug>` runtime isolation across co-loaded plugins in the same DAW process.
- **Deep Dive:** [01-abi-and-format-adapters.md](./01-abi-and-format-adapters.md)

### ADR-5: Directly Linking Blood `0.0.26`'s Pure `caps: []` `pkg/audio` Into `blood_dsp_core`
- **Decision:** Directly depend on Blood `0.0.26`'s first-party **`pkg/audio`** (`Dep { name: "audio", source: .Blood }`) inside **`blood_dsp_core` (`caps: []`)** — **retiring the `0.0.25` `caps: [.Fs]` workaround completely**. Blood `0.0.26` (`#26b18274`) dropped the 4 file-writing WAV helpers from `pkg/audio` (retaining in-memory `encode_wav_*`/`decode_wav_*`), making `pkg/audio` strictly `caps: []` natively AND on `wasm32-unknown` (empirically verified at **7,737 B raw / 0 imports**, and **3,401 B** WCLAP32 w/ `pkg/audio`, 0 imports). Reuse `pkg/audio`'s zero-alloc primitives (`CytomicSvf`, ZDF `LadderFilter`/`Ladder2x`, `TapeSaturator`, `StereoConvolver`, `fft_radix2_inplace`, `hermite_tap`, `fast_sin01_x4`/`tanh7_x4`, `denorm_bias4`, BS.1770-4 LUFS QA) alongside `0.0.26`'s new stdlib primitives (`std.NonEmptyVec.get_masked`, `std.BitSet.words`, `bind.unpack_u8_span`, `f64` math) and extend `blood_dsp_core`, `blood_dsp_params`, and `blood_dsp_synth` with plugin-grade abstractions: `ChannelPair` aliasing safety, multi-bus `AudioIo`, sample-accurate `EventSlice` sub-blocking, `SoftBypass`, pure `caps: []` zero-`Unsafe` `blood_dsp_core.rt_sync` (`SpscU64Ring`, `LinearAssetPipe<T>`, `TripleBuffer<T>`, 8-byte `DiagRing`), `WrapIndex` delays/Dattorro plate, ADAA1/2, HIIR/FIR `VariableOversampling` + `SincResampler`, `f64` ADSR/STFT, `ParamStore` (w/ `group` & dynamic rescan) + CRC-framed `StateCodec` (w/ `version_added` for Logic AUv2 ordering) + `.bdsp-preset` / `UndoStack`, `@derive(std.SoA)` 4-lane SIMD `VoiceManager` (CLAP poly-mod + MPE + MIDI 2.0 UMP + microtuning `blood_dsp_synth.tuning` + retiring kill-ramp slots), two-pass `ModMatrix`, and BBT `TransportTracker` with drift hysteresis.
- **Rationale:** Zero code duplication with first-party `pkg/audio`, airtight `caps: []` supply-chain purity on both native and `wasm32-unknown`, LLVM-tuned Blood `0.0.26` SIMD idioms (`312.2 ns/iter` `bench_simd4_ops`), and full coverage of every real-time plugin requirement across Helge's entire catalog.
- **Deep Dive:** [02-dsp-stdlib-and-rt-safety.md](./02-dsp-stdlib-and-rt-safety.md)

### ADR-6: Single-Codebase WebAssembly Targets (`--formats wasm,wam2,wclap`) & Split 2-WASM Browser GUI
- **Decision:** Standardize all three Web targets on bare **`--target wasm32-unknown --emit cdylib`** (**0 WASM imports**, SIMD128 enabled, zero Emscripten/WASI-SDK, explicitly avoiding `wasm32-wasip1`), with **target-width pointer fields** across every shared C/Blood ABI struct (never `u64` for pointers on `wasm32`, verified by `_Static_assert(sizeof/offsetof)` against `--emit-header` on both 64-bit & `wasm32`):
  1. **`--formats wasm` (Standalone `AudioWorklet` ESM):** Zero-import `dsp.wasm` (`blood_dsp_wasm_v1`, ~7.7–60 KB raw) + zero-GC JS `AudioWorkletProcessor` with `memory.buffer` detachment check, dynamic quantum handling (`128` & `renderSizeHint`), **connected silent dummy output (`numberOfOutputs: 1, outputChannelCount: [1]`) for `0→0` MIDI-only plugins (`PathogenArp`)** so Web Audio clocks `process()` while keeping 0 logical DSP buses, automatic dual transport (`SharedArrayBuffer` `Atomics` SPSC ring when `crossOriginIsolated`, transparent ping-pong `MessagePort` fallback otherwise for zero-config/Safari), WebMIDI (`{ sysex: false }` default, `{ sysex: true }` for HW editors) + Safari QWERTY fallback, and `AudioContext` gesture unlock.
  2. **`--formats wam2` (WAM 2.0):** Thin zero-GC `BloodWamProcessor` + `WebAudioModule` + auto-generated `descriptor.json` over the exact same `dsp.wasm` (avoiding upstream WAM SDK's per-block JS object allocations and `sdk-parammgr`), full `WamGroup` audio-thread event routing (`wam-automation`, `wam-midi`, `wam-mpe`, `wam-transport`, `wam-sysex`), Shadow DOM `createGui()`.
  3. **`--formats wclap` (WCLAP32):** Reuses `blood_dsp_cabi` + `shims/clap_entry` + Blood's built-in `malloc` via an automated 2-line `BLOOD_WASM_LD` wrapper (`--export=clap_entry --export=malloc --export-table --growable-table`, empirically proven at **2.6 KB raw** minimal / **3.4 KB raw** w/ `pkg/audio`, **0 imports**) -> `.wclap.wasm` / `.wclap.tar.gz` (+ optional `clap.webview/3` Canvas GUI bundle), running in both browser hosts (`browser-test-host`, `openDAW`) and sandboxed native DAWs (`wclap-bridge`).
  - **Split 2-WASM Browser GUI:** Compile Tier-1 `blood_dsp_ui_cpu` into a separate lazy-loaded main-thread `ui.wasm` (~40–90 KB gzipped, non-shared linear memory so zero-copy `new ImageData(...)` dirty-rect `putImageData` onto `<canvas>` inside Shadow DOM avoids the browser `SharedArrayBuffer` `TypeError`!, paired with a hidden semantic ARIA DOM mirror for screen-reader/keyboard A11y), with opt-in `--web-ui blood-web` (`pkg/ui/web` WebGPU/Canvas2D + DOM A11y) and `--web-ui dom` auto-GUI.
- **Rationale:** Empirical `0.0.25`/`0.0.26` probes proved bare Blood `wasm32-unknown` delivers 10×–30× smaller binaries than Emscripten with 3.68 ns/sample SIMD128 speed, direct `caps: []` `pkg/audio` linkage, zero host polyfills, 100% binary state compatibility with desktop plugins, and pixel-identical UI parity.
- **Deep Dive:** [01-abi-and-format-adapters.md](./01-abi-and-format-adapters.md), [03-gui-tooling-and-testing.md](./03-gui-tooling-and-testing.md), [06-web-audio-and-wasm.md](../research/06-web-audio-and-wasm.md)

### ADR-7: Unified Out-of-the-Box MIDI 1.0 / MPE v1.0 / MIDI 2.0 UMP & Typed `service MidiHardware` SysEx Architecture
- **Decision:** Treat MIDI 1.0, MPE v1.0, MIDI 2.0 UMP, and SysEx Hardware Editors as first-class framework pillars split cleanly along the RT & capability boundaries:
  1. **Pure RT Protocol Layer (`packages/blood_dsp_midi`, `caps: []`, `needs {}`):** Implements `Midi1ByteParser` (Running Status + transparent `0xF8..0xFF` interleaving), `MpeZoneConfig` (dual Lower/Upper zones, RPN `00 06` MCM collision arbitration, mandatory Note-Off member-expression latching), `UmpDecoder` (`MT=0x0..0xF`, 256 ch, Pitch 7.9 & RPNC `#3` Pitch 7.25, Per-Note Pitch Bend w/ RC `00 07`, Per-Note Management `Detach`/`Reset`, exact `M2-115-U` Appendix-D Min-Center-Max bit-scaling + Note-On `0x0000..0x01FF -> 1` downscale guard), `MidiNormalizer` (all 4 dialects preserving BOTH `port_index` and `ump_group` -> one canonical `NormalizedEvent` stream driving `VoiceManager` [`detached`, `expr_abs_pitch_st`, `abs_pitch_level`, `master_pb_st`, original host `(port, ch, key, note_id)` for unison-safe `NOTE_END`] with microtuning precedence `Pitch 7.25 > Pitch 7.9 > MTS-ESP/clap.tuning/.scl > 12-TET + expr_tuning + master_pb_st` and `ModMatrix`), `MidiOutputEncoder`, `SmfWriter` (`RP-001` `.mid`), and `blood_dsp_midi.sysex` (MIDI 1.0 + UMP `SysEx7`/`SysEx8`/`MDS`, checksums, 4-bit nibbles, 7↔8-bit packing, `.syx`/`.mid` scanner).
  2. **Pure WASM-Clean Hardware Core (`packages/blood_dsp_hw`, `caps: []` + `pkg/fuzzy`) + Quarantined Desktop Librarian (`packages/blood_dsp_hw_librarian`, `caps: [.Clock, .Env, .Fs, .Stdio]` for `pkg/bsqlite` WAL + `pkg/watch`) + `shims/midi_hw/`:** Direct OS MIDI port transport (`CoreMIDI` UMP incl. macOS 14+ `MIDISendUMPSysex`/`SysEx8`, `Windows MIDI Services` multi-client UMP + `WinMM` fallback, `ALSA Seq/UMP` + `PipeWire`, `WebMIDI`) exposed strictly off the audio thread behind **`service MidiHardware`** (statically rejected from `AudioProcessor` `needs {}` and 100% mockable in CI via `layer MidiHardware.FakeSynth(...)`!). Provides declarative `SysExParamBinding` (OS migrations, base-byte preservation, `is_destructive` SafeMode), **Endpoint-Atomic Complete MIDI Message Scheduler** (ONLY System Real-Time `0xF8..0xFF` may interleave inside an open `F0..F7` DIN stream — NEVER Note On/Pitch Bend mid-SysEx; backend-specific framing w/ 6B-aligned DIN/USB chunks, complete WebMIDI sends, and `F0`/`F7`-stripped UMP `SysEx7`; explicit deadline/timebase separating DSP offset from OS jitter), 30–60 Hz latest-value-wins Drag Coalescer, **coherent atomic `(value, ParamSource)` 2-layer Echo Suppressor** + `SysExRoutingDefaults` 4-flag anti-loop matrix, async `BulkTransferFsm`, **local installation+endpoint write-authorized `TotalRecallChunk`** (untrusted project files can NEVER blindly overwrite hardware; automatic recall requires explicit local opt-in + verified volatile edit-buffer identity; persistent writes always require confirmation), hybrid `0→0`/`0→2` (`aumu`)/`2→2` (`aumf` Audio+MIDI bridge w/ latency ping PDC & `0xF8` clock sync), and tiered Active-Part + Macro-Slot parameter exposure (w/ `BloodHostCallbacksV1.rescan_params`, targeting **`<5 ms` warm AUv2 open, `<15 ms` CI gate, `<50 ms` hard fail**, avoiding Aura Virus Editor's empirical 11,606-param 1.4 s open-time tax).
- **Rationale:** Empirically verified against local installed macOS editors (`AURA Plugins`, `Dexed`, `Osirus`, `ShowMIDI`), DAW SysEx stripping realities, [codex-astra-review.md](../codex-astra-review.md) Findings #11, #13, #15, #16, and Blood `0.0.25`/`0.0.26` tests — giving every synth native MIDI 2.0/MPE out of the box and letting Blood DSP build commercial-grade hardware synth editors that are faster, smaller, installer-free (`pkg/bsqlite`), WASM-compatible at the core, and CI-testable without cables.
- **Deep Dive:** [01-abi-and-format-adapters.md](./01-abi-and-format-adapters.md), [02-dsp-stdlib-and-rt-safety.md](./02-dsp-stdlib-and-rt-safety.md), [07-midi-mpe-and-midi2.md](../research/07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](../research/08-sysex-and-hardware-editors.md)

### ADR-8: Production Platform Capabilities (Suites, Undo/Redo, Microtuning, Presets, Legacy DPF Migration, Offline/SR Lifecycle, Installers & Opt-In Licensing/AAX)
- **Decision:** Bake eight production-grade workflows directly into the core contracts so commercial & open-source plugins never bolt them on ad hoc:
  1. **Multi-Plugin Suites (`--suite`):** One shared library can register N plugins (`PathogenFx` + `PathogenArp`), emitting multi-entry AUv2 `AudioComponents[]`, multi-class VST3 `moduleinfo.json`, and multi-plugin LV2 `manifest.ttl` -> N `.ttl` files.
  2. **Undo / Redo Transaction Stack (`blood_dsp_params.undo`):** Main-thread `UndoStack` + `Transaction` coalesces continuous knob drags, preset/randomizer/sequencer/hardware-editor edits, and arbitrates `Cmd+Z` / `Ctrl+Z` cleanly with the DAW responder chain.
  3. **Microtuning & Scales (`blood_dsp_synth.tuning` + optional `shims/mts_esp/`):** Pure-Blood `.scl`/`.kbm` parser building a `linear struct TuningTable` swapped via `LinearAssetPipe`, plus `clap.tuning/2` and optional 0-BSD `ODDSound/MTS-ESP`, enforcing strict pitch precedence (`Pitch 7.25 > Pitch 7.9 > MTS-ESP/clap.tuning/.scl > 12-TET + expr_tuning + master_pb_st`).
  4. **Cross-Format Preset Discovery & Exchange:** Native `.bdsp-preset` schema, cross-OS user preset directories, `clap.preset-discovery-factory/2`, `.vstpreset`/`.aupreset`/LV2 `pset:Preset` import/export, coherent generation-snapshotted state saves (never tearing mid-preset), and Clipboard Base64/JSON Copy/Paste.
  5. **Explicit Legacy DPF Migration Policy (Portfolio Ports M2–M5):** For every ported plugin, explicitly choose **side-by-side identity** (new VST3 CID / AU FourCC / LV2 URI) vs. **compatible in-place replacement** (freezing original host IDs, normalized curves, port symbols, and running a pre-`BDSP` legacy DPF state decoder *before* `BDSP` framing, verified against real saved DAW project fixtures such as `NineOhNine` with non-default patterns/mutes/automation, keeping original state intact if conversion fails).
  6. **Offline Render Quality & Mid-Session Sample-Rate Lifecycle:** Propagate `BLOOD_PROCESS_OFFLINE` + `blood_dsp_v1_set_render_mode()` across CLAP/VST3/AUv2/LV2 (e.g., 4× -> 16× oversampling on bounce), guarantee `deactivate() -> activate(new_sr)` preserves live parameter state & linear assets on mid-session sample-rate changes, and cleanly dry-passthrough out-of-range sample rates.
  7. **Distribution Installers & Release Pipeline:** `blood-dsp package --installer pkg|dmg|inno|msi|deb|rpm|tarball` (macOS `pkgbuild`/`productbuild`/`productsign`, Windows Inno Setup/WiX + Authenticode, Linux `.deb`/`.rpm`/tarball) plus a reusable tag-verified GitHub Actions release workflow.
  8. **Opt-In Commercial Licensing & Pro Tools AAX:** Keep core Blood DSP 100% DRM-free and permissive; expose an optional off-RT `service LicenseVerifier` returning `LicenseStatus` (`Full | Trial | DemoMute`) for commercial authors, and document opt-in Pro Tools AAX via `clap-wrapper` + bring-your-own Avid NDA `BLOOD_AAX_SDK_DIR`.
- **Rationale:** Closes every operational gap between a prototype DSP library and a real-world commercial audio plugin framework without violating `caps: []` purity, RT safety, or permissive licensing.
- **Deep Dive:** [01-abi-and-format-adapters.md](./01-abi-and-format-adapters.md), [02-dsp-stdlib-and-rt-safety.md](./02-dsp-stdlib-and-rt-safety.md), [03-gui-tooling-and-testing.md](./03-gui-tooling-and-testing.md)

---

## 6. Risk Register & Pre-Alpha Blood Mitigation Matrix

| ID | Risk | Sev / Prob | Concrete Impact on Blood DSP | Active Mitigation (Day 1) | Exit Criteria / Upstream Trigger |
|---|---|---|---|---|---|
| **R1** | **macOS `14.4` Hard Deployment Floor** (`minos 15.0` default; `11.0` ignored) | High / Confirmed | Excludes studio users on macOS 11–13 (Big Sur, Monterey, Ventura) until upstream lowers `TARGET_PROFILES`. | Document `LSMinimumSystemVersion = 14.4` explicitly in generated `Info.plist`; exploit guaranteed macOS 14+ APIs (`CADisplayLink` on `NSView`, CoreMIDI `MIDISendUMPSysex`/`SysEx8`). File upstream Blood issue requesting `12.0`/`13.0` floor option. | Upstream lowers macOS floor in `compiler/codegen/target_profile.blood`. |
| **R2** | **`--emit staticlib` Refused on `macos-x64` & `windows-x64`** | High / Confirmed | Cannot produce single-file static Universal2 `.clap` or single-file Windows `.clap` directly in `0.0.26`. | Ship sibling `cdylib` (`@loader_path/` inside macOS bundle `Contents/MacOS/`; sibling DLL inside Windows `.vst3`/`.lv2` & subfolder `.clap` per CLAP recursive scan spec) with unique `--rt-prefix`. | Upstream enables `staticlib` for `x86_64-apple-darwin` & `x86_64-pc-windows-msvc`. |
| **R3** | **`needs {}` Does Not Gate Heap Allocation or `std.sync.Mutex`** | High / Confirmed | An author could accidentally call `Vec.push` or `Mutex.with` inside `process()` and still pass `needs {}` checking. | Enforce **4-Layer RT Safety** (ADR-2): `linear` assets prevent drops; mandatory `@budget(max_heap_allocs: 0)` test wrapper + `blood profile --alloc` CI gate; `blood-dsp lint-rt` banning `Mutex`/`Channel`/`Barrier` in `dsp/`; binary `RTSan` / `malloc` interposition in `blood-dsp validate`. | Upstream adds `std.mem.Alloc` and `std.sync.Block` effects. |
| **R4** | **Pre-1.0 Blood Syntax & `std` Churn** | High / High | Compiler upgrades (`0.0.27+`) may break manifests, `std` paths, or remove modules (as `0.0.26` removed `ui.inbox`) with no backward-compatibility promise. | Pin `toolchain: "0.0.26"` in `workspace.blood` and `package.lock`; isolate `std`/`pkg` wrappers inside `blood_dsp_core` and `blood_dsp_ui`; upgrade deliberately in dedicated branches using `blood rewrite` + `blood lint --fix` + golden WAV diffs. | Blood reaches `1.0` stability commitment. |
| **R5** | **Windows MSVC Target Experimental in `0.0.26`** | High / Medium | Potential codegen, ABI, TLS, or unwinding bugs when loaded into Windows DAWs (Cubase, Ableton, FL Studio, REAPER). | Stand up `windows-2022` GitHub Actions CI in **M1** running `blood test`, `pluginval` strictness 10, `clap-validator`, and multi-instance DLL load/unload tests; zero OpenGL avoids MinGW-w64 fallback. | Green Windows CI across M1–M5 and real-DAW smoke tests. |
| **R6** | **Pre-Alpha Ownership Checker Soundness Gaps (`SECURITY.md`)** | Medium / Medium | Compiler may fail to reject an aliasing or lifetime bug, causing UB or crashes inside a user's DAW. | Run `blood test --asan`, `blood test --tsan`, and `blood test --ubsan` **separately** (plus `blood test --fuzz 5s` and `BLOOD_RT_GUARD=1` / `BLOOD_RT_SCRUB=1`) in CI; use scoped `std.hot.try_with_box_mut` + same-thread `blood_dsp_v1_unstrand_after_trap` + `<prefix>_last_trap_code`/`msg` fault latch so unexpected traps mute cleanly, keep slot tables leak-free & sibling instances rendering, and surface `[Reset DSP]`/`[Export Bug Bundle]`. | Upstream closes known ownership-checker soundness gaps. |
| **R7** | **x86-64 Default `x86-64-v3` (AVX2) SIGILL on Older CPUs** | Medium / Confirmed | Release binaries crash with `SIGILL` on pre-Haswell Intel / older AMD studio machines. | Enforce `BLOOD_CPU=generic` (SSE2 baseline) in `blood-dsp bundle --release` by default; standardize on 128-bit `simd<f32, 4>` (1:1 SSE2 + ARM64 NEON, zero AVX2 turbo downclocking). | Optional fat/runtime-dispatched AVX2 kernels if profiling warrants. |
| **R8** | **Blood `0.0.26` FFI & `std.hot` Traps (Nested Lease Alloc, Trap Stranding, `box_retire` `_free`, `0`-Return Ambiguity, Pairwise Aliasing, `wasm32` Ptr Width, FTZ/DAZ Sinking)** | High / Confirmed | Silent 2× allocs/call, stranded `BUSY` handles, RT `_free` calls, traps masquerading as success `0`, swapped-channel corruption (`out[0]==in[1]`), broken `wasm32` struct offsets, or denormal spikes. | Structural prevention verified on `0.0.26`: scoped `try_with_box_mut` + same-thread `unstrand_after_trap`, non-zero success + immediate trap-code check, pre-allocated reusable return slots + `ReaperCap` seal, pairwise cross-channel alias staging, target-width C-ABI `_Static_assert`s on 64-bit & `wasm32`, generated FFI entry crate, and outer C-shim `MXCSR`/`FPCR.FZ`. | Verified green in M0 full-path zero-alloc/zero-free & 20-cycle trap stress gates. |
| **R9** | **Multi-Instance macOS Obj-C & Linux Wayland Fragmentation** | Medium / Confirmed | Obj-C duplicate class crashes across loaded plugins; Linux Wayland embedded plugin GUIs remain unstandardized (`clap#474`). | Dynamic `objc_allocateClassPair` + `objc_disposeClassPair` per view, UUID `WNDCLASSW` on Win32, unique `--rt-prefix` per plugin; ship X11/XWayland Day 1 behind `PlatformSurface` ready for future `xdg-foreign-v2`/token Wayland. | Verified by 10-instance concurrent editor stress test in M2 & M5. |
| **R10** | **`clap-wrapper` v0.14.0 VST3 Automation, Note-Vector, MIDI/SysEx & AUv2 Offline Gaps** | High / Confirmed | Unpatched `v0.14.0` drops intermediate VST3 automation (`getPoint(nums - 1)`), grows a 32-note vector on RT, drops VST3/AUv2 raw MIDI/SysEx/MIDI2 outputs, uses AUv2 timestamp `0`, and lacks AUv2 offline bounce. | Maintain tracked `shims/clap_wrapper/patches/` fixing VST3 automation & `>=256` fixed note pool before **M1** (verified by `../awakth/tests/vst3_host.cpp` 0/64/128 dip test) and MIDI/SysEx outputs before **M3**; Phase 2 (`M6`) direct VST3 (`vst3_c_api.h` + **mapped MIDI 2.0 `IMidiMapping2`**) & direct AUv2 C-shim (`kMusicDeviceMIDIEventListSelect` UMP + `OfflineRender`) eliminate wrapper overhead cleanly. | M1 VST3 dip test, M3 MIDI/SysEx routing tests, & Phase 2 direct adapters in M6. |
| **R11** | **WASM Trap Poisoning, Missing Hardware FTZ/DAZ, `0→0` AudioWorklet Clock, Safari Gaps & Clang `23.1.1` Miscompile** | High / Confirmed | No `setjmp` firewall on `wasm32` (traps poison instance); no FTZ/DAZ register causes x86 browser denormal spikes; Web Audio rejects `0→0` `AudioWorkletNode`s; Safari lacks `COEP: credentialless` & native WebMIDI; `blood 0.0.26` warns on **Clang `23.1.1`** loop-vectorization miscompiles (`0.0.25` `pkg/audio` `.Fs` risk is **RETIRED**!). | Raw `Ptr`/`MutPtr` + JS `try/catch` silence/recover guard; mandatory algorithmic `DENORM_BIAS`; connected silent dummy output (`numberOfOutputs: 1, outputChannelCount: [1]`) for `0→0` MIDI-only web plugins; auto dual `SharedArrayBuffer`/`MessagePort` + Safari QWERTY fallback; pin **`BLOOD_CC` to Clang 22 or Clang 23.1.8+**; auto-detect `BLOOD_WASM_LD`. | Verified by M1 Node WASM parity & `_Static_assert` gate, `BLOOD_CC` preflight & M3 Playwright tests. |
| **R12** | **DAW SysEx Stripping, Mid-SysEx Interleaving, DIN UART Overruns, Untrusted Hardware Recall & Multitimbral Param Bloat** | High / Confirmed | Ableton/Logic/Cubase/LV2 drop or cap host SysEx; Note/PB interleaved inside `F0..F7` aborts dumps; unpaced bursts corrupt 3,125 B/s DIN UARTs; untrusted project `AutoSendToHardware` risks overwriting hardware patches; 11,606 flat AU params cause 1.4 s open lag. | Off-RT Direct OS MIDI (`service MidiHardware` + `shims/midi_hw/`); **endpoint-atomic complete message scheduler** (only `0xF8..0xFF` real-time mid-SysEx; backend-specific 6B DIN framing); coherent `(value, ParamSource)` echo guard; **local installation+endpoint write authorization** (explicit confirm for persistent writes); tiered Active-Part + Macro-Slot exposure w/ `rescan_params` (<500 host params). | Verified by M4/M5 `MidiHardware.FakeVirus` CI (interleaving & unauthorized-recall tests) + `auval` (`<5 ms` target, `<15 ms` CI gate, `<50 ms` hard fail). |

---

## 7. Phased Implementation Roadmap (`M0` → `M6`)

The roadmap interleaves framework milestones with **progressive real-world ports of all 7 of Helge's shipping plugins PLUS a flagship open-source Hardware Synth Editor (`examples/virus_editor/`)**, ensuring every native, web, MIDI 2.0/MPE, and SysEx layer is battle-tested against concrete musical, DSP, bus-layout, and host-compliance demands.

### Milestone Summary Matrix

| Milestone | Core Theme | Key Framework Deliverables | Portfolio & Web/HW Benchmarks | Mandatory Acceptance Gates |
|---|---|---|---|---|
| **M0** | **Foundation Spike & Provisional `blood_dsp_v1` CLAP Gain** | `workspace.blood` (`0.0.26`), `blood_dsp_core` linking `caps: []` `pkg/audio`, generated FFI entry package (`target/entry`), `blood_dsp_cabi` (provisional `blood_dsp_v1`), `shims/clap_entry` (post-success `g_init_count`, non-zero success), `shims/include/blood_rt_guard.h` external FTZ/DAZ + fault-latch + **`blood_dsp_v1_unstrand_after_trap`**, scoped **`try_with_box_mut`** on compact `linear` state, **`ReaperCap`** + zero-`_free` reusable return slots, pairwise `ChannelPair` aliasing guard, `--rt-prefix`, `BLOOD_CC` Clang 22/23.1.8+ check | `examples/gain` (2→2 stereo gain `.clap` w/ 16,384-elem heap-backed state) | `clap-validator` green; full-path `@budget(0)` + **`malloc`/`_free` = 0** (swapping, stalled reaper, full-queue teardown); **20-cycle trap->unstrand->destroy->recreate** w/ live sibling instance; `blood test --asan`, `--tsan`, `--ubsan` (run separately) + `--fuzz 5s`; pairwise `out[0]==in[1]` & denormal tests; `_Static_assert` C-vs-Blood layout on 64-bit & `wasm32`; ARM64 NEON disassembly audited |
| **M1** | **Core Model + All-4 Formats + Patched `clap-wrapper` + MIDI Core + WASM Guardrail** | `blood_dsp_plugin`, `blood_dsp_params` (unified `ParamSpec` w/ `symbol`/`default_plain`/`.Logarithmic`/`group`, coherent `(value, ParamSource)` & generation snapshots, `Smoother`, CRC-framed `StateCodec`, `.bdsp-preset` & `UndoStack`), **`blood_dsp_midi` core**, offline render mode & mid-session SR-change lifecycle, **patched `shims/clap_wrapper` v0.14.0** (all VST3 automation points + fixed `>=256` note pool + VST3 `3.8.1+`/AUv2/Standalone w/ `os_workgroup_join`), `shims/lv2` + auto-`.ttl` (full framing `rsz:minimumSize`, deferring `state:threadSafeRestore`), `blood-dsp` CLI (`lint-rt`, `new --archetype`, `bundle --formats`) + 3-OS CI + **`wasm32-unknown` compile & Node v22 WCLAP struct-offset/parity CI guardrail** | `examples/gain` across **CLAP, VST3, AUv2, LV2, Standalone** + headless `wasm32-unknown` parity | `clap-validator`, `pluginval` strictness 10 (VST3+AU), `auval -strict -real-time-safety`, `sord_validate`, `lv2lint`, **`../awakth/tests/vst3_host.cpp` 0/64/128 automation dip test through packaged VST3**, 33-note & 2,049-event overflow stress, 0-sample flush, 1-sample block, mid-session SR swap & offline-mode tests, Node v22 0-import/0-growth/2-bus WASM parity, `M2-115-U` & MPE MCM property tests |
| **M2** | **DSP Core + Accessible Tier-1 CPU GUI + Legacy Migration Spec** | Pure `caps: []` `blood_dsp_core` + `pkg/audio` (`CytomicSvf`, `TptLadder4`/`DiodeLadder4`, 4× `HiirOversampler`/`FirOversampler`, `DattorroPlate`, `WrapIndex` `DelayLine`, `PolyBlepOsc`, `f64` `AdsrEnv`, `SoftBypass`, 8B `DiagRing`, BBT `TransportTracker` w/ drift hysteresis, `-ffp-contract=off`); `blood_dsp_ui` + `blood_dsp_ui_cpu` (A11yNode tree, keyboard nav, WCAG AA/color-blind tokens, UTF-8/CJK glyph fallback, generation-keyed 32×32 dirty tiles, bounded-CAS peak meters, fault banner, host context menus, `UndoStack` drag coalescing) + `shims/platform_view/` (`blood_view.h` macOS `NSAccessibility`/Win32 UIA/X11); explicit **legacy DPF migration policy** (side-by-side vs replacement); Audio Widget Kit + `blood-dsp screenshots` | **`Reverberb`** (2→2 morphing plate + sprite layers + live canvas) & **`ThreeOhThree`** (0→2 4×-oversampled mono acid synth + 16-step seq + discrete scale UI) | Null/golden WAV match against C++ originals; bit-exact headless PNG screenshots at 1×/2× (incl. tile-invalidation under mutated image/atlas gen); VoiceOver/Narrator A11y smoke test; mixed-DPI drag test; 10-instance concurrent editor stress test; zero Obj-C class warnings |
| **M3** | **Suites, Sidechain, Rate Conversion, MIDI-Only/SysEx Codecs & Standalone Web ESM** | **Multi-plugin suites (`blood-dsp bundle --suite`)**; multi-bus sidechain (`4→2` across VST3/CLAP/AUv2/LV2 w/ pairwise alias staging); 95-tap 64-phase `SincResampler` w/ dynamic latency reporting; 68+ item enums & non-automatable mode params; `0→0` MIDI-only (`aumi`/`note-effect`) + Standalone `preview --signal` synth + **patched `clap-wrapper` VST3/AUv2 MIDI/SysEx output & non-zero AUv2 timestamps**; **`blood_dsp_midi.sysex`** (`u32` length, instance-owned output buffer, MIDI 1.0/UMP `SysEx7`/`SysEx8`/`MDS`, `.syx`/`.mid` scanner); **`--formats wasm`** (Standalone `AudioWorklet` ESM, **connected silent dummy output for `0→0` WebMIDI**, dual SAB/`MessagePort`, split `ui.wasm` Shadow DOM `<canvas>` + ARIA DOM mirror, `blood-dsp preview --web`) | **`Pathogen` Suite** (`PathogenFx` 4→2 46.875 kHz Virus C 7-unit multi-FX + `PathogenArp` 0→0 MIDI in/out 64-pattern arp in 1 binary!) & **Browser Web Demos** (`Reverberb`, `ThreeOhThree`, `PathogenFx`, `PathogenArp`) | Multi-entry AUv2/VST3/LV2 suite validation passes; AUv2 4→2 sidechain passes `auval` without `kAudio_ParamError`; GarageBand unconnected-sidechain fallback passes; host-observed multi-offset MIDI/SysEx output passes across CLAP/VST3/AUv2/LV2 (`@budget(0)`); latency null test < -120 dBFS; Chromium + Safari Playwright AudioWorklet (incl. `PathogenArp` preview-off silent output), ARIA & `MessagePort` fallback pass |
| **M4** | **Multi-Out, Sequencer, Spectral STFT, Full UMP/MPE/Microtuning & `blood_dsp_hw` Foundation** | Multi-output instruments (`0→12` across VST3/CLAP/LV2 **and AUv2**!); flexible mono/stereo bus negotiation (`1→1`/`2→2`); infinite tail (`u32::MAX`); SIMD `RealFftF32`/`RealFftF64` + `StftProcessor` + `clap.thread-pool`; out-of-process `TripleBuffer` spectrum + `CommandChannel`; ADAA1/2 (3-way repeated-value fallback); **`SmfWriter` (`.mid` drag-out)** + native file bridge; **`blood_dsp_synth.tuning`** (`.scl`/`.kbm` + `clap.tuning/2` + optional 0-BSD `shims/mts_esp/`); full **MPE + MIDI 2.0 UMP `VoiceSlot`** (preserving both `port_index` & `ump_group`); pre-`BDSP` legacy DPF state migration; **`blood_dsp_hw` + `shims/midi_hw/`** foundation (`service MidiHardware`, **endpoint-atomic complete message scheduler** w/ `0xF8`-only mid-SysEx interleaving, Drag Coalescer, coherent Echo Guard, `BulkTransferFsm`, **local-authorized recall**) | **`NineOhNine`** (0→12 TR-909 drum machine + 48-pattern seq + `.mid` drag-out + partial kits + legacy DPF session reopen test) & **`Spectral Afterimage`** (2→2 / 1→1 STFT freeze/warp + 160-band waterfall + infinite tail) | AUv2 exposes all 12 outs (retiring `NineOhNineStereo` hack); legacy DPF `NineOhNine` project reopens & resaves cleanly; `Spectral Afterimage` meets 64-sample M2 RT budget (<70% CPU under paced RT benchmark); out-of-process Capture/Clear & 160-band waterfall pass in Bitwig sandbox; MPE latching, UMP `Detach`/Pitch 7.9/7.25 & `.scl`/MTS-ESP pitch precedence pass; `MidiHardware.FakeSynth` CI (SysEx+Note+Clock interleaving & unauthorized-recall zero-TX tests) green |
| **M5** | **Flagship Poly-Synth, Flagship Hardware Editor, Cross-Format Presets, WAM 2.0, WCLAP32 & Release Packaging** | `blood_dsp_synth`: `@derive(std.SoA)` 4-lane cross-voice SIMD `VoiceManager` (Poly/Mono/Legato, unison groups w/ single `NOTE_END` on last subvoice & no fabricated host IDs, retiring kill-ramp slots, CLAP poly-mod w/ presence bits in plain units + MPE + MIDI 2.0 UMP + microtuning); 189+ param dirty-bitmask scaling; two-pass 16-route `ModMatrix`; dynamic tail; **Preset Discovery (`clap.preset-discovery-factory/2`) & `.bdsp-preset`/`.vstpreset`/`.aupreset`/LV2 `pset:Preset` + Clipboard exchange** + `clap.remote-controls/2` + opt-in `service LicenseVerifier`; **`blood_dsp_hw_librarian`** (`pkg/bsqlite` WAL + `pkg/watch`, tiered param exposure w/ `rescan_params`, local-authorized `TotalRecallChunk`, hybrid `0→2` `aumu` / `2→2` `aumf` Audio+MIDI bridge w/ PDC & `0xF8` clock); **`--formats wam2,wclap`**; **`blood-dsp package --installer pkg\|dmg\|inno\|msi\|deb\|rpm\|tarball`** + release CI | **`Awakth`** (0→2 dual-layer 9-unison supersaw poly-synth, 189 params, 47 presets, CLAP poly-mod + MPE + UMP + microtuning) **AND** **`examples/virus_editor/`** (Access Virus B/C/TI Hardware Synth Editor & WAL Librarian) + WAM 2.0 & WCLAP32 builds | Full `../vst-host` trance timeline & 189-param format/parse round-trip pass; CLAP poly-mod (`0.0` per-note overriding `+2.0` mono on log cutoff) & MPE/UMP verified in Bitwig/REAPER/Logic; `virus_editor` passes `MidiHardware.FakeVirus` CI + `auval` warm open **`<5 ms` target / `<15 ms` CI gate / `<50 ms` hard fail** (vs. 595 ms Aura baseline) + real-hardware/Osirus SysEx round-trip; WAM 2.0 (`sequencer.party`/`wam-studio`), WCLAP32 (`browser-test-host`/`wclap-bridge`) & signed OS installers pass |
| **M6** | **AUv3, Tier-2 GPU, Opt-in WebView/AAX & Phase-2 Direct Adapters** | AUv3 `.appex` + standalone container `.app` (macOS + iOS `ios-arm64` `staticlib`); `blood_dsp_ui_gpu` (thin Metal/D3D11/Vulkan instanced renderer over identical `FrameBuffers`); opt-in `blood_dsp_ui_webview` + **`clap.webview/3` WCLAP GUI** + `--web-ui blood-web`; opt-in bring-your-own-SDK Pro Tools AAX (`BLOOD_AAX_SDK_DIR`); Phase-2 zero-C++ direct VST3 (`vst3_c_api.h` + **mapped MIDI 2.0 via `3.8.1+` `IMidiMapping2`/`IMidiLearn2`** + `moduleinfo.json`) & direct AUv2 C-shim (**`kMusicDeviceMIDIEventListSelect` native UMP** + `OfflineRender` + ~260 KB Universal2 binaries); upstream `staticlib` cutover & Wayland prep | Full 7-plugin portfolio + `virus_editor` packaged & signed (macOS Developer ID + notarized `.pkg`/`.dmg`, Windows MSVC Inno/MSI, Linux `.deb`/`.rpm`, Web WAM2/WCLAP, plus iOS AUv3 demo) | `auval -oop` passes AUv3; Tier-2 GPU renders `Spectral Afterimage` / `Awakth` at 120 fps with zero UI code edits; Phase-2 direct VST3 (mapped MIDI 2.0) & direct AUv2 (native UMP) pass full validator gates at <350 KB binary size |

### Detailed Milestone Highlights

- **`M0` (De-Risk Blood `0.0.26` End-to-End First — Keep `blood_dsp_v1` Provisional):** Before writing any DSP library or GUI code, prove the entire FFI chain (`target/entry` -> `blood_dsp_cabi` -> `shims/clap_entry` -> `clap-validator`) with `blood_dsp_core` linking `0.0.26`'s `caps: []` `pkg/audio`, full-path `@budget(0)` + **zero `_free` calls** on 16,384-elem heap-backed state, scoped `try_with_box_mut` + 20-cycle trap/unstrand/destroy/recreate stress with sibling rendering, `ReaperCap` compile-time seal, pairwise cross-channel aliasing, outer `MXCSR`/`FPCR.FZ`, separate `--asan`/`--tsan`/`--ubsan` + `--fuzz 5s`, and `_Static_assert` C-vs-Blood layout parity on 64-bit & `wasm32`.
- **`M1` (Lock Down All 4 Native Formats, Patched `clap-wrapper`, MIDI Core, Windows MSVC & `wasm32-unknown` Early):** Catch Windows MSVC experimental risks (`R5`), `clap-wrapper` v0.14.0 VST3 automation/note-vector bugs (`../awakth/tests/vst3_host.cpp` 0/64/128 dip test!), LV2 auto-`.ttl` edge cases, offline/SR-change lifecycle, and WASM struct-layout/portability issues immediately on `examples/gain` rather than discovering them 20,000 LOC later.
- **`M2`–`M5` (Complexity Ramp Driven by All 7 Shipping Plugins + Hardware Editor + Web Targets + Explicit Legacy Migration):**
  - `Reverberb` + `ThreeOhThree` (`M2`) stress deterministic FP (`-ffp-contract=off`), 4× oversampling, step sequencing, PNG sprite + vector compositing, generation-keyed dirty tiles, bounded-CAS meters, mixed-DPI scaling, A11y/keyboard nav, `UndoStack` drag coalescing, and per-product legacy DPF migration decisions.
  - `Pathogen` Suite (`PathogenFx` + `PathogenArp` via `--suite`) + `--formats wasm` (`M3`) prove multi-plugin suites in one binary, sidechain routing w/ pairwise alias staging, dynamic resampler latency, huge enums, patched `clap-wrapper` MIDI/SysEx output, `blood_dsp_midi.sysex` codecs, and zero-install browser playgrounds (`AudioWorklet` w/ `0→0` silent dummy output + `ui.wasm` `<canvas>` + ARIA DOM mirror).
  - `NineOhNine` + `Spectral Afterimage` + `blood_dsp_hw` foundation (`M4`) defeat DPF's hardest walls: AUv2 multi-out (`0→12`), pre-`BDSP` legacy DPF project reopen, cross-format mono/stereo (`1→1`/`2→2`), STFT SIMD under macOS E-core pacing (`os_workgroup_join` / `clap.thread-pool`), out-of-process telemetry/commands, SMF `.mid` drag-out, `.scl`/`.kbm`/MTS-ESP microtuning, full MPE/UMP voice latching/detach, endpoint-atomic SysEx scheduling, and local-authorized direct OS MIDI transport.
  - `Awakth` + `examples/virus_editor/` + `--formats wam2,wclap` + `blood-dsp package` (`M5`) validate peak scale across **every** pillar: 189-param 36-osc/voice `@derive(std.SoA)` poly-synth with CLAP poly-mod (plain units + presence bit)/MPE/UMP/microtuning & cross-format presets, an Aura-caliber hardware synth editor & `blood_dsp_hw_librarian` (`pkg/bsqlite` WAL) tested cable-free in CI via `MidiHardware.FakeVirus` (`<5 ms` target / `<15 ms` CI gate warm AUv2 open), full WAM 2.0 + WCLAP32 web plugin distribution, and signed OS installers.
- **`M6` (Mobile/iOS AUv3, 120 fps GPU, `clap.webview/3`, Opt-In AAX & Phase-2 Direct Adapters):** Delivers iOS AUv3 (via Blood `0.0.26`'s `ios-arm64` `staticlib`), zero-code-change GPU acceleration over `FrameBuffers`, opt-in bring-your-own-SDK Pro Tools AAX, and direct VST3 (`3.8.1+` **mapped MIDI 2.0 `IMidiMapping2`**) / AUv2 (`kMusicDeviceMIDIEventListSelect` native UMP + `OfflineRender`) adapters.

---

## 8. Cross-Reference Map

This Master Plan defines the unified system architecture, contracts, ADRs, risks, and roadmap. Each technical subsystem is specified in full implementation detail in its companion plan document:

| Companion Plan Document | Owner | Scope & Key Specifications Covered |
|---|---|---|
| **[01 — C-ABI, Format Adapters & Packaging Plan](./01-abi-and-format-adapters.md)** | `@plugin-formats` | Provisional `blood_dsp_v1` `@repr(C)` ABI structs (target-width pointers + `_Static_assert`s on 64-bit & `wasm32`, `BLOOD_EVT_TRANSPORT`, AU ramp, `f32`/`f64` negotiation, `u32` SysEx w/ instance-owned output) & vtables (`shims/include/blood_dsp_v1.h`, `blood_rt_guard.h` w/ fault-latch + **`blood_dsp_v1_unstrand_after_trap`**); generated FFI entry package (`target/entry`); scoped **`try_with_box_mut`** on compact `linear` state + non-zero success/post-success `g_init_count` + pairwise cross-channel `ChannelPair` staging; **multi-plugin suites (`--suite`)**, **offline render switching**, **mid-session SR-change lifecycle**, **dynamic `rescan_params`**, **`clap.preset-discovery-factory/2`**, **`clap.context-menu/1` / VST3 `IComponentHandler3`**, **`clap.remote-controls/2`**, **`clap.thread-pool` & CoreAudio `os_workgroup_join`**, **opt-in Pro Tools AAX (`BLOOD_AAX_SDK_DIR`)**, **legacy DPF migration**, and **consolidated DAW Quirk Matrix (`01` §9.2)**; Phase 1 (`shims/clap_entry`, **patched `shims/clap_wrapper` v0.14.0** pinning VST3 `3.8.1+` w/ all VST3 auto points, `>=256` note pool & MIDI/SysEx out, direct C99 `shims/lv2` + build-time auto-`.ttl` + accurate `rsz:minimumSize` framing, `shims/standalone`); **Web/WASM adapters** (`--formats wasm,wam2,wclap` w/ `0→0` silent dummy output, dual `SharedArrayBuffer`/`MessagePort`, WASM `try/catch` guard); **endpoint-atomic `shims/midi_hw/`** + optional 0-BSD **`shims/mts_esp/`**; Phase 2 direct VST3 (`vst3_c_api.h` + **mapped MIDI 2.0 `IMidiMapping2`** + `moduleinfo.json`) & direct AUv2 C-shim (native `MIDIEventList` UMP + `OfflineRender`); OS bundle & `staticlib`/`cdylib` Universal2 linkage matrix; explicit **15-item DPF bug acceptance table**. |
| **[02 — DSP Standard Library & Real-Time Safety Plan](./02-dsp-stdlib-and-rt-safety.md)** | `@frameworks` | Full 4-layer RT-safety specification in authentic Blood `0.0.26` code (`needs {}`, compact `linear` state in `std.hot`, **`ReaperCap`** compile-time seal + **pre-allocated reusable return slots with zero `box_retire`/`_free`**, full-path `@budget(0)` + zero-`_free` & separate `--asan`/`--tsan`/`--ubsan` + `--fuzz 5s`, external FTZ/DAZ & `blood-dsp lint-rt`/RTSan, plus **WASM RT addendum** & 8B `DiagRing` -> rotating `std.Log`); direct **`0.0.26` `caps: []` `pkg/audio`** integration; module-by-module design of `blood_dsp_core` (pairwise aliasing, ADAA2 3-way fallback), **`blood_dsp_midi`** (MIDI 1.0, MPE v1.0, UMP `MT=0x0..0xF`, `M2-115-U` scaling, `MidiNormalizer` preserving `port_index` + `ump_group`, `SmfWriter`, `blood_dsp_midi.sysex`), `blood_dsp_params` (unified `ParamSpec` w/ `symbol`/`default_plain`/`.Logarithmic`/`group`, coherent `(value, ParamSource)` & generation snapshots, pre-`BDSP` legacy DPF decoder, `.bdsp-preset`/`.vstpreset`/`.aupreset`/LV2 `pset:Preset` + Clipboard, **`blood_dsp_params.undo` `UndoStack`**), `blood_dsp_synth` (`@derive(std.SoA)` 4-lane SIMD `VoiceManager` w/ CLAP poly-mod presence bits in plain units, unison-safe `NOTE_END`, `blood_dsp_synth.tuning` `.scl`/`.kbm`/`TuningTable` + pitch precedence, two-pass `ModMatrix`, BBT `TransportTracker`), opt-in **`service LicenseVerifier`**, and **`blood_dsp_hw`** (`caps: []` + `pkg/fuzzy`, `service MidiHardware`, **endpoint-atomic complete message scheduler** w/ `0xF8`-only mid-SysEx interleaving, Drag Coalescer, coherent Echo Guard, `BulkTransferFsm`, **local-authorized `TotalRecallChunk`**) + **`blood_dsp_hw_librarian`** (`pkg/bsqlite` WAL + `pkg/watch`). |
| **[03 — GUI Embedding, Tooling & Verification Plan](./03-gui-tooling-and-testing.md)** | `@gui-and-rt` | Authentic Blood `0.0.26` `Editor` trait & `linear struct EditorHandle`; headless `UiModel`; zero-FFI `blood_dsp_ui` (`FrameBuffers`/`HostEvent` mirror — zero `pkg/ui` `WindowHost` FFI & zero removed `ui.inbox` — + **Native/Web A11y `A11yNode` tree, full keyboard nav, WCAG AA/color-blind tokens, host context menus, fault banner `[Reset DSP]`/`[Export Bug Bundle]`, bounded-CAS peak meters**, Audio & Hardware-Editor Widget Kit); `blood_dsp_ui_cpu` **generation-keyed 32×32 dirty-tile** SIMD software rasterizer w/ **UTF-8/CJK glyph fallback** + ~600 LOC `shims/platform_view/` (`blood_view.h`; macOS `NSAccessibilityElement`, Win32 `WM_GETOBJECT` UIA, Linux X11/`MIT-SHM`) + **split 2-WASM Browser GUI** (`ui.wasm` -> Shadow DOM `<canvas>` + hidden ARIA DOM mirror + `0→0` MIDI-only silent dummy worklet output + Safari QWERTY/`AudioContext` unlock); Tier-2 GPU & Tier-3 WebView opt-ins; unified `blood-dsp` CLI (`new --archetype`, `build --formats`, `bundle --suite`, `test`, `lint-rt`, `bench --workgroup`, `preview --signal\|--web`, `screenshots`, `validate --web`, `install`, `sign`, `notarize`, **`package --installer`** + GH Actions release workflow); 6-tier verification harness enforcing full-path zero-alloc **and zero-`_free`** gates, separate `--asan`/`--tsan`/`--ubsan` + `--fuzz 5s`, `../vst-host`, `clap-validator`, `pluginval`, `auval`, `sord_validate`, `lv2lint`, Node/Playwright WASM parity, and `MidiHardware.FakeVirus`. |
| **[Research Archive `01`–`08` (`docs/research/README.md`)](../research/README.md)** | All Research Specialists | Executive index and empirical `Blood 0.0.26` cheat sheet linking to all 8 primary-source research reports (`01`–`08`). |
| **[Independent Architecture Review (`docs/codex-astra-review.md`)](../codex-astra-review.md)** | Independent Audit | 16 empirical architecture, C-ABI, `std.hot`, wrapper, MIDI, and verification findings (all resolved across Wave 6 and tracked as M0–M6 acceptance gates). |
