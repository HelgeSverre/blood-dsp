# Plugin Authoring & Distribution Guide

This guide covers building, testing, linting, and bundling your own audio plugin with **Blood DSP** — without cloning the Blood DSP repository.

*(Looking to contribute to Blood DSP itself or build the reference plugins? See the **[Framework Development Guide](framework-development.md)** instead.)*

---

## 1. Prerequisites & Installation

Blood DSP targets **[Blood `0.0.28`](https://github.com/anomalyco/blood)** and **Clang 22** (or Clang 23.1.8+; on Linux, system Clang 18+ works for native C shims; avoid **Clang 23.1.1** due to an upstream LLVM loop-vectorization miscompile).

### Platform Toolchain Dependencies

**macOS (Homebrew):**
```sh
brew install llvm@22 lld lv2 sord node
export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang
```

**Linux (Ubuntu 24.04+ / Debian):**
```sh
sudo apt-get update && sudo apt-get install -y \
  git curl clang lld pkg-config nodejs \
  libx11-dev libxext-dev libcairo2-dev libpango1.0-dev lv2-dev sordi
```

**Windows (PowerShell):**
```powershell
winget install Git.Git LLVM.LLVM OpenJS.NodeJS.LTS
# Plus Visual Studio Build Tools (Desktop development with C++) for Direct2D/DirectWrite native shims
# Note: Blood 0.0.28 uses clang.exe for BLOOD_CC (auto-discovered by blood-dsp); cl.exe is used for C/C++ shims.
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

Both scripts install the v0.3.0 native CLI and SDK by default, check the archive against the release checksum and verify the embedded version before replacing an installation. New projects pin their SDK dependencies to the installed tag. Native releases start at v0.3.0.

Use `blood-dsp update --version v0.3.0` to select a release. For a source build, select `--version main` in the shell installer or `-Version main` in PowerShell. To uninstall, rerun the installer with `--uninstall` or `-Uninstall`.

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
- `midi-fx` — `0→0` sample-accurate MIDI note effect (`aumi` / `note-effect`). VST3 has no note-effect kind, so the VST3 build is listed as `Instrument` with one silent stereo output (Ableton Live refuses a VST3 without an audio output); route its note output to another track or MIDI port in the host
- `hw-editor` — `0→2` hardware synth editor with MIDI CC/SysEx output + audio preview (`aumu`)

`blood-dsp new` creates:
- `package.blood` — pure `caps: []` manifest with `.Git` dependencies on Blood DSP packages (tracks the installed SDK's `.sdk-ref` by default; override with `--sdk-tag` / `--sdk-branch`)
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

When you run `blood-dsp bundle`, the CLI inspects your `plugin.json` and pure Blood types (`create_pair`, `prepare`, `reset`, `set_param`, `process_stereo` / `process_stereo_sc` / `render_stereo` / `process_sample`, `note_on`/`note_off`, optional `encode_state_payload`/`decode_state_payload`, and optional GUI hooks including `gui_file`) and synthesizes a temporary C-ABI entry crate exporting all `blood_dsp_v1_*` symbols. Pass `--emit-entry` to `blood-dsp new` only if you want to customize the FFI entry file yourself.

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
        Dep {
            name: "blood_dsp_synth"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.3.0"
                path: "packages/blood_dsp_synth"
            }
        }
        Dep {
            name: "blood_dsp_ui"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.3.0"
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

> **Strict direct dependencies:** Blood `0.0.28` requires declaring every package whose namespace you reference directly in `deps` (e.g., if your code calls both `blood_dsp_core.*` and `blood_dsp_params.*`, list both). Transitive dependencies (such as Blood's first-party `audio` package) are fetched and locked automatically by `blood pkg lock`.
>
> **Using `blood_dsp_test` from a `caps: []` package:** `blood_dsp_test` declares `caps: [.Stdio]` + `ffi` (for hardware FTZ test scopes). Add `test_caps: [.Stdio]` to your `Package` and place `blood_dsp_test` in `test_deps` with `caps: [.Stdio], allow_ffi: true`:
> ```blood
> test_caps: [.Stdio]
> test_deps: [
>     Dep {
>         name: "blood_dsp_test"
>         source: .Git {
>             url: "https://github.com/HelgeSverre/blood-dsp.git"
>             tag: "v0.3.0"
>             path: "packages/blood_dsp_test"
>         }
>         caps: [.Stdio]
>         allow_ffi: true
>     }
> ]
> ```
>
> **Using `blood_dsp_hw_librarian`:** Unlike the 10 strictly `caps: []` runtime packages, `blood_dsp_hw_librarian` declares `caps: [.Clock, .Env, .Fs, .Stdio]` for desktop `pkg/bsqlite` WAL patch storage.

### Wrapping External Blood DSP Libraries

If you already have DSP code in a standalone pure-Blood (`caps: []`) crate — such as a third-party synth/FX library or an internal audio engine — you can wire it straight into a zero-FFI Blood DSP plugin without modifying the external crate's API. See **[Wrapping External Blood DSP Libraries](external-dsp-libraries.md)** for `.Path` / `.Git` manifest setup, `blood pkg lock` + `blood-dsp lint-rt` auditing across both crates, adapting mono `f64`, stereo, and slice-based `process_block` kernels, off-thread `AssetPipe` + `ReaperCap` handoff, and `SoftBypass` latency alignment.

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
- **Sidechain bus and file input:** a second `in_buses` entry with `"is_sidechain": true`, and `"file_types": ["wav"]`; see section 5.
- **Apple FourCC rule:** `auv2_manufacturer` and `auv2_subt` must be 4 ASCII characters with at least one uppercase letter.
- **Pro Tools AAX overrides:** Add an optional `"aax"` block (`manufacturer`, `product`, `category`, `audiosuite`, `gr_meter`, `stem_ids`) to customize AAX IDs and features; see the **[Pro Tools AAX Guide](aax-pro-tools.md)**.

---

## 5. Adding a Tier-2 `Canvas2D` GUI

To give your plugin a 2× Retina GUI across macOS (Metal GPU default, CoreGraphics fallback), iOS AUv3, Windows (Direct2D), Linux (Cairo/Pango), and Web (HTML5 Canvas2D):

1. Add `blood_dsp_ui` to `deps` in `package.blood`.
2. Build draw commands inside a pure function using `blood_dsp_ui.canvas.Canvas2D` (rounded rects, gradients, circles, arcs, Bezier paths, shadows, transforms, opacity layers, tiled patterns, embedded OFL fonts, `measure_text`) and the ready-made controls and displays of the [Widget Library](widgets.md), which `blood-dsp new --gui` starts with. To draw your own controls, use the `*_control` functions of `blood_dsp_ui.canvas_widgets`.
3. Handle pointer events (`PTR_DOWN`, `PTR_DRAG`, `PTR_UP`, `PTR_MOVE`, `PTR_SCROLL`, `PTR_RIGHT_DOWN`, `PTR_DOUBLE_CLICK`, `PTR_LEAVE`) and optional keyboard events (`KEY_CHAR`, `KEY_TAB`, `KEY_ESCAPE`, etc.).
4. Use `blood_dsp_params.undo.UndoStack` for gesture-coalesced `Cmd+Z` / `Cmd+Shift+Z` undo/redo and `blood_dsp_params.state.encode_params_and_blob` / `decode_params_and_blob` (`"BDPB"`) for count-tolerant state recall.
5. For real-time scopes, meters, or step highlights in split-memory hosts (such as Web `AudioWorklet`), define `Shared.pack_rt_blob(mut s, mut out: Vec<u8>)` and `Shared.apply_rt_blob(mut s, data: [u8]) -> bool`: `blood-dsp gen-entry` turns them into `blood_dsp_v1_gui_get_rt_blob` / `blood_dsp_v1_gui_set_rt_blob` (up to `BLOOD_RT_BLOB_MAX_BYTES = 8192` bytes; a `pub const RT_BLOB_BYTES: u64` in the plugin sets the buffer capacity). `examples/biopsy` uses them.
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
- **Fonts:** embedded font files load on every platform (Windows 10 1703 or later). The web runtime shows a fallback font until the file has arrived. A name that is not a file is taken as an installed font family.
- **Text widths:** `c.measure_text` estimates proportional fonts. For a font of your own, pass its glyph advances in 1/1000 em to `c.set_font_advances(slot, ascii, others)` after registering it, and the widths are exact. Leave kerning and ligatures out of the file, because backends apply them differently. `scripts/fonts/instrument_sans.py` makes such files and prints the numbers; `examples/blood_eq/fonts.blood` uses them.

`examples/reverberb` is a full editor built this way.

### What the audio side tells the editor: the status word

The audio side publishes one 64-bit word for the editor, a couple of hundred times a second: meter levels, a playhead, flags. It crosses every host the same way, including the web, where the editor and the audio processor are two instances that share no memory.

Name the fields once. `Layout` hands them out in order, so two can never overlap:

```blood
pub struct StatusFields { pub level: blood_dsp_core.rt_status.Field, pub frozen: blood_dsp_core.rt_status.Field }

pub fn status_fields() -> StatusFields {
    let l = blood_dsp_core.rt_status.Layout.new()
    StatusFields { level: l.bits(6u8), frozen: l.flag() }
}
```

Keep the two ends in the plugin: `pub status: blood_dsp_core.rt_status.RtStatus` on the Shared struct and a `blood_dsp_core.rt_status.RtStatusWriter` on the Audio struct, both from `rt_status_pair()`.

```blood
// audio side, per sample or per block
if a.status.due(1u32) {
    let f = status_fields()
    a.status.publish(blood_dsp_core.rt_status.put_flag(blood_dsp_core.rt_status.put_unit(0u64, f.level, a.level), f.frozen, a.frozen))
}

// editor, once per frame
let w = s.status.poll(blood_dsp_core.rt_status.FRAME_SEC)
let level = blood_dsp_core.rt_status.get_unit(w, status_fields().level)
```

- **`s.status.running()` says whether audio is being processed right now.** The framework keeps a heartbeat in the top six bits of the word, so a word that stands still is told apart from a stopped host. Use it to animate only while there is something to show. It stays true for 0.25 s after the last publish.
- **58 bits are yours.** `put_uint`, `put_flag`, `put_unit` (0..1) and `put_range` (any range) write a field and saturate; `put_counter` wraps; `get_*` read it. A word that was never published is all zero: check `status.seen()` where zero is not a sensible reading. `Layout.ok()` is false when you asked for more than fit: assert it in a test.
- **No hooks to write.** With the `status` field, `blood-dsp gen-entry` exports the word itself. `pack_rt_status` / `apply_rt_status` are still honoured for a plugin that needs all 64 bits.
- **Use the RT blob instead** (`pack_rt_blob` / `apply_rt_blob`, up to 8192 bytes) for arrays, more than 58 bits or full-precision floats.

### Not redrawing when nothing changed: the frame gate

Hosts ask for a frame about 60 times a second. Building the whole command list each time just to find it equal to the last one is wasted work. Add `pub gate: blood_dsp_ui.frame.FrameGate` to the Shared struct and tell it what a frame depends on:

```blood
pub fn MyShared.gui_build_canvas(mut s: MyShared) -> bool {
    let st = s.status.poll(blood_dsp_core.rt_status.FRAME_SEC)
    s.gate.watch_status(s.status)    // the status word, and whether audio is running
    s.gate.watch_store(s.store)      // the parameters
    if s.gate.can_rest(blood_dsp_core.rt_status.FRAME_SEC) { return false }
    s.gate.animate(s.status.running())   // this frame depends on time
    s.ui[0].draw(s.store, st)
    s.gate.finish(s.ui[0].canvas)
}
```

- **`watch(value)`** for every other number the frame reads (a counter, a hash of shared data), **`touch()`** when something changed that no watched number shows (call it in `gui_pointer`, and in `gui_key` when the key was used), **`animate(on)`** while the picture depends on time (a running animation, a meter falling back until it arrives), **`wake_for(sec)`** for something that lasts a fixed time (a toast, a blink).
- **A rested frame runs nothing after `can_rest`.** A timer the editor counts in frames, or anything else with a side effect, must be declared with `animate` or done before `can_rest`.
- **`apply_rt_blob` returns true only when the blob changed what is shown.** The entry touches the gate on true, and the web host delivers the same blob about 60 times a second.
- **The generated entry also touches the gate** on every pointer, key, file, state-load and new RT-blob event it delivers.
- **A stale frame cannot last.** The gate rests only after three identical builds in a row, and every 30th rested frame is built anyway. If that one differs, an input was not declared: `gate.missed_inputs` counts it and the gate stops resting for the session. Assert `missed_inputs == 0` in your editor tests.

### State that is not a parameter

Patterns, samples and patches are state no parameter holds. The framework needs to know when they change: the web host copies the editor's state to the audio instance then, and CLAP and VST3 hosts are told the project has unsaved changes (so the user is asked to save).

Hold such state in a `StateCell`. It can be read freely and written only through `edit` or `set`, which count the change, so there is nothing to remember:

```blood
pub patterns: blood_dsp_params.state.StateCell<Vec<Pattern>>

s.patterns.edit({ mut p => p[i].steps[step] = on })
let n = s.patterns.read({ p => p.len() })
// a write-back that runs on every pointer event: count it only when it changed something
s.mutes.update({ mut m => if m == new_mutes { false } else { m = new_mutes; true } })
```

- **For state that cannot live in a cell** (it is tangled with parameters, or written in a hundred places), add `pub state_rev: blood_dsp_params.state.StateRev` and call `s.state_rev.bump()` after each change. The generated entry bumps it for you after a state load and an accepted file. A plugin can also derive the serial from revisions it already keeps: define `Shared.state_serial()` and return `serial_of_hash(...)`.
- **`blood-dsp gen-entry` sums the cells and `state_rev`** into `blood_dsp_v1_state_serial`. A plugin with no state codec of its own always reports 0: its state is its parameters.
- **Do not count what the audio side writes for display** (a playhead, a meter). The serial is for what the user changed and what a load replaced.
- **A plugin with its own codec and neither field reports "unknown".** It keeps working: the web host then saves and compares the whole state after each interaction, and native hosts get no notification.

`blood-dsp gen-entry` prints what it found (`status=field, gate=field, state=fields`), so a misspelt field name shows up there.

### Latency and tail that change while running

A plugin reports its latency and tail through `Shared.latency_samples` / `Shared.tail_samples` (an atomic field the audio side writes, or a method). When a parameter changes them at run time (a look-ahead switch, a delay's feedback), nothing else is needed: every format adapter notices and tells the host in the way that format requires.

| Format | What the host sees |
| :--- | :--- |
| CLAP | `request_restart`, then `clap_host_latency.changed` inside the next `activate`; `clap_host_tail.changed` on the audio thread |
| VST3 | `restartComponent(kLatencyChanged)` on the UI thread. VST3 has no flag for the tail: hosts call `getTailSamples` |
| Audio Unit v2 | property-changed for `kAudioUnitProperty_Latency` / `kAudioUnitProperty_TailTime` on the main thread |
| AUv3 | key-value change of `latency` / `tailTime` on the main queue |
| LV2 | the `lv2:reportsLatency` output port, written on every run |
| WAM 2.0 | the node's `getCompensationDelay()` follows, and `wam-info` is dispatched on the audio node |
| Web playground | `node.latencySamples`, `node.onLatency(fn)` |

- Write the value from the audio side when the parameter is applied (see `examples/tourniquet`), not from the editor: hosts compensate for what the DSP does.
- The comparison never runs on the audio thread. CLAP's audio thread only decides when to ask for a main-thread callback (shortly after parameter traffic, otherwise once a second); VST3 and Audio Units poll about 8 times a second from a main-thread timer.
- VST3 on Linux uses the host's `IRunLoop` for that timer; a host that offers none gets no run-time notification.
- `scripts/verify/latency/run.sh` checks every format with small host stubs (`scripts/verify/latency/run-linux-docker.sh` on Linux, `scripts/verify/windows/verify-latency.ps1` on Windows).

### Sidechain input

An effect reads a second input bus by declaring it in `plugin.json` and defining `process_stereo_sc` on its audio struct:

```json
"in_buses": [
  { "id": 0, "symbol": "main",      "name": "Main Input", "channels": 2 },
  { "id": 1, "symbol": "sidechain", "name": "Sidechain",  "channels": 2, "is_sidechain": true, "is_optional": true }
]
```

```blood
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn DuckerAudio.process_stereo_sc(mut a: DuckerAudio, in_l: f32, in_r: f32, sc_l: f32, sc_r: f32) -> (f32, f32) {
    let key = std.f32.max(std.f32.abs(sc_l), std.f32.abs(sc_r))
    // ...
}
```

- `blood-dsp gen-entry` calls `process_stereo_sc` instead of `process_stereo` when the manifest has a second input bus that is flagged `"is_sidechain": true` (or whose symbol is `sc` or contains `sidechain`).
- The key is `0.0` on both channels whenever the host leaves the bus unconnected, sends no channels, or does not offer the bus at all. A mono key is copied to both channels.
- Keep `process_stereo` as well if the plugin should also build without the sidechain bus; without the bus in the manifest the entry calls `process_stereo`.
- The standalone hosts and the web playground feed one stereo input, so the key is silent there unless the host passes a second bus (the macOS standalone does when the plugin has four input channels).

### Receiving a file

A plugin takes a file (a sample, an impulse response, a preset in its own format) through two optional hooks on its shared struct and one manifest field:

```json
"file_types": ["wav", "wave"]
```

```blood
/// Called with the whole file. Return false to refuse it (wrong format, too long, ...).
pub fn SamplerShared.gui_file(mut s: SamplerShared, name: str, bytes: [u8]) -> bool {
    let rate = std.sync.Shared.with(s.rate, { r => std.f64.from_bits(r.load(std.sync.Ordering.Relaxed)) })
    match blood_dsp_core.audiofile.decode_wav_at(bytes, rate, MAX_FRAMES) {
        .Some(audio) => {
            let blood_dsp_core.audiofile.StereoAudio { sample_rate: _, source_channels: _, left, right } = move audio
            s.clip_tx.publish(Clip { left: move left, right: move right })
        }
        .None => false
    }
}

/// Return true once when the editor wants the host's open dialog (for example after a LOAD button).
pub fn SamplerShared.gui_take_file_request(mut s: SamplerShared) -> bool {
    let want = s.want_dialog
    s.want_dialog = false
    want
}
```

What the hosts do with them:

| Host | Drop | Open dialog on request | Command line |
| :--- | :--- | :--- | :--- |
| macOS (standalone, CLAP, VST3, AUv2, LV2 UI) | `NSDraggingDestination` on the editor view | `NSOpenPanel` sheet | `--file <path>` |
| Windows (standalone, CLAP, VST3, LV2 UI) | `IDropTarget` on the editor HWND, `WM_DROPFILES` fallback | `IFileOpenDialog` | `--file <path>` |
| Linux (standalone, CLAP, VST3, LV2 UI) | XDND 5 (`text/uri-list`) | `zenity`, `qarma` or `kdialog` as a helper process | `--file <path>` |
| Web (`BloodCanvas2DHost`) | `drop` on the canvas | `<input type="file">` | `host.deliverFile(name, bytes)` |

Rules for the hooks:

- **`gui_file` runs on the editor thread, never on the audio thread.** Decode there, then hand the result to the audio side through a lock-free channel such as `blood_dsp_core.rt_sync.snapshot_channel` (publish in `gui_file`, `take_if_new` in `process`).
- **On the web the hook runs twice, in two WASM instances that share no memory:** once in the editor instance (so it can draw a waveform) and once in the audio instance (`node.sendFile(name, bytes)`, which the playground calls from `onFile`). Do not depend on editor state inside `gui_file`; store the editor's view of the file and publish the decoded audio in the same call, and both instances do the right thing.
- **Note on LV2 out-of-process UIs:** LV2 UI adapters (`lv2_ui_{macos,linux,win32}`) run a separate UI-local plugin instance that syncs control ports and MIDI atoms with the DSP instance. File drops/dialogs in LV2 UIs update the UI instance only (full audio-engine file loading is supported in Standalone, CLAP, VST3, AUv2, and Web).
- A file is at most `BLOOD_FILE_MAX_BYTES` (256 MiB). The hosts check the extension against `file_types` before they read the file; `"*"` accepts everything.
- Without `file_types` nothing is compiled into the native hosts, and plugins that do not define `gui_file` export nothing new.
- The hooks are generated by `blood-dsp gen-entry` as `blood_dsp_v1_gui_file` and `blood_dsp_v1_gui_take_file_request`. A hand-written entry exports them itself (see `shims/include/blood_dsp_ui_v1.h`).

`blood_dsp_core.audiofile` decodes WAV without allocation surprises: PCM 8/16/24/32-bit, float 32/64-bit, `WAVE_FORMAT_EXTENSIBLE`, mono or the first two channels of more, capped at the frame count you pass. `decode_wav_at(bytes, sample_rate, max_frames)` also resamples to the session rate with a windowed-sinc filter. Malformed input returns `.None`.

On Linux the open dialog needs `zenity`, `qarma` or `kdialog` on `PATH`. No toolkit is loaded into the host process: a helper process is started with `fork`/`exec` and read through a pipe from the editor's tick.

`examples/file_probe` is a small effect that uses all of this: it plays a dropped WAV over its input and ducks it with the sidechain.

**Testing without a mouse.** These environment variables work in every native host:

| Variable | Effect |
| :--- | :--- |
| `BLOOD_FILE_LOG=1` | One line on stderr per delivery: `[blood-file] via=<cli\|drop\|dialog> name="..." bytes=N result=<accepted\|rejected\|bad-type\|unreadable\|too-large>` |
| `BLOOD_FILE_DIALOG_RESULT=<path>` | An open-dialog request is answered with this path and no dialog is shown |
| `BLOOD_FILE_DIALOG_CMD=<command>` | Linux: run this instead of `zenity`/`kdialog`; it prints the chosen path |

`scripts/verify/linux/run.sh` builds the Linux standalone of `examples/file_probe` in Docker and checks `--file`, synthesized XDND drops (`scripts/verify/linux/xdnd_send.c`) and the dialog under Xvfb. `scripts/verify/windows/verify.ps1` does the same on Windows with the standalone's `--drop`, `--ole-drop` and `--click` test actions.

### Handing text and files to the host

Plugin code is `caps: []`: it cannot reach the clipboard or the file system. An editor that wants to copy text or save a file fills an export slot, and the host does the platform's part. One field on the shared struct and one manifest field:

```json
"editor_export": true
```

```blood
pub exports: blood_dsp_ui.export.ExportSlot   // ExportSlot.new() in create_pair

// in a pointer or key handler
let _ = s.exports.copy_text(log_as_text)                        // a COPY button
let _ = s.exports.save_file("capture.mid", move smf_bytes)      // a SAVE button
```

What the hosts do with it:

| Host | Clipboard text | File |
| :--- | :--- | :--- |
| macOS (standalone, CLAP, VST3, AUv2, LV2 UI) | `NSPasteboard` | `NSSavePanel` sheet, written when the user confirms |
| Windows (standalone, CLAP, VST3, LV2 UI) | `CF_UNICODETEXT` | `IFileSaveDialog` (`GetSaveFileNameW` when COM is unusable on the thread) |
| Linux (standalone, CLAP, VST3, LV2 UI) | `wl-copy` (under Wayland), `xclip` or `xsel` as a helper process | `zenity`, `qarma` or `kdialog` as a helper process |
| Web (`BloodCanvas2DHost`) | `navigator.clipboard.writeText`, else a hidden textarea and `execCommand("copy")` | a download named after the suggested name |

Rules:

- **The host polls once a frame** and takes what waits, on the editor thread. Nothing here touches the audio thread.
- **One slot, not a queue.** A second request before the host took the first replaces it. The host takes it within a frame, so only the earlier of two requests made in the same frame is lost. `s.exports.pending()` says whether one is waiting.
- **The plugin is not told how it ended.** A cancelled dialog, a full disk or a missing clipboard helper is logged by the host (below) and not reported back. Do not show "saved" from the request alone.
- **Limits:** `EXPORT_MAX_BYTES` (64 MiB) per export and `EXPORT_NAME_MAX` (255 bytes) for the suggested name. `copy_text` and `save_file` return false for an empty or oversized request. The name is a base name with its extension: no directory, no `:` and no control characters. The host reduces it to a base name again, and the save dialog filters on its extension.
- **Without `"editor_export"` nothing is compiled into the native hosts**, and a plugin without the `exports` field exports nothing new.
- `blood-dsp gen-entry` generates `blood_dsp_v1_gui_peek_export` and `blood_dsp_v1_gui_take_export` from the field and prints `export=field`. A hand-written entry exports them itself (see `shims/include/blood_dsp_ui_v1.h`).
- **Web:** the export is taken after each pointer or key event, so the browser still counts the clipboard write and the download as part of the user's gesture. The host option `onExport(kind, name, bytes)` sees every export; returning `true` replaces the default.
- **Note on LV2 out-of-process UIs:** as with file input, the export comes from the UI-local plugin instance.

On Linux the save dialog needs `zenity`, `qarma` or `kdialog` on `PATH`, and the clipboard needs `wl-copy` (package `wl-clipboard`), `xclip` or `xsel`. No toolkit is loaded into the host process: each is a helper process started with `fork`/`exec` and served from the editor's tick. On X11 the clipboard helper stays alive in the background to own the selection, which is how X11 clipboards work.

`examples/file_probe` has a COPY and a SAVE button that hand a one-line report on the loaded clip to the host.

**Testing without a mouse or a clipboard.** These environment variables work in every native host:

| Variable | Effect |
| :--- | :--- |
| `BLOOD_EXPORT_LOG=1` | One line on stderr per export: `[blood-export] kind=<clipboard\|save> name="..." bytes=N result=<copied\|saved\|cancelled\|failed>`, and `path="..."` for a file |
| `BLOOD_EXPORT_SAVE_RESULT=<path>` | A file is written to this path and no dialog is shown |
| `BLOOD_EXPORT_CLIPBOARD_FILE=<path>` | Clipboard text is written to this file; the system clipboard is not touched |
| `BLOOD_EXPORT_DIALOG_CMD=<command>` | Linux: run this instead of `zenity`/`kdialog`; it prints the chosen path. The suggested name is in `$BLOOD_EXPORT_NAME` |
| `BLOOD_EXPORT_CLIPBOARD_CMD=<command>` | Linux: run this instead of `wl-copy`/`xclip`/`xsel`; it reads the text on stdin |

The macOS standalone's headless replay (`--click x,y ... --snapshot`) answers an export from the first two variables and otherwise drops it (logged as `cancelled`): a headless run never shows a panel and never writes the clipboard. `scripts/verify/linux/run.sh` checks all five variables, a real `xclip` and a real `zenity` save dialog under Xvfb; `scripts/verify/windows/verify.ps1` checks the first three with the standalone's `--click`.

### Passing MIDI through and watching it

A monitor, a logger or a filter that should not alter what it watches declares one constant in the plugin package:

```blood
pub const MIDI_THRU: bool = true
```

With it the generated entry copies every note-on, note-off, note choke, MIDI 1.0 message and SysEx message from the input list to the output list before any hook runs: the same event, in the same order, at the same sample offset. Note events keep their note id and float velocity, so a CLAP host gets back exactly what it sent. Note chokes pass through and notify `all_notes_off` or `on_midi1` (as Note Off or CC 123 All Notes Off); note expressions and MIDI 2.0 packets have no hook and pass as well. The plugin's hooks then only observe; nothing they do can delay or drop a message. `blood-dsp gen-entry` prints `midi_thru=const`.

The hooks on the Audio struct (all optional, all run on the audio thread, all `@budget(max_heap_allocs: 0, max_buffer_copies: 0)`):

| Hook | Called for |
| :--- | :--- |
| `on_midi1(mut a, off: u32, status: u8, d1: u8, d2: u8)` | Every short message, including notes the host sent as note events (and note chokes, as Note Off or CC 123 when `all_notes_off` is not defined). A note-off now carries its release velocity in `d2` (it was always 0 before) |
| `on_sysex(mut a, off: u32, len: u32)` | A SysEx message of `len` bytes. Needs a field `pub sysex_in: Vec<u8>` on the Audio struct; the entry copies the first `sysex_in.len()` bytes into it before the call. Size the vector when the struct is built, never in the hook |
| `on_thru_drop(mut a)` | A message could not be forwarded: the host's output list was full, or a SysEx did not fit its arena. Count it and show the count |

- **The output list belongs to the host.** Adapters size it from the input, so a drop needs a host that hands over more events than it accepts back. It is still possible, so count it instead of assuming it away.
- **Logging must not block the thru.** Push to a preallocated `SpscU64Producer` and count a failed `try_push` as a dropped log entry. `SpscU64Producer.free_slots()` tells a writer whether a message of several words fits before it starts one.
- **VST3 has no MIDI controller events.** The direct VST3 adapter takes controllers, channel pressure, pitch bend and program change the way the format provides them: a plugin with no audio buses, a note input and a note output gets 131 hidden, automatable proxy parameters per channel (2096 in all) and `IMidiMapping`, and each parameter change arrives in `on_midi1` at its sample offset and leaves as a `LegacyMIDICCOutEvent`. Program change also has the format's own route: `IUnitInfo` describes one unit per MIDI channel with a 128-entry program list, and that channel's program parameter is flagged `kIsProgramChange`, so a host that sends program changes to a unit's program selector reaches the same parameter. Notes, poly pressure and SysEx travel as VST3 events. MIDI clock, start, stop, continue and song position do not exist in VST3; read the transport from `set_transport` there.
- **CLAP:** the note ports of a note effect (no audio buses, note in and out) prefer the MIDI dialect and still accept CLAP note events. A host or wrapper that honours the preference hands over the bytes; a float velocity does not survive every wrapper's trip back to 7 bits. A plugin with no parameters offers no parameter extension (an empty one crashes `clap-validator`'s conversion test), except to the VST3 wrapper, which needs it to build its controller parameters.
- **Audio Unit v2:** MIDI output goes to the host's `kAudioUnitProperty_MIDIOutputCallback` as one `MIDIPacketList` per block, each packet stamped with its sample offset; notes leave as MIDI 1.0 note messages. A note effect declares the MIDI 1.0 protocol, so the bytes arrive as sent; under MIDI 2.0 the system rescales values and folds controller sequences into RPN messages before the plugin sees them. Other units keep MIDI 2.0 and now get controllers, pressure, pitch bend, program change, system messages and SysEx decoded into the same events as everywhere else (they were dropped before). Up to 1024 messages per block; SysEx input is kept up to 1024 bytes per message.
- **VST3 built through clap-wrapper (`just build`):** controllers, pitch bend, channel and poly pressure pass; program change does not (the wrapper has no `IMidiMapping` entry for it). The direct VST3 adapter (`blood-dsp bundle`) carries it.
- `scripts/verify/midi/run.sh` (`just midi-thru`) checks the guarantee with small hosts: the C ABI itself, CLAP, VST3, Audio Unit v2 and the web worklet. `WRAPPED=output` adds the bundles `just build` makes through clap-wrapper.

`examples/bloodwork` is the reference: a 16-channel MIDI monitor whose audio side copies each message into a ring of 64-bit words and whose editor decodes them.

**Feeding MIDI to a standalone without a keyboard.** The macOS standalone's headless replay takes `--midi "<hex bytes>"` next to `--note`: one message per flag, SysEx included, delivered at the start of the next `--audio <ms>`:

```sh
./dist/Bloodwork_standalone --midi "B0 65 00" --midi "B0 64 06" --midi "B0 06 01" --audio 20 \
    --midi "F0 41 10 42 12 40 00 7F 00 41 F7" --audio 1 --snapshot /tmp/bloodwork.png
```

---

## 6. Bundle, Test & Validate Your Plugin

### Bundle All Target Formats

```sh
# macOS default:   clap,vst3,auv2,lv2,wasm,wam2,wclap,standalone
# Linux default:   clap,vst3,lv2,wasm,wam2,wclap,standalone
# Windows default: clap,vst3,lv2,wasm,wam2,wclap,standalone
blood-dsp bundle . --out-dir dist
```

Select specific formats with `--formats` (`vst3` and `auv2`/`au` are aliases for `direct-vst3` and `direct-auv2`):

```sh
# Native desktop formats only (macOS)
blood-dsp bundle . --formats clap,vst3,auv2,lv2,standalone --out-dir dist

# Optional Pro Tools AAX (macOS & Windows x64, requires your local Avid AAX SDK via BLOOD_AAX_SDK_DIR / --aax-sdk)
blood-dsp bundle . --formats aax --out-dir dist

# Web formats only (macOS or Linux)
blood-dsp bundle . --formats wasm,wam2,wclap --out-dir dist
```

See the **[Pro Tools AAX Guide](aax-pro-tools.md)** for `BLOOD_AAX_SDK_DIR` setup, `"aax"` manifest overrides, PeTE `PageTables` XML generation, DigiShell validation, and PACE signing.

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

# Live-reload edit loop (rebuilds on save and relaunches standalone, or triggers browser reload with --web)
blood-dsp watch .
blood-dsp watch . --web

# Package staged bundles into release installers (tarball, macOS pkg/dmg, Linux deb, Windows Inno Setup 6/7)
blood-dsp package --input-dir ./dist --installer tarball --name blood-drive --version 0.1.0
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

`--file <path>` hands a file to a plugin with `file_types` on all three desktop platforms (the Linux standalone also takes `--snapshot`, and the Windows standalone `--click x,y`, `--drop <path>` and `--ole-drop <path>`).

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
