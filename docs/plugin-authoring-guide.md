# Plugin Authoring & Distribution Guide

This guide covers building, testing, linting, and bundling your own audio plugin with **Blood DSP** — without cloning the Blood DSP repository.

*(Looking to contribute to Blood DSP itself or build the 9 reference plugins? See the **[Framework Development Guide](framework-development.md)** instead.)*

---

## 1. Prerequisites & Installation

Blood DSP targets **[Blood `0.0.26`](https://github.com/anomalyco/blood)** and **Clang 22** (or Clang 23.1.8+; on Linux, system Clang 18+ works for native C shims; avoid **Clang 23.1.1** due to an upstream LLVM loop-vectorization miscompile).

### Platform Toolchain Dependencies

**macOS (Homebrew):**
```sh
brew install llvm@22 lld lv2 sord node
export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang
```

**Linux (Ubuntu 24.04 / Debian):**
```sh
sudo apt-get update && sudo apt-get install -y \
  clang lld pkg-config python3 nodejs \
  libx11-dev libxext-dev libcairo2-dev libpango1.0-dev lv2-dev sordi
```

**Windows (PowerShell):**
```powershell
winget install Python.Python.3.12 OpenJS.NodeJS.LTS LLVM.LLVM
# Plus Visual Studio Build Tools (Desktop development with C++) for Direct2D/DirectWrite native shims
```

*(Optional format validators: `clap-validator`, `pluginval`, `lv2lint`, plus macOS `auval` included with Xcode Command Line Tools.)*

### Install the `blood-dsp` CLI & SDK

Install the `blood-dsp` CLI, C/ObjC/C++/JS format shims, and SDK packages into `~/.blood-dsp` with a launcher in `~/.local/bin` — no git clone required:

```sh
# macOS / Linux
curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh

# Windows (PowerShell)
irm https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.ps1 | iex
```

*(Update anytime with `blood-dsp update`, pin a specific tag with `--version v0.1.0` / `-Version v0.1.0`, or uninstall with `--uninstall` / `-Uninstall`.)*

Verify your environment:

```sh
blood-dsp --version
blood-dsp doctor
```

---

## 2. Create a Zero-FFI Plugin

Use `blood-dsp new` to scaffold a standalone, strictly pure (`caps: []`) plugin with starter unit tests and zero hand-written FFI (pass `--gui` to also include a starter `Canvas2D` GUI wired to `ParamStore` and `UndoStack`):

```sh
blood-dsp new blood-drive --archetype fx --gui
cd blood_drive
```

Available archetypes:
- `fx` — `2→2` stereo audio effect (`aufx` / `Fx|Tools`)
- `synth` — `0→2` synthesizer (`aumu` / `Instrument|Synth`)
- `midi-fx` — `0→0` sample-accurate MIDI note effect (`aumi` / `note-effect`)
- `hw-editor` — `0→2` hardware synth editor with MIDI CC/SysEx output + audio preview (`aumu`)

`blood-dsp new` creates:
- `package.blood` — pure `caps: []` manifest with `.Git` dependencies on Blood DSP packages (defaults to `tag: "v0.1.0"`; override with `--sdk-tag` / `--sdk-branch`)
- `plugin.json` — single source of truth for plugin metadata, bus layout, parameters, GUI size, and format IDs
- `<slug>.blood` — pure Blood `Shared`/`Audio` structs and RT-safe DSP functions
- `<slug>_tests.blood` — ready-to-run unit tests covering parameter bounds, DSP/MIDI processing, and (with `--gui`) Canvas2D rendering, drag gestures, and `Cmd/Ctrl+Z` undo/redo
- `ui.blood` *(with `--gui`)* — starter Tier-2 `Canvas2D` panel with interactive rotary knobs and `UndoStack` wired to `Cmd/Ctrl+Z` / `Cmd/Ctrl+Shift+Z` / `Ctrl+Y` (`gui_key`)

Lock dependencies, run unit tests, and run the Layer-4 static RT-safety linter:

```sh
blood pkg lock
blood-dsp test
blood-dsp lint-rt .
```

### Anatomy of a Pure Blood Plugin

```blood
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

pub linear struct BloodDriveShared {
    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>
}

pub linear struct BloodDriveAudio {
    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>
    pub last_gen: u64
    pub sample_rate: f64
    pub drive: f32
    pub mix: f32
    pub scratch_l: Vec<f32>
    pub scratch_r: Vec<f32>
}

pub fn create_pair() -> (BloodDriveShared, BloodDriveAudio) {
    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())
    let i = 0u32
    while i < PARAM_COUNT {
        let spec = param_spec_of(i)
        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()
        store.set_normalized_from(i.to_u64(), norm, .StateRestore)
        i = i + 1u32
    }
    let st = std.sync.Shared.new(move store)
    let sh = BloodDriveShared { store: std.sync.Shared.share(st) }
    let au = BloodDriveAudio {
        store: .Some(move st)
        last_gen: 0u64
        sample_rate: 48000.0
        drive: 2.5f32
        mix: 1.0f32
        scratch_l: Vec.filled<f32>(4096u64, 0.0f32)
        scratch_r: Vec.filled<f32>(4096u64, 0.0f32)
    }
    (move sh, move au)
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

When you run `blood-dsp bundle`, the CLI inspects your `plugin.json` and pure Blood types (`create_pair`, `prepare`, `reset`, `set_param`, `process_stereo` / `render_stereo` / `process_sample`, `note_on`/`note_off`, optional `encode_state_payload`/`decode_state_payload`, and optional GUI hooks) and synthesizes a temporary C-ABI entry crate exporting all `blood_dsp_v1_*` symbols. Pass `--emit-entry` to `blood-dsp new` only if you want to customize the FFI entry file yourself.

---

## 3. Using Blood DSP Packages in an Existing Blood Project

If you only want Blood DSP's pure Blood libraries (DSP primitives, filters, synth voice manager, MIDI/MPE/UMP/SysEx codecs, parameters, or Canvas2D UI) inside your own Blood project, add `.Git` dependencies directly in `package.blood` — the `blood-dsp` CLI is completely optional until you want to bundle DAW plugins:

```blood
// your-plugin/package.blood
Package {
    name: "my_synth"
    version: "0.1.0"
    caps: []
    deps: [
        Dep {
            name: "blood_dsp_core"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.1.0"
                path: "packages/blood_dsp_core"
            }
        }
        Dep {
            name: "blood_dsp_params"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.1.0"
                path: "packages/blood_dsp_params"
            }
        }
        Dep {
            name: "blood_dsp_synth"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.1.0"
                path: "packages/blood_dsp_synth"
            }
        }
        Dep {
            name: "blood_dsp_ui"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.1.0"
                path: "packages/blood_dsp_ui"
            }
        }
    ]
}
```

Resolve and pin BLAKE3 hashes in `package.lock`, then check and test:

```sh
blood pkg lock
blood check
blood test --release
```

> **Strict direct dependencies:** Blood `0.0.26` requires declaring every package whose namespace you reference directly in `deps` (e.g., if your code calls both `blood_dsp_core.*` and `blood_dsp_params.*`, list both). Transitive dependencies (such as Blood's first-party `audio` package) are fetched and locked automatically by `blood pkg lock`.
>
> **Using `blood_dsp_test` from a `caps: []` package:** `blood_dsp_test` declares `caps: [.Stdio]` + `ffi` (for hardware FTZ test scopes). Add `test_caps: [.Stdio]` to your `Package` and place `blood_dsp_test` in `test_deps` with `caps: [.Stdio], allow_ffi: true`:
> ```blood
> test_caps: [.Stdio]
> test_deps: [
>     Dep {
>         name: "blood_dsp_test"
>         source: .Git {
>             url: "https://github.com/HelgeSverre/blood-dsp.git"
>             tag: "v0.1.0"
>             path: "packages/blood_dsp_test"
>         }
>         caps: [.Stdio]
>         allow_ffi: true
>     }
> ]
> ```
>
> **Using `blood_dsp_hw_librarian`:** Unlike the 10 strictly `caps: []` runtime packages, `blood_dsp_hw_librarian` declares `caps: [.Clock, .Env, .Fs, .Stdio]` for desktop `pkg/bsqlite` WAL patch storage.

---

## 4. Configuring `plugin.json`

`plugin.json` drives C profile header generation, LV2 Turtle (`manifest.ttl`, `<slug>.ttl`), VST3 `moduleinfo.json`, AUv2/AUv3 `Info.plist`, WAM 2.0 `descriptor.json`, and Web ARIA metadata:

```json
{
  "vendor": "Your Studio",
  "url": "https://example.com/blood-drive",
  "email": "mailto:dev@example.com",
  "license": "https://spdx.org/licenses/MIT",
  "project_uri": "https://example.com/projects/blood-drive",
  "project_name": "BloodDrive",
  "version": "0.1.0",
  "auv2_manufacturer": "BlDs",
  "id": "com.example.blood-drive",
  "name": "BloodDrive",
  "desc": "Stereo soft-clipping saturator written in Blood",
  "vst3_features": "Fx|Distortion",
  "vst3_cid": [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16],
  "auv2_type": "aufx",
  "auv2_subt": "BDrv",
  "in_buses":  [{ "id": 0, "symbol": "in",  "name": "Main Input",  "channels": 2, "is_main": true }],
  "out_buses": [{ "id": 0, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": true }],
  "has_note_in": false,
  "has_note_out": false,
  "clap_features": ["audio-effect", "distortion", "stereo"],
  "lv2_uri": "https://example.com/plugins/blood-drive",
  "lv2_class": "lv2:DistortionPlugin",
  "params": [
    { "id": 0, "symbol": "drive", "name": "Drive", "module": "Stage",  "min": 1.0, "max": 12.0,  "default": 2.5 },
    { "id": 1, "symbol": "mix",   "name": "Mix",   "module": "Output", "min": 0.0, "max": 100.0, "default": 100.0, "units": "%" }
  ]
}
```

### Advanced Manifest Options
- **Multi-plugin suites:** Replace top-level `id`/`params` with `"plugins": [ ... ]` to bundle multiple instruments/effects in one binary.
- **Stepped / discrete / bypass parameters:** Add `"stepped": true`, `"scale": "log" | "power" | "stepped" | "toggle" | "enum"`, `"is_bypass": true`, or `"presets": [...]` for CLAP preset discovery.
- **Apple FourCC rule:** `auv2_manufacturer` and `auv2_subt` must be 4 ASCII characters with at least one uppercase letter.

---

## 5. Adding a Tier-2 `Canvas2D` GUI

To give your plugin a 2× Retina GUI across macOS (Metal GPU default, CoreGraphics fallback), iOS AUv3, Windows (Direct2D), Linux (Cairo/Pango), and Web (HTML5 Canvas2D):

1. Add `blood_dsp_ui` to `deps` in `package.blood`.
2. Build draw commands inside a pure function using `blood_dsp_ui.canvas.Canvas2D` (rounded rects, gradients, circles, arcs, Bezier paths, shadows, transforms, opacity layers, tiled patterns, embedded OFL fonts, `measure_text`) and widgets in `blood_dsp_ui.widgets` (`draw_panel`, `draw_rotary_knob`, `draw_slider`, `draw_peak_meter`, `draw_piano_keybed`, `TextFieldState`, etc.).
3. Handle pointer events (`PTR_DOWN`, `PTR_DRAG`, `PTR_UP`, `PTR_MOVE`, `PTR_SCROLL`, `PTR_RIGHT_DOWN`, `PTR_DOUBLE_CLICK`, `PTR_LEAVE`) and optional keyboard events (`KEY_CHAR`, `KEY_TAB`, `KEY_ESCAPE`, etc.).
4. Use `blood_dsp_params.undo.UndoStack` for gesture-coalesced `Cmd+Z` / `Cmd+Shift+Z` undo/redo and `blood_dsp_params.state.encode_params_and_blob` / `decode_params_and_blob` (`"BDPB"`) for count-tolerant state recall.
5. For real-time scopes, meters, or step highlights in split-memory hosts (such as Web `AudioWorklet`), export `blood_dsp_v1_gui_get_rt_blob` / `blood_dsp_v1_gui_set_rt_blob` (up to `BLOOD_RT_BLOB_MAX_BYTES = 8192` bytes).
6. Pass `--has-gui` to `blood-dsp bundle` (or set `"has_gui": true` in `plugin.json`).

### Images and custom fonts

List bitmap artwork and fonts under `"assets"` in `plugin.json`, relative to that file. They are compiled into the plugin binary, so nothing has to ship next to it:

```json
"assets": ["assets/panel.png", "assets/knob-strip.png", "assets/label.ttf"]
```

Register each asset every frame under the name listed there, then draw it. Registration is cheap: backends decode an asset once and skip unchanged names.

```blood
c.register_image(0u32, "assets/panel.png")
c.register_font(blood_dsp_ui.canvas.FONT_USER_0, "assets/label.ttf")

// Whole image stretched into a rect; white tint leaves it unchanged
c.draw_image(0u32, blood_dsp_ui.scene.Rect.new(0.0f32, 0.0f32, 640.0f32, 360.0f32), white)

// Images follow the current transform, clip and opacity
c.save()
c.translate(320.0f32, 180.0f32)
c.rotate(angle)
c.draw_image(1u32, blood_dsp_ui.scene.Rect.new(-32.0f32, -32.0f32, 64.0f32, 64.0f32), white)
c.restore()
```

- **Slots:** `0..IMAGE_MAX_SLOTS` (64). Formats: PNG everywhere, JPEG everywhere except Linux.
- **Tint:** multiplies the image. Its alpha fades the image; a coloured tint over a white mask prints the mask in that colour.
- **Sprite sheets:** `draw_image_region(slot, rect, u0, v0, u1, v1, tint, flags)` takes a normalized source rect. Pass `IMAGE_NEAREST` in `flags` for pixel art.
- **Sizes:** the canvas does not report image dimensions, so pass the destination size you want.
- **Web:** the runtime fetches the same names relative to `assetBaseUrl` (a `BloodCanvas2DHost` option), so serve the asset files next to the page.
- **Lookup order:** embedded asset, then file path, then `$BLOOD_DSP_ASSET_DIR/<name>`.
- **Fonts:** embedded font assets load on macOS, iOS and Windows (Windows 10 1703 or later). On Linux and web a `register_font` name is still a font family name.

`examples/reverberb` is a full editor built this way.

---

## 6. Bundle, Test & Validate Your Plugin

### Bundle All Target Formats

```sh
# macOS default:   clap,vst3,auv2,lv2,wasm,wam2,wclap,standalone
# Linux default:   clap,vst3,lv2,wasm,wam2,wclap,standalone
# Windows default: clap,vst3,wasm,wam2,wclap,standalone
blood-dsp bundle . --out-dir dist
```

Select specific formats with `--formats` (`vst3` and `auv2`/`au` are aliases for `direct-vst3` and `direct-auv2`):

```sh
# Native desktop formats only (macOS)
blood-dsp bundle . --formats clap,vst3,auv2,lv2,standalone --out-dir dist

# Web formats only (macOS or Linux)
blood-dsp bundle . --formats wasm,wam2,wclap --out-dir dist
```

### Real-Time Safety, Unit Tests & Sanitizers

```sh
# Static RT-safety lint on your plugin package
blood-dsp lint-rt .

# Release unit + @budget(max_heap_allocs: 0) tests
blood-dsp test

# Run AddressSanitizer, ThreadSanitizer, and UBSan on your plugin tests
blood-dsp test --sanitizers
```

### Install Locally, Validate & Preview in the Browser

```sh
# Run installed host conformance validators (clap-validator, pluginval L10, sord_validate, AUv2 plist/auval)
blood-dsp validate ./dist

# Install .clap / .vst3 / .component / .lv2 into your user DAW plugin directories
blood-dsp install ./dist

# Serve an interactive COOP/COEP WebAssembly AudioWorklet + Canvas2D + ARIA preview
blood-dsp preview --web ./dist
```

### Headless Standalone Verification (macOS)

Every standalone Canvas2D binary built by `blood-dsp bundle` supports deterministic headless CLI replay (useful in CI and visual regression checks):

```sh
# Render a 2x Retina Metal GPU screenshot after a MIDI note + 350 ms offline DSP
./dist/BloodDrive_standalone --note 60,110 --audio 350 --snapshot /tmp/blood_drive.png

# Benchmark Metal GPU vs CoreGraphics fallback
./dist/BloodDrive_standalone --bench
BLOOD_UI_BACKEND=cg ./dist/BloodDrive_standalone --bench
```

### iOS / iPadOS `arm64` AUv3 Cross-Compilation (macOS + Xcode)

```sh
blood-dsp auv3 --ios \
  --name BloodDrive --slug blood_drive \
  --rt-prefix bloodbdrv \
  --manifest ./plugin.json \
  --subtype BDrv \
  --sdk iphoneos \
  --out-dir dist/ios
```

Pass `--sdk iphonesimulator` to build an interactive iPad/iPhone Simulator `.app` + `.appex` host bundle.
