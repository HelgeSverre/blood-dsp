# Local Audio Plugin Portfolio Audit

> **Scope:** Primary-source technical audit of Helge Sverre's ten sibling audio repositories in `/Users/helge/code/` to establish what is currently built, which frameworks and toolchains are relied on, what works well, what hurts, and what concrete requirements **Blood DSP** must solve to unify or replace this stack.
>
> **Audit date:** 2026-12-29  
> **Repositories surveyed:**
> - **Primary focus (6 plugin projects, 7 shipping plugins):** `awakth`, `nineohnine`, `pathogen-fx` (`PathogenFx` + `PathogenArp`), `threeohthree`, `reverberb`, `spectral-afterimage`
> - **Supporting hosts, references & standalone audio (4 repos):** `vst-host`, `vst3-plugin-lib`, `vst3-rs`, `devrand-audio`

---

## Executive Summary

1. **Unanimous convergence on C++17 + DPF + NanoVG — including a deliberate migration away from Rust/NIH-plug.**  
   All six active plugin repositories (`awakth`, `nineohnine`, `pathogen-fx`, `threeohthree`, `reverberb`, `spectral-afterimage`) use **C++17** and **DISTRHO Plugin Framework (DPF)** pinned to the exact same git revision (`4238e1c7f0351bbe488d79f0899c540543ac7583`), fetched via CMake `FetchContent`, paired with custom immediate-mode **OpenGL + NanoVG** vector UIs and **zero WebViews**. Tellingly, `reverberb` originally shipped in **Rust with `nih-plug` + `vizia`** (`reverberb` git commits `4498f28`..`d5cbf7f`, July 2026) and was ported to **C++17 + DPF + NanoVG** in December 2026 (`e7356d7`) to unify with the rest of the portfolio (see also mentions of sibling DPF plugins `Monolizer`, `Ducker`, and `Bassliner` in `spectral-afterimage/README.md:190` and `reverberb/CMakeLists.txt:55`).

2. **A disciplined, high-craft architecture already exists — and is being copy-pasted six times.**  
   Across every plugin repo, Helge maintains clean separation between framework-free header-only DSP (`dsp/` or `src/`), pure-logic UI geometry/interaction models (`*UIModel.hpp`), thin plugin adapters (`plugin/`), headless DPF-free unit tests, deterministic framebuffer screenshot captures (`*Capture`), `justfile` workflows, and 3-OS GitHub Actions CI. However, because C++/DPF provides no shared crate/package layer for these conventions, **hundreds of lines of CMake, DPF patch scripts, parameter boilerplate, NanoVG widget helpers, install scripts, and CI YAML are duplicated in every repo**.

3. **DPF itself is the single largest source of friction — every repo carries mandatory patches against it.**  
   Not a single one of the six plugin repos builds cleanly against unpatched upstream DPF without losing host compliance or macOS usability. Across the portfolio, Helge maintains **15 distinct patches/workarounds** covering VST3 sample-accurate automation, custom parameter formatting/parsing, dynamic/infinite VST3 tail reporting, VST3 MIDI Program Change assertions, CLAP latency-callback thread violations, CLAP chunked/corrupt state loading, single-frame buffer assertions, AU asymmetric I/O (`kAudio_ParamError`), AU single-bus limits, AU plist `resourceUsage` stripping, macOS Pugl mixed-DPI / `acceptsFirstMouse:` bugs, macOS Objective-C class collisions across multiple DPF plugins in one host, macOS RtAudio shutdown deadlocks, DPF CMake generator-expression bugs, and Windows MSVC incompatibility (forcing MinGW-w64).

4. **Real-world host testing is unusually strong — and `vst-host` is a strategic asset.**  
   Helge maintains his own production-grade Rust VST3 host library (`vst-host`, v0.13.1, 87.5k LOC) with process isolation, `rtrb` lock-free audio runner, `DenormalGuard`, `GlobalAlloc` zero-alloc tests, and an instrumented pure-Rust `TestSynth` (`vst-host/test-plugin/src/lib.rs`). Combined with `awakth/tests/vst3_host.cpp`, `spectral-afterimage/tools/host_check.py` (Python `pedalboard`), `pluginval`, `clap-validator`, `lv2_validate`, and `auval`, Blood DSP inherits a battle-tested validation philosophy and existing host harness.

---

## 1. Repository Inventory & Cross-Repo Comparison Matrix

### 1.1 Plugin Portfolio Overview (6 Repos, 7 Plugins)

| Repo | Plugin(s) | Category | Formats Built | Audio I/O | MIDI | Params | State Keys | Factory Programs | Authored LOC (excl. builds/deps) | Test Binaries |
|---|---|---|---|---|---|---:|---:|---:|---:|---:|
| `awakth` | **Awakth** | Polyphonic dual-layer supersaw synth + arp + trance gate + 7-FX rack | VST3, Standalone (`jack`) | 0 in / 2 out | In (notes, CC, PB, AT, PolyAT, CC16–19 macros) | 189 | 0 (DPF params + `.awakth` disk presets) | 47 | 8,798 (31 files) | 2 (+ offline VST3 host) |
| `nineohnine` | **NineOhNine** | TR-909 drum machine (11 voices) + 48-pattern step sequencer + FX | VST3, CLAP, LV2, AUv2, Standalone | 0 in / 12 out (VST3/CLAP/LV2); **0 in / 2 out (AUv2)** | In (drum map + Ch16 pattern switch) + macOS `.mid` export/drag | 69 | 50 (`ui_scale`, `mutes`, `pattern_00`..`47`) | 6 kits | 22,275 (46 files; ~5.0k generated) | 15 |
| `pathogen-fx` | **PathogenFx** | Access Virus C 7-unit multi-FX (Chorus, Reverb, Delay, Phaser, Distortion, Ring Mod, EQ) | VST3, CLAP, LV2, AUv2, Standalone | **4 in (2 main + 2 sidechain) / 2 out** | None | 44 | 1 (`schema_version`) | 0 | 41,918 (58 files; ~29.2k generated tables) | 16 (shared across FX + ARP) |
| `pathogen-fx` | **PathogenArp** | Virus C MIDI arpeggiator (64 factory patterns) | VST3, CLAP, LV2, AUv2 (`aumi`), Standalone (`Preview` adds 2 out) | **0 in / 0 out** (Preview: 0 in / 2 out) | **In + Out** | 8 | 1 (`schema_version`) | 0 (64 patterns via param) | *(included in `pathogen-fx`)* | *(4 of 16)* |
| `threeohthree` | **ThreeOhThree** | TB-303 monophonic acid bass synth + 16-step sequencer | VST3, CLAP, LV2, AUv2, Standalone | 0 in / 2 out (mono duplicated) | In (notes, CC120/123) | 12 | 2 (`ui_scale`, `pattern`) | 4 | 4,929 (27 files) | 9 |
| `reverberb` | **Reverberb** | Morphing Dattorro figure-8 stereo plate reverb (2/3 snapshots) | VST3, CLAP, Standalone | 2 in / 2 out (Preview: 0 in / 2 out) | None | 36 | 1 (`snapshot-count`) | 0 | 1,794 (9 files) | 1 |
| `spectral-afterimage` | **Spectral Afterimage** | STFT spectral snapshot freeze/warp/envelope-morphing effect (4+4 voice slots) | VST3, CLAP, LV2, AUv2, Standalone | 2 in / 2 out (VST3/CLAP/LV2); **2/2 or 1/1 (AUv2)** | None | 15 | 2 (`ui_size`, `schema_version`) | 0 (8 UI-only presets) | 11,506 (45 files) | 12 (+ 15 JSON render fixtures) |

### 1.2 Supporting Host, Reference & Standalone Audio Repos (4 Repos)

| Repo | Role | Language & Key Crates/APIs | Authored LOC | Relationship to Helge's Plugin Stack |
|---|---|---|---:|---|
| `vst-host` | Production Rust VST3 host library (`vst3-host` v0.13.1), GUI inspector (`vst3-inspector`), and instrumented VST3 test plugin (`test-plugin`) | Rust 2021 (MSRV 1.85); `vst3 = "0.3.0"`, `rtrb`, `crossbeam-queue`, `cpal`, `egui`, `objc2`, `xcb`, `winapi`, `raw-window-handle` | 87,537 (78 files) | Actively used by `awakth/tools/host-test.sh` to drive and offline-render `Awakth.vst3` via `trance_timeline_demo`; provides real-world DAW-side VST3 lessons & compatibility data. |
| `vst3-plugin-lib` | Earlier macOS VST3 host prototype | Rust 2021; `vst3 = "0.1.2"`, `libloading`, `cocoa`, `objc`, `eframe` | 1,671 (3 files) | Superseded by `vst-host`; macOS-only inspection and `NSWindow`/`IPlugView` attachment prototype (`vst3-plugin-lib/src/lib.rs:236-306`). |
| `vst3-rs` | Cloned upstream reference (`jesnor/vst3-rs`, Feb 2022) | Rust 2021; `vst3-sys`, `vst3-com`, `widestring`, `once_cell` | 2,447 (15 files) | External reference showing trait-based safe Rust VST3 plugin wrapping (`vst3-rs/src/plugin.rs`, `examples/sine_synth.rs`); Windows-only, incomplete GUI. |
| `devrand-audio` | Standalone macOS generative ambient synth from `/dev/random` | Pure C17 + Apple `AudioToolbox` (`AudioQueue`) + ANSI truecolor TUI; zero third-party deps | 3,697 (18 files) | Demonstrates Helge's raw-C DSP style (lock-free SPSC rings, SVF, PolyBLEP, 2-op FM, Karplus-Strong, 8-line Hadamard FDN reverb, `denormals_off()`, `wavcheck` spectral verifier). |

---

## 2. Plugin Frameworks, Format Wrappers, Build Systems & CI

### 2.1 Framework Stack Across All Repos

Every active plugin repo uses **DISTRHO Plugin Framework (DPF)** (`https://github.com/DISTRHO/DPF.git`) pinned to commit **`4238e1c7f0351bbe488d79f0899c540543ac7583`** with `UI_TYPE opengl`, `DISTRHO_UI_USE_NANOVG 1`, and `FORCE_NATIVE_AUDIO_FALLBACK`:

- `awakth/CMakeLists.txt:36-43`, `awakth/plugin/DistrhoPluginInfo.h:1-23`
- `nineohnine/CMakeLists.txt:31-37`, `nineohnine/plugin/DistrhoPluginInfo.h:1-43`
- `pathogen-fx/CMakeLists.txt:42-48`, `pathogen-fx/plugin/DistrhoPluginInfo.h:1-31`, `pathogen-fx/plugin/arpeggiator/DistrhoPluginInfo.h:1-32`
- `threeohthree/CMakeLists.txt:30-36`, `threeohthree/plugin/DistrhoPluginInfo.h:1-36`
- `reverberb/CMakeLists.txt:34-38`, `reverberb/plugin/DistrhoPluginInfo.h:1-28`
- `spectral-afterimage/CMakeLists.txt:30-36`, `spectral-afterimage/plugin/DistrhoPluginInfo.h:1-39`

**Why DPF was chosen over JUCE and NIH-plug (primary evidence):**
1. **Vs. JUCE:** In `spectral-afterimage/README.md:190`, the implementation spec originally called for JUCE 8 + C++20, but Helge chose DPF + C++17 to match his existing repos (`Monolizer`, `NineOhNine`, `Ducker`, `Bassliner`), keeping permissive licensing (DPF is ISC; Helge's plugins are MIT except `reverberb` GPL-3.0-or-later and `awakth` All rights reserved), fast builds, small self-contained binaries, and zero JUCE bloat.
2. **Vs. Rust + NIH-plug:** `reverberb` is a direct controlled experiment. On 2026-07-07 (`reverberb` commits `4498f28`..`d5cbf7f`), it was built with **NIH-plug** + **Vizia** + a separate **egui + cpal** standalone test host + `xtask` bundler. On 2026-12-18 (`e7356d7`), Helge ported it entirely to **C++17 + DPF + NanoVG** to get the custom animated Ka-Doom canvas editor, unified standalone preview (`ReverberbPreview-jack`), and uniform build/test tooling across his catalog. Notably, even in `reverberb`'s NIH-plug era, NIH-plug did not natively ship AUv2 or LV2, and Vizia required layout workarounds (`8867957 fix: explicit pixel sizing in editor layout to prevent vizia row collapse`).
3. **Why `awakth` only targets VST3 while others target VST3/CLAP/LV2/AUv2:** `awakth/docs/research/brief.md:3` scoped it as a VST3 instrument integrated with `vst-host` (`Trancewave`), and `awakth/tools/{automation.patch, tail.patch, vst3.patch}` invested heavily in patching DPF's VST3 wrapper (`DistrhoPluginVST3.cpp`) specifically for sample-accurate automation, unit formatting/parsing, and dynamic tail samples (`awakth/CMakeLists.txt:76`).

### 2.2 Build System, Toolchains & CI Packaging

All six plugin repos share an almost identical **CMake (3.15–3.20+) + Ninja + `justfile` + Python 3** build pipeline:

| Concern | Current Implementation | Primary Source Citations |
|---|---|---|
| Dependency fetching | `FetchContent` pulling pinned DPF commit (`FETCHCONTENT_UPDATES_DISCONNECTED ON`), with escape hatch `*_DPF_DIR` cache var for a local tree | `awakth/CMakeLists.txt:19,35-43`; `nineohnine/CMakeLists.txt:19,24-38`; `pathogen-fx/CMakeLists.txt:30,40-49` |
| Asset embedding | DPF's `utils/res2c.py` invoked via `add_custom_command` (Python 3 or `uv run` in `reverberb`) to embed `.ttf`/`.png` into C++ arrays; `spectral-afterimage` avoids Python via CMake `file(READ ... HEX)` + `file(GENERATE ...)` | `awakth/CMakeLists.txt:69-74`; `reverberb/CMakeLists.txt:61-71`; `spectral-afterimage/CMakeLists.txt:82-88` |
| Standalone & dev targets | Multiple DPF `jack` (`FORCE_NATIVE_AUDIO_FALLBACK`) targets per repo: `*Standalone` (live input), `*Preview` (built-in test signal generator, `#ifdef *_PREVIEW`), `*Capture` (silent framebuffer screenshot runner, `#ifdef *_UI_CAPTURE`) | `nineohnine/CMakeLists.txt:140-156`; `pathogen-fx/CMakeLists.txt:154-255`; `spectral-afterimage/CMakeLists.txt:115-134` |
| Windows toolchain | **Forced to MinGW-w64 (`gcc`/`g++`) + `-static` linker flags** in every `justfile` because DPF requires `GL/glext.h`, absent from the Visual Studio Windows SDK | `awakth/justfile:23-26`; `nineohnine/justfile:21-24`; `pathogen-fx/justfile:24-27`; `threeohthree/justfile:21-24`; `spectral-afterimage/justfile:21-24` |
| Linux build deps | `ninja-build pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev libgl1-mesa-dev libdbus-1-dev` | `awakth/.github/workflows/build.yml:62-66`; `spectral-afterimage/.github/workflows/build.yml:62-66` |
| macOS architectures | Universal binary `"-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=10.15` on `macos-15` runner | `awakth/.github/workflows/build.yml:32-36` (duplicated in all 5 CI workflows) |
| macOS signing & notarization | Post-build ad-hoc `codesign --force --sign - --timestamp=none` in CMake; local `just sign <identity>` (Developer ID + `--options runtime`) and `just notarize <profile>` (`xcrun notarytool submit --wait` + `xcrun stapler staple`, skipping plain `.dylib` inside `.lv2` bundles) | `nineohnine/CMakeLists.txt:195-199`; `nineohnine/justfile:118-143`; `awakth/justfile:104-121`; `reverberb/justfile:96-118` |
| CI release gating | Matrix build (`macos-15`, `ubuntu-22.04`, `windows-2022`) running `just test`, `just warnings`, `just install` with `*_BUILD_STANDALONE=OFF`; tag job verifies `vX.Y.Z` matches `project(... VERSION ...)` in `CMakeLists.txt` before `gh release create` | `awakth/.github/workflows/build.yml:1-145`; `spectral-afterimage/.github/workflows/build.yml:1-145` |

---

## 3. Plugin Categories & Audio Requirements

Helge's portfolio spans **every major plugin archetype** — any Blood DSP framework must support all of these cleanly without compile-time hacks or duplicate targets:

### 3.1 Audio I/O & Bus Topologies

| Topology | Concrete Plugin(s) | Requirements & Current DPF Workarounds |
|---|---|---|
| **0 in / 2 out (Stereo Synth)** | `awakth`, `threeohthree` | Standard instrument output bus (`kPortGroupStereo`). |
| **0 in / 12 out (Multi-Out Drum Machine)** | `nineohnine` | 1 stereo mix bus + 10 mono voice buses (`Bass Drum`..`Ride`) via `initAudioPort` + `initPortGroup` (`nineohnine/plugin/NineOhNinePlugin.cpp:58-82`). **DPF AUv2 only supports 1 output bus**, forcing a separate CMake target `NineOhNineStereo` (`NINEOHNINE_STEREO_ONLY=1`) that silently drops multi-out on macOS AU (`nineohnine/CMakeLists.txt:130-138`, `nineohnine/IDEAS.md` #26). |
| **2 in / 2 out + Optional 1 in / 1 out (Flexible Mono/Stereo Effect)** | `spectral-afterimage`, `reverberb` (2/2) | `spectral-afterimage` handles mono and stereo natively (`AfterimageEngine::prepare(sr, channels)`), declares `DISTRHO_PLUGIN_EXTRA_IO { 1, 1 }`, and reacts in `ioChanged()`. **DPF only honors `EXTRA_IO` in AUv2**, leaving VST3, CLAP, and LV2 stuck with fixed stereo buses (`spectral-afterimage/plugin/DistrhoPluginInfo.h:18-23`, `README.md:195`). |
| **4 in / 2 out (Stereo Effect + Stereo Sidechain)** | `pathogen-fx` (`PathogenFx`) | Main stereo bus + 2 sidechain inputs (`kAudioPortIsSidechain`, `pathogen-fx/plugin/PathogenPlugin.cpp:36-52`). **Broken out of the box in DPF AUv2** (`kAudio_ParamError -50`), requiring `patch_au()` in `pathogen-fx/tools/patch_dpf_au.py:34-213`. |
| **0 in / 0 out (MIDI-Only Effect)** | `pathogen-fx` (`PathogenArp`) | Pure MIDI processor (`aumi` on AU, `note-effect` on CLAP, `Fx|Tools` on VST3). **DPF standalone requires ≥1 audio port**, forcing a separate `PathogenArpPreview` target with header-search-path shadowing (`plugin/arpeggiator/preview/DistrhoPluginInfo.h`) and an embedded preview synth (`pathogen-fx/CMakeLists.txt:185-206`). |

### 3.2 Polyphony, MIDI, Note Expressions & Host Transport

- **Polyphony & Voice Allocation:**
  - `awakth`: up to 16 voices in Poly mode, plus Mono (retrigger + glide) and Legato (glide without envelope/LFO retrigger), stealing oldest released voice first then oldest active voice (`awakth/dsp/Engine.hpp:74-96`). Up to 4 oscillators × 9 unison lanes = 36 oscillators/voice!
  - `nineohnine`: 11 fixed drum voices with closed-hat choking open-hat (`nineohnine/README.md:155`) and insertion-sorted per-sample trigger queue (`std::array<Event, 256>`, `NineOhNinePlugin.cpp:290-303`).
  - `spectral-afterimage`: 4 active + 4 retiring spectral snapshot voice slots (`voices_[8]`, `afterimage_engine.h:174`), retiring the quietest voice with a 20 ms fade on a 5th capture.
  - `vst-host/test-plugin`: polyphonic voices keyed by VST3 `noteId` (with fallback pitch+channel matching when `noteId == -1`), **bitimbral** across MIDI channels 1 and 2, plus **`INoteExpressionController` Tuning** (per-note ±1 octave MPE-style pitch bend) (`vst-host/test-plugin/src/lib.rs:384-490`).
- **MIDI Handling:**
  - Input: Note On/Off, velocity, release velocity (`awakth/dsp/Modulation.hpp:19`), Pitch Bend (14-bit), Mod Wheel CC1, Sustain CC64, Breath CC2, Foot CC4, Volume CC7, Pan CC10, Expression CC11, Timbre CC74, Performance Macros CC16–19, Channel Aftertouch, Polyphonic Aftertouch (`awakth/dsp/Engine.hpp:47-61`), All Notes/Sound Off CC120/123 (`threeohthree/plugin/ThreeOhThreePlugin.cpp:224-235`), and MIDI Ch16 pattern selection (`nineohnine/plugin/NineOhNinePlugin.cpp:218-230`).
  - Output: Sample-accurate MIDI event emission via `writeMidiEvent` (`pathogen-fx/plugin/arpeggiator/PathogenArpPlugin.cpp:150-169`), plus offline Standard MIDI File generation (`nineohnine/plugin/MidiFile.hpp`) and native macOS drag-out (`FileDrag.mm`).
- **Host Transport / Tempo Sync:** Used by `awakth`, `nineohnine`, `pathogen-fx` (`PathogenFx` + `PathogenArp`), and `threeohthree`. Notice the exact same `bar/beat/tick -> quarter notes` BBT conversion math is duplicated in `nineohnine/plugin/NineOhNinePlugin.cpp:324-337` and `threeohthree/plugin/ThreeOhThreePlugin.cpp:249-265`, with drift hysteresis (`std::abs(ticks - expectedTicks_) > 0.5`) to survive host transport rounding jitter (`NineOhNinePlugin.cpp:262-267`).

### 3.3 Sample Rate, Block Size, Latency, Tail & Oversampling

- **Sample Rate Handling:**
  - All plugins support arbitrary host sample rates (typically tested at 44.1, 48, 96, and 192 kHz).
  - `spectral-afterimage` validates supported range (`32..192 kHz`), falling back cleanly to 0-latency dry passthrough with an `"Unsupported sample rate"` UI status outside range (`afterimage_engine.h:126-144`).
  - `pathogen-fx` runs its entire DSP core at the fixed **Access Virus C hardware rate of 46,875 Hz** via `CoreRateAdapter` (bypassed at 46,875 Hz; 95-tap 64-phase windowed-sinc resampling at all other rates; `pathogen-fx/plugin/CoreRateAdapter.hpp:24-75`).
- **Block Size Edge Cases:**
  - Tested across adversarial variable block sizes `{1, 17, 64, 256, 1000, 4096}` (`spectral-afterimage/tests/realtime_test.cpp:74`).
  - **1-sample blocks crashed unpatched DPF** (`DISTRHO_SAFE_ASSERT(bufferSize >= 2)` patched to `bufferSize > 0` in `reverberb/cmake/dpf.patch:33-44`).
  - **0-sample VST3 parameter flush calls** (`data->nframes == 0`) were mishandled in unpatched DPF (`awakth/tools/automation.patch:31-51`).
- **Latency Reporting:**
  - `pathogen-fx`: host-rate-dependent resampler latency (`CoreRateAdapter::latencyFramesFor(rate)`, ~95–190 samples), dynamically updated in `sampleRateChanged()` and `activate()` (`PathogenPlugin.cpp:23,144,149`).
  - `spectral-afterimage`: exact STFT frame latency `N` (2048 at 32–48 kHz, 4096 at 96 kHz, 8192 at 192 kHz), null-verified against delayed dry signal in `tools/host_check.py:66-85`.
  - **DPF CLAP bug:** DPF violated CLAP's threading/lifecycle spec by calling `clap_host_latency::changed` outside `activate()`, requiring `patch_clap_latency()` in `nineohnine`, `threeohthree`, and `spectral-afterimage`.
- **Tail Reporting:**
  - **DPF has NO tail API at all** (`getTailSamples()` hardcoded to `0`).
  - `awakth` patched `DistrhoPluginVST3.cpp` (`tools/tail.patch`) to compute conservative dynamic tail length (envelope release + modulated delay repeats + reverb pre-delay & RT80 in `dsp/Tail.hpp:7-55`).
  - `spectral-afterimage` patched `DistrhoPluginVST3.cpp` (`tools/patch_dpf.py:508-525`) to return `kInfiniteTail` (`0xffffffffu`) because Hold sustains indefinitely — noting that AUv2 still reports no tail time (`spectral-afterimage/README.md:196`).
- **Oversampling:**
  - `nineohnine`: internal 2×/4× voice oversampling with windowed-sinc `Decimator<Factor>` (`nineohnine/dsp/common.h:119-168`; e.g., bass drum runs 2× with 8-sample decimator delay, `bass_drum.h:22-25`).
  - `threeohthree`: internal 4× oversampling of `DiodeLadder` via two cascaded 15-tap half-band FIR stages (`threeohthree/dsp/filter.h:26-73,121-140`).

### 3.4 State & Preset Formats

| Repo | Host State Mechanism | Schema Versioning | Factory Presets | User Presets |
|---|---|---|---|---|
| `awakth` | DPF parameters only (`stateCount = 0`) | Append-only `enum Id` contract | 47 `Programs` (`dsp/Programs.hpp`) with 4 macros each | Custom `.awakth` `key = value` files in OS app-support dir (`plugin/UserPresets.hpp`) |
| `nineohnine` | 50 DPF `State` string keys (`ui_scale`, `mutes`, `pattern_00`..`47`) | Append-only `ParameterId`, `kPrograms`, fixed text pattern format | 6 DPF `Programs` (kits — deliberately exclude sequencer & routing!) + 48 generated factory patterns | In-session pattern edits only (user kit save on wishlist, `IDEAS.md` #25) |
| `pathogen-fx` | 1 DPF `State` key (`schema_version` = `"8"` for FX, `"1"` for ARP) | Explicit `schema_version` key | 0 (64 ARP patterns via `Pattern` param) | Host-managed |
| `threeohthree` | 2 DPF `State` string keys (`ui_scale`, `pattern`) | Append-only `ParameterId` | 4 DPF `Programs` (set both params AND pattern!) | Host-managed |
| `reverberb` | 1 DPF `State` key (`snapshot-count`: `"2"` or `"3"`) | None (breaking change from NIH-plug IDs/state noted in `README.md:45`) | 0 | Host-managed |
| `spectral-afterimage` | 2 DPF `State` keys (`ui_size` as `"WxH"`, `schema_version` = `"1"`) | Explicit `schema_version` | 8 UI-only presets (affect Tail + Timbre only, `plugin/ui/Presets.hpp`), not DPF Programs | Host-managed |
| `vst-host/test-plugin` | Versioned binary `IBStream` (`TSY1` magic + u32 count + f64 values; `TSC1` controller state) | Magic header + param count | 4 `IUnitInfo` program list entries + `kIsProgramChange` param | N/A |

**Subtle requirement highlighted by `nineohnine` and `spectral-afterimage`:** Presets are often **partial** — `nineohnine` kits overwrite sound + FX parameters while leaving sequencer/routing untouched (`isKitParameter`, `NineOhNinePlugin.cpp:124-132`), and `spectral-afterimage` presets change only Tail + Timbre while leaving Capture/Output untouched! Also, `awakth` preserves non-destructive **A/B & Vary** workflows (`spectral-afterimage/README.md:94-98`) and **clipboard copy/paste** (`awakth/plugin/Editor.cpp:45-46`).

---

## 4. Parameter Systems

### 4.1 Parameter Types & Scaling Curves Needed

Across the 373 total parameters defined in the six plugin repos (189 + 69 + 44 + 8 + 12 + 36 + 15), Helge needs all of the following first-class parameter representations:

1. **Linear float** (unipolar `0..1`, bipolar `-1..+1`, dB `-60..+6` / `-48..+6`, BPM `37..290`, ms `0..250`, width `0..200%`).
2. **Logarithmic / exponential float** (`Hz` `20..20000` / `40..2000`, envelope times `0.001 * 2^(13*x)` = 1 ms..8.192 s, LFO rates `0.05 * 2^(9*x)` = 0.05..25.6 Hz, decay/memory `0.10..12 s`).
3. **Custom power/skewed float** (e.g., `awakth` Detune `spread(x) = 72 * x^2` cents, `awakth/dsp/Parameters.hpp:132-134`, `plugin/VstValues.hpp:51-52`).
4. **Stepped integer** (Virus C 7-bit `0..127` controls in `pathogen-fx`, unison voices `1..9`, semitones `-36..+36`, pattern index `0..47` / `0..63`, polyphony `1..16`).
5. **Boolean / Toggle** (`Off`/`On`, `Drift`/`Reset`, `Free`/`Retrig`, `Hold`, `Low Anchor`).
6. **Named Enumeration** (up to **68 items** for `Chorus Shape` in `pathogen-fx/plugin/PathogenPlugin.cpp:250-266` and **110+ items** for modulation destinations in `awakth/dsp/Modulation.hpp:158-189`).
7. **Host-designated special parameters:** `kParameterDesignationBypass` (`spectral-afterimage/plugin/AfterimagePlugin.cpp:47-50`), `kIsProgramChange` (`vst-host/test-plugin`).
8. **Automatable vs. non-automatable structural selectors:** `pathogen-fx` explicitly marks mode/unit switches (`Unit`, `Reverb Room`, `Delay Mode`, `Distortion Type`, `Phaser Stages`) as `automatable = false` (`pathogen-fx/plugin/Parameters.hpp:64-109`), while `awakth` makes even `Filter Routing` automatable with an 8 ms crossfade (`awakth/README.md:149`).
9. **Separate host plain range vs. UI display scaling + tooltips:** `spectral-afterimage/plugin/Parameters.hpp:43-95` embeds `displayScale` (e.g., host sees `0..1`, UI shows `0..100%`), `decimals`, and per-parameter `tooltip` strings right in `ParameterSpec`.

### 4.2 Threading, Smoothing & Sample-Accurate Automation

- **Parameter storage & thread transfer (duplicated 6×):** Every DPF plugin stores `std::array<std::atomic<float>, Count>` with `std::memory_order_relaxed` and copies the entire array via `parameterSnapshot()` at the top of `run()`. For `awakth`'s 189 parameters, `awakth/docs/research/nineohnine.md:62` flags this per-block full copy as a scaling concern.
- **Sample-accurate automation:**
  - **DPF does NOT support sample-accurate automation.** Its VST3 wrapper only applies frame-0 points before `run()` and the last point after `run()`, discarding intermediate ramps and sample offsets.
  - `awakth` had to patch `DistrhoPluginVST3.cpp` (`tools/automation.patch`) and write a custom zero-allocation multi-lane merge splitter (`awakth/plugin/VstAutomation.hpp:7-48`) that splits the audio buffer at each incoming VST3 automation point while keeping MIDI offsets aligned!
  - `vst-host/test-plugin/src/lib.rs:25` also implements sample-accurate block splitting, and `vst-host` exposes `set_parameter_at` / `set_parameter_batch` specifically to test it (`vst-host/README.md:116-127`).
- **Value formatting & string parsing:**
  - **DPF has NO `valueToString` / `stringToValue` plugin callbacks.** It formats floats with raw `snprintf_f32_utf16` and parses with `std::atof`, completely ignoring non-linear mappings (so a DAW displays `0.80` instead of `4.92 kHz` or `250 ms`)!
  - `awakth` patched `DistrhoPluginVST3.cpp` (`tools/automation.patch:175-210`) and wrote `plugin/VstValues.hpp` to convert normalized↔physical units (`kHz`↔`Hz`, `s`↔`ms`, locale-independent comma/period decimal handling), then wrote an automated round-trip verification test across all 189 parameters in `awakth/tests/vst3_host.cpp:126-175`.
  - Without that patch, `spectral-afterimage/tools/host_check.py:70-72` ran into a real JUCE/`pedalboard` bug where plain-value snapping guessed a coarse grid from DPF's display text (`0 dB` arrived as `+0.012 dB`).
- **Parameter Smoothing:** Implemented ad hoc in each DSP engine:
  - `reverberb/plugin/Plate.hpp:159-197`: linear ramps for Mix (20 ms), Decay/etc. (30 ms), Predelay/Freeze (100 ms), Size (200 ms), and **logarithmic (multiplicative) ramp** for Output Gain (50 ms), retargeted every 64 frames; exact termination on final sample.
  - `spectral-afterimage/dsp/afterimage_engine.h:178-200`: exponential one-pole smoothers split between **hop-rate** (30–100 ms for Memory, Bend, Pivot, Body, Trim) and **sample-rate** (20–30 ms for Mix, Output, Low Anchor, Bypass).
  - `awakth`: 8-sample control-rate stride (`stride = 8`, `Voice.hpp:6`), linear per-sample gain interpolation on unison lanes (`v.l += v.dl`), audio-rate slew on delay/pre-delay/swing read heads (`Effects.hpp:208-212`), and 8 ms crossfades on filter routing & delay pattern switches (`Effects.hpp:105-123`).
- **Modulation Matrix:** `awakth/dsp/Modulation.hpp` + `Matrix.hpp` implements a **compiled 16-route matrix** (40 sources including MPE-adjacent Poly Pressure / CC74 / macros / step seq / envelopes / LFOs, 110+ voice/layer/osc/global targets, plus **route-depth-as-destination** modulation evaluated in two passes to prevent recursive loops and preserve row-order independence, while never mutating host base parameters!).

---

## 5. DSP Architecture & Reusable Building Blocks

### 5.1 Architectural Pattern That Works Brilliantly

Every single plugin repo enforces a strict **two-layer split**:
- **Framework-free DSP core** (`dsp/*.hpp`, `dsp/*.h`, `src/*.h`) — header-only C++17 (or C17 in `devrand-audio`), zero `#include "Distrho*"`, explicit `prepare(sampleRate)` vs. `reset()` vs. `process()` lifecycle.
- **Thin plugin adapter** (`plugin/*Plugin.cpp`) — bridges host parameters, MIDI, transport, and state to the core.

This makes offline rendering, benchmarking, sanitizers (ASan/UBSan), firmware A/B testing, and unit testing fast and deterministic.

### 5.2 Inventory of DSP Primitives (and Duplication Across Repos)

| DSP Building Block | Implementations Found Across Portfolio | Notable Engineering Details |
|---|---|---|
| **Anti-aliased Oscillators (PolyBLEP)** | **4× duplicated:** `awakth/dsp/Voice.hpp:31-165` (9-lane unison stereo supersaw/pulse/tri/sine/white/pink + FM), `threeohthree/dsp/oscillator.h:18-68` (saw + pitch-dependent PWM `tanh`-shaped square), `vst-host/test-plugin/src/lib.rs:284-490` (7-osc JP-8000 Szabo supersaw), `devrand-audio/src/dsp.h:70-81` | Supersaw pan alternation, Szabo detune/mix polynomials, golden-ratio deterministic start phases vs free-running drift, Nyquist fadeout guard (`(.49f - ratio) * 16`). |
| **Filters (ZDF / TPT & Biquad / One-Pole)** | **5× duplicated:** `awakth/dsp/Voice.hpp:170-217` (12/24 dB TPT SVF: LP/HP/BP/Notch + pre-drive), `threeohthree/dsp/filter.h:75-171` (4-pole TPT diode ladder + feedback HPF + `tanh`), `vst-host/test-plugin/src/lib.rs:565-580` (4-pole ZDF ladder), `devrand-audio/src/dsp.h:42-68` (TPT SVF), `pathogen-fx/src/{equalizer.h, phaser.h}` (Virus C 3-band EQ + Analog Boost + 6-stage phaser) | TPT/ZDF is Helge's universal filter standard for analog synthesis; double-precision coefficients and state in `threeohthree` and `pathogen-fx`. |
| **Fractional Delay Lines & Allpasses** | **5× duplicated:** `awakth/dsp/Effects.hpp:6-30`, `nineohnine/dsp/effects.h:69-168` (`PingPongDelay`), `pathogen-fx/src/core.h:55-109` (power-of-two masked `DelayLine`), `reverberb/plugin/Plate.hpp:10-40` (`Delay` + `allpass()`), `devrand-audio/src/fx.c` | Both power-of-two masked rings and arbitrary-length rings; linear fractional interpolation + integer-snap mode in `reverberb` freeze to prevent energy loss (`Plate.hpp:127`). |
| **Reverbs** | **4 distinct topologies:** `reverberb/plugin/Plate.hpp` (Dattorro figure-8 modulated plate with Freeze & Size), `awakth/dsp/Effects.hpp:143-260` (8-line Householder FDN + pre-delay), `devrand-audio/src/fx.c` (8-line Hadamard FDN + 4 allpass diffusers), `pathogen-fx/src/reverb.h` (Virus C Q23 multi-tap rooms/halls) | **`reverberb/CMakeLists.txt:16-18` requires `-ffp-contract=off`** because FMA contraction alters recursive fractional-tap feedback trajectories! |
| **Modulation Effects & Pattern Delays** | `awakth/dsp/Effects.hpp` (`PatternEcho` 12 stereo rhythms + swing, 4-stage phaser, dual-tap chorus), `pathogen-fx/src/{chorus.h, delay.h, phaser.h, ring_modulator.h}` | Shared DSP helper math (`awakth/dsp/Effects.hpp:39-63`, `pathogen-fx/plugin/PathogenUIDisplay.hpp`) is directly reused by UI response plots so visuals always match audio. |
| **Drum Circuit & ROM Voices** | `nineohnine/dsp/{bass_drum.h, snare_drum.h, tom.h, rim_shot.h, hand_clap.h, hi_hat.h, cymbal.h, rom_playback.h, common.h}` | Physical transistor/diode junction modeling via single-step Newton implicit Euler (`bass_drum.h:76-99`), 31-bit LFSR noise clocked at 320 kHz (`common.h:72-113`), 6-bit ROM sample playback (`rom_data.generated.h`). |
| **Envelopes, LFOs & Dynamics** | `awakth/dsp/Voice.hpp:44-89` (double-precision ADSR to avoid float stall at high SR), `awakth/dsp/Engine.hpp:5-31` (tempo-synced LFO w/ S&H), `nineohnine/dsp/effects.h:26-260` (`Ducker`, soft-knee `Compressor`), `threeohthree/dsp/envelope.h` (303 decay + C13 accent sweep), `pathogen-fx/src/core.h:117-139` (`TriangleLfo`) | Double-precision envelope state in `awakth` prevents stalls at 192 kHz (`Voice.hpp:47`). |
| **Waveshaping & ADAA** | `nineohnine/dsp/effects.h:216-265` (**1st-order ADAA `tanh`** via `ln(cosh(k*x))` antiderivative!), `awakth/dsp/Voice.hpp:17-23` (rational Padé `clip()`), `pathogen-fx/src/distortion.h` (11 Virus C curves + bit/rate reducers) | Note `nineohnine/dsp/effects.h:236-240` warning: storing previous antiderivative while `k` modulates causes crackles unless evaluated with current `k` at both endpoints. |
| **Oversampling & Rate Conversion** | `nineohnine/dsp/common.h:119-168` (`Decimator<2|4>`), `threeohthree/dsp/filter.h:26-73` (`HalfBand` 15-tap FIR), `pathogen-fx/plugin/CoreRateAdapter.hpp` (95-tap 64-phase Blackman-Harris windowed-sinc, dual-buffered contiguous ring) | `CoreRateAdapter` manually unrolls 8 partial sums in `dot()` (`CoreRateAdapter.hpp:239-253`) to break FP dependency chains. |
| **Spectral / FFT / STFT** | `spectral-afterimage/dsp/{fft.h, centered_stft.h, cepstral_envelope.h, peak_analysis.h, frequency_warp.h, sinc_kernel.h, onset_detector.h, snapshot_voice.h, low_anchor.h, spectrum.h}` | All `double` precision (`-335 dB` identity error), centered periodic Hann STFT (`H = N/4`), phase-locked peak tracking, 16-tap windowed-sinc partial translation, 2 ms cepstral lifter, spectral-flux onset detector. |
| **Step Sequencers & Arpeggiators** | `nineohnine/plugin/NineOhNineSequencer.hpp` (48 ppqn, shuffle, flam, chain, host-sync), `threeohthree/plugin/ThreeOhThreeSequencer.hpp` (parallel time/pitch lists, slide/accent latch), `pathogen-fx/plugin/arpeggiator/ArpeggiatorEngine.hpp` (64 patterns), `awakth/dsp/Engine.hpp` (16-step arp + trance gate) | Four separate tempo-synced step/arp engines! |

### 5.3 Real-Time Safety, Denormals & SIMD

- **Zero-allocation RT discipline:** Universally respected (`prepare()` allocates, `process()`/`run()` never allocates or locks). Large state objects (e.g., `PathogenDSP` 256 KiB delay ring) are explicitly heap-allocated at construction/prepare to avoid overflowing Windows' 1 MiB default thread stack (`pathogen-fx/AGENTS.md:88-90`).
- **Automated RT verification:**
  - `spectral-afterimage/tests/realtime_test.cpp:1-125` overrides global `operator new` / `operator delete` and asserts `allocations == 0` across 44.1/48/96/192 kHz with variable block sizes, heavy automation, and queue traffic.
  - `vst-host/vst3-host/tests/alloc_tests.rs:1-160` installs a `#[global_allocator]` counting alloc + realloc + dealloc (proving both alloc-free and `Drop`-free steady-state execution!).
- **Denormal handling — inconsistent across repos:**
  - `spectral-afterimage/dsp/dsp_math.h:73-105` has a proper RAII `ScopedDenormalGuard` (ARM64 `FPCR.FZ` bit 24, x86 `MXCSR` `0x8040` FTZ+DAZ) plus `flushTiny()`.
  - `devrand-audio/src/dsp.h:84-94` and `vst-host/vst3-host/src/internal/denormal.rs:1-140` (with unit test!) also set FTZ/DAZ.
  - **`awakth`, `nineohnine`, `pathogen-fx`, `threeohthree`, and `reverberb` do NOT set hardware FTZ/DAZ** (relying on manual thresholds like `abs(sample) > 1e-18` in `nineohnine/dsp/effects.h:141-146` or `safeOutputSample()` NaN/Inf clamping).
- **SIMD usage:** **Zero explicit SIMD intrinsics** in any of the 6 plugin repos (`awakth` through `spectral-afterimage`). Performance relies on scalar C++17 auto-vectorization and manual unrolling (`CoreRateAdapter::dot`). Yet `spectral-afterimage/docs/benchmark.md:14-60` shows that a single-threaded unvectorized STFT hop takes **1.8–4.9 ms** on an Apple M2 Max under macOS real-time pacing (E-core throttling when outside a DAW audio workgroup), **missing deadlines at 64-sample buffers at 44.1/48 kHz (151–167%) and 64–512 samples at 96/192 kHz** — demonstrating both the need for SIMD/f32-option primitives and the value of background/partitioned work or CLAP thread-pool support.

---

## 6. GUI Stack, Audio↔UI Telemetry & Embedding Quirks

### 6.1 Rendering Stack: 100% Native OpenGL + NanoVG

Every single plugin editor (`awakth`, `nineohnine`, `pathogen-fx` FX & ARP, `threeohthree`, `reverberb`, `spectral-afterimage`) is built directly on **DPF's DGL (`DISTRHO::UI`) + OpenGL + NanoVG** (`DISTRHO_UI_USE_NANOVG 1`).

- **No WebViews in any plugin:** Every `CMakeLists.txt` explicitly calls `dpf__add_dgl_opengl(TRUE FALSE FALSE)` to strip DPF's WebView and file-browser code (`nineohnine/CMakeLists.txt:52-55`, `pathogen-fx/CMakeLists.txt:61-65`). Interestingly, `reverberb` uses HTML/JS (`mockups/kaboom/`) purely as an **offline design mockup + Playwright PNG layer exporter** (`node mockups/kaboom/export.cjs`), then composites the exported PNG sprites with live NanoVG vector geometry in C++ (`reverberb/plugin/Artwork.hpp:23-120`).
- **Self-contained embedded fonts:** Every plugin embeds OFL `.ttf` fonts directly into the binary via `res2c.py` or CMake hex arrays — never relying on OS system fonts (`awakth/plugin/Surface.hpp:30-32`, `spectral-afterimage/CMakeLists.txt:82-88`).
- **Pure-logic UI Model pattern:** `NineOhNineUIModel.hpp`, `PathogenUIModel.hpp`, `PathogenArpUIModel.hpp`, `ThreeOhThreeUIModel.hpp`, `AfterimageUIModel.hpp`, `awakth/plugin/Layout.hpp`, and `reverberb/plugin/Comic.hpp` separate all layout geometry, hit testing, cursor mapping, and text formatting into DPF-free headers so **UI layout & hit-testing are unit-tested headlessly** (no overlaps, bounds checks, center hit tests, cursor checks, scroll accumulator tests).

### 6.2 Duplicated Widget & Interaction Primitives

Because DPF/NanoVG provides only low-level vector path drawing, every repo re-implements its own mini UI toolkit (`Surface.hpp`, `UIComponents.hpp`, `UIInteraction.hpp`, `PathogenUIComponents.hpp`, `PathogenUIInteraction.hpp`):
- Rotary knobs (270° arc, bipolar origin, vertical+horizontal drag, Shift fine adjustment, double-click/right-click reset, hover & keyboard focus rings, dimmed/disabled state).
- Fractional trackpad scroll accumulator (`ScrollAccumulator` in `nineohnine`/`pathogen-fx`/`threeohthree` so smooth trackpads don't skip or stall on integer parameters).
- Inline numeric text entry with physical unit parsing (`1.2k`, `250 ms`, locale comma/period) in `awakth/plugin/EnvelopeEdit.hpp`, `reverberb/plugin/ReverberbUI.cpp`, and `spectral-afterimage/plugin/AfterimageUI.cpp`.
- Dropdown option popups, context menus (`QuickMod` right-click modulation assign in `awakth`), tooltips, step-sequencer grids with click-drag painting & right-click flam, on-screen piano keybeds + standalone computer-keyboard note input (`awakth/plugin/ComputerKeyboard.hpp`).
- Live DSP response visualizers: filter curves with real-time modulated overlay (`awakth`), 7 live processor plots (`pathogen-fx/plugin/PathogenUIDisplay.hpp`), 160-band decaying spectral waterfall + interactive Pivot/Bend drag surface (`spectral-afterimage`), animated comic pose driven by reverb parameters (`reverberb`).

### 6.3 Audio↔UI Telemetry & Out-of-Process Failure Mode

Four of the six plugins rely on **`DISTRHO_PLUGIN_WANT_DIRECT_ACCESS 1`** (`getPluginInstancePointer()` cast to a custom `Plugin` subclass):

| Repo | Audio → UI Telemetry | UI → Audio Non-Param Commands | Behavior if UI Runs Out-of-Process |
|---|---|---|---|
| `awakth` | Atomics: L/R peaks, BPM, hostTiming, effect LFO motion, live modulated filter cutoff/res/balance, voice count, active key bitmask (`uint64_t`), arp step (`plugin/Shared.hpp`) | `std::atomic<int> audition` (on-screen keyboard) | Meters, keyboard highlight, live filter curves, and mouse audition silently stop (`Editor.cpp:74`). |
| `nineohnine` | Atomics: `running`, `step`, `playingPattern`, `tempo`, 11 per-voice hit counters, plus `PatternStore` (`std::array<std::atomic<uint8_t>>`) (`plugin/NineOhNineShared.hpp`, `PatternStore.hpp`) | Direct `PatternStore` writes + DPF `setState` | No playhead or hit lamps; falls back to DPF `stateChanged` copies (`NineOhNineShared.hpp:3-6`). |
| `threeohthree` | Atomics: `step`, `note`, `tempo` (`plugin/ThreeOhThreeShared.hpp`) | DPF `setState` (`pattern`) | No playhead/LED sync (`ThreeOhThreeShared.hpp:3-5`). |
| `spectral-afterimage` | Atomics (`Diagnostics`: peaks, voices, status, faults, overloads, SR/N/hop/latency) + atomic-flag single-frame 160-band `SpectrumMonitor` (`dsp/spectrum.h`) | Lock-free 32-slot SPSC `CommandQueue` for `Capture` & `Clear` (`dsp/command_queue.h`) | **Capture and Clear buttons and spectrum/status completely stop working!** (`AfterimageShared.hpp:3-6`). |

Additionally, `nineohnine/plugin/NineOhNineUI.cpp:71-74` registers a custom 16 ms `DGL::IdleCallback` timer because *"Some hosts call the idle function of a plugin only 30 times in a second, and the playhead is then visibly late."*

### 6.4 Resizing, HiDPI & Host Embedding Quirks (Empirical Horror Stories)

1. **macOS Mixed-DPI / Multi-Display Failures (Pugl):** Moving a window between a 2× Retina and 1× external display broke unpatched DPF/Pugl in **four separate ways** (`nineohnine/tools/patch_dpf.py:8-29`):
   - `dispatchExpose:` queried `[NSScreen mainScreen]` instead of the view's actual screen.
   - `puglRealize` and `puglSetWindowSize` called `convertRectFromBacking:` on unrealized/stale views, rendering the editor at **quarter size** or 2× overflow.
   - Missing `viewDidChangeBackingProperties` on both `PuglWrapperView` and `PuglOpenGLView` left OpenGL drawables stuck at the old display's pixel dimensions.
   - Missing `acceptsFirstMouse:` swallowed the first click-and-drag whenever switching from a DAW window to the plugin UI.
2. **NanoVG Stale Stencil Buffer Across Display Scale Changes:** Moving a window between displays allocates a new OpenGL framebuffer whose stencil buffer is non-zero, causing NanoVG multi-part paths to fill their entire bounding boxes — requiring `glStencilMask(0xffffffffu); glClearStencil(0); glClear(GL_STENCIL_BUFFER_BIT);` on every single frame (`nineohnine/plugin/ui/UIComponents.hpp:104-112`, `threeohthree/plugin/ui/UIComponents.hpp:94-101`, `spectral-afterimage/plugin/ui/UIComponents.hpp:84-91`).
3. **macOS Objective-C Class Name Collisions:** Loading two DPF plugins built with the same Apple Clang version in one DAW triggers Objective-C duplicate class warnings/crashes because DPF's `pugl.mm` defaults `DISTRHO_MACOS_NAMESPACE_TIME` to `__apple_build_version__`. Every `CMakeLists.txt` hacks around this by ripping `pugl.mm` out of `dgl-opengl` and compiling a separate static library per plugin target (`pathogen-fx/CMakeLists.txt:67-93`, `nineohnine/CMakeLists.txt:57-80`). `nineohnine/plugin/ui/FileDrag.mm:22-39` even uses `objc_allocateClassPair` with a runtime address suffix (`NineOhNineDragSource_%p`) so VST3, CLAP, and AU builds of the *same* plugin don't collide inside one DAW! (And `vst-host/docs/reference/compatibility.md:40-44` documents identical Obj-C duplicate-class teardown crashes in commercial plugins like Waves WaveShell!)
4. **Resizing strategies:** Split between fixed-aspect continuous resize (`awakth`, `reverberb`), responsive reflow + scrolling (`spectral-afterimage`, min 420×360, saved as `"WxH"`), and discrete scale presets (`nineohnine` 75/100/125/150% checked against active screen bounds via `FileDrag.mm:displaySize()`, `threeohthree` 100/150/200%).
5. **macOS-Only Native OS Bridges:** `nineohnine/plugin/ui/FileDrag.mm` implements `NSDraggingSession` (drag MIDI pattern into DAW timeline) and `NSSavePanel` sheet — currently macOS-only (`IDEAS.md` #27).
6. **VST3 `IConnectionPoint` & `yabridge` RTTI Quirk (from `vst-host`):** `vst-host/docs/explanation/threading.md:67-76` documents that C++ bridges like `yabridge` run `dynamic_cast` on `IConnectionPoint*` peers, crashing non-C++ COM proxies — reinforcing why single-component VST3 (when clean) or strict C-ABI compliance matters.

---

## 7. Testing, Offline Rendering & Validation Workflows

Helge's testing discipline is a major strength that Blood DSP should preserve and automate out of the box:

| Layer | Current Practice & Primary Sources |
|---|---|
| **Headless DSP & UI-Model Unit Tests** | 55 test executables across the 6 plugin repos (`tests/*_test.cpp` using a tiny custom `check.h`), compiling with zero DPF dependency. Cover voice circuits, impulse energy across 44.1/48/96/192 kHz, tuning, aliasing, mono compatibility, parameter clamping/mapping/sensitivity, pattern serialization, sequencers, presets, and UI geometry/hit-test/no-overlap proofs. |
| **Static Warning Gate** | `tools/warnings.cmake` runs `-std=c++17 -Wall -Wextra -Wpedantic -Werror -fsyntax-only` over all headers via test files (`just warnings`, run in CI). |
| **Sanitizers** | `awakth/tests/instrument_test.cpp` verified under ASan + UBSan (`awakth/README.md:292-296`). |
| **Real-Time Zero-Alloc Tests** | Global `operator new` interposition (`spectral-afterimage/tests/realtime_test.cpp`) and Rust `#[global_allocator]` interposition (`vst-host/vst3-host/tests/alloc_tests.rs`). |
| **Real-Time Callback Benchmarks** | `spectral-afterimage/tools/benchmark.cpp` (with macOS `THREAD_TIME_CONSTRAINT_POLICY` paced timing vs unpaced, `docs/benchmark.md`) and `pathogen-fx/tools/dsp_benchmark.cpp` (`just bench`). |
| **Offline Fixture & Golden Rendering** | `spectral-afterimage/tools/render_fixture.cpp` + 15 JSON fixtures (`tests/fixtures/*.json` -> WAV + JSON metrics checked in `ctest`); `pathogen-fx/src/offline.cpp` + `dsp-reverse` firmware A/B panels (`just <unit>-ab`); `awakth/tools/{demo.cpp, adsr.cpp}`; `devrand-audio/tools/wavcheck.c` (spectral flatness, chroma, peak/RMS, diff checks). |
| **Scripted Host Integration Tests** | 3 different harnesses across repos: (1) C++ Travesty minimal VST3 host verifying 189 params, round-trip formatting/parsing, MIDI CC mapping, mid-block automation splitting, and state (`awakth/tests/vst3_host.cpp`); (2) Helge's Rust `vst-host` rendering trance timelines (`awakth/tools/host-test.sh`); (3) Python `pedalboard` (JUCE) host verifying latency nulling, onset capture, bypass, and state (`spectral-afterimage/tools/host_check.py`). |
| **Format Validators** | `pluginval --strictness-level 10 --validate-in-process` (VST3 + AU), `clap-validator validate --only-failed`, `lv2_validate tools/lv2_dpf_extensions.ttl *.lv2/*.ttl`, `auval -v <type> <subt> <manu>` (requiring `killall -9 AudioComponentRegistrar && sleep 3` on macOS). |
| **Visual & Multi-Display Verification** | Dedicated `*Capture` targets read back OpenGL framebuffers (`glReadPixels` -> PPM/BMP -> PNG) at fixed `DPF_SCALE_FACTOR` without screen-recording permissions (`tools/screenshots.sh`, `awakth/tools/capture.sh`), plus `tools/display_test.sh` moving the window between 2× and 1× displays and capturing via `screencapture`. |

---

## 8. Catalog of Pain Points & Duplicated Boilerplate

### 8.1 Complete Catalog of DPF Bugs & Limitations Encountered (15 Empirical Issues)

| # | Area | Exact DPF Failure (Pinned `4238e1c7`) | Repos Affected & Patch Citation |
|---|---|---|---|
| 1 | **VST3 Automation** | Only applies frame-0 and last point; ignores mid-block sample offsets; drops automation on `nframes == 0` flush; controller overwrites running processor cache; pitchbend `step_count` 127 instead of 16383 and `/16384` scaling error | `awakth/tools/automation.patch`, `plugin/VstAutomation.hpp` |
| 2 | **VST3 Param Text/Units** | No plugin hook for `valueToString` / `stringToValue` / physical-unit plain conversion | `awakth/tools/automation.patch`, `plugin/VstValues.hpp`; JUCE `pedalboard` snapping bug in `spectral-afterimage/tools/host_check.py:70-72` |
| 3 | **VST3 Tail** | Hardcoded `getTailSamples() { return 0; }`; no tail API in DPF (nor AU tail support) | `awakth/tools/tail.patch` (dynamic tail); `spectral-afterimage/tools/patch_dpf.py:508-525` (`kInfiniteTail`) |
| 4 | **VST3 MIDI Program Change** | Asserts on `cc == 130` query in `getMidiControllerAssignment` | `awakth/tools/vst3.patch` |
| 5 | **VST3 Shutdown Leak Warnings** | `pluginval` and `vst-host` log DPF shutdown warnings about unreleased processor/controller refs until module unload | `awakth/README.md:297-298` |
| 6 | **CLAP Latency Threading** | Calls `clap_host_latency::changed` from `deactivate()`, `on_main_thread()`, and inactive parameter flush -> fails `clap-validator` | `nineohnine`, `threeohthree`, `spectral-afterimage` (`tools/patch_dpf.py` patch #3) |
| 7 | **CLAP State Deserialization** | Reads past chunk boundary on small buffered reads (`clap-validator` `state-buffered-streams` failure); accepts truncated/corrupt non-empty streams without terminator | `nineohnine`, `threeohthree`, `spectral-afterimage` (`patch_dpf.py` patch #5); `reverberb/cmake/dpf.patch:1-31` |
| 8 | **Single-Frame Audio Blocks** | `DISTRHO_SAFE_ASSERT(bufferSize >= 2)` crashes/asserts on 1-frame blocks | `reverberb/cmake/dpf.patch:33-44` |
| 9 | **AUv2 Asymmetric I/O** | `auRender()` asserts `ioData->mNumberBuffers == max(in, out)`, breaking 4-in/2-out sidechain AU with `kAudio_ParamError (-50)` | `pathogen-fx/tools/patch_dpf_au.py`, `nineohnine`, `threeohthree`, `spectral-afterimage` (`patch_dpf.py` patch #1) |
| 10 | **AUv2 Single Output Bus** | DPF AU wrapper only exposes 1 output bus -> forces stereo-only AU target (`NineOhNineStereo`) losing 10 individual voice outs | `nineohnine/CMakeLists.txt:130-138` |
| 11 | **AUv2 Over-Broad Plist Permissions** | DPF injects broad network/file `AudioComponents.0.resourceUsage` into `Info.plist` -> must strip with `plutil -remove` post-build | `nineohnine`, `pathogen-fx`, `threeohthree`, `spectral-afterimage` (`CMakeLists.txt`) |
| 12 | **Fixed Stereo Bus on VST3/CLAP/LV2** | `DISTRHO_PLUGIN_EXTRA_IO` only works on AUv2; VST3/CLAP/LV2 cannot negotiate mono `[1,1]` | `spectral-afterimage/plugin/DistrhoPluginInfo.h:18-23`, `README.md:195` |
| 13 | **macOS Mixed-DPI / Pugl / GL Stencil** | Wrong screen scale, quarter-size realize/resize, stale GL backing, swallowed first click (`acceptsFirstMouse:`), dirty NanoVG stencil buffer | `awakth/tools/pugl.patch`; `nineohnine`/`threeohthree`/`spectral-afterimage`/`pathogen-fx` `patch_dpf*.py`; `UIComponents.hpp` `glClear(GL_STENCIL_BUFFER_BIT)` |
| 14 | **macOS Obj-C Collisions & RtAudio Hang** | `DISTRHO_MACOS_NAMESPACE_TIME` collides across DPF plugins; `RtApiCore::stopStream()` calls `pthread_cond_wait` on unlocked mutex with no timeout | All 6 `CMakeLists.txt`; `awakth/tools/rtaudio.patch`; `patch_dpf.py` patch #4; `nineohnine/plugin/ui/FileDrag.mm:22-39` |
| 15 | **Build Ecosystem Friction** | CMake generator-expression bug (`dpf__add_dgl_opengl(TRUE FALSE FALSE)`), Windows MSVC unsupported (`GL/glext.h` forces MinGW-w64 + `-static`), standalone requires ≥1 audio port (breaks MIDI-only `PathogenArp`), LV2 validator needs custom `lv2_dpf_extensions.ttl`, `WANT_DIRECT_ACCESS` breaks out-of-process UIs | All 6 `CMakeLists.txt` & `justfile`s; `pathogen-fx/CMakeLists.txt:185-206`; `*/tools/lv2_dpf_extensions.ttl`; `*Shared.hpp` |

### 8.2 Duplicated Boilerplate Quantified

Across the 6 plugin repositories, the following non-DSP infrastructure is copy-pasted and manually kept in sync:
- **~1,500+ lines of DPF patching scripts** (`patch_dpf.py` copied nearly verbatim across `nineohnine` [506 LOC], `threeohthree` [506 LOC], `spectral-afterimage` [537 LOC], `pathogen-fx` [285 LOC], plus 5 `.patch` files in `awakth` and 1 in `reverberb`).
- **~1,500+ lines of CMake & `justfile` packaging/signing/notarization/install/CI boilerplate** (`CMakeLists.txt`, `justfile`, `tools/install.cmake`, `tools/warnings.cmake`, `tools/lv2_dpf_extensions.ttl`, `.github/workflows/build.yml`).
- **~2,000+ lines of Parameter Registry & DPF adapter plumbing** (re-writing `ParameterSpec`, `clampParameter`, `normaliseParameter`, `denormaliseParameter`, `parameterSnapshot`, `setEnumeration`, `initParameter`, `hostTicks`).
- **~3,000+ lines of NanoVG Canvas, Knob, Drag, ScrollAccumulator, Popup, TextEntry, and OpenGL Capture boilerplate** (`UIComponents.hpp`, `UIInteraction.hpp`, `Surface.hpp`, `screenshots.sh`).
- **5 copies of `DelayLine`**, **4 copies of PolyBLEP oscillators**, **4 copies of ZDF/TPT filters**, **4 copies of sequencers/arps**, and **3 copies of FTZ/DAZ denormal guards**.

---

## 9. Implications for Blood DSP (Concrete Requirements)

To cleanly replace DPF and unify Helge's entire plugin catalog under a single **Blood DSP** framework, Blood DSP should satisfy these primary-source-derived requirements:

### 9.1 Plugin Format & ABI Layer
1. **First-class multi-format output from one Blood plugin descriptor:** **VST3, CLAP, AUv2 (and AUv3 trajectory), LV2 (with auto-generated standard-compliant `.ttl` requiring no custom extension vocabularies), plus Standalone** (supporting audio-in, synth, MIDI-only with optional built-in preview synth, and headless screenshot capture modes).
2. **Full bus & layout flexibility across ALL formats (no AU-only or stereo-only regressions):**
   - Stereo effects (`2→2`), flexible mono/stereo negotiation (`1→1` and `2→2`), stereo + stereo sidechain (`4→2` with proper auxiliary bus flags in VST3, CLAP, AUv2, LV2), stereo synth (`0→2`), multi-output instruments (`0→2 + 10×1` on VST3, CLAP, LV2 **and AUv2**!), and pure MIDI effects (`0→0` with MIDI in/out).
3. **Strict validator compliance built in from day one:**
   - Pass `pluginval` strictness 10, `clap-validator` (including `state-buffered-streams` and latency callback thread/state rules), `lv2_validate` / `lv2lint`, and `auval` without per-plugin patches.
   - Handle **0-frame parameter flush** and **1-frame audio blocks** cleanly.
   - First-class **`tail_samples()`** (dynamic finite OR infinite) and **`latency_samples()`** APIs wired properly to VST3, CLAP, AUv2, and LV2.
   - Clean COM/Obj-C teardown and **zero cross-plugin Objective-C class collisions** (unique or runtime-namespaced Obj-C classes automatically per plugin bundle/symbol!).
   - Clean AUv2 `Info.plist` with minimal capabilities (no spurious network/file `resourceUsage`).
   - Full Windows support without forcing MinGW-w64 (no `GL/glext.h` dependency!).

### 9.2 Declarative Parameter, Preset & State System
4. **Single declarative parameter schema** (inspired by `nih-plug`'s declarative ergonomics + `spectral-afterimage`/`awakth`'s rich metadata):
   - Stable immutable IDs/symbols, ranges, defaults, automatable flags, host designations (`Bypass`, `ProgramChange`), and tooltips.
   - Built-in **scaling curves**: Linear, Logarithmic, Power/Skew, Integer/Stepped, Boolean, and Named Enum (supporting 100+ items with zero raw `new[]` heap boilerplate).
   - Built-in **bidirectional unit formatting & parsing** (`Hz`/`kHz`, `ms`/`s`, `dB`, `%`, `ct`, `BPM`, `×`, locale-independent `,`/`.` decimal parsing) wired automatically to VST3, CLAP, AUv2, and the UI!
   - **Sample-accurate automation block splitting** built into the format adapter layer (not hand-patched per plugin!), keeping MIDI events and parameter points sample-aligned.
   - **Per-note / MPE / CLAP polyphonic modulation** support (`note_id`, tuning, timbre, pressure — matching `vst-host/test-plugin` and `awakth` modulation needs).
5. **Structured, versioned state & partial presets:**
   - Versioned binary or structured state serialization (with clean migration hooks, replacing ad-hoc DPF key-value strings like 48 separate `pattern_00`..`47` keys).
   - First-class **partial preset groups** (e.g., NineOhNine "Kit" vs "Pattern" vs "Outputs"; Spectral Afterimage "Timbre+Tail" vs "Capture+Output") plus built-in A/B compare and cross-platform user preset directory management.
6. **Transport & MIDI utilities:**
   - Canonical host BBT/tempo/playhead adapter (with drift hysteresis helper so sequencers don't re-implement `hostTicks()`).
   - Sample-accurate MIDI in/out queue (supporting 14-bit pitch bend, CC, poly aftertouch, SysEx/all-notes-off).

### 9.3 Real-Time Audio Safety & Standard DSP Library (`blood_dsp_core` / `blood_dsp_*`)
7. **Compiler-enforced + empirically verifiable RT safety:**
   - Strict `prepare()` (allocating) vs. `reset()` / `process()` (zero-alloc, zero-lock, zero-syscall — ideally enforced at compile time via Blood's effect system, backed by an automated allocation-counting test helper!).
   - Built-in scoped **RAII Denormal Guard** (ARM64 `FPCR.FZ`, x86 `MXCSR` FTZ+DAZ) wrapped automatically around every host audio callback, plus `safe_output_sample()` NaN/Inf/clamp helper and deterministic FP contraction controls (`-ffp-contract=off` option where feedback reproducibility matters, as in `reverberb`).
8. **Reusable DSP building blocks to eliminate 5× duplication:**
   - `DelayLine` (power-of-two masked + arbitrary length, linear/cubic/integer-snap interpolation, allpass helper).
   - `Smoother` (one-pole exponential, linear ramp, logarithmic/multiplicative gain ramp, exact termination).
   - `PolyBLEP` oscillators (saw, variable-width pulse, triangle, sine, white/pink/LFSR noise, unison bank helper).
   - `TptSvf` (12/24 dB LP/HP/BP/Notch) & `ZdfLadder` / `DiodeLadder`.
   - `Adsr` (double-precision state so high sample rates never stall), `Lfo` (free & tempo-synced).
   - `Oversampler` (2×/4× half-band FIR + windowed-sinc `Decimator`) & arbitrary-ratio `RateAdapter` (for fixed-rate hardware models like `pathogen-fx`).
   - `AdaaWaveshaper` (`tanh` / soft clip), `Compressor` / `Ducker`, `FdnReverb` / `PlateReverb`, and `Stft` / `Fft` (with double-precision option and SIMD/vectorized inner loops for `spectral-afterimage`-class workloads).
   - `VoiceAllocator` (Poly / Mono / Legato, voice stealing, glide, MPE `note_id`) & `ModMatrix` (compiled active-route list, voice vs global targets, depth-of-depth modulation).

### 9.4 Native Vector GUI & Out-of-Process-Safe Audio↔UI Bridge
9. **Modern native vector + sprite 2D GUI (no mandatory WebView, no deprecated OpenGL):**
   - Helge's aesthetic is fast, crisp, custom-drawn 2D vector UIs + optional pre-rendered PNG sprites + embedded OFL fonts (`awakth`, `nineohnine`, `pathogen-fx`, `threeohthree`, `reverberb`, `spectral-afterimage`), with zero browser runtime or network dependency.
   - Must avoid DPF/Pugl's OpenGL pain: native Metal/CoreGraphics (macOS), Direct2D/D3D/software (Windows), X11/Vulkan/software (Linux) — **zero stencil-buffer hacks, native per-monitor/mixed-DPI handling, `acceptsFirstMouse` by default, and deterministic offscreen framebuffer rendering for headless screenshot tests!**
   - Retain the **headless-testable UI Model** separation (layout geometry + hit testing testable without opening a window).
   - Ship reusable widget primitives: rotary knob (vertical/horizontal drag, Shift fine, double-click reset, `ScrollAccumulator`, keyboard focus/arrows), inline unit-parsing numeric edit, dropdowns/context menus, tooltips, live DSP plot canvas, step grid, and cross-platform file save / drag-out (MIDI/WAV).
10. **First-class Audio↔UI Telemetry & Command Channel (solving `WANT_DIRECT_ACCESS`):**
    - Replace raw `getPluginInstancePointer()` hacks with a framework-owned, **lock-free Audio↔UI bridge**:
      - UI → Audio bounded SPSC command queue (`Capture`, `Clear`, audition note triggers, pattern edits).
      - Audio → UI lock-free telemetry (atomic meters/playhead/voice counts + triple-buffered / atomic-handoff spectrum & scope frames).
      - Transported via shared memory / host messaging (CLAP/VST3 `IConnectionPoint`/data-exchange) or in-process atomics transparently, with built-in 60 Hz display-synced UI timer so playheads never stutter on 30 Hz hosts.

### 9.5 Unified CLI Workflow (`blood-dsp` CLI / Build & Validation)
11. **Eliminate duplicated `CMakeLists.txt` / `justfile` / CI boilerplate** with a standard CLI/toolchain workflow covering:
    - `build` (all formats + universal macOS + clean `output/` bundle staging),
    - `test` (DSP unit tests + UI model tests + RT zero-alloc test + offline fixture render assertions),
    - `ui` / `preview` (standalone with optional built-in signal/chord generator — zero duplicate CMake targets!),
    - `screenshots` (deterministic offscreen PNG capture at fixed scale factors),
    - `validate` (automated runner invoking `pluginval`, `clap-validator`, `lv2_validate`, `auval`, and optionally `vst-host` smoke/timeline checks),
    - `install`, `sign`, and `notarize`.

---

## Companion Research Cross-References

- **[02-blood-language-capabilities.md](./02-blood-language-capabilities.md)** — Empirical Blood `0.0.25` / `0.0.26` C-ABI, `needs {}`, `linear` types, SIMD/NEON benchmarks, and `pkg/audio` (`caps: []` in `0.0.26`).
- **[03-plugin-frameworks-and-dsp-libs.md](./03-plugin-frameworks-and-dsp-libs.md)** — JUCE, iPlug2, DPF, CPLUG, `clap-wrapper`, NIH-plug, Clack, SST, ChowDSP, Signalsmith, FAUST, and Cmajor comparative audit.
- **[04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md)** — Deep ABI specifications for CLAP 1.2.11, VST3 (MIT `3.8.0`, pinned `3.8.1+`), AUv2/AUv3, and LV2 1.18.
- **[05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md)** — Cross-format native GUI embedding, 4-layer RT-safety architecture, lock-free telemetry, and modular DSP design.
- **[06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md)** — Web Audio / `AudioWorklet`, WAM 2.0, WCLAP32, and empirical Blood `wasm32-unknown` SIMD128 compilation.
- **[07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)** — Unified MIDI 1.0, MPE, MIDI 2.0 UMP, VST3 `3.8.1+` `IMidiMapping2`, and MIDI-CI / Property Exchange architecture.
- **[08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md)** — SysEx framing, hardware synth editor / librarian architecture (`blood_dsp_hw` / `blood_dsp_hw_librarian`), and bidirectional DAW-host MIDI plumbing.
