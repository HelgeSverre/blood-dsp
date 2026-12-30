# Plugin Authoring & Distribution Guide

This guide walks through building, testing, validating, and distributing an audio plugin with Blood DSP, as well as consuming Blood DSP packages from an external Blood repository.

## 1. Prerequisites

Blood DSP targets **Blood `0.0.26`** and **Clang 22** (or Clang 23.1.8+; avoid Clang 23.1.1 due to an upstream loop-vectorization miscompile).

Verify your environment with the built-in preflight check:

```sh
python3 tools/blood_dsp_cli.py doctor
```

Required tools for full native + web builds:
- `blood` (`0.0.26`), `BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang`
- `wasm-ld` (for `wasm32-unknown` / WAM 2.0 / WCLAP32)
- `cmake`, `ninja`, `python3`, `node` (v18+ / v22)
- Optional validators: `clap-validator`, `pluginval`, `auval` (macOS), `sord_validate`, `lv2lint`

---

## 2. Scaffold a Zero-FFI Plugin

Use `blood-dsp new` to generate a self-contained, strictly pure (`caps: []`) plugin package with zero FFI boilerplate:

```sh
python3 tools/blood_dsp_cli.py new blood-drive \
  --archetype fx \
  --dir /tmp/my-plugins
```

Available archetypes:
- `fx` — `2→2` stereo audio effect (`aufx` / `AudioEffect`)
- `synth` — `0→2` polyphonic/monophonic instrument (`aumu` / `Instrument|Synth`)
- `midi-fx` — `0→0` sample-accurate MIDI note effect (`aumi` / `MIDI`)

This creates three files:
- `package.blood` — pure `caps: []` manifest depending on `blood_dsp_core` and `blood_dsp_params`
- `plugin.json` — single source of truth for plugin metadata, bus layout, parameters, and format IDs
- `<slug>.blood` — pure Blood `Shared`/`Audio` structs and RT-safe DSP functions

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
        store: .Some(move st),
        last_gen: 0u64,
        sample_rate: 48000.0,
        drive: 2.5f32,
        mix: 1.0f32,
        scratch_l: Vec.filled<f32>(4096u64, 0.0f32),
        scratch_r: Vec.filled<f32>(4096u64, 0.0f32),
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

When you run `blood-dsp bundle`, `tools/gen_entry_blood.py` automatically detects your `Shared`/`Audio` types, `create_pair`, `prepare`, `reset`, `set_param`, `process_stereo` (or `render_stereo` / `process_sample`), `note_on`/`note_off`, optional `encode_state_payload`/`decode_state_payload`, and optional GUI hooks, and generates a temporary `<slug>_entry` package with all `@export("blood_dsp_v1_*")` symbols.

---

## 3. Configuring `plugin.json`

`plugin.json` drives C profile header generation (`build/gen/<slug>_profile.h`), LV2 Turtle (`manifest.ttl`, `<slug>.ttl`), VST3 `moduleinfo.json`, AUv2/AUv3 `Info.plist`, WAM 2.0 `descriptor.json`, and Web ARIA metadata (`tools/gen_plugin_meta.py`):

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

### Advanced Manifest Features
- **Multi-plugin suites:** Replace top-level `id`/`params` with a `"plugins": [ ... ]` array (see `examples/pathogen_suite_entry/plugin.json`) to bundle multiple instruments/effects in one binary.
- **External / generated parameter tables:** Set `"params_include": "params.json"` or `"params_generator": "python3 tools/gen_rack_tables.py"` and verify drift with `python3 tools/gen_plugin_meta.py --manifest <path> --check`.
- **Stepped / discrete / bypass parameters:** Add `"stepped": true`, `"scale": "log" | "power" | "stepped" | "toggle" | "enum"`, `"is_bypass": true`, or `"presets": [...]` for CLAP preset discovery.
- **Apple FourCC rule:** `auv2_manufacturer` must be 4 ASCII characters with at least one uppercase letter.

---

## 4. Adding a Tier-2 `Canvas2D` GUI

To give your plugin a 2× Retina GUI across macOS (Metal GPU default, CoreGraphics fallback), iOS AUv3, Windows (Direct2D), Linux (Cairo/Pango), and Web (HTML5 Canvas2D):

1. Depend on `blood_dsp_ui` in `package.blood`.
2. Build draw commands inside a pure function using `blood_dsp_ui.canvas.Canvas2D` (rounded rects, gradients, circles, arcs, Bezier paths, shadows, transforms, opacity layers, tiled patterns, embedded OFL fonts, `measure_text`) and widgets in `blood_dsp_ui.widgets` (`draw_panel`, `draw_rotary_knob`, `draw_slider`, `draw_peak_meter`, `draw_piano_keybed`, `TextFieldState`, etc.).
3. Handle pointer events (`PTR_DOWN`, `PTR_DRAG`, `PTR_UP`, `PTR_MOVE`, `PTR_SCROLL`, `PTR_RIGHT_DOWN`, `PTR_DOUBLE_CLICK`, `PTR_LEAVE`) and optional keyboard events (`KEY_CHAR`, `KEY_TAB`, `KEY_ESCAPE`, etc.).
4. Use `blood_dsp_params.undo.UndoStack` for gesture-coalesced `Cmd+Z` / `Cmd+Shift+Z` undo/redo and `blood_dsp_params.state.encode_params_and_blob` / `decode_params_and_blob` (`"BDPB"`) for count-tolerant state recall.
5. For real-time scopes, meters, or step highlights in split-memory hosts (such as Web `AudioWorklet`), export `blood_dsp_v1_gui_get_rt_blob` / `blood_dsp_v1_gui_set_rt_blob` (up to `BLOOD_RT_BLOB_MAX_BYTES = 8192` bytes, see `examples/rack/rack.blood`).

See `examples/bloody/ui.blood`, `examples/awakth/ui.blood`, and `examples/rack/ui.blood` for complete reference GUIs.

---

## 5. Bundle, Test, Benchmark & Validate

### Bundle All Formats in One Command

```sh
python3 tools/blood_dsp_cli.py bundle /tmp/my-plugins/blood_drive \
  --formats direct-vst3,direct-auv2,lv2,wasm,wam2,wclap,standalone \
  --out-dir /tmp/out
```

Or build the full 9-bundle workspace portfolio:

```sh
just build && just build-web
just install
```

### Real-Time Safety, Unit Tests & Audio Benchmarks

```sh
# Static RT-safety lint across all pure packages
python3 tools/lint_rt.py --self-test && python3 tools/lint_rt.py

# Release unit + @budget(max_heap_allocs: 0) tests
BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang blood test --release

# Sanitizers & VM fuzzer
just sanitizers
just fuzz 5s

# Reproducible LUFS / True-Peak / DC / T60 / 16-voice CPU benchmark
python3 tools/blood_dsp_cli.py bench --markdown docs/reports/audio-benchmark.md
```

### Headless UI Verification & Benchmarking

Every standalone Canvas2D binary supports deterministic headless CLI replay (useful in CI and screenshot regression checks):

```sh
# Render a 2x Retina Metal GPU screenshot after a MIDI note + 350 ms offline DSP
output/blood_dsp_bloody_standalone --note 60,110 --audio 350 --snapshot /tmp/bloody.png

# Benchmark Metal GPU vs CoreGraphics fallback
output/blood_dsp_rack_standalone --bench
BLOOD_UI_BACKEND=cg output/blood_dsp_rack_standalone --bench

# Capture screenshots for all 9 GUI plugins
python3 tools/blood_dsp_cli.py screenshots --out /tmp/shots
```

### Multi-Format Validation

```sh
# Validate CLAP, VST3 (pluginval L10), AUv2 (auval -strict), and LV2 (sord_validate + lv2lint)
just validate

# Cross-compile real iOS/iPadOS arm64 AUv3 (.appex + host .app)
python3 tools/blood_dsp_cli.py auv3 --ios \
  --name Bloody --slug bloody --rt-prefix bloodbdy \
  --manifest examples/bloody/plugin.json --subtype Bldy

# Build macOS release installers (.tar.gz, .pkg, .dmg)
python3 tools/blood_dsp_cli.py package --installer pkg --out-dir output/dist
python3 tools/blood_dsp_cli.py package --installer dmg --out-dir output/dist
```

---

## 6. Distributing & Consuming Blood DSP Packages

Blood `0.0.26` distributes external libraries via **Git repository dependencies** pinned by tag/rev and BLAKE3-verified in `package.lock` (there is no separate central third-party package registry yet; `.Blood` is reserved for Blood's first-party stdlib packages).

All 12 framework packages under `packages/` have clean `version: "0.1.0"` manifests with zero local `.Path` runtime dependencies, so external Blood projects can depend on any subset directly from a tagged Git release:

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

Then resolve, lock (generating `package.lock` with BLAKE3 hashes for all transitive workspace dependencies including Blood's `pkg/audio`), and check:

```sh
blood pkg lock
BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang blood check
```

> **Note on Blood strict direct dependencies:** Blood `0.0.26` requires listing every package whose namespace you reference directly in your own `deps` list (for example, if your code calls both `blood_dsp_core.filters.*` and `blood_dsp_params.spec.*`, declare `Dep` entries for both). Transitive dependencies (such as `audio` from `blood_dsp_core`) are fetched and locked automatically by `blood pkg lock`.
>
> **Note on `blood_dsp_hw_librarian` and `blood_dsp_test`:** Unlike the 10 strictly `caps: []` runtime packages, `blood_dsp_hw_librarian` declares `caps: [.Clock, .Env, .Fs, .Stdio]` (for `bsqlite`) and `blood_dsp_test` declares `caps: [.Stdio]` + `ffi` (for `ftz_guard.c`). To use `blood_dsp_test` from a `caps: []` plugin package, add `test_caps: [.Stdio]` and put it in `test_deps` with `caps: [.Stdio], allow_ffi: true`.
