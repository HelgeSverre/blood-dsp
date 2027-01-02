<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/blood-dsp-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="docs/assets/blood-dsp-light.svg">
  <img alt="Blood DSP" src="docs/assets/blood-dsp-light.svg" width="520">
</picture>

<br>

**Write an audio plugin once in [Blood](https://github.com/anomalyco/blood). Ship CLAP, VST3, AUv2, AUv3 (macOS & iOS), LV2, optional BYO-SDK Pro Tools AAX, Standalone, AudioWorklet, WAM 2.0, and WCLAP32 — with zero C++ in your plugin, zero OpenGL, and compile-checked real-time safety.**

<p>
  <a href="https://helgesverre.github.io/blood-dsp/"><img src="https://img.shields.io/badge/Live%20Playground-Try%20in%20Browser-dc1f3a?style=flat" alt="Try Live in Browser"></a>
  <a href="https://github.com/HelgeSverre/blood-dsp/actions/workflows/ci.yml"><img src="https://github.com/HelgeSverre/blood-dsp/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/anomalyco/blood"><img src="https://img.shields.io/badge/Blood-0.0.28-1f2937?style=flat" alt="Blood 0.0.28"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-3b82f6?style=flat" alt="License: MIT"></a>
  <a href="docs/reports/audio-benchmark.md"><img src="https://img.shields.io/badge/audio%20bench-10%2F10%20PASS-16a34a?style=flat" alt="Audio Benchmark: 10/10 PASS"></a>
  <br>
  <img src="https://img.shields.io/badge/CLAP-1.2-1f2937?style=flat" alt="CLAP 1.2">
  <img src="https://img.shields.io/badge/VST3-3.8.1%2B-1f2937?style=flat" alt="VST3 3.8.1+">
  <img src="https://img.shields.io/badge/Audio%20Unit-AUv2%20%7C%20AUv3%20(macOS%2FiOS)-1f2937?style=flat" alt="AUv2 / AUv3">
  <img src="https://img.shields.io/badge/LV2-1.18%20(auto%20.ttl)-1f2937?style=flat" alt="LV2 1.18">
  <img src="https://img.shields.io/badge/AAX-BYO--SDK%20(macOS%2FWin64)-1f2937?style=flat" alt="Pro Tools AAX (BYO-SDK)">
  <img src="https://img.shields.io/badge/Web-AudioWorklet%20%7C%20WAM%202.0%20%7C%20WCLAP32-1f2937?style=flat" alt="Web AudioWorklet / WAM 2.0 / WCLAP32">
  <img src="https://img.shields.io/badge/MIDI-1.0%20%7C%20MPE%20%7C%202.0%20UMP%20%7C%20SysEx-dc1f3a?style=flat" alt="MIDI 1.0, MPE, MIDI 2.0 UMP, SysEx">
</p>

**[▶ Live WebAssembly Playground](https://helgesverre.github.io/blood-dsp/)** · [Examples](#example-plugins) · [Quick Start](#quick-start) · [Formats](#supported-formats) · [Packages](#architecture--packages) · [Documentation](#documentation) · [Comparisons](#framework-comparison) · [Contributing](CONTRIBUTING.md)

</div>

---

## [Download Blood DSP v0.3.0](https://github.com/HelgeSverre/blood-dsp/releases/tag/v0.3.0)

For a DAW, choose a **plugins** download. It includes every example plugin as CLAP, VST3 and LV2, plus standalone apps for the ones that have an editor. No compiler is required.

| System | Installer | Manual install |
| --- | --- | --- |
| Windows x64 | [Setup EXE](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-windows-x86_64-setup.exe) | [ZIP](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-windows-x86_64.zip) |
| Linux x86-64 | [DEB](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins_0.3.0_amd64.deb) | [tar.gz](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-linux-x86_64.tar.gz) |
| Linux ARM64 | [DEB](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins_0.3.0_arm64.deb) | [tar.gz](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-linux-arm64.tar.gz) |
| macOS Apple silicon | [PKG](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-macos-arm64.pkg) | [DMG with AUv2 and other formats](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/blood-dsp-plugins-0.3.0-macos-arm64.dmg) |

Linux builds target Ubuntu 24.04. The macOS downloads are signed and notarized by Apple. The Windows setup is unsigned, so Windows may show a SmartScreen warning. To get a single plugin, pick its file from the [release page](https://github.com/HelgeSverre/blood-dsp/releases/tag/v0.3.0). Check downloads against [SHA256SUMS.txt](https://github.com/HelgeSverre/blood-dsp/releases/download/v0.3.0/SHA256SUMS.txt).

For plugin development, [install the native CLI and SDK](#quick-start). Each release must pass a [clean installation test and audio comparisons](docs/framework-development.md#release-gates) across native DSP, WASM and the packaged host formats. Run `just audio-equivalence` locally.

## Example Plugins

The GUI plugins shown below are built from pure `caps: []` Blood cores and run natively via Metal GPU (`1.1–3.3 ms` @ 2× Retina) and **[live in your browser](https://helgesverre.github.io/blood-dsp/)** with zero WASM imports.

<table>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#bloody"><img src="assets/examples/bloody.png" alt="Bloody Circulation Synthesizer" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#bloody">Bloody</a></strong><br>
      <sub>0→2 · 8-voice circulation wavetable synth with presets, BLD2 recall &amp; Cmd+Z undo</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#rack"><img src="assets/examples/rack.png" alt="Rack Modular Synthesizer Sandbox" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#rack">Rack</a></strong><br>
      <sub>0→2 · Eurorack sandbox with patch cables &amp; 8 KB live <code>rt-blob</code> telemetry</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#awakth"><img src="assets/examples/awakth.png" alt="Awakth Dual-Layer Supersaw Synth" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#awakth">Awakth</a></strong><br>
      <sub>0→2 · 16-voice dual-layer supersaw poly-synth with presets and a mod matrix</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#jt4000"><img src="assets/examples/jt4000.png" alt="JT-4000 Micro Hardware Editor" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#jt4000">JT-4000 Micro Editor</a></strong><br>
      <sub>0→2 · Hardware synth editor, CoreMIDI/WebMIDI SysEx librarian, 32-slot bank &amp; 4-voice preview</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#nineohnine"><img src="assets/examples/nineohnine.png" alt="NineOhNine TR-909 Rhythm Composer" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#nineohnine">NineOhNine</a></strong><br>
      <sub>0→12 multi-out · TR-909 drum machine with patterns and SMF <code>.mid</code> export</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#reverberb"><img src="assets/examples/reverberb.png" alt="Reverberb Morphing Plate Reverb" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#reverberb">Reverberb</a></strong><br>
      <sub>2→2 · 3-bank morphing Dattorro plate reverb with freeze &amp; vector pop-art UI</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#spectral"><img src="assets/examples/spectral.png" alt="Spectral Afterimage STFT Effect" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#spectral">Spectral Afterimage</a></strong><br>
      <sub>1→1 / 2→2 · STFT onset capture, spectral freeze/warp &amp; real-time waterfall</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#pathogen_fx"><img src="assets/examples/pathogen_fx.png" alt="Pathogen FX Multi-FX" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#pathogen_fx">Pathogen | FX</a></strong><br>
      <sub>4→2 sidechain · 7-unit 46.875 kHz multi-FX (bundled as multi-plugin suite w/ ARP)</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#pathogen_arp"><img src="assets/examples/pathogen_arp.png" alt="Pathogen ARP MIDI Arpeggiator" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#pathogen_arp">Pathogen | ARP</a></strong><br>
      <sub>0→0 MIDI FX · Sample-accurate 64-pattern arpeggiator (±0 sample timing error)</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#blood_sausage"><img src="assets/examples/blood_sausage.png" alt="Blood Sausage Fattener" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#blood_sausage">Blood Sausage</a></strong><br>
      <sub>2→2 · Parody fattener: pre-emphasis, drive &amp; 4× oversampled soft clipper, with an ink-drawn sausage whose grin, heat and skin follow the knobs</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#post"><img src="assets/examples/post.png" alt="POST PC-Speaker Synthesizer" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#post">POST</a></strong><br>
      <sub>0→2 · One-voice PC-speaker synth: quantized timer pitch, arpeggio chords, 1-bit PWM digitizer, drive-mechanism drums &amp; a text-mode setup-utility editor</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#vitriol"><img src="assets/examples/vitriol.png" alt="Vitriol Acid Bass Line" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#vitriol">Vitriol</a></strong><br>
      <sub>0→2 · Acid bass line: coupled 4-pole diode ladder, overdrive, filter FM, accent-sweep capacitor, variable slide &amp; a 16-step pattern sequencer</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#tourniquet"><img src="assets/examples/tourniquet.png" alt="Tourniquet Bus Compressor" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#tourniquet">Tourniquet</a></strong><br>
      <sub>4→2 · Bus compressor with external sidechain, look-ahead &amp; a chart-recorder display of level and gain reduction</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#relapse"><img src="assets/examples/relapse.png" alt="Relapse Tape Echo" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#relapse">Relapse</a></strong><br>
      <sub>2→2 · Three-head tape echo: drag the heads along the tape, with wow, flutter, saturation &amp; freeze</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#biopsy"><img src="assets/examples/biopsy.png" alt="Biopsy Sample Slicer" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#biopsy">Biopsy</a></strong><br>
      <sub>2→2 · Samples its input, slices it across the keys and granulates it, drawn as a stained specimen</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#bloodwork"><img src="assets/examples/bloodwork.png" alt="Bloodwork MIDI Monitor" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#bloodwork">Bloodwork</a></strong><br>
      <sub>0→0 MIDI · Monitor and logger that passes every message through: decoded log, 16 channel vials, stuck-note flags, clipboard copy &amp; <code>.mid</code> export</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#blood_eq"><img src="assets/examples/blood_eq.png" alt="Blood EQ 24-Band Equalizer" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#blood_eq">Blood EQ</a></strong><br>
      <sub>4→2 · 24-band equalizer: matched filters, stereo, left/right and mid/side bands, dynamic bells &amp; shelves with external side-chain, and a curve you edit over the live spectrum</sub>
    </td>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#blood_brigade"><img src="assets/examples/blood_brigade.png" alt="Blood Brigade Chorus and BBD Delay" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#blood_brigade">Blood Brigade</a></strong><br>
      <sub>2→2 · Two-button stereo chorus (Shift-click lights both) and a bucket-brigade delay with compander, tap tempo, host sync &amp; feedback up to self-oscillation</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="33%">
      <a href="https://helgesverre.github.io/blood-dsp/#blood_sustain"><img src="assets/examples/blood_sustain.png" alt="Blood Sustain Guitar Amp Suite" width="300"></a><br>
      <strong><a href="https://helgesverre.github.io/blood-dsp/#blood_sustain">Blood Sustain</a></strong><br>
      <sub>1→2 / 2→2 · Guitar amp, cabinet and pedals: three 2×/4× oversampled valve amps with sag, zero-delay 2,048-tap cabs or your own WAV, a microphone you drag, four drive circuits with solo boost, held-note sustain, wah, tape &amp; digital delay, tremolo, chorus &amp; reverb</sub>
    </td>
  </tr>
</table>

---

## Highlights

- **One pure-Blood codebase, every target:** Write zero FFI in your `caps: []` plugin crate; `blood-dsp bundle` synthesizes the thin entry boundary and ships **CLAP, VST3, AUv2, AUv3 (macOS & iOS), LV2 (auto `.ttl`), optional BYO-SDK Pro Tools AAX, Standalone, AudioWorklet ESM, WAM 2.0, and zero-import WCLAP32**.
- **4-layer real-time safety:** Empty `needs {}` effects ban I/O, clocks, tasks, and `Unsafe` at compile time; `linear` assets + `ReaperCap` prevent audio-thread frees; `@budget(max_heap_allocs: 0)` catches accidental allocations; `blood-dsp lint-rt` and outer C-shim FTZ/DAZ (`blood_rt_guard.h`) close remaining holes.
- **Hardware-accelerated native & browser UIs:** Pure-Blood `Canvas2D` vector streams render identically via **macOS Metal GPU** (default `CAMetalLayer` w/ automatic CoreGraphics fallback — `1` draw call, `16×–37×` faster than CG), **iOS UIKit/CoreGraphics**, **Windows Direct2D + DirectWrite OFL fonts**, **Linux X11/Cairo/Pango**, and **HTML5 Canvas2D**, with native **macOS `NSAccessibility`**, **Windows UIA**, **Linux AT-SPI2**, and **Web ARIA** built in.
- **Ready-made plugin controls:** Knobs, faders, menus, envelopes, step editors, a keyboard, spectrum displays and meters share one look, with light and dark versions. See them all in the **[Widget Library](docs/widgets.md)**.
- **MIDI 1.0, MPE, MIDI 2.0 UMP & SysEx Hardware Editors:** Unified RT-safe `blood_dsp_midi` codecs plus off-RT `service MidiHardware` (`blood_dsp_hw` + `pkg/bsqlite` WAL `blood_dsp_hw_librarian`) for DIN-paced hardware synth editors testable without cables.
- **Zero-import WebAssembly:** Compiles directly with `blood build --target wasm32-unknown` (zero Emscripten or WASI-SDK), supporting lock-free `SharedArrayBuffer` seqlocks (`8 KB rt-blob` live telemetry) with automatic `MessagePort` fallback.
- **100% MIT licensed:** Built exclusively on permissive MIT / Apache-2.0 / ISC headers and SDKs.

---

## Quick Start

### 1. Install the `blood-dsp` CLI & SDK

Requires **[Blood `0.0.28`](https://github.com/anomalyco/blood)**, **Clang 22** (or Clang 18+ on Linux / MSVC or Clang on Windows; avoid Clang 23.1.1), and **`wasm-ld`** (`lld`). No repository clone required:

```sh
# macOS / Linux
curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh

# Windows (PowerShell)
irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.ps1 | iex

blood-dsp doctor
```

### 2. Scaffold, Test, Bundle & Preview Your Plugin

```sh
# Scaffold a pure caps: [] plugin with starter tests + Canvas2D GUI
# (archetypes: fx | synth | midi-fx | hw-editor; omit --gui for headless)
blood-dsp new blood-drive --archetype fx --gui
cd blood_drive

# Resolve & pin Blood DSP packages, run unit tests, and lint real-time safety
blood pkg lock && blood-dsp test
blood-dsp lint-rt .

# Bundle native & web plugin formats (auto-synthesizes the FFI boundary)
blood-dsp bundle . --out-dir dist

# Validate, install into your DAW plugin folders, or preview in your browser
blood-dsp validate ./dist
blood-dsp install ./dist
blood-dsp preview --web ./dist
```

On macOS `--formats` defaults to `clap,vst3,auv2,lv2,wasm,wam2,wclap,standalone` (signed). On Linux and Windows it defaults to `clap,vst3,lv2,wasm,wam2,wclap,standalone`.

### 3. Or Add Packages Directly to Any Blood Project

The packages under `packages/` can be consumed directly via Blood's Git subfolder dependencies (`blood pkg lock` resolves transitive workspace deps and pins BLAKE3 hashes in `package.lock`):

```blood
// package.blood
Package {
    name: "blood_drive"
    version: "0.1.0"
    caps: []
    deps: [
        Dep {
            name: "blood_dsp_core"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.3.0"
                path: "packages/blood_dsp_core"
            }
        }
        Dep {
            name: "blood_dsp_params"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.3.0"
                path: "packages/blood_dsp_params"
            }
        }
    ]
}
```

```blood
// blood_drive.blood — strictly caps: [], zero FFI, zero @export
namespace blood_drive

pub const PARAM_DRIVE: u32 = 0u32
pub const PARAM_MIX: u32   = 1u32
pub const PARAM_COUNT: u32 = 2u32
pub const STATE_SCHEMA_VER: u32 = 1u32

pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {
    if id == PARAM_DRIVE {
        return blood_dsp_params.spec.ParamSpec.linear(
            0u32, "drive", "Drive", "Stage", 1.0, 12.0, 2.5, blood_dsp_params.spec.UnitKind.None
        )
    }
    blood_dsp_params.spec.ParamSpec.linear(
        1u32, "mix", "Mix", "Output", 0.0, 100.0, 100.0, blood_dsp_params.spec.UnitKind.Percent
    )
}

@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn BloodDriveAudio.process_stereo(a: BloodDriveAudio, in_l: f32, in_r: f32) -> (f32, f32) {
    let wl = blood_dsp_core.math.soft_clip_f32(in_l * a.drive)
    let wr = blood_dsp_core.math.soft_clip_f32(in_r * a.drive)
    let dry = 1.0f32 - a.mix
    let yl = blood_dsp_core.math.safe_output_f32(blood_dsp_core.math.flush_denormal_f32(in_l * dry + wl * a.mix), 2.0f32)
    let yr = blood_dsp_core.math.safe_output_f32(blood_dsp_core.math.flush_denormal_f32(in_r * dry + wr * a.mix), 2.0f32)
    (yl, yr)
}
```

See the **[Plugin Authoring & Distribution Guide](docs/plugin-authoring-guide.md)** for the full walkthrough, `plugin.json` schema, Canvas2D UI guide, and iOS AUv3 cross-compilation.

Building an editor? The **[Widget Library](docs/widgets.md)** shows every ready-made control with a picture, its parameters and a code example. `blood-dsp new --gui` starts with them.

---

## Supported Formats

| Target | Platforms | Artifact | GUI & Accessibility | Verification |
| :--- | :--- | :--- | :--- | :--- |
| **CLAP 1.2** | macOS, Linux, Windows | `.clap` | Metal / CG / Direct2D / Cairo + `NSAccessibility` + `CLAP_EXT_CONTEXT_MENU` / zoom (`0.6×–1.6×`) / `TUNING` / `THREAD_POOL` | `clap-validator`, Bitwig, FL Studio |
| **VST3 3.8.1+** | macOS, Linux, Windows | `.vst3` + `moduleinfo.json` | Patched `clap-wrapper` + Phase-2 zero-C++ Direct C11 VST3 (`IPlugView` gestures/zoom, `IMidiMapping2`) | `pluginval` L10, Ableton Live 12 |
| **Audio Unit v2** | macOS | `.component` (`sandboxSafe`) | Patched `clap-wrapper` + Phase-2 zero-C++ Direct C11 AUv2 (`AUCocoaUIBase`, UMP, `0→12` multi-out, `4→2` sidechain) | `auval -strict`, `pluginval` L10 |
| **Audio Unit v3** | macOS & **iOS/iPadOS** (`arm64`) | `.appex` + host `.app` | AppKit `AUViewController` (macOS) & UIKit touch/Retina `BloodAuv3View_iOS` (`iphoneos` & Simulator) | `auval -oop -strict`, iPad & iPhone |
| **LV2 1.18** | macOS, Linux, Windows | `.lv2/` + auto `.ttl` | Direct C11 adapter + out-of-process `ui:CocoaUI`, `ui:X11UI`, & `ui:WindowsUI` (vendored LV2 1.18 headers) | `sord_validate`, `lv2lint -Ewarn`, live Win32 probe |
| **Pro Tools AAX** *(optional BYO-SDK)* | macOS, Windows x64 | `.aaxplugin` + PeTE `PageTables` XML | Direct C++17 adapter (`BLOOD_AAX_SDK_DIR`, 0 vendored Avid files), Metal/CG `NSView` & Direct2D `HWND`, AudioSuite, sidechain, `CLGain` GR meter, Aux Output Stems, `MIDIEffect` | Avid DigiShell (`aaxval` + `aaxh`), macOS & Win64 `aax_mock_host` (0 RT allocs) |
| **Standalone** | macOS, Linux, Windows | Native app + CLI | Native `blood-dsp bundle` (`miniaudio`, CoreMIDI/ALSA/WinMM, headless `--snapshot`/`--bench`/`--drag`/`--file`) | Automated PNG, file-drop & bench suite |
| **AudioWorklet ESM** | Chrome, Firefox, Safari | `*_core.wasm` (0 imports) | HTML5 Canvas2D (`devicePixelRatio`) + `BloodA11yOverlay` ARIA + SAB / `MessagePort` + `rt-blob` | Node v22 + the plugin Playground |
| **WAM 2.0** | WAM 2.0 hosts | Zero-GC `BloodWamProcessor` + `descriptor.json` | Canvas2D + WebAudio worklet | Node syntax & WAM metadata checks |
| **WCLAP32** | Web & `wclap-bridge` | `.wclap.wasm` (0 imports) | Reuses `clap_entry_shim.c` via `wasm-ld` | Freestanding `wasm32` build |

---

## Architecture & Packages

Blood DSP separates strictly pure `caps: []` Blood packages from a quarantined C-ABI entry layer (`blood_dsp_cabi` + auto-generated `<slug>_entry`) and minimal platform shims (`shims/`):

```mermaid
flowchart LR
    Pure["Pure Blood Core (caps: [])\nYour Plugin + blood_dsp_{core,params,midi,synth,plugin,hw,ui,ui_cpu,ui_gpu}"]
    Entry["Quarantined Entry\nblood_dsp_cabi + auto <slug>_entry\n(blood_dsp_v1_*, --rt-prefix)"]
    Native["Native & Mobile Shims\nCLAP · VST3 · AUv2 · AUv3 (macOS/iOS) · LV2\nAAX (BYO-SDK) · Standalone · Metal/CG/D2D/Cairo · NSAccessibility"]
    Web["Web / WASM (0 imports)\nAudioWorklet (SAB + rt-blob) · WAM 2.0 · WCLAP32\nHTML5 Canvas2D + ARIA"]

    Pure --> Entry
    Entry --> Native
    Entry --> Web
```

| Package | Capabilities | Purpose |
| :--- | :--- | :--- |
| **`blood_dsp_core`** | `caps: []` | DSP stdlib over Blood's `pkg/audio`: buffers & alias checks, SVF/ZDF ladder/biquad/Butterworth/Chebyshev/Elliptic/LR crossovers, linear-phase FIR EQ & `DynamicEqBand`, PolyBLEP/BLAMP oscillators, modulation FX (`StereoChorus`, `Flanger`, `Phaser`, `Tremolo`/`Vibrato`, `Ensemble`), dynamics (`Compressor`, `BrickwallLimiter` + 4× true-peak, `GateExpander`, `MultibandDynamics`), `ModLfo`/`AhdsrEnv`/`MultiStageEnv`, analog saturation (`TubeTriode`, `TapeSaturator`, `DiodeClipper`, `Wavefolder`, ADAA1/2), `SamplePlayer`/`GrainEngine`/`PitchShifter`/WSOLA, RT metering (BS.1770 LUFS, 4× True Peak, correlation, `SpectrumAnalyzer`, `OnsetDetector`), BBD + compander, CV/modular utilities, delays, Dattorro/FDN reverbs, HIIR/FIR oversampling, bounded WAV decoder (`audiofile`), FFT/STFT, zero-delay 2,048-tap `CabinetConvolver`, lock-free `rt_sync` (`SpscU64`, `TripleBuffer`, `Snapshot<T>`, `TraceRing`, `ReaperCap`) |
| **`blood_dsp_params`** | `caps: []` | `ParamSpec`/`ParamTable`, atomic dirty-bitmask `ParamStore`, smoothers, zero-alloc unit format/parse, CRC-32 `"BDSP"` & count-tolerant `"BDPB"` state codecs, cross-format presets, `RemoteControlBank`, gesture-coalesced `UndoStack` |
| **`blood_dsp_midi`** | `caps: []` | RT-safe MIDI 1.0 parser, MPE v1.0 dual-zone MCM & Note-Off latching, MIDI 2.0 UMP + `M2-115-U` scaling, unified `MidiNormalizer`, SysEx7/SysEx8/MDS + checksums, `SmfWriter` (`.mid`) |
| **`blood_dsp_synth`** | `caps: []` | Cross-voice SoA `VoiceManager` (Poly/Mono/Legato, MPE, UMP, poly-mod), 2-pass `ModMatrix`, first-class `mod_sources` (`StepModulator`, `RandomMod`, `ModSourceBank`), `.scl`/`.kbm` `TuningTable`, BBT `TransportTracker`, `StepSequencer` |
| **`blood_dsp_plugin`** | `caps: []` | `PluginMeta`, `HardwareTopology`, latency-compensated `SoftBypass`, `Editor` trait & `linear` `EditorHandle` |
| **`blood_dsp_hw`** | `caps: []` | Pure off-RT hardware synth editor engine over mockable `service MidiHardware`: `SysExParamBinding`, 6-byte DIN TX pacer, drag coalescer, echo suppressor, `BulkTransferFsm`, local-authorized `TotalRecallChunk` |
| **`blood_dsp_hw_librarian`** | `[.Clock, .Env, .Fs, .Stdio]` | Desktop persistent patch librarian on first-party `pkg/bsqlite` WAL + `pkg/fuzzy` |
| **`blood_dsp_ui`** | `caps: []` | `Canvas2D` vector API (`BloodDrawCmdV1`), headless `WidgetContext.*_control` interaction layer + [standard widgets](docs/widgets.md) (knobs, menus, envelopes, spectrum, meters, keyboard), `layout` helpers, `UiModel`, `A11yTree` + WCAG 2.1 AA / color-blind palettes |
| **`blood_dsp_ui_cpu`** | `caps: []` | Pure-Blood 32×32 dirty-tile software rasterizer + BGRA PNG encoder |
| **`blood_dsp_ui_gpu`** | `caps: []` | Pure-Blood GPU display-list batcher (128-byte `@repr(C)` `GpuInstance`, Z-ordered `DrawRun`s) paired with the analytical SDF macOS Metal renderer (`shims/ui_native/blood_ui_metal.m`) |
| **`blood_dsp_cabi`** | `caps: []` + `ffi` | Canonical `@repr(C)` `blood_dsp_v1` ABI mirrors, `"BDSP"` stream bridge, event decoder |
| **`blood_dsp_test`** | `[.Stdio]` + `ffi` | Goertzel/FFT/RMS/DC/T60/THD+alias signal measurement helpers, `ClockDriver`, denormal injection & hardware FTZ test scope |

---

## Documentation

### For Plugin Authors
- **[Plugin Authoring & Distribution Guide](docs/plugin-authoring-guide.md)** — Installing the CLI, consuming `.Git` packages, scaffolding zero-FFI plugins, `plugin.json`, `Canvas2D` GUIs, RT linting, multi-format bundling, and iOS AUv3 builds.
<<<<<<< HEAD
- **[Widget Library](docs/widgets.md)** — Every standard widget with a picture, its parameters and a code example.
=======
- **[Pro Tools AAX (BYO-SDK) Guide](docs/aax-pro-tools.md)** — Optional MIT-clean Pro Tools AAX target (`--formats aax`) on macOS & Windows x64 using your local Avid AAX SDK, PeTE `PageTables` XML, DigiShell validation, and PACE signing.
>>>>>>> b342096 (feat(aax): add optional BYO-SDK Pro Tools AAX target (#26))
- **[External Blood DSP Libraries Guide](docs/external-dsp-libraries.md)** — Wrapping third-party `caps: []` Blood DSP crates (`blood-sound`, `bruit`, or internal libraries) inside Blood DSP plugins with verified lifecycle, `AssetPipe`, `SoftBypass`, and `lint-rt` patterns.
- **[API Reference](docs/api-reference.md)** — Source-verified reference for the Blood packages, C-ABI headers, Web JS runtime modules, and `blood-dsp` CLI commands.
- **[Architecture Overview](docs/architecture.md)** — Capability boundaries, 4-layer RT safety, `blood_dsp_v1` C-ABI, format adapters, Metal GPU / cross-OS UI pipeline, Accessibility, and `rt-blob` telemetry.

### For Framework Contributors & Reference Portfolio
- **[Framework Development Guide](docs/framework-development.md)** — Cloning the repository, running the workspace tests, building/installing the reference plugins, launching standalone & WebAssembly demos, and running multi-format validators & release installers.
- **[Portfolio Audio Quality & CPU Benchmark](docs/reports/audio-benchmark.md)** — Reproducible 48 kHz / 128-sample LUFS, True Peak, DC, T60, unity null, MIDI timing, and 16-voice CPU % report across the benchmarked reference plugins.

---

## Framework Comparison

The [cross-framework DSP benchmark](benchmarks/compare/README.md) compares pure-Blood DSP CLAP plugins against pinned **JUCE 8.0.18**, **DPF**, and **iPlug2** builds across 4-band parametric EQ, stereo bus compression, and 2,048-tap zero-delay cabinet convolution (CPU µs, stripped binary size, `alloc_spy` zero-alloc RT verification, and audio parity). The [four-way CLAP adapter benchmark](benchmarks/clap/README.md) isolates CLAP callback overhead vs. Vessel, DPF, and CPLUG, and the [portfolio benchmark](docs/reports/audio-benchmark.md) covers the sound and CPU use of individual Blood DSP plugins.

### Audio Plugin Frameworks

| Dimension | **Blood DSP** | **JUCE 9** | **DPF** | **iPlug2** | **CPLUG** | **NIH-plug** | **Clack** |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Language** | **Blood** | C++17 | C++11/17 | C++17 | C99 | Rust | Rust |
| **License** | **MIT** | AGPLv3 / Paid | ISC | zlib-like | MIT / PD | ISC *(VST3 GPLv3)* | MIT / Apache-2.0 |
| **CLAP / VST3 / AUv2 / AUv3 / LV2 / AAX** | **All 6** (incl. iOS AUv3, auto LV2 `.ttl`, & opt-in BYO-SDK AAX) | VST3, AUv2, AUv3, LV2, AAX (BYO) | CLAP, VST3, AUv2, LV2 | CLAP, VST3, AUv2, AUv3, AAX (BYO) | CLAP, VST3, AUv2 | CLAP, VST3 | CLAP only |
| **Web (AudioWorklet / WAM 2.0 / WCLAP32)** | **All 3** (0-import bare WASM) | Experimental Emscripten | Experimental Emscripten | WAM v1 (Emscripten) | No | No | No |
| **RT Safety** | **4-Layer:** `needs {}`, `linear`/`ReaperCap`, `@budget(0)`, lint + FTZ | Manual C++ | Manual C++ | Manual C++ | Manual C99 | Runtime assert + FTZ | 3-way type split |
| **MIDI 1.0 / MPE / 2.0 UMP / SysEx HW** | **All built-in** (+ mockable `MidiHardware`) | MIDI 1 + MPE + partial UMP | MIDI 1 only | MIDI 1 + MPE | MIDI 1 + partial expr | MIDI 1 + poly-mod | Raw CLAP |
| **GUI Stack** | **Metal GPU / CG / Direct2D / Cairo / HTML5 Canvas2D** + `NSAccessibility`/ARIA | Retained `Component` + WebView | OpenGL / NanoVG | NanoVG / Skia / WebView | BYO | `baseview` + GL | BYO |

### Web Audio & WASM Packaging

| Dimension | **Blood DSP (`wasm` / `wam2` / `wclap`)** | **FAUST `faustwasm`** | **Cmajor WASM** | **iPlug2 WAM** |
| :--- | :--- | :--- | :--- | :--- |
| **Toolchain** | Bare `blood --target wasm32-unknown` (**0 Emscripten**) | `faust` → C++/WASM | `cmaj` compiler | Emscripten C++ |
| **WASM Imports** | **0 imports** | Minimal JS glue | JS host runtime | Emscripten runtime |
| **Transport** | Auto `SharedArrayBuffer` seqlock (`8 KB rt-blob`) + `MessagePort` fallback | `AudioWorklet` / `MessagePort` | `AudioWorklet` | SAB (WAM1) |
| **Browser UI** | Same pure-Blood `Canvas2D` stream → HTML5 Canvas2D + ARIA mirror | Auto HTML sliders | WebView | Emscripten Canvas/WebGL |

---

## Framework Development

Want to contribute to Blood DSP itself, build the reference plugins, or run the interactive browser playground locally? Clone this repository and see the **[Framework Development Guide](docs/framework-development.md)** (`just build`, `just test`, `just run bloody`, `just web-demo`, `just validate`).

For historical pre-build architecture design documents and primary-source format/MIDI/Blood probes, see the archived [Master Architecture Plan](docs/plans/00-blood-dsp-master-plan.md) and [Research Archive](docs/research/README.md).

---

## License

Blood DSP is licensed under the **[MIT License](LICENSE)**. All upstream format headers and companion SDKs carry compatible permissive licenses (MIT, Apache-2.0, ISC, BSD-3-Clause).
