# Audio Plugin Frameworks & DSP Libraries: Primary-Source Comparative Research for Blood DSP

**Target:** Informing the architecture of **Blood DSP** — a single-codebase audio plugin framework and standard DSP library in Anomaly's Blood language targeting **VST3, CLAP, AU (AUv2 / AUv3), LV2**, and optionally **Standalone**.  
**Methodology:** Every architectural detail, API signature, feature matrix, and license claim below was verified directly against primary upstream repositories, source headers, wikis, and license files (inspected December 2026).

---

## Table of Contents

1. [Major C++ Multi-Format Plugin Frameworks](#1-major-c-multi-format-plugin-frameworks)
   - [1.1 JUCE](#11-juce-juce-frameworkjuce)
   - [1.2 iPlug2](#12-iplug2-iplug2iplug2)
   - [1.3 DPF — DISTRHO Plugin Framework](#13-dpf--distrho-plugin-framework-distrhodpf)
   - [1.4 CPLUG](#14-cplug-tremuscplug)
   - [1.5 The CLAP-First Wrapper Ecosystem (`clap-wrapper`, `clap-helpers`, `clap-juce-extensions`)](#15-the-clap-first-wrapper-ecosystem)
2. [Rust Audio Plugin Ecosystem](#2-rust-audio-plugin-ecosystem)
   - [2.1 NIH-plug & `clap-wrapper-rs`](#21-nih-plug-robbert-vdhnih-plug--clap-wrapper-rs)
   - [2.2 Clack](#22-clack-prokopylclack)
   - [2.3 `vst3-rs` / Coupler vs `vst3-sys`](#23-vst3-rs--coupler-vs-vst3-sys)
   - [2.4 `rust-lv2`](#24-rust-lv2-rustaudiorust-lv2)
3. [DSP Libraries & Audio DSLs](#3-dsp-libraries--audio-dsls)
   - [3.1 Signalsmith DSP](#31-signalsmith-dsp-signalsmith-audiodsp)
   - [3.2 ChowDSP (`chowdsp_utils` & `chowdsp_wdf`)](#32-chowdsp-chowdhury-dspchowdsp_utils--chowdsp_wdf)
   - [3.3 Surge Synth Team (`sst-*`) Libraries](#33-surge-synth-team-sst--libraries)
   - [3.4 DaisySP](#34-daisysp-electro-smithdaisysp)
   - [3.5 FAUST](#35-faust-grame-cncmfaust)
   - [3.6 Cmajor](#36-cmajor-cmajor-langcmajor)
   - [3.7 FunDSP](#37-fundsp-samiperttufundsp)
   - [3.8 Cross-Library DSP API Pattern Synthesis](#38-cross-library-dsp-api-pattern-synthesis)
4. [Side-by-Side Comparison Matrices](#4-side-by-side-comparison-matrices)
   - [4.1 Plugin Frameworks Matrix](#41-plugin-frameworks-comparison-matrix)
   - [4.2 DSP Libraries & DSLs Matrix](#42-dsp-libraries--dsls-comparison-matrix)
5. [Concrete Synthesis: What Blood DSP Should Steal vs. Avoid](#5-concrete-synthesis-what-blood-dsp-should-steal-vs-avoid)

---

## 1. Major C++ Multi-Format Plugin Frameworks

### 1.1 JUCE (`juce-framework/JUCE`)

- **Repository:** [`github.com/juce-framework/JUCE`](https://github.com/juce-framework/JUCE) (currently on JUCE 9.0.x; C++17 minimum per `modules/juce_dsp/juce_dsp.h`).
- **License:** Dual-licensed (`LICENSE.md`):
  - **Open Source:** GNU **AGPLv3** (strong network/distribution copyleft — distributing closed-source plugins is prohibited under AGPLv3).
  - **Commercial (JUCE 9 EULA — `https://juce.com/legal/juce-9-licence/`):** Identical feature set across revenue-gated tiers:
    - *Starter*: Free (perpetual), annual gross revenue/funding ≤ $20,000 (splash screen removed since JUCE 8).
    - *Indie*: $40/user/month (1-month min) or $800 perpetual, revenue/funding ≤ $300,000.
    - *Pro*: $175/user/month (12-month min) or $3,500 perpetual, unlimited revenue.
    - *Educational*: Free (perpetual) for qualifying institutions.
  - Examples are ISC-licensed; third-party dependencies are inventoried in `JUCE.spdx.json`.
- **Supported Formats (`docs/CMake API.md`):** `Standalone`, `Unity`, `VST3`, `AU` (AUv2), `AUv3` (macOS/iOS via Xcode generator), `AAX`, `VST` (VST2, requires external SDK path), `LV2` (with auto-generated Turtle metadata via `LV2URI` / `LV2_PLUGIN_CLASS`). **CLAP is NOT officially supported**; developers rely on third-party [`free-audio/clap-juce-extensions`](https://github.com/free-audio/clap-juce-extensions) (Section 1.5).

#### Architecture
- **Module System:** Self-describing modules with a `BEGIN_JUCE_MODULE_DECLARATION` header block specifying `ID`, `dependencies`, `OSXFrameworks`, `minimumCppStandard`, etc. Notably, recent JUCE split audio processing into `juce_audio_processors_headless` (`modules/juce_audio_processors_headless/processors/juce_AudioProcessor.h`) and GUI-coupled `juce_audio_processors` (`juce_AudioProcessorEditor.h`), reducing link dependencies for headless DSP/testing targets.
- **CMake Integration (`docs/CMake API.md`):** `juce_add_plugin(<target> FORMATS ...)` generates a shared static code library `<target>` plus one format-wrapper target per format (`<target>_VST3`, `<target>_AU`, `<target>_LV2`, `<target>_Standalone`, etc.) that links the shared library with the corresponding wrapper in `modules/juce_audio_plugin_client/`.
- **`AudioProcessor`:** Monolithic virtual base class owning bus layouts (`BusesProperties`), `prepareToPlay(sampleRate, maxSamplesPerBlock)`, `processBlock(AudioBuffer<float>&, MidiBuffer&)`, `releaseResources()`, latency/tail queries, state blobs (`getStateInformation`/`setStateInformation`), and `createEditor()`.
- **`AudioProcessorValueTreeState` (APVTS, `modules/juce_audio_processors/utilities/juce_AudioProcessorValueTreeState.h`):** Binds a flat `ParameterLayout` (`AudioParameterFloat`/`Int`/`Bool`/`Choice`) to a hierarchical `juce::ValueTree` (XML/binary serializable) and provides UI attachment classes (`SliderAttachment`, `ButtonAttachment`, `ComboBoxAttachment`) plus `UndoManager` integration.
- **`AudioProcessorEditor`:** A `juce::Component` subclass hosted inside each format's native view wrapper (`NSView`/`HWND`/`X11`), painted via JUCE's 2D graphics engine (Direct2D on Windows since JUCE 8, CoreGraphics/Metal on macOS, software/OpenGL on Linux, plus WebView via `WebBrowserComponent`).
- **`juce::dsp` (`modules/juce_dsp/juce_dsp.h`):** Template-based DSP toolbox providing `AudioBlock`, `ProcessContextReplacing`/`NonReplacing`, `ProcessorChain<T...>`, `ProcessorDuplicator`, `SIMDRegister` (SSE/AVX2/NEON), `StateVariableTPTFilter`, `FirstOrderTPTFilter`, `LadderFilter`, `Oversampling`, `DelayLine`, `FFT` (vDSP/MKL/FFTW/fallback), `Convolution`, `Compressor`, `Limiter`, `WaveShaper`, and `ScopedNoDenormals` / `util::snapToZero`.

#### Strengths & Pain Points
- **Strengths:** Unmatched battle-tested DAW quirk coverage (thousands of host workarounds accumulated over ~20 years across Logic, Cubase, Pro Tools, Ableton, FL Studio, Reaper, Ardour); mature AUv3/iOS and LV2 support; turnkey CMake multi-target bundling; massive community ecosystem.
- **Pain Points:**
  1. **APVTS Threading Pitfalls:** `AudioProcessorValueTreeState::Listener::parameterChanged()` can fire from the **message thread, audio thread, or a host automation thread** depending on the DAW. Naive UI updates or allocations inside it cause crashes/glitches. Meanwhile, the backing `ValueTree` itself is **not real-time safe** (asynchronous message-thread dispatch, allocations, locks); DSP must read `std::atomic<float>*` via `getRawParameterValue()` and still lacks built-in sample-accurate automation or CLAP non-destructive modulation. (Notably, ChowDSP built `chowdsp_plugin_state` specifically to replace APVTS.)
  2. **Compile Times & Binary Bloat:** Including `juce_audio_processors` / `juce_gui_basics` pulls tens of thousands of lines of macro-heavy C++ headers; clean builds take minutes without unity builds / PCH, and minimal plugins ship multi-megabyte binaries.
  3. **UI Performance & Architecture:** Software-oriented retained `Component` tree triggers cascading parent `repaint()` storms under high-rate host automation unless developers carefully manage `setOpaque(true)`, path caching, and timer-decoupled visualizers.
  4. **Licensing Friction & Missing Native CLAP:** AGPLv3 is unacceptable for closed-source commercial plugins without paying recurring/per-seat fees; CLAP remains an unofficial bolt-on (`wrapperType_Undefined`).
  5. **No Sample-Accurate Parameter Automation:** `AudioProcessor::processBlock` delivers parameters out-of-band (block-rate atomics), forcing plugins to approximate or rely on format-specific hacks.

---

### 1.2 iPlug2 (`iPlug2/iPlug2`)

- **Repository:** [`github.com/iPlug2/iPlug2`](https://github.com/iPlug2/iPlug2) (evolved from Cockos WDL/iPlug v1).
- **License (`LICENSE.txt`):** Permissive **zlib-like license** (free for commercial closed-source use without royalties). Bundled components: Cockos WDL (zlib), NanoVG/NanoSVG (zlib), MetalNanoVG (MIT), RtAudio/RtMidi (MIT), optional Skia (BSD), and `IPlug/Extras/WebView` (MIT).
- **Supported Formats (`README.md`):** **CLAP**, VST2, **VST3**, **AUv2**, **AUv3** (macOS/iOS/visionOS), AAX Native, **WAM v1** (Web Audio Modules via Emscripten), Standalone (Win32/macOS/Linux), and Reaper extensions. Also supports Windows ARM64EC. **No LV2 support.**

#### Architecture
- **Split Processor / API Base (`IPlug/IPlugProcessor.h`, `IPlug/IPlugAPIBase.h`):**
  - `IPlugAPIBase` handles format-specific lifecycle, host identification (`OnHostIdentified()`), AUv3 view configurations, state chunk serialization (`CompareState`), and parameter metadata (`IParam` supporting `kTypeBool`, `kTypeInt`, `kTypeEnum`, `kTypeDouble`, with `ShapeLinear`/`ShapeExp`/`ShapePowCurve` and custom `DisplayFunc` in `IPlug/IPlugParameter.h`).
  - `IPlugProcessor` owns audio/MIDI processing (`ProcessBlock(sample** inputs, sample** outputs, int nFrames)` and `ProcessMidiMsg(const IMidiMsg&)` queued via `IMidiQueue` for sample-offset dispatch inside `ProcessBlock`).
  - **Distributed Architecture Awareness:** Designed with separate Processor/Controller messaging (`SendControlMsgFromDelegate`, `IPlugQueue` lock-free queues) so AUv3 / WAM / split VST3 can cross process/thread boundaries cleanly.
- **IGraphics (`IGraphics/IGraphics.h`) & Pluggable UI:** Vector/bitmap GUI layer backed by **NanoVG** (OpenGL/Metal) or **Skia** (CPU/Metal/GL), with HiDPI scaling and built-in audio controls. Crucially, iPlug2 treats `IGraphics` as **optional** (`NO_IGRAPHICS`) and ships first-class examples for **WebView (HTML/CSS/JS)** and **SwiftUI** UIs on top of the C++ DSP layer, plus live **FAUST** compilation (`IPlugFaustDSP`).
- **Extras (`IPlug/Extras/Synth/VoiceAllocator.h`):** Includes a lightweight built-in synth `VoiceAllocator` (MPE/MIDI support) and oversampler utilities.

#### Strengths & Pain Points
- **Strengths:** Truly permissive zlib/MIT licensing; widest platform/format reach including native CLAP, AUv3, iOS/visionOS, and WebAssembly (WAM); clean separation between DSP (`IPlugProcessor`) and optional UI (`IGraphics` or WebView); much lighter than JUCE.
- **Pain Points:** Historically relies on heavyweight project-generator templates (`iPlug2Templates`, Xcode/Visual Studio project files + Python scripts; CMake support is less idiomatic than JUCE/DPF); heavy macro configuration (`config.h` preprocessor flags like `PLUG_CHANNEL_IO`, `PLUG_DOES_MIDI_IN`); `WDL_PtrList` / Cockos WDL legacy C++ idioms; no LV2 target; smaller community and less exhaustive DAW-quirk testing than JUCE.

---

### 1.3 DPF — DISTRHO Plugin Framework (`DISTRHO/DPF`)

- **Repository:** [`github.com/DISTRHO/DPF`](https://github.com/DISTRHO/DPF) by Filipe Coelho (`falkTX`).
- **License (`LICENSE`, `LICENSING.md`):** **ISC license** — maximally permissive. Crucially, DPF maintains **per-format license hygiene**:
  - **LV2, VST3, AUv2:** ISC (DPF does **not** link Steinberg's VST3 SDK; it uses its own clean-room ISC C-ABI definitions in `distrho/src/travesty/`!).
  - **CLAP:** MIT (`clap.h`).
  - **VST2:** BSD-3 (clean-room `Xaymar/vst2sdk`, avoiding GPLv2 VeSTige).
  - **JACK/Standalone:** MIT (RtAudio/RtMidi).
  - **LADSPA/DSSI:** LGPLv2.1+ headers (explicitly flagged in `LICENSING.md` as legally ambiguous for proprietary builds).
- **Supported Formats (`README.md`, `FEATURES.md`):** **AUv2, CLAP, LV2, VST2, VST3**, DSSI, LADSPA, and **JACK/Standalone** (plus WebAssembly/Emscripten experimental support).

#### Architecture
- **Minimalist C++ API (`distrho/DistrhoPlugin.hpp`, `distrho/DistrhoUI.hpp`):**
  - A plugin subclasses `DISTRHO::Plugin(paramCount, programCount, stateCount)`, implements `initAudioPort`, `initParameter`, `initPortGroup`, `initState`, `getParameterValue`/`setParameterValue`, `activate`/`deactivate`, and `run(const float** inputs, float** outputs, uint32_t frames[, const MidiEvent*, uint32_t])`, exported via `extern Plugin* createPlugin()`.
  - **Compile-Time Capability Opt-In:** Features like MIDI I/O, latency, transport (`TimePosition` modeled on JACK transport), programs, and state are gated via `DISTRHO_PLUGIN_WANT_*` macros in `DistrhoPluginInfo.h`, stripping unused code and adapting the `run()` signature.
  - **Metadata Introspection via `isDummyInstance()`:** For formats requiring static external metadata — specifically **LV2 Turtle (`.ttl`) manifests** — DPF compiles a tiny generator (`lv2_ttl_generator`) that instantiates the plugin with `isDummyInstance() == true`, queries `initParameter`/`initAudioPort`/`initState`, and **auto-generates accurate `manifest.ttl` and `<plugin>.ttl` files** guaranteed never to drift from the compiled binary.
  - **DSP ↔ UI State Model:** Parameters are floats (`getParameterValue`/`setParameterValue`), while rich state uses **key-value string pairs** (`setState(key, value)` / `getState(key)`), keeping DSP and UI decoupled (supporting out-of-process/remote UIs, with optional `DISTRHO_PLUGIN_WANT_DIRECT_ACCESS` for in-process shared pointers).
  - **Built-in Self-Test Harness:** `DPF_RUNTIME_TESTING` + `isSelfTestInstance()` runs automated DSP/UI smoke tests from the standalone binary.
- **DGL Graphics (`distrho/DistrhoUI.hpp`, `dgl/`):** Lightweight windowing/widget toolkit supporting **OpenGL, NanoVG, Cairo, and Vulkan**, plus `DISTRHO_UI_USE_CUSTOM` to plug in Dear ImGui or custom renderers. Explicitly handles logical vs OS-scaled DPI (`InternalScalingMode`) and exposes `isResizable()`.

#### Strengths & Pain Points
- **Strengths:** **Gold standard for clean-room licensing and LV2 integration** (auto-generated `.ttl` via dummy instantiation is a killer pattern); transparent `FEATURES.md` matrix documenting exact cross-format capabilities; tiny codebase and fast builds; both Makefile and CMake support; proven Linux/macOS/Windows portability.
- **Pain Points:** Look at `FEATURES.md` — macro-driven configuration limits multi-plugin bundles and runtime flexibility; no built-in sample-accurate parameter automation or CLAP polyphonic modulation; AUv2 support lags behind LV2/VST3/CLAP (audio port groups, sidechain, parameter groups, and host-resize are still marked WIP/No for AU in `FEATURES.md`); no AUv3; string key-value state requires manual encoding for structured/binary data; `run()` passes raw `float**` without audio-buffer helpers or DSP library.

---

### 1.4 CPLUG (`Tremus/CPLUG`)

- **Repository:** [`github.com/Tremus/CPLUG`](https://github.com/Tremus/CPLUG) by Tré Dudman.
- **License (`LICENSE`, `README.md`):** **Public Domain / MIT** for all CPLUG code (`cplug.h`, `cplug_clap.c`, `cplug_auv2.c`, standalones, `window.h`); `src/clap/clap.h` is MIT; `src/vst3_c_api.h` and `src/cplug_vst3.c` currently reference the VST3 SDK license (with CPLUG 2.0 roadmap updating to Steinberg's MIT-licensed VST3 C API).
- **Supported Formats:** **CLAP, VST3, AUv2, Standalone (macOS & Windows)**. (No LV2, no AUv3, Linux desktop support still on roadmap.)

#### Why CPLUG Is an Extraordinary Blueprint for Blood DSP
CPLUG proves how remarkably small a **pure C99, zero-dependency, single-codebase** multi-format wrapper actually is (`README.md`, `src/cplug.h`):

| Source File | ~LOC | Format / Role | External Dependencies |
|---|---:|---|---|
| `src/cplug.h` | ~323 | Common C99 plugin ABI | None (C99 std headers) |
| `src/cplug_clap.c` | ~900 | CLAP wrapper | `clap/clap.h` (single header) |
| `src/cplug_auv2.c` | ~1,700 | Audio Unit v2 wrapper | Apple AudioToolbox (OS) |
| `src/cplug_vst3.c` | ~2,700 | VST3 COM-in-C wrapper (adapted from DPF) | `vst3_c_api.h` (single header) |
| `src/cplug_standalone_osx.m` | ~1,500 | macOS Standalone + hot-reload | CoreAudio / Cocoa (OS) |
| `src/cplug_standalone_win.c` | ~1,900 | Windows Standalone + hot-reload | WASAPI / WinMM / Win32 (OS) |

Key architectural gems in `src/cplug.h`:
1. **Unified Sample-Accurate Event-Sliced `cplug_process` Loop:** Instead of forcing plugins to parse separate parameter queues and MIDI buffers, CPLUG defines a tagged `union CplugEvent` containing `CPLUG_EVENT_PROCESS_AUDIO { endFrame }`, `CPLUG_EVENT_PARAM_CHANGE_{BEGIN,UPDATE,END}`, `CPLUG_EVENT_MIDI`, and `CPLUG_EVENT_NOTE_EXPRESSION_TUNING`. Inside `cplug_process(void* plugin, CplugProcessContext* ctx)`, the plugin calls `ctx->dequeueEvent(ctx, &ev, frame)` in a `while` loop; whenever `ev.type == CPLUG_EVENT_PROCESS_AUDIO`, it renders samples `[frame .. ev.processAudio.endFrame)`! **Sample-accurate automation and MIDI become the default, uniform execution model** across CLAP and VST3 with zero extra boilerplate.
2. **Explicit Host/Process Callback Structs:** `CplugHostContext` (`sendParamEvent`, `rescan`, `getHostName`, `requestResize`) and `CplugProcessContext` (`numFrames`, transport fields + flags, `enqueueEvent`, `dequeueEvent`, `getAudioInput`, `getAudioOutput`) pass all host interaction as plain C function-pointer tables — trivially callable from any C-ABI language like Blood!
3. **Stream-Based State I/O:** `cplug_saveState(plugin, stateCtx, writeProc)` / `cplug_loadState(plugin, stateCtx, readProc)` mirror CLAP's `clap_ostream`/`clap_istream` chunked read/write callbacks, avoiding intermediate whole-buffer copies.
4. **Honest Exposure of AUv2 Leaks (`src/cplug.h` lines 214–228):** CPLUG documents a critical macOS trap: AUv2's `AUCocoaUIBase` expects the plugin factory to return an `NSView*` directly rather than receiving a parent `NSView*` to attach into, causing CPLUG to require `cplug_createGUI()` to return a pointer castable to `NSView` on AUv2 (while CLAP/VST3 use `cplug_setParent`). Blood DSP should hide this behind a tiny Obj-C wrapper `NSView` container inside its AUv2 adapter (just as `clap-wrapper`'s `wrappedview.mm` does) so user GUIs never leak AUv2 conventions.
5. **CPLUG 2.0's Self-Critique (`README.md` Roadmap):** CPLUG 1.x requires implementing fixed global `cplug_*` C symbols configured via build-time preprocessor macros (`example/config.h`), which makes **multiple plugins per binary** impossible and bloats CMake scripts. CPLUG 2.0's #1 planned change is: *"Move all cplug methods to one big vtable. This makes supporting multiple plugins in a single dll trivial; want of extensions (eg. parameter, gui, midi) could be implied by setting function pointers on the vtable."* Blood DSP should start directly with a **descriptor/vtable model** from day one.
6. **Optional Window Extension (`src/cplug_extensions/window.h`) & Standalone Hot-Reloading:** Decouples GUI entirely (BYO Pugl/NanoVG/etc.) while providing an optional minimal native window helper and standalone DLL hot-reloading for fast iteration.

#### Limitations of CPLUG
- Intentional YAGNI omissions (`README.md`): no parameter groups, no bus activation/deactivation, no distributed/out-of-process UI, incomplete note expressions (only tuning implemented; volume/pan/vibrato/brightness commented out in `cplug.h`), AUv2 lacks multi-bus and sample-accurate parameter processing, no LV2 or Linux backend yet, and no DSP/parameter-smoothing helpers.

---

### 1.5 The CLAP-First Wrapper Ecosystem

#### A. `free-audio/clap-wrapper`
- **Repository:** [`github.com/free-audio/clap-wrapper`](https://github.com/free-audio/clap-wrapper) + [Wiki](https://github.com/free-audio/clap-wrapper/wiki).
- **License (`README.md`, `LICENSE`):** **MIT** for `clap-wrapper` itself. Crucially, Steinberg re-licensed **VST3 SDK under MIT in `3.8.0`** (Oct 2025, verified in `clap-wrapper/README.md` and `ChangeLog.md` 0.14.0; **pin `3.8.1+`** for the `IMidiMapping2` / `Midi2Controller` cross-compiler ABI fix — see [./07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)), and Apple's `AudioUnitSDK` is **Apache-2.0**. Only **AAX** (Avid) and optional Windows **ASIO** (Steinberg via RtAudio) carry GPLv3/commercial dual-license obligations. macOS/Windows standalones use native CoreAudio/CoreMIDI and WASAPI/WinMM without RtAudio/RtMidi!
- **Architecture ("CLAP-First"):** Implements a **CLAP host** inside each foreign format wrapper (VST3, AUv2, AUv3, AAX, Standalone) and projects a single CLAP plugin (`clap_entry`) into all target formats. Supports two deployment modes (`Wiki: Wrapping-your-CLAP`):
  - **Thin:** Wrapper binary searches standard CLAP paths at runtime for `<name>.clap` (tiny, but fragile if `.clap` moves).
  - **Thick / `make_clapfirst_plugins` (recommended):** Static library containing the CLAP plugin linked directly into each format binary (self-contained `.clap`, `.vst3`, `.component`, `.appex`, `.app`/`.exe`), plus **WCLAP** (WebAssembly `.wclap` with `-msimd128` via Emscripten/WASI-SDK).

#### Exact Maturity & Feature Coverage (verified from `README.md`, `ChangeLog.md` up to `0.14.0` March 2026, `Wrapper-Missing-Features.md`, `DAW-Compatibilty-Matrix.md`, and `src/detail/*`):
- **Overall Maturity:** Pre-1.0 (`0.14.0`, actively developed on `next`, pushed Dec 2026), **production-proven** in real commercial/open-source releases (e.g., Surge Synth Team's *Six Sines*, *Shortcircuit XT*, *Surge XT* ecosystem).
- **VST3 (Mature, CI-validated with Steinberg VST3 `validator`):**
  - Uses `SingleComponentEffect` against **VST3 SDK 3.8.0+ (MIT; pin `3.8.1+` for `IMidiMapping2` ABI fix)**.
  - Maps `CLAP_EVENT_NOTE_EXPRESSION` (volume, pan, tuning, vibrato, expression, brightness, pressure via `clapwrapper/vst3.h` `clap_plugin_as_vst3`), PolyAT fallback to CLAP MIDI, `IPlugViewContentScaleSupport` (HiDPI on Win/Linux), `clap_host_track_info`, `gain_adjustment_metering` (PreSonus extension), ARA, and `IPluginCompatibility` (JSON5 CID migration via `clap.plugin-factory-info-as-vst3/1`).
  - Handles painful real-world DAW quirks: sets `kMain` on all output busses (required so Studio One allows activating multi-out busses), platform-consistent CID endianness across macOS/Win/Linux, thread-safe `request_resize` marshaling (CLAP `[thread-safe]` → VST3 `[main-thread]`), UTF-8↔UTF-16 parameter names, and stepped parameter off-by-one fixes.
  - Verified green in Ableton Live, Bitwig, Cubase, FL Studio, Reaper, Renoise, Studio One, Komplete Kontrol, Maschine (Reason 12.6 on macOS noted as an issue in the matrix, works on Windows 12.7).
- **AUv2 (Mature audio/params, CI-validated with Apple `auval` — ⚠️ `v0.14.0` MIDI/SysEx/VST3-Automation Caveats Verified Below):**
  - Supports MIDI 1.0 input, MPE (`CLAP_NOTE_DIALECT_MIDI_MPE`), note expressions, multi-bus audio ports (`process.cpp`), dynamic `param_refresh`, GUI resizing (`wrappedview.mm`), and AUv2 state-stream compatibility modes (matching JUCE or AUSDK).
  - **⚠️ Correction (Direct `v0.14.0` Source Verification — Supersedes Initial Docs Summary):** While `clap-wrapper` documents AUv2 SysEx/MIDI 2.0 support, direct inspection of pinned `v0.14.0` source uncovered four concrete gaps tracked as mandatory patches in [`docs/plans/01-abi-and-format-adapters.md`](../plans/01-abi-and-format-adapters.md#L780-L793) and the [directional routing matrix](../plans/01-abi-and-format-adapters.md#L889-L901):
    1. AUv2 incoming SysEx (`auv2_base_classes.h:290-293`) returns success without consuming data; outgoing notes/MIDI (`auv2_base_classes.h:167-200`) stamp timestamp `0`; outgoing SysEx & MIDI 2.0 (`auv2/process.cpp:385-388`) are acknowledged without delivery.
    2. VST3 ordinary parameter queues (`vst3/process.cpp:275-353`) call `getPoint(nums - 1, ...)` once per queue (dropping intermediate mid-block automation points!), and active notes reserve 32 slots and grow a `std::vector` (`vst3/process.cpp:101-109, 766-781`).
    3. VST3 output (`vst3/process.cpp:756-764`) returns `true` for raw MIDI, SysEx, and MIDI 2.0 without forwarding them.
    4. **Known AUv2 Gap (`Wrapper-Missing-Features.md`):** **Offline rendering is not yet supported in AUv2** (works in VST3).
  - Ships dedicated C extensions in `include/clapwrapper/auv2.h`:
    - `clap_plugin_factory_as_auv2` (FourCC `type`/`subtype`/`manufacturer`),
    - `clap_plugin_factory_auv2_legacy` (multiple `Info.plist` `AudioComponents` identities for seamless Logic session migration — noting Apple's `kAudioComponentFlag_Unsearchable` fails in Logic's AU scan!),
    - `clap_plugin_auv2_param_ordering` (critical for Logic Pro/GarageBand where adding new parameters shifts automation lanes unless ordered identically to previous versions!).
- **AUv3 (Active on `main`):** Supports macOS and **iOS** (requires Xcode generator `-G Xcode`, static linkage into `.appex`, and `CLAP_WINDOW_API_UIKIT` from CLAP ≥ 1.2.8 on iOS; uses only Apple system frameworks).
- **Polyphonic Parameter Modulation:** **CLAP-only** (`Wrapper-Missing-Features.md`) — VST3 and AUv2 protocols cannot express non-destructive per-voice parameter modulation natively, so wrapped formats fall back to monophonic automation + MPE/note expressions.
- **Standalone:** Native CoreAudio/CoreMIDI (macOS), WASAPI/WinMM (Windows), pure X11/epoll + RtAudio/RtMidi (Linux — GTK dependency removed in 0.14!), plus splash screen, window geometry persistence, and custom URL scheme activation.
- **LV2 Status:** **Explicitly NOT supported** and not on the roadmap. LV2's RDF/Turtle static metadata model (`manifest.ttl`), URID/Atom message architecture, and Linux-FOSS niche sit outside `clap-wrapper`'s scope.

#### Trade-Offs: `clap-wrapper` vs. Direct Format Adapters

| Dimension | CLAP-Native + `clap-wrapper` (+ Direct LV2) | Direct Format Adapters for All 4 (CPLUG/DPF/JUCE style) |
|---|---|---|
| **Engineering & Maintenance Cost** | **Drastically lower** — write and test ONE clean C99 CLAP adapter in Blood; inherit years of DAW quirk fixes (`auval`, VST3 `validator`, Studio One `kMain`, Logic param ordering, AUv3 `.appex`, Windows/macOS Standalone) for free. | High — 5,000–10,000+ LOC of subtle COM/CoreAudio/Obj-C/Win32/X11 glue to write and continually maintain against DAW updates. |
| **Toolchain Dependency** | Requires C++20 compiler + CMake (or `cc` build step like `clap-wrapper-rs`) to compile the wrapper shim alongside Blood's static/shared library. | Can be pure Blood + tiny C/Obj-C shims with zero C++ toolchain or external SDKs (except Apple frameworks for AU). |
| **Format Coverage** | Instant CLAP, VST3, AUv2, AUv3, AAX, Standalone, WCLAP; **must still write a direct LV2 adapter + `.ttl` generator**. | Complete control over CLAP, VST3, AUv2, LV2; AUv3/AAX still very expensive. |
| **Fidelity & Edge Cases** | Occasional double-translation quirks (e.g., AUv2 offline rendering gap, extra translation layer for debugging); mitigated by `clapwrapper/{vst3,auv2}.h` C extensions. | Direct 1:1 mapping to every format quirk, smaller binary footprint, zero C++ runtime/STL linkage. |
| **Licensing** | **100% permissive (MIT + Apache-2.0)** for CLAP, VST3, AUv2, AUv3, Standalone (thanks to MIT VST3 SDK 3.8.0+, pinned `3.8.1+`!). | 100% permissive (self-owned). |

#### B. `free-audio/clap-helpers`
- **Repository:** [`github.com/free-audio/clap-helpers`](https://github.com/free-audio/clap-helpers) (**MIT**, header-only C++).
- **Key Design Pattern (`include/clap/helpers/plugin.hh`):** Parameterizes the plugin base class on two compile-time policies: `template <MisbehaviourHandler h, CheckingLevel l> class Plugin`. In debug/CI builds (`CheckingLevel::Maximal`, `MisbehaviourHandler::Terminate`), every CLAP callback automatically asserts **thread affinity** (`[main-thread]` vs `[audio-thread]`), **lifecycle state invariants** (e.g., `process()` only called while active & started), and **null-pointer/host-contract violations** — and compiles down to zero overhead when set to `CheckingLevel::None`. Also includes `ReducingParamQueue`, `EventList`, `NoteEndQueue`, and `HostProxy`/`PluginProxy`.

#### C. `free-audio/clap-juce-extensions`
- **Repository:** [`github.com/free-audio/clap-juce-extensions`](https://github.com/free-audio/clap-juce-extensions) (**MIT**).
- **Design:** "Forkless" out-of-tree CMake bridge (`clap_juce_extensions_plugin(...)`) that adapts an existing `juce::AudioProcessor` to CLAP using `clap-helpers`, hashing JUCE string param IDs identically to JUCE's VST3 wrapper and passing `getStateInformation`/`setStateInformation` transparently.
- **Escape Hatches & Limitations (`README.md`):** Because JUCE lacks native CLAP concepts, plugins must multiple-inherit optional mixins (`clap_properties` to work around `AudioProcessor::wrapperType == wrapperType_Undefined`, `clap_juce_audio_processor_capabilities` for poly-mod/note-expressions, `clap_juce_parameter_capabilities`). Discrete/stepped parameters and sample-accurate splitting (`CLAP_PROCESS_EVENTS_RESOLUTION_SAMPLES`) require opt-in flags and still have rough edges. Lesson for Blood DSP: **bolting modern CLAP semantics onto an older lowest-common-denominator processor API is always leaky — design the core abstraction around CLAP's richer model and project *downward* to older formats.**

---

## 2. Rust Audio Plugin Ecosystem

### 2.1 NIH-plug (`robbert-vdh/nih-plug`) & `clap-wrapper-rs`

- **Repository:** [`github.com/robbert-vdh/nih-plug`](https://github.com/robbert-vdh/nih-plug) (note: upstream `README.md` explicitly states the framework is now in **maintenance mode**, pointing framework users to the community fork [`codeberg.org/BillyDM/nih-plug`](https://codeberg.org/BillyDM/nih-plug); see also `Nice-Plug` at `codeberg.org/RustAudio/nice-plug`).
- **License (`LICENSE`, `README.md`, `Cargo.toml`):** **ISC** for the framework itself — **HOWEVER**, upstream `nih_export_vst3!()` still links Robbert's fork of `RustAudio/vst3-sys`, which is **GPLv3**, making any VST3 binary built with upstream NIH-plug GPLv3-encumbered unless the `vst3` Cargo feature is disabled or replaced (e.g., via `clap-wrapper-rs` or `coupler-rs/vst3-rs`).
- **Supported Formats:** **CLAP**, **VST3**, and **Standalone** (JACK/CPAL + `midir` + CLI). **No official AUv2 or LV2 support.**

#### Architecture & Ergonomic Innovations (verified from `src/plugin.rs`, `src/params.rs`, `src/params/smoothing.rs`, `src/buffer.rs`, `src/editor.rs`, `nih_plug_xtask/src/lib.rs`)
1. **Declarative Parameter System (`#[derive(Params)]`):**
   - Parameters are plain struct fields (`FloatParam`, `IntParam`, `BoolParam`, `EnumParam<T>` where `T: Enum`) tagged with stable string IDs (`#[id = "gain"]`, max 6 chars to avoid hash collisions).
   - **Composable Hierarchy:** `#[nested(group = "...")]`, `#[nested(id_prefix = "osc1")]`, and `#[nested(array, group_name = "Band")]` allow reusing parameter sub-structs across oscillators/EQ bands without manual ID wiring.
   - **Persistent Non-Parameter State:** Arbitrary `serde`-serializable fields (`#[persist = "editor-state"]` wrapped in `PersistentField`, e.g. `RwLock`/`Mutex`/`AtomicCell`) serialize alongside parameters into human-readable JSON (optionally Zstd-compressed), with a `Plugin::filter_state(&mut PluginState)` hook for versioned state migrations.
   - **Sealed `Param` Trait + Modulation Awareness:** Explicitly distinguishes `unmodulated_plain_value()` from `modulated_plain_value()`, plus `poly_modulation_id()` and `preview_modulated(normalized_offset)` for CLAP polyphonic modulation.
2. **Trait Separation (`Plugin`, `Vst3Plugin`, `ClapPlugin`):**
   - `Plugin` defines compile-time constants (`NAME`, `VENDOR`, `AUDIO_IO_LAYOUTS: &'static [AudioIOLayout]`, `MIDI_INPUT`, `SAMPLE_ACCURATE_AUTOMATION`, `HARD_REALTIME_ONLY`), associated types (`SysExMessage`, `BackgroundTask`), one-time setup getters (`params() -> Arc<dyn Params>`, `editor()`, `task_executor()`), and lifecycle methods (`initialize`, `reset`, `process`, `deactivate`).
   - Format-specific metadata lives in small opt-in extension traits (`Vst3Plugin` with compile-time endian-swapped `PLATFORM_VST3_CLASS_ID`, `ClapPlugin` with `CLAP_ID`, `CLAP_FEATURES`, `CLAP_POLY_MODULATION_CONFIG`, `remote_controls()`).
3. **Built-in `Smoother<T>` (`src/params/smoothing.rs`):**
   - Supports `None`, `Linear(ms)`, `Logarithmic(ms)`, `Exponential(ms)` (single-pole IIR snapping at 99.99%), and **`OversamplingAware(Arc<AtomicF32>, &'static SmoothingStyle)`** — dynamically scaling smoothing step counts when oversampling factor changes at runtime! Provides both per-sample (`next()`) and block (`next_block()`) APIs.
   - *Notable Rust friction noted in source comments:* `Smoother` fields must use atomics (`AtomicI32`, `AtomicF32`) because `Params` lives in an `Arc` shared with the GUI thread!
4. **Ergonomic `Buffer` & RT-Safety Checks (`src/buffer.rs`, `Cargo.toml`):**
   - Wraps pre-allocated output channel slices (copying inputs in-place when host buffers differ) with zero-allocation iterators: `iter_samples()` (frame-by-frame), `iter_blocks(max_block_size)` (fixed-chunk block processing), and optional nightly `std::simd` channel adapters.
   - Automatically enables hardware denormal suppression around `process()`, and provides the `assert_process_allocs` Cargo feature (via `assert_no_alloc`) to abort in debug builds if any heap allocation occurs inside `process()`.
   - *Self-critique in `src/buffer.rs`:* Storing `Vec<&'a mut [f32]>` inside `Buffer<'a>` requires unsound-looking lifetime casts internally because Rust cannot easily express self-referential re-bound slice pointers per `process()` call.
5. **Type-Safe `AsyncExecutor` / `BackgroundTask` (`src/context/process.rs`):**
   - Plugin defines an enum `type BackgroundTask: Send` (allocation-free!) and a closure `task_executor()`. From `process()`, `initialize()`, or GUI, the plugin calls `context.execute_background(task)` or `context.execute_gui(task)` over a lock-free ring buffer — cleanly offloading IR loading, FFT plan building, or file I/O off the audio thread.
6. **GUI Decoupling via `Editor` Trait & `baseview` (`src/editor.rs`, `nih_plug_{egui,vizia,iced}`):**
   - `Editor` takes `ParentWindowHandle` (`X11Window` / `AppKitNsView` / `Win32Hwnd`, implementing `raw_window_handle`) and `Arc<dyn GuiContext>`, returning an opaque RAII handle dropped on close.
   - Ships adapters for **`egui`**, **`VIZIA`**, and **`iced`** (all riding on RustAudio's `baseview` windowing crate) plus BYO OpenGL, `wgpu`, and `softbuffer` examples.
   - *Pain point:* `nih_plug_egui` requires OpenGL (`compile_error!` without `opengl`), `baseview` suffers from ongoing macOS/Linux/HiDPI/event-loop quirks (note the `TODO` comments in `src/editor.rs` regarding Linux VST3 `IRunLoop` and host→plugin resizing), and `nih_plug_iced`/`vizia` pull heavy dependency trees.
7. **Single-Macro Export & `nih_plug_xtask` Bundler:**
   - Exporting formats is literally `nih_export_clap!(MyPlugin); nih_export_vst3!(MyPlugin);`.
   - `cargo xtask bundle <pkg> --release` (and `bundle-universal` on macOS using `lipo`) inspects the compiled `.dylib`/`.so`/`.dll`'s exported symbol table (`nih_plug_xtask/src/symbols.rs`) to auto-detect whether CLAP and/or VST3 symbols exist and assembles OS-correct `.clap` and `.vst3` bundles automatically!

#### Why NIH-plug Does NOT Support AUv2 / LV2 — and How `clap-wrapper-rs` Bridges AUv2
- **Why no AUv2/LV2 in NIH-plug:** Upstream prioritized modern cross-platform formats (VST3 + CLAP) to keep wrapper complexity bounded. AUv2 requires Objective-C/CoreAudio interop (`AudioComponentPlugInInterface`, `AUCocoaUIBase`), macOS-only testing (Robbert develops primarily on Linux + Wine/yabridge), and legacy Apple quirks (`auval`, FourCCs, Logic param ordering). LV2 requires RDF/Turtle `.ttl` generation and an atom/URID port paradigm that conflicts with NIH-plug's dynamic/parameter-centric design.
- **The `clap-wrapper-rs` Bridge (`CrushedPixel/clap-wrapper-rs`, Apache-2.0 / MIT):**
  - Embeds `free-audio/clap-wrapper` (v0.14.0), **MIT VST3 SDK**, and **Apache-2.0 AudioUnitSDK** directly inside a Rust crate compiled via `cc` (no CMake required!).
  - A `nih-plug` (or `clack`) plugin exports `clap_entry` via `nih_export_clap!`, then adds `clap_wrapper::export_auv2!(); clap_wrapper::export_vst3!();` — producing fat, self-contained **AUv2 `.component`** and **MIT-clean VST3 `.vst3`** bundles (incidentally solving NIH-plug's GPLv3 `vst3-sys` licensing problem too!). Limitations: up to 4 plugins per AUv2 binary currently, no standalone target yet, and required a unique suffix hack on generated Obj-C view classes (`0.3.1`) to avoid Objective-C runtime class-name collisions when multiple `clap-wrapper-rs` plugins load into the same DAW process!

---

### 2.2 Clack (`prokopyl/clack`)

- **Repository:** [`github.com/prokopyl/clack`](https://github.com/prokopyl/clack) (Apache-2.0 / MIT; split into `clack-plugin`, `clack-host`, `clack-common`, `clack-extensions` over `clap-sys`).
- **Core Architectural Innovation — Encoding CLAP's Thread Contract in the Type System (`plugin/src/plugin.rs`):**
  Instead of putting all plugin state into one struct behind `Arc`/`Mutex`/atomics (as JUCE and NIH-plug do), Clack splits a plugin into **three distinct types** mirroring CLAP's `[thread-safe]`, `[main-thread]`, and `[audio-thread]` annotations:
  ```rust
  pub trait Plugin: 'static {
      type Shared<'a>: PluginShared<'a>;        // Send + Sync  (immutable/atomic shared state)
      type MainThread<'a>: PluginMainThread<'a, Self::Shared<'a>>; // !Send + !Sync (GUI, host ext, state I/O)
      type AudioProcessor<'a>: PluginAudioProcessor<'a, Self::Shared<'a>, Self::MainThread<'a>>; // Send + !Sync (&mut exclusive on audio thread!)
  }
  ```
  - `AudioProcessor` is constructed in `activate(&mut MainThread, &'a Shared, config)` and destroyed in `deactivate(self, &mut MainThread)` — giving the audio thread **exclusive `&mut self` access without any mutexes**, while `MainThread` gets exclusive non-`Send` access for GUI handles (`NSView*`/`HWND`), and `Shared` holds strictly thread-safe atomics/channels!
  - **Safe Audio Buffer Aliasing (`ChannelPair`):** Exposes `InputOnly(&[f32])`, `OutputOnly(&mut [f32])`, `InputOutput(&[f32], &mut [f32])`, and `InPlace(&mut [f32])` — preventing Rust `&`/`&mut` aliasing UB when hosts pass identical input and output pointers!
  - **FFI Boundary Hygiene:** Catches Rust panics before unwinding across `extern "C"` boundaries and supports third-party custom CLAP extensions through the exact same `PluginExtensions` builder used by official extensions.

---

### 2.3 `vst3-rs` / Coupler vs. `vst3-sys`

- **`RustAudio/vst3-sys` (Legacy):** Raw hand-written/generated bindings over Steinberg's COM-like VST3 C++ ABI. Last pushed June 2023; **GPLv3-licensed** (inherited from pre-2025 VST3 SDK), causing licensing headaches across the Rust audio ecosystem (`nih-plug` had to fork it as `robbert-vdh/vst3-sys` to fix a `Box::from_raw` drop bug and gate VST3 behind a Cargo feature for license compliance).
- **`coupler-rs/vst3-rs` (`github.com/coupler-rs/vst3-rs`, Apache-2.0 / MIT):** Modern, actively maintained replacement built around **`com-scrape`** and **`com-scrape-types`** (`com-scrape-types/src/lib.rs`).
  - Pre-generates bindings from Steinberg's official headers (now MIT-licensed `vst3sdk`) so downstream users don't need `libclang` or SDK paths.
  - **Safe COM Smart Pointers & Multi-Interface Classes:**
    - `ComPtr<I>` (owned reference, auto-calls `release()` on drop) vs. `ComRef<'a, I>` (borrowed host pointer with zero atomic refcount churn unless explicitly upgraded via `to_com_ptr()`).
    - `unsafe trait Interface: Unknown` + `unsafe trait Inherits<J>` enforce prefix-compatible vtable layouts and safe upcasting.
    - `impl Class for MyObj { type Interfaces = (IComponent, IAudioProcessor); }` + `ComWrapper::new(MyObj)` automatically synthesize COM vtable headers, atomic refcounting, and `queryInterface` dispatch!
- **`coupler-rs/coupler` (`github.com/coupler-rs/coupler`, Apache-2.0 / MIT):** Early-stage Rust multi-format framework (VST3 + CLAP, AUv2/AAX planned) built atop `vst3-rs`, `clap-sys`, `portlight` (cross-platform plugin windowing), and `flicker` (SIMD-accelerated software 2D vector renderer!). Worth watching for its clean separation of `portlight` + `flicker` (avoiding OpenGL driver crashes inside DAWs!).

---

### 2.4 `rust-lv2` (`RustAudio/rust-lv2`)

- **Repository:** [`github.com/RustAudio/rust-lv2`](https://github.com/RustAudio/rust-lv2) (Apache-2.0 / MIT; modular crates: `lv2-core`, `lv2-atom`, `lv2-midi`, `lv2-state`, `lv2-time`, `lv2-units`, `lv2-urid`, `lv2-worker`, `urid`).
- **Smart FFI Patterns (`core/src/plugin/mod.rs`):**
  - `#[derive(PortCollection)]` turns LV2's raw `connect_port(index, void*)` pointers into typed safe slices (`InputPort<Audio>`, `OutputPort<Audio>`, `InputPort<Control>`, `InputPort<AtomPort>`) validated before `run()`.
  - Splits host features by LV2 threading class into `type InitFeatures` vs. `type AudioFeatures` so non-RT features cannot be touched inside `run()`.
  - Uses `#[repr(C)] struct PluginInstance<T>` with `instance: T` as its first field so `LV2_Handle` (`*mut c_void`) casts cleanly to both `*mut PluginInstance<T>` and `*mut T`.
- **Cautionary Lessons (Why It Stalled — last commit June 2024):**
  1. **Manual `.ttl` Drift:** `rust-lv2` did not auto-generate `manifest.ttl` / `<plugin>.ttl` from the Rust `PortCollection`/`Plugin` metadata, forcing error-prone manual Turtle authoring where a single port-index mismatch crashes hosts.
  2. **Unimplemented UI & Presets:** Custom UIs and presets remain marked "(Not yet implemented)" in `README.md` years later.
  3. **Pre-Generated Target Bindings Fragility:** Maintained manual per-target `lv2-sys` bindings (`linux/x86_64.rs`, etc.), leaving macOS / Apple Silicon without Tier-1 support.

---

## 3. DSP Libraries & Audio DSLs

### 3.1 Signalsmith DSP (`Signalsmith-Audio/dsp`)

- **Repository:** [`github.com/Signalsmith-Audio/dsp`](https://github.com/Signalsmith-Audio/dsp) by Geraint Luff (**MIT**, C++11 header-only).
- **Contents:** `filters.h`, `delay.h`, `fft.h`, `rates.h`, `envelopes.h`, `curves.h`, `mix.h`, `spectral.h`, `windows.h`, `perf.h`.
- **Standout API & Algorithmic Patterns:**
  - **Zero-Ceremony Single-Header Classes:** No framework base classes, no global context, no virtual dispatch; just `#include "dsp/delay.h"` and instantiate `Delay<float, InterpolatorCubic>(1024)`.
  - **Matched Biquads (`filters.h`):** `BiquadStatic<Sample>` offers four design methods (`bilinear`, `cookbook`, `oneSided`, and **Martin Vicanek's `vicanek`** impulse-invariant-pole / matched-zero biquads that eliminate bilinear frequency cramping near Nyquist without oversampling!).
  - **Block-Oriented Kaiser-Sinc Oversampling (`rates.h`):** `Oversampler2xFIR<Sample>` exposes an internal upsampled buffer (`oversampler.up(in, n)` → mutate `oversampler[ch][i]` → `oversampler.down(out, n)`) and explicitly reports `latency()` in samples.
  - **Portable RAII Denormal Guard (`perf.h`):** `signalsmith::perf::StopDenormals` sets SSE `MXCSR` FTZ+DAZ (`0x8040`) on x86_64 and ARM64 `FPCR.FZ` (`0x01000000`) via inline asm, restoring on scope exit; also provides NaN-check-free `perf::mul(complex, complex)` so debug builds auto-vectorize.
  - **Audio-Measured Testing (`README.md`):** Tests explicitly verify actual frequency responses and aliasing levels rather than merely smoke-testing code paths. (Also note Geraint's MIT-licensed **Elliptic BLEP** library adopted by SST.)

---

### 3.2 ChowDSP (`Chowdhury-DSP/chowdsp_utils` & `chowdsp_wdf`)

- **Repositories:** [`github.com/Chowdhury-DSP/chowdsp_utils`](https://github.com/Chowdhury-DSP/chowdsp_utils) (C++17+; **mixed BSD-3-Clause and GPLv3 per module** — `chowdsp_core`, `chowdsp_data_structures`, `chowdsp_buffers`, `chowdsp_math`, `chowdsp_simd`, `chowdsp_parameters`, `chowdsp_plugin_state`, `chowdsp_clap_extensions` are **BSD-3**; higher-level DSP modules `chowdsp_filters`, `chowdsp_waveshapers`, `chowdsp_dsp_utils`, `chowdsp_compressor`, `chowdsp_eq`, `chowdsp_reverb`, `chowdsp_sources` are **GPLv3**) and [`github.com/Chowdhury-DSP/chowdsp_wdf`](https://github.com/Chowdhury-DSP/chowdsp_wdf) (**BSD-3-Clause**).
- **Framework Independence:** Even though structured as JUCE modules, `README.md` provides `setup_chowdsp_lib(...)` to compile the DSP/Common modules as a standalone CMake static library with **zero JUCE dependency**.
- **Standout API & Algorithmic Patterns:**
  - **XSIMD Abstraction (`chowdsp_simd`):** Wraps [`xsimd`](https://github.com/xtensor-stack/xsimd) (`xsimd::batch<float>`) with `SIMDSmoothedValue`, SIMD-capable `Buffer<xsimd::batch<float>>`, `StaticBuffer` (stack/inline storage), and non-owning `BufferView` (zero-copy interop).
  - **RT-Safe Allocators & Data Structures (`chowdsp_data_structures`, `chowdsp_dsp_data_structures`):** `ArenaAllocator`, `PoolAllocator`, `SmallVector`, `DoubleBuffer` (contiguous circular buffer), **`RealtimeLatestObject`** (wait-free triple-buffer/latest-value snapshot for audio-thread state swaps), `COLAProcessor` (Constant Overlap-Add STFT), `RebufferedProcessor` (fixed internal block size adapter), `SmoothedBufferValue` (block-filled parameter ramps).
  - **State-of-the-Art Nonlinear & Analog-Modeling DSP:**
    - `chowdsp_waveshapers`: **Antiderivative Antialiasing (ADAA)** clippers (`ADAAHardClipper`, `ADAATanhClipper`, `ADAASoftClipper`, `ADAAFullWaveRectifier`) + Buchla 259 `WestCoastFolder` / Serge `WaveMultiplier`.
    - `chowdsp_filters`: Modified TPT `StateVariableFilter`, `OnePoleSVF`, `ModFilterWrapper`, `WernerFilter` (generalized Octave-CAT SVF), `ARPFilter`, `FractionalOrderFilter`, `ConformalMaps`, `FilterChain`, SIMD `FIRFilter`.
    - `chowdsp_wdf`: Compile-time static and runtime dynamic **Wave Digital Filters** for circuit-accurate analog modeling.
  - **APVTS Replacement (`chowdsp_plugin_state`, `chowdsp_parameters`):** Jatin Chowdhury replaced JUCE's APVTS with a lighter, strongly typed `PluginState` + `chowdsp_reflection` + `ModParameterMixin` (BSD-3), confirming real-world dissatisfaction with JUCE's ValueTree parameter architecture.

---

### 3.3 Surge Synth Team (`sst-*`) Libraries

- **Repositories (`github.com/surge-synthesizer`):**
  - `sst-filters` (GPLv3; `CytomicSVF.h` explicitly MIT-reusable)
  - `sst-waveshapers` (GPLv3)
  - `sst-basic-blocks` (GPLv3; selected headers like `EllipticBlepOscillators.h` explicitly MIT-reusable)
  - `sst-effects` (GPLv3 — note: **houses BOTH bus effects in `include/sst/effects/` AND voice effects in `include/sst/voice-effects/`**; there is no separate `sst-voice-effects` repo!)
  - `sst-voicemanager` (**MIT**!)
  - Supporting MIT repos: `sst-cpputils`, `sst-clap-helpers`, `sst-plugininfra`, `sst-oscillators-mit`.
- **C++20 Policy-Based Architecture (verified in `EffectCore.h`, `VoiceEffectCore.h`, `voicemanager.h`, `ModMatrix.h`, `CytomicSVF.h`, `simd/setup.h`):**
  1. **Zero-Virtual Policy Templates via C++20 Concepts:** `EffectTemplateBase<FXConfig>` and `VoiceEffectTemplateBase<VFXConfig>` take a compile-time `FXConfig` trait providing `blockSize` (power of 2 ≥ 4), parameter readers (`floatValueAt`/`intValueAt`), tuning (`noteToPitch`), sample rate, and — for voice effects! — a **pre-reserved memory pool interface** (`preReservePool`, `checkoutBlock`, `returnBlock`) so per-voice delay/comb lines never call `malloc` on voice start! `VoiceEffectCore.h` even enforces `Keytrackable` via a `Pitch<FX>` wrapper that triggers a `static_assert` if an effect reads pitch without implementing keytracking.
  2. **Portable 4-Lane SIMD (`sst-basic-blocks/simd/setup.h`):** Uses native SSE2/4.2 on x86_64 and [`SIMDe`](https://github.com/simd-everywhere/simde) (`SIMD_M128`, `SIMD_MM(...)`) on ARM64 / **Windows ARM64EC** (where MSVC's x86 intrinsic emulation would otherwise defeat native NEON!). `QuadFilterUnit` and `QuadWaveshaper` process **4 voices or 4 channels simultaneously in one `SIMD_M128` register**; `CytomicSVF` even supports **distinct filter modes per SIMD lane** (e.g., LP + HP in parallel for Linkwitz-Riley crossovers!).
  3. **Composable `SmoothingStrategies` (`SmoothingStrategies.h`):** Parameterizes DSP classes (like `EBOscillatorBase<Impl, SmoothingStrategy>`) on `LagSmoothingStrategy` (1-pole lag), `BlockInterpSmoothingStrategy<N>` (`lipol` linear block interpolator), or `NoSmoothingStrategy` — letting callers pay zero smoothing cost when modulated at audio rate.
  4. **Anti-Aliased Oscillators:** Both cubic-integrated second-derivative **`DPWSawPulseOscillator`** and Geraint Luff's **`EllipticBlepOscillators`** (minimum-phase IIR elliptic BLEP with sample-rate-cached pole tables).
  5. **Generic Modulation Matrix (`ModMatrix.h`):** Evaluates `source1 * source2 * depth` (via-modulation) with `ADDITIVE` / `MULTIPLICATIVE` modes, optional shaping curves, per-source exponential/linear lag (in ms), **self-modulation of routing depths**, distinct base vs. unmodulated target pointers (for CLAP non-destructive modulation!), and `FixedLengthRoutingTable` (zero heap allocation).
  6. **Best-in-Class `VoiceManager` (`sst-voicemanager`, MIT):** Collaborates with synth engines via three traits (`Cfg`, `Responder`, `MonoResponder`), supporting:
     - `MIDI1` & `MIDI1_MPE` dialects + CLAP note/voice IDs,
     - Polyphony groups & multi-voice **unison** (stealing unison voice groups atomically together),
     - `RepeatedKeyMode` (`MULTI_VOICE`, `PIANO` sustain/release retrigger-in-place, `MONO_PER_KEY`),
     - `PlayMode::POLY_VOICES` vs. `MONO_NOTES` with bitflag `MonoPlayModeFeatures` (`MONO_RETRIGGER`, `MONO_LEGATO`, `MONO_AUTO_LEGATO`, `ON_RELEASE_TO_LATEST` / `HIGHEST` / `LOWEST`),
     - Configurable voice-stealing priority modes and voice continuation data (for portamento/legato glide).
     - **Real-Time Sanitizer Enforcement:** Every audio-thread method is marked `SST_VOICEMANAGER_NONBLOCKING` (`noexcept [[clang::nonblocking]]`), verified statically/dynamically by Clang's RealtimeSanitizer (RTSan)!

---

### 3.4 DaisySP (`electro-smith/DaisySP`)

- **Repository:** [`github.com/electro-smith/DaisySP`](https://github.com/electro-smith/DaisySP) (**MIT**, embedded C++).
- **Architecture (`Source/Synthesis/oscillator.h`, `Source/Filters/svf.h`, `Source/Filters/ladder.h`):**
  - **Embedded-First Strict Zero-Heap Discipline:** Every DSP module is a plain stack/static-allocatable C++ struct with `Init(float sample_rate)`, lightweight inline setters (`SetFreq`, `SetRes`, `SetPw`), and per-sample `float Process([float in])` (plus `ProcessBlock(float*, size_t)` on newer modules like `LadderFilter`). Large delay/reverb buffers are statically placed (e.g., `DSY_SDRAM_BSS` on STM32 hardware) or passed in — **zero `new`/`malloc` anywhere**.
  - **Clean Minimal Implementations:** `Oscillator` implements PolyBLEP saw, square, and triangle alongside naive waveforms + `PhaseAdd()` for PM/FM + `IsEOR()`/`IsEOC()` triggers; `LadderFilter` implements Richard van Hoesel's 4x linearly-oversampled **Huovilainen New Moog** 4-pole nonlinear ladder with LP/BP/HP 12 & 24 dB/oct modes, input drive, and passband gain compensation; also includes analog/synth drum models (808/909-style), Karplus-Strong/modal physical modeling, and granular engines.
- **Limitations:** No SIMD abstraction, scalar `f32`-only, limited parameter smoothing (left to caller), setters often recalculate trig/coeffs immediately per call (expensive if called per sample without rate-limiting).

---

### 3.5 FAUST (`grame-cncm/faust`)

- **Repository:** [`github.com/grame-cncm/faust`](https://github.com/grame-cncm/faust) by GRAME / INRIA.
- **License (`COPYING.txt`):** The FAUST compiler (`v2.98.5`) is **LGPLv2.1+**, while **generated C/C++/Rust/WASM DSP code belongs to the author** (no copyleft taint on generated DSP), and standard architecture files use permissive STK-4.3/MIT/BSD terms (format SDK licenses still apply per target).
- **Paradigm — Pure Functional Block-Diagram Algebra:**
  - Signals are mathematical functions of discrete time; processors compose via 5 core algebraic operators: sequential (`:`), parallel (`,`), split (`<:`), merge (`:>`), and recursive feedback (`~`).
  - The compiler performs **symbolic algebraic simplification**, delay-line sharing, automatic loop vectorization (`-vec`, `-sch` work-stealing), and generates single-file imperative `compute(int count, float** inputs, float** outputs)` loops in C++, C, Rust, LLVM IR (JIT via `libfaust`), or WebAssembly.
  - **Declarative UI/Parameter Tree:** `hslider`, `vslider`, `checkbox`, `nentry`, `hbargraph` embed parameter names, ranges, steps, units, and hierarchical layout metadata directly in the DSP expression; `buildUserInterface(UI*)` reflects them automatically to any target architecture (`faust2vst`, `faust2au`, `faust2lv2`, `faust2clap`, etc.).
- **Strengths vs. Limitations for a General Plugin Framework:**
  - *Strengths:* Extraordinary conciseness for linear/nonlinear signal chains, mathematically verifiable diagrams (`faust2svg`, `faust2mathdoc`), massive battle-tested `faustlibraries`, zero possibility of memory corruption or audio-thread allocation inside generated DSP.
  - *Limitations:* Poor fit for complex **imperative state machines** (custom polyphonic voice allocation, MPE/unison stealing, modulation matrices with dynamic routings, preset migrations, FFT/spectral frame logic, custom vector/interactive GUIs, or background file loading). Best treated as a **complementary embedded DSP algorithm generator** rather than a full plugin framework.

---

### 3.6 Cmajor (`cmajor-lang/cmajor`)

- **Repository:** [`github.com/cmajor-lang/cmajor`](https://github.com/cmajor-lang/cmajor) by Cmajor Software Ltd (co-created by JUCE's creator, Julian Storer!).
- **License (`docs/Cmaj Licensing.md`):** Dual-licensed **GPLv3 (or later)** vs. **Commercial License** (perpetual + revenue tiers similar to JUCE's Indie/Pro thresholds).
- **Architecture (`docs/Cmaj Language Guide.md`, `docs/Cmaj Patch Format.md`):**
  - **Hybrid Imperative `processor` + Declarative `graph` Language:**
    - A `processor` runs imperative C-family code inside `void main() { loop { ... advance(); } }` with typed persistent state variables and **three distinct endpoint kinds**:
      - `stream` (sample-accurate continuous audio/SIMD vectors, auto-summed on fan-in),
      - `value` (low-overhead control rate with built-in automatic frame ramping!),
      - `event` (discrete typed messages/MIDI/triggers with `event handler(T e)` callbacks).
    - A `graph` wires child `node` instances with `connection a -> b;` and supports **built-in per-node oversampling/undersampling factors** right in the node declaration (`node shaper = Waveshaper * 4;`)!
  - **Language-Level RT-Safety & DSP Types:**
    - **No heap allocation, no raw pointers, no locks, no unbounded recursion, no exceptions on the audio path** — RT-safety is enforced structurally by the compiler.
    - **`wrap<N>` and `clamp<N>` Bounded Integer Types:** Compile-time-ranged integers (`0 .. N-1`) that automatically wrap modulo `N` or saturate on arithmetic — enabling **100% bounds-check-free, branchless, zero-UB circular delay buffers and lookup tables**!
    - First-class **`complex32`/`complex64`** and **SIMD vectors (`float32<4>`, `complex64<4>`)**.
  - **Compilation & Packaging:** LLVM JIT (for live hot-reload in the Cmajor DAW plugin / VS Code) or AOT export to standalone C++, WebAssembly, CLAP, VST3, AU via `.cmajorpatch` (manifest JSON + optional HTML/JS WebView GUI).
- **Strengths vs. Limitations:**
  - *Strengths:* The single clearest proof that a dedicated language design (`wrap<N>`, stream/value/event separation, graph-level oversampling, zero-allocation guarantee) makes DSP drastically cleaner and safer than C++.
  - *Limitations:* Dual GPLv3/commercial license blocks open commercial embedding without fees; narrow ecosystem; relies on WebViews for rich custom GUIs; lacks general-purpose systems capabilities (disk I/O, custom preset/sample streaming, native host integrations must live outside Cmajor in a host shell).

---

### 3.7 FunDSP (`SamiPerttu/fundsp`)

- **Repository:** [`github.com/SamiPerttu/fundsp`](https://github.com/SamiPerttu/fundsp) by Sami Perttu (**Apache-2.0 / MIT**, Rust, `no_std` + `alloc` compatible).
- **Architecture (`README.md`, `src/audionode.rs`, `src/audiounit.rs`):**
  - **Dual Static / Dynamic Component System:**
    - **`AudioNode`:** Static, stack-allocated, fully monomorphized/inlined graph nodes whose input/output channel arities are encoded at **compile time** via `typenum` (`U0`, `U1`, `U2`, ...). Composed inline with Rust operator overloading: `>>` (pipe/series), `+` (sum), `-` (difference), `*` (product), `|` (stack/parallel), `&` (bus/mix), `^` (branch). Example FM synth: `sine_hz(f) * f * m + f >> sine()`. Channel mismatches fail at compile time!
    - **`AudioUnit`:** Object-safe dynamically dispatched trait (`Box<dyn AudioUnit>`) for runtime-mutable graphs (`Net`, `Sequencer`). Bidirectional bridges (`An<T>` converts static→dynamic; `unit::<U0, U1>(box)` converts dynamic→static).
  - **Hybrid Sample + Fixed-64-Sample SIMD Processing:** Every node supports both single-sample `tick(&Frame<f32, Inputs>)` and block `process(size, &BufferRef, &mut BufferMut)`, where buffers are fixed-max 64 samples (`MAX_BUFFER_SIZE = 64`) packed in non-interleaved **`wide::f32x8`** SIMD lanes.
  - **Explicit Pre-Allocation Hook:** `allocate()` preallocates any internal buffers before sending the graph to an audio thread.
  - **Analytic Frequency Response:** Linear networks expose `response(channel, freq) -> Option<Complex64>`, enabling exact filter plotting and automated unit-test verification without running impulses!
- **Strengths vs. Limitations:**
  - *Strengths:* Remarkably expressive inline graph syntax without an external DSL; zero-overhead static inlining + seamless dynamic `Net` escape hatch; explicit `wide::f32x8` SIMD; `no_std` portability; analytic `response()` inspection.
  - *Limitations:* Type-level `typenum` signatures produce notoriously unreadable compiler error messages and slow Rust compile times on deep graphs; `f32`-only audio paths; fixed 64-sample buffer chunks require adapter loops when hosts pass arbitrary/sample-accurate sub-blocks; stateful interactive parameter routing (automation, voice stealing, host modulation) is more awkward in combinator trees than in explicit imperative DSP structs.

---

### 3.8 Cross-Library DSP API Pattern Synthesis

Synthesizing across all 7 libraries/DSLs reveals clear industry consensus on what works in production audio engines:

| Pattern Area | Best-in-Class Reference(s) | Consensus & Key Takeaways for Blood DSP |
|---|---|---|
| **Block vs. Sample Processing** | FunDSP (`tick` + `process`), NIH-plug (`iter_samples` + `iter_blocks`), DaisySP (`Process` + `ProcessBlock`), CPLUG (`endFrame` slicing) | **Support both without forcing either.** Non-recursive ops (gains, waveshapers, FIR, FFT) want block slices for auto-vectorization; tight feedback loops (FM, filter FM, per-sample mod) want `#[inline]` per-sample `tick()`. Slice host blocks at sample-accurate event boundaries (CPLUG/CLAP style), optionally chunking to fixed max sub-blocks (e.g., 32/64 samples like SST/FunDSP) for stack-allocated scratch buffers. |
| **Compile-Time Graphs vs. Imperative Structs** | Imperative structs (Signalsmith, SST, ChowDSP, DaisySP) vs. Static graphs (FunDSP, FAUST) vs. Hybrid (Cmajor `processor` + `graph`) | **Lead with clean imperative stateful structs** (far easier to debug, modulate, voice-manage, and read compiler errors), plus optional lightweight combinator/chain helpers (`Chain<A, B>`, `Parallel<A, B>`) and Cmajor-inspired `stream`/`value`/`event` distinctions. Avoid `typenum`-heavy giant nested generic types. |
| **SIMD Abstractions** | ChowDSP (`xsimd`), SST (`SIMD_M128` + `simde` + ARM64EC), FunDSP (`wide::f32x8`) | Provide a portable fixed-width vector type (`f32x4` / `f32x8` mapping to SSE/AVX/NEON/WASM128) with **both vertical (4 voices / 4 channels in parallel, SST `QuadFilterUnit` style) and horizontal (block-of-samples) ergonomics**, plus fast SIMD `tan`/`tanh`/`exp`/`sin`/`cos` approximations (`sst-basic-blocks/FastMath.h`). |
| **Oversampling** | Signalsmith (`Oversampler2xFIR` Kaiser sinc), SST (`HalfRateFilter` polyphase IIR), JUCE (`Oversampling` FIR/IIR), NIH-plug (`OversamplingAware` smoother), Cmajor (node `* 4`) | Offer **both** Minimum-Phase Polyphase Half-Band IIR (ultra-low CPU/latency for nonlinear filters/synths) and Linear-Phase Kaiser-Sinc FIR (zero phase distortion for mastering/EQ/dynamics), reporting exact latency in samples and notifying oversampling-aware parameter smoothers! |
| **Parameter Smoothing** | NIH-plug (`SmoothingStyle`: Linear, Log, Exp, `OversamplingAware`), SST (`SmoothingStrategies`: `Lag`, `BlockInterp`/`lipol`, `NoSmoothing`), ChowDSP (`SmoothedBufferValue`, `SIMDSmoothedValue`) | Decouple smoothing policy from DSP algorithms (SST strategy pattern) and support both per-sample `next()` and block `fill_block(&mut [f32])` + `skip(n)`. Handle zero-crossing safely (exponential/linear) vs. frequency/gain (logarithmic/multiplicative), plus instant snap on `reset()` / preset load. |
| **Anti-Aliased Oscillators** | DaisySP (`PolyBLEP`), SST (`DPWSawPulseOscillator` + Signalsmith `EllipticBlepOscillators`), ChowDSP (`chowdsp_sources`) | Ship a tiered oscillator toolkit: **PolyBLEP** (cheapest, clean for standard VA), **Elliptic BLEP** (minimum-phase IIR BLEP, handles hard-sync & arbitrary discontinuities cleanly), **DPW** (cheap cubic saw/pulse), and **mipmapped band-limited wavetables** (for arbitrary harmonic spectra + FM/PM). |
| **ZDF / TPT Filters** | SST (`CytomicSVF` MIT), ChowDSP (`StateVariableFilter`, `WernerFilter`, `chowdsp_wdf`), Signalsmith (`BiquadStatic::vicanek`), DaisySP (`LadderFilter` Huovilainen) | Make **Cytomic Trapezoidal/TPT SVF** (audio-rate modulation stable, multi-mode LP/HP/BP/Notch/Bell/Shelf/Allpass, 4-lane SIMD capable) the flagship filter; add **Vicanek matched biquads** for surgical EQ without oversampling, a **nonlinear ZDF/Huovilainen 4-pole ladder** for analog character, and **Linkwitz-Riley** crossovers. |
| **Modulation Matrices** | SST (`ModMatrix`: `source * via * depth`, lag, curves, self-mod, distinct unmodulated base) + CLAP poly/mono mod | Design parameters with **separate base value + monophonic offset + per-voice polyphonic offset** (matching CLAP & NIH-plug/SST), and build an allocation-free fixed-capacity routing table supporting `source * via * depth`, additive/multiplicative modes, per-source smoothing lag, and curve shaping. |
| **Voice Allocators** | SST (`sst-voicemanager`, MIT), iPlug2 (`VoiceAllocator`) | Steal `sst-voicemanager`'s exact architecture: trait/callback-based `VoiceManager` decoupled from synth DSP, supporting **Poly, Mono, Legato, Auto-Legato, Unison/Polyphony Groups, Repeated-Key Modes (Piano/Multi/Mono-per-key), Configurable Stealing, MPE, and CLAP Voice IDs + `VoiceTerminated` reporting**. |
| **RT-Safety & Bounded Buffers** | Cmajor (`wrap<N>`/`clamp<N>`), SST (`[[clang::nonblocking]]` RTSan), NIH-plug (`assert_no_alloc`), Signalsmith (`StopDenormals`) | Combine **Blood's compile-time typed effects** (disallowing `Alloc`/`IO`/`Block` effects in `process()`) with Cmajor-inspired **bounded/power-of-two ring indices** (zero-branch, panic-free delay lines), automatic **RAII FTZ/DAZ denormal guards**, and wait-free state swap primitives (`RealtimeLatestObject` / SPSC command queues). |

---

## 4. Side-by-Side Comparison Matrices

### 4.1 Plugin Frameworks Comparison Matrix

| Framework | Target Formats | Language | ABI / Format Strategy | Parameter Model | GUI Model | License | Key Strengths | Key Weaknesses |
|---|---|---|---|---|---|---|---|---|
| **JUCE 9** (`juce-framework/JUCE`) | VST3, AUv2, AUv3, LV2, AAX, VST2, Unity, Standalone *(CLAP via unofficial ext)* | C++17 | Direct per-format C++ wrappers in `juce_audio_plugin_client` + CMake shared-code lib | `AudioProcessorParameter` + `APVTS` (`ValueTree` XML/binary) | Retained `Component` tree (D2D/CG/Metal/GL) + `WebBrowserComponent` | Dual: **AGPLv3** or Paid Commercial ($800–$3,500+) | Gold-standard DAW quirk handling; AUv3 & LV2 built-in; huge ecosystem | Heavy bloat & slow compiles; APVTS threading traps; no native CLAP; AGPLv3/paid licensing |
| **iPlug2** (`iPlug2/iPlug2`) | CLAP, VST3, AUv2, AUv3, AAX, VST2, WAM v1, Standalone, Reaper | C++17 | Direct C++ API subclasses (`IPlugAPIBase` + `IPlugProcessor`) | Imperative `IParam` array + shapes + distributed delegate queues | Optional `IGraphics` (NanoVG / Skia) OR WebView / SwiftUI | **zlib-like** (+ MIT WebView) | Permissive license; CLAP + AUv3 + iOS + WAM; pluggable WebView/SwiftUI | No LV2; macro-heavy config; legacy WDL idioms; weaker CMake ergonomics |
| **DPF** (`DISTRHO/DPF`) | LV2, CLAP, VST3, AUv2, VST2, DSSI, LADSPA, JACK/Standalone | C++11/17 | Direct C++ wrappers; **clean-room ISC VST3 (`travesty`)** & BSD VST2; dummy-inst `.ttl` gen | Float params + key-value string `State` pairs | `DGL` (OpenGL, NanoVG, Cairo, Vulkan) or custom widget | **ISC** (format headers ISC/MIT/BSD; LADSPA/DSSI LGPL) | Best-in-class LV2 `.ttl` auto-gen; pristine permissive licensing; tiny & fast | Macro config limits multi-plugin; AUv2 incomplete; no sample-accurate automation or poly-mod |
| **CPLUG** (`Tremus/CPLUG`) | CLAP, VST3, AUv2, Standalone (macOS/Win) | **C99** | Ultra-thin C99 single-file format adapters (~900–2700 LOC each) | Pull/push callbacks + unified sample-accurate `CplugEvent` slice queue | Completely BYO (`setParent` + optional `window.h`); AUv2 leaks `NSView*` | **Public Domain / MIT** *(VST3 migrating to MIT)* | Tiny, readable C-ABI blueprint; sample-accurate by default; hot-reload standalone | No LV2/Linux/AUv3; global symbols/macros (until v2.0 vtable); minimal AUv2 multi-bus |
| **`clap-wrapper`** (`free-audio/clap-wrapper`) | Projects CLAP → VST3, AUv2, AUv3 (macOS/iOS), AAX, Standalone, WCLAP | C++20 (wraps C99 CLAP) | Embeds a CLAP host inside foreign format wrappers (thin or thick/clap-first) | Translates native CLAP params + `clapwrapper/{vst3,auv2}.h` extensions | Proxies `clap_plugin_gui` (Cocoa/Win32/X11/UIKit) | **MIT** (+ MIT VST3 SDK 3.8, Apache-2.0 AU SDK) | Write 1 CLAP plugin → ship VST3/AUv2/AUv3/Standalone; `auval` & VST3 validator in CI | **No LV2**; pre-1.0 (`0.14.0`); AUv2 offline render gap; requires C++20/CMake build step |
| **`clap-juce-extensions`** (`free-audio`) | Adds CLAP to existing JUCE plugins | C++17 | Forkless out-of-tree CMake adapter using `clap-helpers` | Bridges JUCE params + optional CLAP mixin subclasses | Wraps `AudioProcessorEditor` | **MIT** *(still subject to JUCE license)* | Drops CLAP into existing JUCE codebases without forking JUCE | Leaky abstraction (`wrapperType_Undefined`, discrete param quirks, unofficial) |
| **NIH-plug** (`robbert-vdh/nih-plug`) | CLAP, VST3, Standalone *(AUv2 via `clap-wrapper-rs`)* | Rust | Direct Rust traits + `nih_export_*!` macros + `xtask` symbol-inspecting bundler | Declarative `#[derive(Params)]`, `#[nested]`, `#[persist]` JSON/Zstd, built-in `Smoother` | Decoupled `Editor` trait (`raw_window_handle`) + `baseview` (`egui`/`VIZIA`/`iced`) | **ISC** *(upstream VST3 bindings GPLv3!)* | Best declarative param UX in industry; `AsyncExecutor`; `assert_process_allocs`; poly-mod | Upstream in maintenance mode; no native AUv2/LV2; `baseview` quirks; GPLv3 `vst3-sys` trap |
| **Clack** (`prokopyl/clack`) | CLAP (both **plugin** and **host**) | Rust | Low-level zero-cost safe Rust wrapper over `clap-sys` | Direct safe CLAP extension traits | Direct safe CLAP GUI extension | **Apache-2.0 / MIT** | Brilliant 3-way thread-split type system (`Shared` / `MainThread` / `AudioProcessor`); safe `ChannelPair` | CLAP-only (needs `clap-wrapper-rs` for VST3/AUv2); low-level boilerplate |
| **Coupler / `vst3-rs`** (`coupler-rs`) | VST3, CLAP *(AUv2/AAX planned)* | Rust | `com-scrape` generated safe COM (`ComPtr`/`ComRef`/`ComWrapper`) + `clap-sys` | Serde-like `#[derive(Params)]` | `portlight` windowing + `flicker` SIMD software vector renderer | **Apache-2.0 / MIT** | Cleanest safe COM ABI in Rust; MIT VST3 SDK; software vector GUI avoids GL crashes | Early stage, not yet production-ready |
| **`rust-lv2`** (`RustAudio/rust-lv2`) | LV2 only | Rust | `#[derive(PortCollection)]` + `InitFeatures`/`AudioFeatures` thread classes | LV2 Control Ports + Atom/Patch | **Not implemented** | **Apache-2.0 / MIT** | Clean LV2 threading-class encoding; zero-cost `#[repr(C)]` handle layout | Stalled (2024); manual `.ttl` drift; no UI or presets; weak macOS/ARM bindings |

---

### 4.2 DSP Libraries & DSLs Comparison Matrix

| Library / DSL | Paradigm | Language | Granularity | SIMD Strategy | RT / Allocation Model | Signature Algorithms | License | Strengths / Weaknesses |
|---|---|---|---|---|---|---|---|---|
| **Signalsmith DSP** | Imperative header-only classes | C++11 | Sample & block | Auto-vec helpers (`perf::mul`) | Manual pre-alloc (`resize` in init); `StopDenormals` RAII | Vicanek matched biquads, Kaiser-sinc 2x FIR oversampler, `EllipticBlep`, FFT, delays | **MIT** | Ultra-clean, minimal, audio-measured tests / No synth voices, mod matrix, or SIMD types |
| **ChowDSP** (`chowdsp_utils`, `chowdsp_wdf`) | Modular C++17 DSP + plugin utils | C++17 | Block & sample (`BufferView`) | **`xsimd`** (`chowdsp_simd`) | Arena/pool allocators, `RealtimeLatestObject`, `StaticBuffer` | **ADAA** waveshapers, **WDF** circuit modeling, Werner/ARP/TPT filters, COLA STFT | **Mixed BSD-3 & GPLv3** | Cutting-edge analog modeling & RT data structures / Copyleft GPLv3 on core DSP modules |
| **SST Suite** (`sst-*`) | Policy-based C++20 concept templates | C++20 | Fixed power-of-2 blocks (4+) + 4-lane SIMD | **`SIMD_M128` + `SIMDe`** (ARM64EC-safe) | Memory pool checkout (`VoiceEffectCore`) + **Clang RTSan** (`[[clang::nonblocking]]`) | `CytomicSVF` (MIT), `QuadFilterUnit`, `VoiceManager` (MIT), `ModMatrix`, `EllipticBlep`, DPW | **GPLv3** *(VoiceManager & CytomicSVF MIT)* | Production synth battle-tested (Surge/Shortcircuit); best voice manager & mod matrix / Heavy C++20 template ergonomics; mostly GPLv3 |
| **DaisySP** | Embedded imperative structs | C++14 | Per-sample `Process()` (+ `ProcessBlock`) | Scalar `f32` | Strict zero-heap static/stack allocation | PolyBLEP `Oscillator`, 4x Huovilainen `LadderFilter`, SVF, analog drums, physical modeling | **MIT** | Simple, readable, embedded-safe / No SIMD, no smoothing, per-call coeff overhead |
| **FAUST** | Pure functional block-diagram algebra | FAUST DSL → C/C++/Rust/WASM/LLVM | Sample-level compiled into vectorized blocks | Compiler `-vec` / `-sch` auto-vectorization | Structurally zero-heap / RT-safe in generated `compute()` | Huge `faustlibraries` (filters, physical models, effects, spatialization) | Compiler **LGPLv2.1+**; generated code **user-owned** | Mathematical clarity, diagram gen, multi-target / Poor fit for dynamic voice stealing, mod matrices, custom UIs |
| **Cmajor** | Hybrid imperative `processor` + declarative `graph` | Cmajor DSL → LLVM JIT / C++ / WASM | Sample-accurate `advance()` + graph scheduling | Native `float<4>`, `complex64<4>` vectors | Structurally RT-safe (no heap/locks/pointers); `wrap<N>`/`clamp<N>` | Built-in node oversampling, `stream`/`value`/`event` endpoints, stdlib DSP | Dual **GPLv3 / Commercial** | Best DSP language ergonomics (`wrap<N>`, oversampled graphs) / Dual license; needs external host shell & WebView GUI |
| **FunDSP** | Inline static/dynamic typed audio graph | Rust (`no_std` + `alloc`) | Sample `tick()` + fixed 64-sample SIMD blocks | **`wide::f32x8`** | Pre-allocated via `allocate()`; stack `AudioNode` / heap `AudioUnit` | Inline operators (`>>`, `|`, `&`, `^`), analytic linear `response()`, filters, synths, reverbs | **Apache-2.0 / MIT** | Zero-cost graph composition + dynamic `Net` escape hatch / Brutal `typenum` type errors; 64-sample coupling |

---

## 5. Concrete Synthesis: What Blood DSP Should Steal vs. Avoid

### What to STEAL (Core Architectural Pillars for Blood DSP)

1. **Clack's 3-Way Type-System Thread Split + Blood's 4-Layer RT-Safety Contract (The Killer Differentiator):**
   - Split every Blood plugin into three explicit state domains:
     - **`Shared`** (immutable/atomic parameters, lock-free telemetry/command queues — safe everywhere),
     - **`MainThread`** (non-RT setup, state serialization, GUI handles, host queries — allowed `Fs` / `Clock` / `Stdio` / FFI effects),
     - **`AudioProcessor`** (exclusive mutable DSP state created on `activate()` and dropped on `deactivate()` — **`process()` declared with empty `needs {}` and `fails {}`!**).
   - **Empirical Blood `0.0.25` / `0.0.26` Reality Check (see [./02-blood-language-capabilities.md](./02-blood-language-capabilities.md) §4.2 & [./05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md) §2.2):** Blood's empty `needs {}` **statically rejects** all I/O (`Fs`, `Net`, `Stdio`), `Clock`, `Tasks`, `Mem.Arena`, `Unsafe`, and `extern service` at compile time, **but does NOT statically reject heap allocation (`Vec`/`Box`) or `std.sync.Mutex`**. Blood DSP therefore fuses Clack's zero-mutex ownership with a **4-layer RT-safety contract**: (1) compile-time `needs {}` + `fails {}`, (2) compile-time `linear` (`?Discard`) zero-drop reclamation forbidding audio-thread deallocation of hot-swapped assets, (3) Blood `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` + `blood profile --alloc --compare` regression gates, and (4) static call-graph lint banning `std.sync.Mutex` in DSP + binary-level LLVM `RTSan` (`-fsanitize=realtime`) in CI.

2. **CLAP-First Internal Model + `clap-wrapper` for VST3/AUv2/AUv3/Standalone + Direct LV2 Adapter:**
   - **Never design the core plugin abstraction around lowest-common-denominator VST2/AUv2/JUCE semantics** (which forced `clap-juce-extensions` into leaky mixins). Model Blood DSP's core directly on CLAP's superset (sample-accurate events, non-destructive mono + polyphonic parameter modulation, voice IDs, explicit thread contracts, stream state I/O, optional extensions).
   - **Pragmatic Format Adapter Strategy (Phased):**
     - **Export a native C99 CLAP ABI (`clap_entry`) directly from Blood**, plus `clapwrapper/vst3.h` and `clapwrapper/auv2.h` C extensions (so VST3 CIDs, compatibility IDs, AUv2 FourCCs, legacy AU identities, and Logic parameter ordering are first-class declarative metadata in Blood!).
     - **Leverage `free-audio/clap-wrapper` (MIT) + MIT VST3 SDK `3.8.1+` (re-licensed MIT in `3.8.0`, pinned `3.8.1+` for `IMidiMapping2` ABI fix) + Apache-2.0 AudioUnitSDK** for immediate, `auval`-passing, VST3-validator-passing **VST3, AUv2, AUv3 (macOS/iOS), and Standalone** targets — inheriting years of DAW quirk fixes (Studio One `kMain` busses, Logic param ordering, AUv2 autorelease-pool lifetime, HiDPI scaling) with **100% permissive licensing**!
     - **Write ONE direct, clean-room LV2 adapter + DPF-style `.ttl` metadata generator** (since neither `clap-wrapper` nor `nih-plug` supports LV2). Follow DPF's exact pattern: instantiate plugin metadata in a build/bundle tool to auto-generate `manifest.ttl` and `<plugin>.ttl` so Turtle files can *never* drift from Blood parameter definitions (avoiding `rust-lv2`'s fatal flaw).
     - *Optional Future Track (CPLUG-style):* If Blood later wants zero-C++-toolchain pure-Blood/C99 builds, CPLUG proves direct CLAP (~900 LOC), AUv2 (~1,700 LOC), and clean-room VST3 (~2,700 LOC) adapters are totally tractable behind a single vtable ABI (CPLUG 2.0's design) — keep Blood's internal descriptor clean enough that swapping `clap-wrapper` for direct adapters later requires zero plugin-author code changes!

3. **CPLUG's Unified Sample-Accurate Event-Sliced Processing Loop + NIH-plug's Buffer Ergonomics:**
   - Adopt CPLUG's `PROCESS_AUDIO { end_frame }` interleaved event stream (or NIH-plug's `SAMPLE_ACCURATE_AUTOMATION` automatic sub-block splitting) so sample-accurate parameter automation, MIDI, MPE, and CLAP polyphonic note expressions work identically across formats.
   - Adopt Clack's aliasing-safe buffer representation (explicitly distinguishing in-place vs. separate input/output slices, or guaranteeing copied-to-output in-place buffers like NIH-plug) and NIH-plug's dual per-sample / fixed-block iterators.
   - Automatically wrap every `process()` call in a Signalsmith-style **RAII FTZ/DAZ denormal guard** (`MXCSR` / `FPCR`).

4. **NIH-plug's Declarative Parameter, State Migration, and Background Task Ergonomics:**
   - Steal declarative parameter structs with stable string IDs, composable nested groups/arrays (for multi-oscillator / multi-band plugins), strongly typed `Float`/`Int`/`Bool`/`Enum` params, non-parameter persistent state with `filter_state` version migrations, and `OversamplingAware` smoothers — **fixing NIH-plug's atomic-smoother compromise** by keeping parameter *targets* in `Shared` (atomics) while storing smoother *state* inside `AudioProcessor` (plain uncontended floats!).
   - Steal NIH-plug's **typed `BackgroundTask` enum + `AsyncExecutor`** for lock-free audio→worker offloading (sample loading, IR partitioning, preset disk I/O), and **`xtask`-style single-command bundler** (`blood-dsp bundle` inspecting plugin metadata to emit `.clap`, `.vst3`, `.component`, `.lv2` + `.ttl`, and macOS universal binaries).

5. **Decoupled, Pluggable GUI Boundary (iPlug2 + NIH-plug + Coupler Lessons):**
   - Keep DSP 100% headless and independent of GUI (like JUCE 9's new `juce_audio_processors_headless`, iPlug2's `NO_IGRAPHICS`, CPLUG, and NIH-plug's `Editor` trait).
   - Never leak AUv2's `NSView*`-return quirk into plugin UIs (hide it in the AUv2 adapter's wrapper view, unlike CPLUG).
   - Follow `clap-wrapper-rs`'s hard-won macOS lesson: **dynamically unique-prefix any registered Objective-C runtime class names per plugin/version** to prevent silent Objective-C class collisions when two Blood DSP plugins load in the same DAW process!
   - Prefer **software/SIMD 2D vector rendering** (like Coupler's `flicker` blitted to native surfaces) or native Metal/Direct2D/WebView over OpenGL (which causes notorious multi-instance context-switching crashes inside DAWs, as seen in `nih_plug_egui` / `baseview`).

6. **Best-of-Breed Standard DSP Library (Signalsmith + SST + ChowDSP + Cmajor):**
   - **Core Math & Types:** Cmajor-inspired **`WrapIndex<N>` / `ClampIndex<N>`** (power-of-two bitmask circular buffers with zero bounds-check panics), portable **`f32x4`/`f32x8` SIMD** + fast approximations (`fast_tan`, `fast_tanh`, `fast_exp`), and explicit **`Latency` reporting** on every latency-inducing module.
   - **Primitives (Imperative Structs First, Optional Thin Chains):**
     - *Filters:* Cytomic TPT SVF (mono/stereo/4-lane SIMD, audio-rate mod stable), Vicanek matched biquads (EQ), nonlinear 4-pole ZDF/Huovilainen ladder, Linkwitz-Riley crossovers.
     - *Oscillators:* PolyBLEP, Elliptic BLEP, DPW, mipmapped wavetable.
     - *Nonlinear & Rates:* 1st/2nd-order ADAA waveshapers (ChowDSP), 2x/4x/8x Polyphase Half-Band IIR + Kaiser-Sinc FIR oversamplers (SST/Signalsmith), `COLAProcessor` STFT overlap-add.
     - *Control & Polyphony:* Policy-based `SmoothingStrategy` (`Linear`, `Exp`, `Log`, `BlockInterp`, `OversamplingAware`), fixed-capacity `ModMatrix` (`source * via * depth`, lag, curves, mono+poly offsets), and an MIT-clean **`VoiceManager`** modeled directly on `sst-voicemanager` (poly/mono/legato/auto-legato/unison/repeated-key/MPE/CLAP voice IDs) with pre-reserved voice memory pools (`VoiceEffectCore`).
   - **Verification Culture:** Follow Signalsmith DSP & SST — ship built-in **audio-measurement test utilities** (impulse-response FFT verification, THD/aliasing sweeps, null tests) + CI `clap-validator`, VST3 `validator`, `auval`, and `lv2lint` gates.

---

### What to AVOID (Proven Failure Modes Across Existing Frameworks)

| Anti-Pattern | Where It Hurts | How Blood DSP Avoids It |
|---|---|---|
| **Single-object shared state & ambiguous listener threads** | JUCE APVTS (`parameterChanged` firing on UI/audio/host threads; non-RT `ValueTree`) | Clack-style `Shared` / `MainThread` / `AudioProcessor` split + 4-layer RT contract (`needs {}` compile-time I/O & FFI exclusion + `linear` zero-drop + `@budget(max_heap_allocs: 0)` + `Mutex` lint / `RTSan`). |
| **Copyleft license contamination in core or bindings** | JUCE (AGPLv3), Cmajor (GPLv3), upstream NIH-plug (`vst3-sys` GPLv3), ChowDSP/SST core DSP (GPLv3) | Permissive **MIT / Apache-2.0 / ISC** from top to bottom; use MIT CLAP, MIT VST3 SDK `3.8.1+` (MIT since `3.8.0`; or clean-room C ABI), Apache-2.0 AudioUnitSDK, ISC LV2 headers, and original/MIT DSP algorithms only. |
| **Manual LV2 `.ttl` files** | `rust-lv2` (drift-prone, crashes hosts on port mismatch) | Auto-generate `manifest.ttl` & `<plugin>.ttl` from the plugin's declarative Blood descriptor (DPF's proven approach). |
| **Global symbols & preprocessor macro configuration** | CPLUG 1.x, DPF (`DISTRHO_PLUGIN_WANT_*`), iPlug2 (`config.h`) | Single descriptor/vtable struct per plugin enabling clean multi-plugin bundles and zero build-script macro soup (CPLUG 2.0's own lesson). |
| **Block-only parameter automation & bolted-on CLAP** | JUCE `AudioProcessor` + `clap-juce-extensions` | CLAP-native sample-accurate event model & polyphonic modulation at the core, projecting downward to VST3/AUv2/LV2. |
| **Mandatory heavy/OpenGL GUI coupling** | JUCE monolithic GUI linkage, `nih_plug_egui` OpenGL requirement, `baseview` Linux/macOS fragility | Headless-first DSP core; pluggable `Editor` trait; avoid OpenGL in DAWs; unique-prefix Obj-C classes per plugin. |
| **Heavy type-level graph gymnastics as the only DSP API** | FunDSP (`typenum` arity errors, 64-sample coupling), FAUST (awkward voice/state logic) | Lead with readable, zero-heap imperative DSP structs with explicit `prepare`/`reset`/`tick`/`process_block`; keep graph combinators optional and shallow. |
| **Ignoring real-world DAW quirks** | Raw toy wrappers failing in Logic/Studio One/Cubase/Ardour | Leverage `clap-wrapper` (with CI `auval` + VST3 `validator`) and explicitly support Logic AUv2 param ordering, Studio One `kMain` multi-out busses, consistent VST3 CID endianness, and `lv2lint`. |

---

## Primary Sources Cited

- **JUCE:** `github.com/juce-framework/JUCE` — `LICENSE.md`, `docs/CMake API.md`, `modules/juce_audio_processors_headless/processors/juce_AudioProcessor.h`, `modules/juce_audio_processors/utilities/juce_AudioProcessorValueTreeState.h`, `modules/juce_dsp/juce_dsp.h`, `https://juce.com/legal/juce-9-licence/`.
- **iPlug2:** `github.com/iPlug2/iPlug2` — `README.md`, `LICENSE.txt`, `IPlug/IPlugProcessor.h`, `IPlug/IPlugAPIBase.h`, `IPlug/IPlugParameter.h`, `IPlug/CLAP/IPlugCLAP.h`, `IPlug/Extras/Synth/VoiceAllocator.h`, `IGraphics/IGraphics.h`.
- **DPF:** `github.com/DISTRHO/DPF` — `README.md`, `LICENSE`, `LICENSING.md`, `FEATURES.md`, `distrho/DistrhoPlugin.hpp`, `distrho/DistrhoUI.hpp`, `dgl/NanoVG.hpp`.
- **CPLUG:** `github.com/Tremus/CPLUG` — `README.md`, `LICENSE`, `src/cplug.h`, `src/cplug_clap.c`, `src/cplug_auv2.c`, `src/cplug_vst3.c`, `src/cplug_extensions/window.h`.
- **CLAP Wrapper Ecosystem:**
  - `github.com/free-audio/clap-wrapper` — `README.md`, `LICENSE`, `include/clapwrapper/vst3.h`, `include/clapwrapper/auv2.h`, `src/detail/{vst3,auv2,auv3,standalone}/*`, Wiki (`Home`, `Wrapping-your-CLAP`, `ChangeLog` through `0.14.0`, `DAW-Compatibilty-Matrix`, `Wrapper-Missing-Features`, `The-Clap-Wrapper-Project-Roadmap`).
  - `github.com/free-audio/clap-helpers` — `LICENSE`, `include/clap/helpers/plugin.hh`.
  - `github.com/free-audio/clap-juce-extensions` — `README.md`, `CMakeLists.txt`.
- **Rust Ecosystem:**
  - `github.com/robbert-vdh/nih-plug` — `README.md`, `LICENSE`, `Cargo.toml`, `src/lib.rs`, `src/plugin.rs`, `src/plugin/{vst3,clap}.rs`, `src/params.rs`, `src/params/smoothing.rs`, `src/buffer.rs`, `src/context/process.rs`, `src/editor.rs`, `nih_plug_egui/src/lib.rs`, `nih_plug_xtask/src/lib.rs`.
  - `github.com/CrushedPixel/clap-wrapper-rs` — `README.md`, `Cargo.toml`.
  - `github.com/prokopyl/clack` — `README.md`, `LICENSE-MIT`, `plugin/src/plugin.rs`.
  - `github.com/coupler-rs/vst3-rs` & `github.com/coupler-rs/coupler` — `README.md`, `com-scrape-types/src/lib.rs`; `github.com/RustAudio/vst3-sys`.
  - `github.com/RustAudio/rust-lv2` — `README.md`, `LICENSE-MIT`, `core/src/plugin/mod.rs`.
- **DSP Libraries & Audio DSLs:**
  - `github.com/Signalsmith-Audio/dsp` — `README.md`, `LICENSE.txt`, `filters.h`, `rates.h`, `delay.h`, `perf.h`.
  - `github.com/Chowdhury-DSP/chowdsp_utils` & `chowdsp_wdf` — `README.md`, `LICENSE`, `modules/dsp/chowdsp_simd/chowdsp_simd.h`, `modules/plugin/chowdsp_parameters/chowdsp_parameters.h`.
  - `github.com/surge-synthesizer/sst-{filters,waveshapers,basic-blocks,effects,voicemanager}` — `CytomicSVF.h`, `QuadFilterUnit.h`, `QuadWaveshaper.h`, `simd/setup.h`, `mod-matrix/ModMatrix.h`, `dsp/SmoothingStrategies.h`, `dsp/DPWSawPulseOscillator.h`, `dsp/EllipticBlepOscillators.h`, `effects/EffectCore.h`, `voice-effects/VoiceEffectCore.h`, `voicemanager/voicemanager.h`.
  - `github.com/electro-smith/DaisySP` — `README.md`, `LICENSE`, `Source/Synthesis/oscillator.h`, `Source/Filters/svf.h`, `Source/Filters/ladder.h`.
  - `github.com/grame-cncm/faust` — `README.md`, `COPYING.txt`.
  - `github.com/cmajor-lang/cmajor` — `README.md`, `docs/Cmaj Licensing.md`, `docs/Cmaj Language Guide.md`, `docs/Cmaj Patch Format.md`.
  - `github.com/SamiPerttu/fundsp` — `README.md`, `LICENSE-MIT`, `src/audionode.rs`, `src/audiounit.rs`.
- **Sibling Research Cross-References:** [01-local-plugins-audit.md](./01-local-plugins-audit.md), [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), [06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md) (Web Audio / `AudioWorklet`, WAM 2.0, WCLAP32), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md) (MIDI 1.0 / MPE / MIDI 2.0 UMP & VST3 `3.8.1+` `IMidiMapping2` ABI fix), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md) (SysEx & hardware synth editors).
