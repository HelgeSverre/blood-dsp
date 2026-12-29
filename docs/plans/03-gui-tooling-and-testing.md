# Blood DSP Plan 03: GUI Architecture, Developer Tooling & 6-Tier Verification Harness

> **Status:** Wave 3 Architecture Plan (updated with Web/WASM, MIDI 1.0/MPE/MIDI 2.0 UMP, and SysEx Hardware Editor integration; companion to [`00-blood-dsp-master-plan.md`](./00-blood-dsp-master-plan.md), [`01-abi-and-format-adapters.md`](./01-abi-and-format-adapters.md), and [`02-dsp-stdlib-and-rt-safety.md`](./02-dsp-stdlib-and-rt-safety.md)).
>
> **Scope:** Authoritative design specification for:
> 1. The pluggable **`Editor` trait**, **`linear struct EditorHandle`**, and headless-testable **`UiModel`** pattern (`blood_dsp_plugin`, `blood_dsp_ui`).
> 2. **`blood_dsp_ui`** (`caps: []`): decoupled Blood `0.0.25` `pkg/ui` `Scene`/`FrameBuffers` integration + the reusable **Audio Widget Kit** (covering all 6 local plugins in `01-local-plugins-audit.md` §6) + **Hardware Synth Editor Widgets** (MIDI Port Picker, TX/RX/SysEx LEDs, Bulk Progress Bar, `pkg/bsqlite`+`pkg/fuzzy` Patch Browser, Compare/Morph/Sync Toolbar, Active-Part/Macro Strip driving `blood_dsp_hw`).
> 3. **`blood_dsp_ui_cpu`** (`caps: []`): Tier-1 Pure-Blood SIMD 2D software rasterizer + tile dirty-rect compositor + bit-exact offscreen screenshot renderer (compiling to both native desktop AND zero-import `ui.wasm`!).
> 4. **`shims/platform_view/`** (~600 LOC total): multi-instance-safe native child-view embedding for macOS (`NSView*` + `CAMetalLayer` + `CADisplayLink`), Windows (`HWND` `WS_CHILD` + PMv2 DPI + `BitBlt`), and Linux (`X11` XEmbed + `MIT-SHM` + `posix-fd`/`IRunLoop` + Wayland readiness).
> 5. **Split 2-WASM Browser GUI (`shims/web/`)** (`ui.wasm` Tier-1 `blood_dsp_ui_cpu` → Shadow DOM `<canvas>` + `--web-ui blood-web`/`dom` opt-ins + Safari QWERTY/`AudioContext` unlock), plus **Tier-2 Opt-In GPU** (`blood_dsp_ui_gpu`) and **Tier-3 Opt-In WebView** (`blood_dsp_ui_webview` + WCLAP `clap.webview/3`).
> 6. **Out-of-Process-Safe Audio↔UI Telemetry & Commands** (eliminating DPF's `DISTRHO_PLUGIN_WANT_DIRECT_ACCESS`, supporting `InProcess`, `Serialized`, and `WebDual` `SharedArrayBuffer`/`MessagePort`).
> 7. **Unified `blood-dsp` Developer CLI** (`tools/cli`) covering native + web formats (`--formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap`), `--web-ui`, `preview --web`, auto-generated WAM 2.0 `descriptor.json` & WCLAP32 `BLOOD_WASM_LD`, and LV2 `.ttl` / VST3 `moduleinfo.json`.
> 8. **6-Tier Automated Verification & CI Pipeline** (`blood_dsp_test`), integrating `../vst-host`, `clap-validator`, `pluginval`, `auval`, `sord_validate`, `lv2lint`, LLVM `RTSan`, Node/Playwright WASM parity, `MidiHardware.FakeVirus` virtual-synth CI tests, MIDI 2.0 Appendix-D & MPE fuzzing, and deterministic PNG/WAV golden checks.
>
> **Language Ground Truth:** All Blood code listings strictly obey verified Blood `0.0.25` syntax (`02-blood-language-capabilities.md`): no `dyn Trait`, no associated types on traits, no generic trait methods, no `+ - * /` operator overloading on user structs, no `as` casts, no `import` statements, no `Atomic<f32>`, and dot-qualified paths throughout.

---

## 1. End-to-End GUI & Telemetry Architecture

### 1.1 System Topology & Strict `caps: []` Isolation

Blood DSP keeps **100% of UI state, layout geometry, widget interaction, vector scene generation, and Tier-1 CPU rasterization in pure, capability-free Blood (`caps: []`)**. Native OS handles, Objective-C classes, Win32 `WndProc`s, X11 sockets, and display-sync timers are isolated inside a tiny, strictly audited ~600 LOC C/Obj-C shim (`shims/platform_view/`) driven via `blood_dsp_cabi`.

```mermaid
flowchart TB
    subgraph HOST["Host DAW / Browser / Sandboxed Plugin Host"]
        FMT["Format Adapter\n(CLAP / VST3 / AUv2 / AUv3 / LV2 / Standalone / WAM2 / WCLAP / ESM)"]
        PARENT["Host Parent Surface\n(NSView* / HWND / X11 Window / Shadow DOM canvas)"]
        AUDIO_T["Real-Time Audio Thread / AudioWorklet\n(Native: C-shim MXCSR/FPCR -> Blood needs {}\nWASM: dsp.wasm + DENORM_BIAS + JS try/catch)"]
    end

    subgraph SHIM["Thin Native & Web View Shims (~600 LOC Native + <8 KB JS)"]
        MAC["platform_view_macos.m\nobjc_allocateClassPair + CAMetalLayer + CADisplayLink"]
        WIN["platform_view_win32.c\nUUID WNDCLASSW + PMv2 DPI + BitBlt"]
        X11["platform_view_x11.c\nXCreateWindow + XEmbed + MIT-SHM + posix-fd"]
        WEB["shims/web/runtime/canvas-ui.js\nShadow DOM canvas + zero-copy putImageData(ui.wasm)\n+ Safari QWERTY & AudioContext unlock"]
    end

    subgraph PURE["Pure Blood Packages (caps: [])"]
        MODEL["Plugin UiModel\n(Layout rects, Hit-test, ScrollAccumulator, Unit parse)"]
        UI["blood_dsp_ui\n(pkg/ui Scene/FrameBuffers + Audio & HW Editor Widget Kit)"]
        CPU["blood_dsp_ui_cpu\n(SIMD 2D Rasterizer + 32x32 Dirty Tiles -> RGBA8 / ui.wasm)"]
        TELEM["TelemetryBus & CommandChannel\n(@align(128) SPSC + Atomic u32 Meters + TripleBuffer T)"]
        HW["blood_dsp_hw (Off-RT Worker, needs { MidiHardware })\nTX Pacer + Drag Coalescer + Echo Guard + pkg/bsqlite Librarian"]
    end

    FMT -->|"open/resize/scale/hide/close"| SHIM
    PARENT -->|"child attach / Shadow DOM"| SHIM
    SHIM -->|"ui.engine.HostEvent\n(mouse/key/wheel/resize/tick)"| UI
    UI <--> MODEL
    UI -->|"ui.engine.FrameBuffers\n(Quad/Tri/Stroke/Text/Image/Clip)"| CPU
    CPU -->|"RGBA8 + DirtyRects"| SHIM
    AUDIO_T <-->|"InProcess / FormatMessage /\nSAB SPSC + MessagePort"| TELEM
    TELEM <--> UI
    HW <-->|"ui.inbox / ParamStore\n(never on RT thread!)"| UI
    HW <-->|"shims/midi_hw/ (CoreMIDI/WinMIDI2/ALSA/WebMIDI)"| HOST
```

### 1.2 Why This Eliminates Every GUI Failure in Helge's Existing Portfolio

Direct mapping from the empirical DPF/Pugl/NanoVG bugs cataloged in [`01-local-plugins-audit.md`](../research/01-local-plugins-audit.md) (§6.3–6.4, §8.1):

| Empirical DPF / Pugl / NanoVG Pain Point | Structural Fix in Blood DSP |
|---|---|
| **macOS Obj-C class collisions** across two DPF plugins in one DAW (`pathogen-fx/CMakeLists.txt:67-93`, `FileDrag.mm:22-39`) | Zero static `@implementation` classes. `platform_view_macos.m` creates a unique runtime class per view via `objc_allocateClassPair` + UUID/pointer suffix and destroys it via `objc_disposeClassPair` on `dealloc` (proven in `baseview` and `JUCE::ObjCClass`). |
| **macOS mixed-DPI quarter-size / stale backing / swallowed first click** (`nineohnine/tools/patch_dpf.py:8-29`) | Always query `view.window.backingScaleFactor` after `viewDidMoveToWindow`, override `isFlipped -> YES`, `acceptsFirstMouse: -> YES`, and `viewDidChangeBackingProperties` syncing `CAMetalLayer.contentsScale` & `drawableSize`. |
| **NanoVG stale OpenGL stencil buffer** across display switches (`glClear(GL_STENCIL_BUFFER_BIT)` hack) + Windows OpenGL AMD/NVIDIA mixed-DPI crash (`baseview#321`) + Windows MSVC unsupported (`GL/glext.h` forcing MinGW-w64) | **Zero OpenGL anywhere in Blood DSP.** Tier-1 renders in pure Blood SIMD CPU buffers blitted via `CAMetalLayer` / `CreateDIBSection`+`BitBlt` / `MIT-SHM` `XShmPutImage` — 100% MSVC-native on Windows, zero GPU driver crashes, zero stencil artifacts. |
| **30 Hz host idle causing late sequencer playheads** (`nineohnine/plugin/NineOhNineUI.cpp:71-74`) | Native display-synced frame pacing: `CADisplayLink` on macOS (unconditionally available on Blood `0.0.25`'s `14.4` floor!), `DwmFlush`/waitable timer on Windows, 16 ms (60 Hz) host timer via `clap.timer-support` / `IRunLoop` on Linux — paused immediately on `hide()`. |
| **`DISTRHO_PLUGIN_WANT_DIRECT_ACCESS` breaking out-of-process UIs** (`spectral-afterimage` Capture/Clear buttons & spectrum failing in sandboxed hosts) | Replaced with transport-agnostic `TelemetryBus` + `CommandChannel` (`InProcess` lock-free atomics/SPSC/TripleBuffer OR `FormatMessage` / `mmap_shm` serialized via `bind.Pack`). |
| **4× duplicated `UIComponents.hpp` / `UIInteraction.hpp` + Python `res2c.py` font embedding** | Single reusable `blood_dsp_ui` Audio Widget Kit + built-in compile-time Blood byte-array asset embedding in `blood-dsp` CLI. |
| **OpenGL `glReadPixels` `*Capture` fragility across GPUs/CI** | `blood_dsp_ui_cpu` renders directly to an in-memory `RgbaBuffer`, giving 100% bit-exact headless PNG screenshots on macOS, Linux, and Windows CI with zero GPU/Xvfb. |

---

## 2. Pluggable `Editor` Trait, `linear struct EditorHandle` & Headless `UiModel`

### 2.1 Authentic Blood `0.0.25` `Editor` Contract (`blood_dsp_plugin`)

Because Blood `0.0.25` has **no `dyn Trait`**, **no associated types on traits**, and **no generic trait methods** (`02-blood-language-capabilities.md` §5.3), Blood DSP achieves pluggable GUI backends cleanly via:
1. **Static monomorphization** (`PluginEntry<P: Plugin, E: Editor>`) at the plugin root, AND
2. **Closed `enum` backend dispatch** (`RenderBackend`) where runtime fallback (e.g., GPU → CPU fallback) is desired, AND
3. **A `linear struct EditorHandle`** (`?Discard`) that **statically forces** format adapters and standalone hosts to close and release native views, display links, timers, and Obj-C classes before destroying the parent container (`linear_not_consumed` compile error on leak!).

```blood
namespace blood_dsp_plugin.editor

/// Native host parent window passed on the UI/main thread.
@derive(Copy) pub enum ParentWindow {
    Cocoa { ns_view: std.ffi.MutPtr<u8> },
    Win32 { hwnd: std.ffi.MutPtr<u8> },
    X11 { window_id: u64, display: std.ffi.MutPtr<u8> },
    WaylandFloating { foreign_handle_ptr: std.ffi.Ptr<u8>, foreign_handle_len: u64 },
    WebCanvas { canvas_id: u32 },
    Headless,
}

@derive(Copy, std.Eq) pub enum ResizeMode {
    Fixed,
    AspectLocked,
    DiscreteScales,
    Free,
}

@derive(Copy, std.Eq) pub struct Size2 {
    pub w: u32,
    pub h: u32,
}

@derive(Copy) pub struct ResizeHints {
    pub mode: ResizeMode = .Fixed,
    pub min: Size2 = Size2 { w: 320u32, h: 200u32 },
    pub max: Size2 = Size2 { w: 3840u32, h: 2160u32 },
    pub aspect_num: u32 = 16u32,
    pub aspect_den: u32 = 10u32,
    /// Up to 8 discrete scale percentages (e.g., [75, 100, 125, 150] for NineOhNine).
    pub scale_presets_pct: [u16; 8] = [100u16, 0u16, 0u16, 0u16, 0u16, 0u16, 0u16, 0u16],
    pub scale_preset_count: u8 = 1u8,
}

/// Host services exposed to an open Editor as pure-Blood non-capturing trampoline functions
/// (constructed inside `blood_dsp_cabi` over `@indirect` C-ABI host callbacks — raw C function
/// pointers use `std.ffi.CFn<F>`, never bare Blood `fn(...) -> ...`!).
@derive(Copy) pub struct GuiContext {
    pub host_ptr: std.ffi.MutPtr<u8>,
    pub begin_edit_fn: fn(std.ffi.MutPtr<u8>, u32) -> (),
    pub set_param_norm_fn: fn(std.ffi.MutPtr<u8>, u32, f32) -> (),
    pub end_edit_fn: fn(std.ffi.MutPtr<u8>, u32) -> (),
    pub request_resize_fn: fn(std.ffi.MutPtr<u8>, u32, u32) -> bool,
    pub mark_state_dirty_fn: fn(std.ffi.MutPtr<u8>) -> (),
}

/// Linear handle representing a live, parented native plugin editor instance.
/// Cannot be implicitly dropped (`linear_not_consumed`); callers MUST invoke `EditorHandle.close`.
pub linear struct EditorHandle {
    pub impl_ptr: std.ffi.MutPtr<u8>,
    pub close_fn: fn(std.ffi.MutPtr<u8>) -> (),
}

pub fn EditorHandle.close(move h: EditorHandle) -> () {
    let EditorHandle { impl_ptr, close_fn } = move h
    close_fn(impl_ptr)
}

/// Core pluggable Editor trait implemented by Tier-1 CPU, Tier-2 GPU, Tier-3 WebView,
/// or HeadlessEditor. Uses only Blood 0.0.25-verified trait features.
pub trait Editor {
    fn initial_size(ed: Self) -> Size2
    fn resize_hints(ed: Self) -> ResizeHints
    fn adjust_size(ed: Self, requested: Size2) -> Size2
    fn spawn(mut ed: Self, parent: ParentWindow, ctx: GuiContext) -> Option<EditorHandle>
    fn set_scale_factor(mut ed: Self, scale: f32) -> bool
    fn set_size(mut ed: Self, logical: Size2) -> bool
    fn set_visible(mut ed: Self, visible: bool) -> ()
    fn on_param_changed(mut ed: Self, param_id: u32, norm: f32) -> ()
    fn on_param_mod_changed(mut ed: Self, param_id: u32, mod_offset: f32) -> ()
    fn on_state_reloaded(mut ed: Self) -> ()
    fn on_host_timer_tick(mut ed: Self, now_ns: u64) -> ()
}

/// Built-in zero-UI editor for DSP-only plugins, unit tests, and host-generic views.
@derive(Copy) pub struct HeadlessEditor {}

impl Editor for HeadlessEditor {
    fn initial_size(_ed: HeadlessEditor) -> Size2 { Size2 { w: 0u32, h: 0u32 } }
    fn resize_hints(_ed: HeadlessEditor) -> ResizeHints { ResizeHints {} }
    fn adjust_size(_ed: HeadlessEditor, req: Size2) -> Size2 { req }
    fn spawn(mut _ed: HeadlessEditor, _p: ParentWindow, _c: GuiContext) -> Option<EditorHandle> { .None }
    fn set_scale_factor(mut _ed: HeadlessEditor, _s: f32) -> bool { false }
    fn set_size(mut _ed: HeadlessEditor, _l: Size2) -> bool { false }
    fn set_visible(mut _ed: HeadlessEditor, _v: bool) -> () {}
    fn on_param_changed(mut _ed: HeadlessEditor, _id: u32, _n: f32) -> () {}
    fn on_param_mod_changed(mut _ed: HeadlessEditor, _id: u32, _m: f32) -> () {}
    fn on_state_reloaded(mut _ed: HeadlessEditor) -> () {}
    fn on_host_timer_tick(mut _ed: HeadlessEditor, _t: u64) -> () {}
}
```

> **Lifecycle Invariant:** When a DAW closes an editor (`clap_plugin_gui::destroy`, VST3 `IPlugView::removed`, AUv2 `removeFromSuperview`, LV2 `cleanup`), the format adapter calls `EditorHandle.close(move handle)` which (1) stops the display link / host timer, (2) detaches from the parent view, (3) destroys the native child window / `CAMetalLayer` / `DIBSection` / `MIT-SHM` image, (4) disposes the unique Objective-C class or unregisters the UUID `WNDCLASSW`, and (5) releases the Blood editor state box. Re-opening the editor spawns a fresh `EditorHandle` with zero leaked resources.

### 2.2 Headless-Testable `UiModel` Separation

Following the pattern proven across all 6 of Helge's repos (`NineOhNineUIModel.hpp`, `PathogenUIModel.hpp`, `AfterimageUIModel.hpp`, `awakth/plugin/Layout.hpp`), every Blood DSP plugin UI splits cleanly into:
1. **`UiModel` (`caps: []`, pure deterministic math):**
   - Computes exact logical bounding rects (`Rect { x, y, w, h }`) for every control given `(viewport: Size2, scale: f32)`.
   - Performs deterministic z-ordered hit testing (`hit_test(x, y) -> HitTarget`), cursor mapping (`cursor_for(target) -> CursorKind`), tooltip lookup, and keyboard focus order.
   - Owns interaction helpers (`DragSession`, `ScrollAccumulator`, `InlineEditState`) so dragging, fine Shift scaling, double-click reset, smooth-trackpad wheel quantization, and physical unit text parsing (`"1.2k"` → `1200.0`, `"250 ms"` → `0.25`, `"-6,5 dB"` → `-6.5`) are 100% unit-tested in `blood test` without ever opening a window!
2. **`UiView` (visual rendering):**
   - Reads `UiModel` rects + live `TelemetrySnapshot` + parameter values and emits `ui.engine.FrameBuffers` primitives.

`blood_dsp_test` provides a reusable **`assert_ui_model_invariants(model, test_sizes)`** verifier that checks across every resize preset and min/max bound:
- Every interactive control rect lies fully inside `[0, w] × [0, h]`.
- Zero pairwise overlaps among interactive hitboxes on the same z-layer.
- Center-point hit-test round-trip: `model.hit_test(rect.cx(), rect.cy()) == expected_target`.
- Every control meets minimum click-target dimensions (≥ 16×16 logical pt).

---

## 3. `blood_dsp_ui` (`caps: []`): Decoupled `pkg/ui` Engine + Audio Widget Kit

### 3.1 Reusing Blood `0.0.25`'s Decoupled `ui.Scene` / `FrameBuffers` (Without `WindowHost`)

As empirically verified in [`02-blood-language-capabilities.md`](../research/02-blood-language-capabilities.md) §6 and `pkg.sig` (lines 15082–15169):
- **Never use `pkg/ui`'s desktop `WindowHost`** (`shell_mac.m`, `shell_win.c`, `shell_linux.c`) in plugins — it hijacks `[NSApp setDelegate:]`, creates `WS_OVERLAPPEDWINDOW`, requires patched `wgpu-native` on Linux, and hard-caps at `UI_MAX_WINDOWS = 16`.
  - *Blood `0.0.25` Manifest Note:* Because top-level `pkg/ui/package.blood` bundles native `ffi` for `WindowHost` (requiring `allow_ffi: true` and `allow_callbacks: ["blood_ui_live_relayout_cb"]` on native targets even if `WindowHost` is never called), `blood_dsp_ui` mirrors the pure `@repr(C)` `FrameBuffers` / `HostEvent` data schema directly in zero-FFI `caps: []` Blood for Tier-1 CPU + `wasm32-unknown` builds, and only pulls `pkg/ui` / `pkg/ui/web` in opt-in adapters (`--web-ui blood-web`).
- **DO build `blood_dsp_ui` directly atop `pkg/ui`'s pure-Blood scene engine (`ui.Scene<Msg>`, `ui.View<Msg>`, `ui.Style`, `ui.Box`, `ui.kit`, `ui.engine.FrameBuffers`, `ui.engine.HostEvent`):**
  - The native child-view shim converts OS events into `ui.engine.HostEvent { kind: u32, mods: u32, a: i32, b: i32, t_ns: u64 }` and pushes them into the Blood editor instance.
  - Blood runs layout, focus, text editing (`v.field`/`v.text_field`), spring animations (`v.spring`), and plugin `draw()`, producing flat `@repr(C)` `ui.engine.FrameBuffers`:
    - `quads: Vec<ui.engine.QuadInst>` — rounded rects, squircles, borders, linear gradients, shadows, glows, frosted layers.
    - `strokes: Vec<ui.engine.StrokeInst>` — quadratic Bézier & arc strokes with feathering, caps, and dashes (ideal for 270° knob arcs & filter response curves!).
    - `tris: Vec<ui.engine.TriInst>` — per-vertex colored triangles (ideal for filled EQ curves, 160-band spectral waterfalls, and vector artwork!).
    - `runs: Vec<ui.engine.TextRun>` + `glyphs: Vec<ui.engine.GlyphInst>` + `text: Vec<u8>` — embedded-font text rendering.
    - `images: Vec<ui.engine.ImageInst>` — pre-rendered PNG sprites (`reverberb` comic layers) and dynamic pixel-canvas textures.
    - `clips: Vec<ui.engine.ClipRect>` — axis-aligned and rounded-corner clip regions.
  - **Bypassing `v.canvas`'s 256-stroke / 128-triangle cap:** `pkg/ui`'s high-level `v.canvas` node caps at 256 strokes and 128 triangles (`02-blood-language-capabilities.md` §6.2). For dense audio visualizers (e.g., 160-band decaying spectral waterfall in `spectral-afterimage`, 512-point oscilloscopes, or high-res filter/phaser plots in `pathogen-fx`), `blood_dsp_ui` exposes a **`VectorCanvas`** helper that appends `TriInst` and `StrokeInst` directly to `FrameBuffers` (or rasterizes directly into a dedicated `ImageInst` pixel surface) with no artificial 256-primitive ceiling!

### 3.2 Embedded Fonts & Sprite Assets (Zero External Scripts)

All 6 local plugins embed OFL `.ttf` fonts (and PNG sprites in `reverberb`) directly into the binary so UIs render identically across macOS, Windows, and Linux with zero OS font fallback drift. Rather than duplicating Python `res2c.py` or CMake `file(READ ... HEX)` scripts:
- `blood-dsp` CLI provides a built-in `assets` step (`package.blood` / `plugin.toml` asset manifest) generating deterministic `.blood` modules with `pub const FONT_INTER_REGULAR: [u8; N] = [...]` stored directly in `.rodata` (Blood `0.0.25` reads large `const` byte arrays straight from `.rodata` with zero stack copy — `02-blood-language-capabilities.md` §3.1!).
- Font rasterization uses a lightweight pure-Blood TrueType glyph rasterizer (cached per `(font_id, size_px_q4, glyph_id)` into a per-instance R8 glyph atlas — **never** a process-global static atlas!), paired with `pkg/image` for PNG sprite decoding at editor spawn time.

### 3.3 Reusable Audio Widget Kit (`blood_dsp_ui.widgets`)

Directly unifies the ~3,000+ LOC of duplicated NanoVG widget code across `awakth`, `nineohnine`, `pathogen-fx`, `threeohthree`, `reverberb`, and `spectral-afterimage`:

| Widget / Helper | Required Behaviors (Verified from `01-local-plugins-audit.md` §6.2) |
|---|---|
| **`RotaryKnob`** | 270° swept arc (`StrokeInst`) + pointer tick; unipolar or bipolar (center-origin) fill; optional live modulation arc overlay (`awakth` poly/LFO mod); vertical + horizontal drag; `Shift` fine-adjustment (0.1× sensitivity); double-click or right-click reset to default; hover & keyboard focus rings; dimmed/disabled state; emits `begin_edit` / `set_param_norm` / `end_edit` host automation gestures. |
| **`ScrollAccumulator`** | Accumulates fractional macOS smooth-trackpad scroll deltas (`f32`) with configurable detent threshold (`±1.0`), emitting crisp integer steps for stepped/enum params and smooth scaled increments for continuous knobs (preventing trackpad stall/skip bugs). |
| **`NumericTextEntry`** | Inline editing overlay triggered by double-click or `Enter` on any focused knob/label; parses physical units (`Hz`/`kHz`, `ms`/`s`, `dB`, `%`, `ct`, `st`, `BPM`, `×`) via `blood_dsp_params` bidirectional parser (locale-independent `,` and `.` decimal handling); `Enter` commits + resigns focus back to host DAW; `Escape` cancels + resigns focus. |
| **`DropdownMenu` & `ContextMenu`** | Overlay popup clamped inside viewport bounds; supports 68–110+ item enums (`pathogen-fx` Chorus Shape, `awakth` Mod Destinations) with scrollable list & type-to-filter; right-click `ContextMenu` supports modulation quick-assign (`awakth` `QuickMod`) and MIDI learn. |
| **`StepGrid`** | Configurable rows × steps (e.g., 11×16 for `nineohnine`, 16-step pitch/accent/slide lanes for `threeohthree`); click-drag painting, right-click accent/flam toggle, live playhead column highlight & hit lamps driven by `TelemetryBus`. |
| **`ResponsePlot`** | Shared-math 2D coordinate plot (`x`: log Hz or linear ms/dB; `y`: dB or amplitude) emitting anti-aliased polyline `StrokeInst` + shaded fill `TriInst`; supports dual static + live-modulated ghost curves (`awakth` filter, `pathogen-fx` 7-unit plots). |
| **`SpectrumWaterfall` & `Oscilloscope`** | 64–256 band log-frequency spectrum + decaying waterfall (`spectral-afterimage`) with optional interactive 2D drag handle (Pivot/Bend); zero-crossing-triggered time-domain oscilloscope pulling from `SpscRing<f32>`. |
| **`PeakMeter`** | Stereo or multi-bus (up to 12-ch for `nineohnine`) segmented/smooth bar meter with peak-hold tick, clip indicator latch, and `dt`-normalized visual decay (`CADisplayLink` 60/120 Hz invariant!). |
| **`PianoKeybed`** | On-screen interactive octave-scrollable keyboard emitting UI→Audio audition notes via `CommandChannel` + highlighting live active MIDI keys via `u64`/`[u64; 2]` key bitmask; supports optional QWERTY keyboard audition in Standalone/Preview mode. |
| **`SpriteLayer`** | Composites pre-rendered PNG layers (`ImageInst`) with live vector overlays and parameter-driven transforms (`reverberb` animated comic art). |
| **`Tooltip` & `FileBridge`** | Hover-delayed viewport-clamped tooltip bar/popover from `ParameterSpec.tooltip`; cross-platform `FileBridge` (`save_file_dialog`, `open_file_dialog`, `begin_file_drag` for `.mid`/`.wav`/`.syx` drag-out to DAW timeline — generalizing `nineohnine/plugin/ui/FileDrag.mm` across macOS/Win/Linux!). |

### 3.4 Hardware Synth Editor & Librarian Widget Suite (`blood_dsp_ui.hw_widgets`)

Grounded in the read-only architectural findings on AURA Plugins (`Access Virus Editor` / `Roland JP-80x0 Editor`), `sysex-util`, and `virooos` ([`08-sysex-and-hardware-editors.md`](../research/08-sysex-and-hardware-editors.md) §1, §6), `blood_dsp_ui` provides a first-class set of pure-Blood UI widgets bound to **`packages/blood_dsp_hw`** via `ui.inbox` and `TelemetryBus` (keeping `service MidiHardware` strictly off the RT audio thread!):

| Hardware Editor Widget | State Binding & UX Behavior |
|---|---|
| **`MidiPortPicker`** | Paired Hardware MIDI **Input** + **Output** + **Device ID** + **Channel** selector with 3-tier port fingerprint matching (survives USB re-enumeration), hot-plug device refresh, active protocol badge (`MIDI 1.0`, `MPE`, `MIDI 2.0 UMP`), and explicit **Direct OS MIDI** vs **Host SysEx** toggle (defaulting to Direct OS MIDI because Ableton/Logic/Cubase strip or throttle host SysEx). |
| **`MidiActivityLeds`** | Low-latency independent `TX`, `RX`, `SysEx`, `Clock (0xF8)`, and `Echo Suppressed` activity LEDs driven by lock-free `Atomic<u32>` event counters (decayed smoothly on the 60/120 Hz UI frame tick with zero polling lock contention). |
| **`BulkTransferBar`** | Non-modal status strip displaying `BulkTransferFsm` phase (`ProbingIdentity`, `StreamingPackets`, `Waiting [WAIT]`, `Retrying`, `Completed`, `Failed`), progress bar + packet/byte counter, `[Cancel]` button, and a mandatory **SafeMode Confirmation Modal** whenever `SysExParamBinding.is_destructive == true` (e.g., Flash bank overwrite or firmware update like `jt4000`). |
| **`PatchBrowser`** | Virtualized scrollable bank/patch librarian powered by first-party **`pkg/bsqlite` (WAL) + `pkg/fuzzy` + `pkg/watch`** (eliminating external `@rpath/libsqlite.dylib` dependencies!): fuzzy instant search, category/model/favorite filter chips (favorites keyed by content hash + path/slot so DB rebuilds never lose stars), virtual search banks matching hardware RAM/ROM bank cursor UX, arrow-key live Edit-Buffer auditioning (never clobbering hardware Flash!), and drag-and-drop `.syx`/`.mid` bank import/export. |
| **`HwControlToolbar`** | Unified top bar providing: **A/B Compare & Revert**, **Init Patch**, **`ParamScope` Section Presets** menu (load/save Osc, Filter, Env, LFO, FX, or Mod Matrix individually), **Safe Smart Randomizer** (per-section Lock mask, randomization amount `0..100%`, automatic exclusion of Master Volume/Pan/MIDI Channel/Routing), **Patch Morph A↔B** slider (driving 30 Hz coalesced TX), **Total Recall Sync Banner** (`AskUser` safe default: `[Send to Synth] [Pull from Synth] [Keep Offline]`), and a one-click **Hardware Audio Bridge Latency Ping** button (measuring MIDI-out → DAC → ADC round-trip PDC!). |
| **`ActivePartStrip`** | Compact 16-part multitimbral selector + **32–64 Assignable Automation Macro Slot** mapper implementing the tiered parameter exposure strategy (`08-sysex-and-hardware-editors.md` §6.6) — giving full 16-part DAW automation while keeping plugin open times `< 5 ms` (avoiding AURA Virus Editor's empirical 11,606-parameter `1,399.8 ms` cold / `595.8 ms` warm `auval` tax!). |

---

## 4. `blood_dsp_ui_cpu` (`caps: []`): Tier-1 Pure-Blood SIMD 2D Software Rasterizer

### 4.1 Why Tier-1 CPU SIMD Rasterization Is the Optimal Default

| Property | Tier-1 Pure-Blood SIMD CPU (`blood_dsp_ui_cpu`) |
|---|---|
| **GPU driver crash risk** | **Zero** — immune to OpenGL `0xC0000005`, stale stencil buffers, AMD/NVIDIA mixed-DPI bugs, Vulkan ICD mismatches, and `wgpu` device-loss panics. |
| **Multi-instance memory (10 open editors)** | ~15–40 MB total (one BGRA8/RGBA8 framebuffer per open editor; released immediately on close). |
| **Cold open time** | **< 5 ms** (zero shader compilation, zero browser process startup, zero white flash). |
| **Binary size overhead** | **~200–450 KB** (pure Blood compiled with LLVM `-O3` + NEON/SSE2). |
| **Windows MSVC support** | **100% native** (`CreateDIBSection` + `BitBlt` — permanently eliminates Helge's MinGW-w64 `GL/glext.h` hack). |
| **Offscreen CI screenshot testing** | **100% bit-exact** across macOS, Linux, Windows, and headless CI containers (no GPU, no Xvfb, no screen-recording permission!). |
| **Frame time on typical plugin UI** | **< 1.0–2.5 ms/frame** at 2× Retina using 32×32 px dirty-tile culling + `simd<f32, 4>` / `simd<u32, 4>` scanlines. |

### 4.2 Rasterization Pipeline & 32×32 Dirty-Tile Compositor

`blood_dsp_ui_cpu` maintains a per-editor **`CpuRenderer`** struct owning:
- **`color_buf: Vec<u32>`** (premultiplied BGRA8 on macOS/Windows or native X11 byte order on Linux, aligned to 64 bytes for SIMD stores; allocated/resized strictly on `spawn`/`set_size`/`set_scale`).
- **`tile_grid: TileCache`** dividing the physical pixel buffer into **`32 × 32` pixel tiles** (`tiles_x = ceil(w / 32)`, `tiles_y = ceil(h / 32)`):
  1. **Binning & Per-Tile Command Hash:** Each frame, iterate emitted `FrameBuffers` primitives (`QuadInst`, `TriInst`, `StrokeInst`, `GlyphInst`, `ImageInst`), clip to `ClipRect`, bin primitive indices into intersecting 32×32 tiles, and accumulate a fast 64-bit FNV/xxHash of `(clip, primitive_bytes)` per tile.
  2. **Dirty-Tile Culling:** Compare each tile's hash against `prev_tile_hashes[tile_idx]`. **Unchanged tiles are skipped completely** (on an idle or single-knob-drag frame, 85–98% of tiles do zero raster work!).
  3. **SIMD Tile Rasterization (`simd<f32, 4>`):** For each dirty tile, process 4 horizontal pixels per iteration:
     - **`QuadInst`:** Analytical signed-distance field (SDF) for rounded rectangles & squircles (`r_tl, r_tr, r_br, r_bl`), smooth 1-pixel analytical anti-aliasing (`clamp(0.5 - sdf, 0.0, 1.0)`), inner border stroke, linear gradient interpolation, and analytical Gaussian box-shadow approximation (Evan Wallace / *MadeByEvan* `erf`-based fast box shadow — zero multi-pass blur buffer!).
     - **`StrokeInst`:** Analytical capsule / quadratic Bézier / circular-arc distance evaluation with round/butt caps, dash phase, and anti-aliased feathering — crisp 270° rotary knob arcs and smooth EQ curves at any Retina DPI!
     - **`TriInst`:** Half-space edge-function triangle rasterizer (4 pixels in parallel via `simd<f32, 4>` edge stepping, 4×4 or analytical edge coverage AA, per-vertex linear color interpolation).
     - **`GlyphInst` / `ImageInst`:** Subpixel-positioned R8 glyph atlas alpha blending (`src_alpha * glyph_cov`) and bilinear/nearest premultiplied RGBA sprite blitting.
     - **Premultiplied `source-over` sRGB/linear blend:** Vectorized 4-pixel-at-a-time blending (`out = src + dst * (1 - src_a)`).
  4. **Coalesced Dirty-Rect Present:** Merge dirty tiles into 1–8 bounding `DirtyRect`s and hand `(color_buf.ptr, stride, dirty_rects)` to `shims/platform_view/` for minimal-bandwidth blit!

---

## 5. Minimal Native Child-View Shim (`shims/platform_view/`, ~600 LOC Total)

### 5.1 Unified C-ABI Surface (`shims/platform_view/blood_view.h`)

All three OS shims implement one tiny C header (~70 LOC) invoked from `blood_dsp_cabi`:

```c
typedef struct BloodDirtyRect { uint32_t x, y, w, h; } BloodDirtyRect;

typedef struct BloodHostEvent {
    uint32_t kind;   // Matches Blood ui.engine.HostEvent exactly
    uint32_t mods;
    int32_t  a;
    int32_t  b;
    uint64_t t_ns;
} BloodHostEvent;

typedef struct BloodViewCallbacks {
    void* user_data;
    // Returns 1 if plugin consumed the event (0 = forward unhandled key to DAW!)
    int  (*on_event)(void* user_data, const BloodHostEvent* ev);
    void (*on_frame)(void* user_data, uint64_t now_ns, uint64_t target_ns);
    void (*on_scale_changed)(void* user_data, float new_scale);
    void (*on_size_changed)(void* user_data, uint32_t logical_w, uint32_t logical_h);
} BloodViewCallbacks;

typedef struct BloodPlatformView BloodPlatformView;

BloodPlatformView* blood_view_create(
    uint32_t platform_api,        // 1=Cocoa, 2=Win32, 3=X11, 4=WaylandFloating
    void*    parent_handle,       // NSView*, HWND, or (void*)(uintptr_t)X11Window
    uint32_t logical_w,
    uint32_t logical_h,
    float    initial_scale,
    const BloodViewCallbacks* cbs);

void blood_view_destroy(BloodPlatformView* view);
void blood_view_set_size(BloodPlatformView* view, uint32_t logical_w, uint32_t logical_h);
void blood_view_set_scale(BloodPlatformView* view, float scale);
void blood_view_set_visible(BloodPlatformView* view, int visible);
void blood_view_present_bgra(
    BloodPlatformView* view,
    const uint8_t* pixels,
    uint32_t phys_w,
    uint32_t phys_h,
    uint32_t stride_bytes,
    const BloodDirtyRect* dirty_rects,
    uint32_t dirty_count);

// Linux host reactor hooks (no-ops on macOS/Windows):
int  blood_view_get_x11_fd(BloodPlatformView* view);
void blood_view_pump_x11_events(BloodPlatformView* view);
void blood_view_on_host_timer(BloodPlatformView* view, uint64_t now_ns);
```

### 5.2 macOS (`shims/platform_view/platform_view_macos.m`, ~220 LOC)

- **Zero Objective-C Class Collisions:** On `blood_view_create`, dynamically allocate a unique `NSView` subclass via `objc_allocateClassPair([NSView class], "BloodDspView_<16hex>", 0)` and a weak display-link proxy class (similarly unique), attach methods via `class_addMethod`, store `BloodPlatformView*` in an ivar/associated object, and call `objc_disposeClassPair` inside `dealloc` after `[super dealloc]` (or on final release). Two different Blood plugins (and VST3 + CLAP + AUv2 builds of the *same* plugin) loaded in Logic Pro / Ableton / REAPER can **never** collide.
- **Coordinate System & Mixed-DPI Perfection:**
  - `isFlipped` → `YES` (top-left origin).
  - `acceptsFirstMouse:` → `YES` (first click on inactive plugin window acts immediately).
  - `preservesContentInLiveResize` → `NO`.
  - After `[parentView addSubview:childView]`, query `childView.window.backingScaleFactor` (falling back to `NSScreen.mainScreen.backingScaleFactor` only if unrealized) and override `viewDidMoveToWindow` + `viewDidChangeBackingProperties` to fire `cbs->on_scale_changed` and update `metalLayer.contentsScale` + `metalLayer.drawableSize`.
- **Polite Responder Chain (Zero DAW Shortcut Stealing):**
  - `acceptsFirstResponder` → `YES` (so clicking an inline text box can focus), **but** in `keyDown:` and `performKeyEquivalent:`:
    - Call `int handled = cbs->on_event(user_data, &key_ev)`.
    - If `!handled`, **always** forward: `[super keyDown:event]` (for `keyDown:`) or `return NO` (for `performKeyEquivalent:`). Transport `Space`, `Cmd+Z`, `Delete`, and `R` flow uninterrupted to the DAW unless a Blood `NumericTextEntry` or text field explicitly claims them!
  - Implement minimal `NSTextInputClient` hooks (`insertText:replacementRange:`) for Unicode/dead-key input inside text fields.
- **`CAMetalLayer` Zero-Shader Blit + `CADisplayLink` Frame Pacing:**
  - Override `makeBackingLayer` returning `[CAMetalLayer layer]` with `wantsLayer = YES`, `pixelFormat = MTLPixelFormatBGRA8Unorm`, `framebufferOnly = NO`, `maximumDrawableCount = 3`, `presentsWithTransaction = NO`.
  - On `blood_view_present_bgra`: upload only `dirty_rects` into a per-view `MTLTexture` (`MTLStorageModeShared`, zero-copy unified memory on Apple Silicon!) via `replaceRegion:mipmapLevel:withBytes:bytesPerRow:`, then `MTLBlitCommandEncoder copyFromTexture:` into `nextDrawable.texture` and `presentDrawable:`. (Automatic `CGContextDrawImage` fallback if `MTLCreateSystemDefaultDevice()` is nil in a headless VM!)
  - Because Blood `0.0.25` floors at **`MACOSX_DEPLOYMENT_TARGET=14.4`**, use **`[childView displayLinkWithTarget:weakProxy selector:@selector(onDisplayLink:)]`** added to `[NSRunLoop mainRunLoop]` in `NSRunLoopCommonModes` unconditionally — automatic ProMotion 120 Hz / 60 Hz tracking, automatic sleep/occlusion pause, and explicit `[link setPaused:YES]` on `blood_view_set_visible(view, 0)` or `viewWillMoveToWindow:nil`.

### 5.3 Windows (`shims/platform_view/platform_view_win32.c`, ~200 LOC)

- **100% MSVC-Native, Zero OpenGL, Zero Class Collisions:**
  - Generate a unique `WNDCLASSW` name `"BloodDspView-<guid>"` via `CoCreateGuid`, call `RegisterClassW`, create the child window with `CreateWindowExW(0, atom, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, phys_w, phys_h, parent_hwnd, NULL, hinst, view)`, store `view` in `GWLP_USERDATA`, and strictly call `DestroyWindow` → `UnregisterClassW` on `blood_view_destroy`.
- **Per-Monitor V2 (PMv2) DPI Discipline:**
  - Dynamically load `GetWindowDpiAwarenessContext`, `GetThreadDpiAwarenessContext`, `SetThreadDpiAwarenessContext`, `GetDpiForWindow`, and `GetWindowDpiHostingBehavior` from `user32.dll`.
  - **Never call `SetProcessDpiAwarenessContext`** inside a plugin DLL. Query the parent's DPI awareness context; if mixed hosting is supported, scope `SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` strictly around `CreateWindowExW` and restore the previous thread context immediately afterward.
  - Handle **`WM_DPICHANGED_AFTERPARENT` (0x02E3)** by querying `GetDpiForWindow(hwnd) / 96.0f` and notifying Blood (`cbs->on_scale_changed`). Also install a safe `SetWindowSubclass` on `parent_hwnd` (removed on `WM_NCDESTROY` or `blood_view_destroy`) to catch top-level `WM_DPICHANGED` in non-PMv2 hosts.
- **Zero-Glitch Blit & Frame Pacing:**
  - Allocate a top-down 32-bit `CreateDIBSection` (`biHeight = -(LONG)phys_h`, `BI_RGB` = native BGRA8 matching `blood_dsp_ui_cpu`!) selected into a per-view memory `HDC`. Copy `dirty_rects` directly into the DIB bits and call `InvalidateRect` + `BitBlt` inside `WM_PAINT` (zero flicker, `WM_ERASEBKGND` returns `1`).
  - Drive 60/120 Hz pacing via a lightweight per-editor waitable timer / `DwmFlush` wakeup posting a coalesced `WM_APP + 1` frame message (guarded by an `InterlockedExchange` pending flag so messages never queue up during modal drag loops!), stopped immediately on `blood_view_set_visible(view, 0)`.
- **Keyboard Focus:** Forward unhandled `WM_KEYDOWN` / `WM_KEYUP` to `parent_hwnd` (via `PostMessageW` / `DefWindowProcW`) unless a text input is focused.

### 5.4 Linux (`shims/platform_view/platform_view_x11.c`, ~180 LOC)

- **Multi-Instance X11 Embedding (Works on Native X11 AND XWayland):**
  - Open a **per-instance X11 connection** (`xcb_connect` / `XOpenDisplay`) so concurrent plugin editors never contend on global Xlib state.
  - Create the child window (`XCreateWindow` / `xcb_create_window`) using the parent's visual depth OR, for 32-bit ARGB visuals, explicitly passing both a matching **`colormap`** and **`border_pixel = 0`** (preventing X11 `BadMatch` errors verified in `baseview/src/platform/x11/xcb_window.rs:54-57`).
  - Write `_XEMBED_INFO = { 0, 1 }` (`XEMBED_MAPPED`), set `XdndProxy` on parent and child, select `StructureNotifyMask` on parent, call `XReparentWindow(dpy, child, parent, 0, 0)`, `XMapWindow`, `XFlush`.
- **Host Reactor Integration (Zero Rogue Polling Threads):**
  - Expose `blood_view_get_x11_fd(view)` (`ConnectionNumber(dpy)` / `xcb_get_file_descriptor(conn)`) for the CLAP adapter (`clap.posix-fd-support` `register_fd` with `CLAP_POSIX_FD_READ`) and VST3 adapter (`Steinberg::Linux::IRunLoop::registerEventHandler`).
  - On `blood_view_pump_x11_events(view)`, **drain ALL pending events** (`while (XPending(dpy) > 0)` / `xcb_poll_for_event`) because CLAP's `on_fd` is **level-triggered**.
  - Register a **16 ms (60 Hz)** periodic timer via `clap.timer-support` / `IRunLoop::registerTimer` / LV2 `ui:idleInterface` driving `blood_view_on_host_timer(view, now_ns)` (fixing `nineohnine`'s 30 Hz late-playhead issue while remaining paused when hidden).
- **Zero-Copy Blit (`MIT-SHM`):**
  - Detect `MIT-SHM` (`XShmQueryExtension`); allocate a `shmget`/`shmat` backed `XImage` and present only `dirty_rects` via `XShmPutImage` (zero socket copy!). Fall back automatically to `XPutImage` if `MIT-SHM` is unavailable (e.g., SSH X forwarding).
- **Wayland Forward Compatibility:**
  - Because `CLAP_WINDOW_API_WAYLAND` does not yet standardize embedded surfaces (`free-audio/clap#474`, open Oct 2026) and Bitwig/REAPER/Ardour still rely on X11/XWayland for embedded plugins, X11 is the Day-1 Linux production path. Keeping `BloodPlatformView` behind `blood_view.h` allows adding a `platform_view_wayland.c` (`xdg-shell` + `xdg-foreign-v2` floating windows + future CLAP fd/token or VST3 3.8 `IWaylandHost` subsurfaces) in `M6` with zero changes to `blood_dsp_ui` or `blood_dsp_ui_cpu`.

---

## 6. Split 2-WASM Browser GUI (`shims/web/`), Tier-2 GPU & Tier-3 WebView Backends

### 6.1 Split 2-WASM Browser GUI Architecture (`shims/web/`, `--format wasm|wam2|wclap`)

Empirically verified on local Blood `0.0.25` (`--target wasm32-unknown --emit cdylib`, [`06-web-audio-and-wasm.md`](../research/06-web-audio-and-wasm.md) §2–4), Blood DSP compiles desktop DSP and UI to the browser with **zero Emscripten, zero WASI-SDK, and zero WASM host imports**, splitting audio and UI cleanly into **two separate `.wasm` modules**:

```mermaid
flowchart LR
    subgraph Worklet["AudioWorkletGlobalScope (Audio Thread)"]
        DSP["dsp.wasm (bare wasm32-unknown, 0 imports, SIMD128)\n~15-90 KB gzipped | DENORM_BIAS mandatory\n0 memory.grow in process() | JS try/catch trap guard"]
    end

    subgraph Bridge["Dual-Transport Bridge (shims/web/runtime/)"]
        SAB["SabRingTransport\n(if globalThis.crossOriginIsolated:\nSharedArrayBuffer Atomics SPSC + TripleBuffer)"]
        PORT["MessagePortTransport Fallback\n(zero COOP/COEP headers / Safari:\nping-pong transferable ArrayBuffers)"]
    end

    subgraph Main["Browser Main Thread (Shadow DOM Element / WAM2 createGui() / WCLAP iframe)"]
        UIWASM["ui.wasm (lazy-loaded, non-shared WebAssembly.Memory)\nTier-1 blood_dsp_ui_cpu SIMD128 (~40-90 KB gzipped)\nOR opt-in pkg/ui/web Surface (~272 KB gzipped)"]
        CANVAS["Shadow DOM canvas + ResizeObserver (dpr)\nZero-copy ImageData -> putImageData(dirtyRects)\n+ Hidden HTML input NumericTextEntry Popover"]
        INPUT["WebMIDI + Safari QWERTY Keyboard Fallback\n+ AudioContext.resume() Gesture Unlock Overlay"]
    end

    DSP <--> Bridge <--> UIWASM
    UIWASM -->|"dirty RGBA rects"| CANVAS
    INPUT --> Bridge
    CANVAS -->|"PointerEvent (setPointerCapture) / Wheel / Key"| UIWASM
```

- **Why a Separate Non-Shared `ui.wasm` Matters:**
  1. Keeps `dsp.wasm` inside `AudioWorkletGlobalScope` ultra-lean (`15–90 KB` gzipped, `3.68 ns/sample` in V8) — UI code is lazy-loaded on the main thread **only** when `createGui()` / `mountUi()` is called.
  2. Browsers throw a `TypeError` if `new ImageData(new Uint8ClampedArray(mem.buffer, ...))` wraps a `SharedArrayBuffer`. Because `ui.wasm` owns a **non-shared** `WebAssembly.Memory` (independent from the `SharedArrayBuffer` SPSC transport rings), `canvas-ui.js` wraps `ui.wasm`'s RGBA framebuffer **zero-copy** in `ImageData` and blits only dirty 32×32 tile bounding rects via `ctx.putImageData(img, 0, 0, x, y, w, h)`.
- **Three Selectable Browser GUI Modes (`--web-ui`):**
  1. **`--web-ui cpu-canvas` *(Default)*:** Compiles Tier-1 `blood_dsp_ui_cpu` into `ui.wasm` (~40–90 KB gzipped, 0 imports, SIMD128) mounted inside a **Shadow DOM** `<canvas>` — delivering **100% pixel-identical desktop parity** across Standalone ESM, WAM 2.0 `createGui()` hosts (`sequencer.party`, `wam-studio`, Amped Studio), and WCLAP `clap.webview/3` (`get_resource()`). Uses `ResizeObserver` (`devicePixelContentBoxSize` + `dpr`), `PointerEvent.setPointerCapture` for off-knob drags, wheel `ScrollAccumulator`, and a positioned transparent `<input>` popover for `NumericTextEntry` physical-unit editing + ARIA slider attributes.
  2. **`--web-ui blood-web` *(Opt-In)*:** Compiles Blood `0.0.25`'s first-party **`pkg/ui/web`** (`ui.web.Surface<Msg>`, empirically verified in Probe 4 at `272 KB` gzipped, 0 imports) with WebGPU (`ui.wgsl`) primary + Canvas 2D fallback + full semantic DOM `A11yNode` / IME mirror *(with Shadow-DOM scoping wrapper for multi-instance WAM hosts)*.
  3. **`--web-ui dom` *(Opt-In Lightweight Auto-GUI)*:** Zero-WASM `<blood-dsp-controls>` Web Component auto-generated from `plugin-meta.json` (`ParamSpec[]`) for minimal headless/WCLAP bundles.
- **Browser-Specific Mandatory Ergonomics (`shims/web/runtime/midi-unlock.js`):**
  - **Safari QWERTY & On-Screen Keybed Fallback:** Because Safari (macOS & iOS) lacks native Web MIDI API support (`06-web-audio-and-wasm.md` §1.4), web previews and instrument bundles always pair optional `navigator.requestMIDIAccess({ sysex })` with clickable `PianoKeybed` / QWERTY keyboard input and WAM2 `wam-midi`/`wam-mpe` routing.
  - **`AudioContext` Autoplay Gesture Unlock:** Automatically detects `audioContext.state === 'suspended'` and binds a one-shot `pointerdown`/`keydown` listener (plus optional unobtrusive click-to-enable audio pill in Standalone preview) calling `await audioContext.resume()`.
  - **`COOP`/`COEP` Resilience:** Because Safari lacks `COEP: credentialless`, `shims/web/runtime/` never assumes `SharedArrayBuffer` exists — automatically using `SabRingTransport` when `crossOriginIsolated === true` (`COOP: same-origin` + `COEP: require-corp`) and falling back transparently to ping-pong transferable `MessagePortTransport` otherwise.

### 6.2 Optional Native Tier-2 GPU & Tier-3 WebView Backends (`M6`)

Because every plugin editor implements the same `Editor` trait and `blood_dsp_ui` emits pure `ui.engine.FrameBuffers`, upgrading a plugin from Tier-1 CPU to Tier-2 GPU requires **zero changes to plugin UI code**:

1. **Tier-2 GPU Backend (`blood_dsp_ui_gpu`, Milestone `M6`):**
   - Consumes the exact same `ui.engine.FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `GlyphInst`, `ImageInst`, `ClipRect`) using Blood `0.0.25`'s built-in **`ui.engine.abi_metal_header()`** (`@derive(abi.Metal)` / `@derive(abi.Wgsl)` / `@derive(abi.Hlsl)`!).
   - Native stateless backends only (**Metal** on macOS via `CAMetalLayer`, **D3D11** on Windows, **Vulkan** on Linux with automatic fallback to Tier-1 CPU if Vulkan/GPU init fails).
   - Unlocks 120 fps 4K full-screen shaders, large Gaussian bloom, backdrop blur, and particle visualizers — with zero external C++ framework dependency (an optional C-ABI bridge to `VitalAudio/visage` can also plug into `Editor` if desired, provided its macOS Obj-C class names are dynamically randomized).
2. **Tier-3 WebView Backend (`blood_dsp_ui_webview`, Milestone `M6`, Strictly Opt-In) & WCLAP `clap.webview/3`:**
   - Separate opt-in package implementing `Editor` over a thin CHOC-style native WebView shim (`WKWebView` + `WKURLSchemeHandler` on macOS, `WebView2` on Windows, `WebKitGTK` on Linux) AND unifying directly with CLAP's **`clap.webview/3`** draft extension (`get_uri`, `get_resource`, binary `send`/`receive`) for WCLAP32 bundles!
   - **Mandatory Safeguards (learned from JUCE 8 & CHOC):**
     - Windows WebView2: per-plugin isolated User Data Folder (or serialized single-environment creation queue preserving `GetThreadDpiAwarenessContext()` to avoid `COMException 0x8007139F` and DPI races).
     - Binary telemetry frames (`ArrayBuffer` / custom scheme polling throttled to `requestAnimationFrame`) rather than per-frame JSON strings.
     - Explicit documentation warning on Linux GTK3 (`libwebkit2gtk-4.1`) vs GTK4 host process symbol collisions (recommending Tier-1 CPU fallback on Linux!).

---

## 7. Out-of-Process-Safe Audio ↔ UI Telemetry & Commands

Blood DSP permanently bans raw plugin-instance pointer casting (`DISTRHO_PLUGIN_WANT_DIRECT_ACCESS`). Every plugin uses the framework's **lock-free `TelemetryBus` and `CommandChannel`**, which run zero-copy in-process and serialize cleanly via `bind.Pack` when a host isolates UI and DSP across process boundaries (Bitwig sandbox, AUv3 `.appex`, REAPER bridged plugins).

### 7.1 The Three Lock-Free Primitives (Apple Silicon 128-Byte Cache-Line Safe)

All concurrently touched atomic indices are padded with Blood `0.0.25`'s **`@align(128)`** / **`std.sync.CachePadded<T>`** so Apple Silicon's 128-byte cache lines (`sysctl hw.cachelinesize == 128`) never suffer false sharing between the RT audio core and UI core:

```blood
namespace blood_dsp_core.rt_sync

/// Atomic f32 wrapper over Blood 0.0.25's Atomic<u32> (Atomic<f32> is unsupported).
pub struct AtomicF32 {
    priv bits: std.sync.Atomic<u32>,
}

pub fn AtomicF32.new(v: f32) -> AtomicF32 {
    AtomicF32 { bits: std.sync.Atomic.new(v.to_bits()) }
}

@inline(always) pub fn AtomicF32.load_relaxed(a: AtomicF32) -> f32 {
    std.f32.from_bits(a.bits.load(std.sync.Ordering.Relaxed))
}

@inline(always) pub fn AtomicF32.store_relaxed(a: AtomicF32, v: f32) -> () {
    a.bits.store(v.to_bits(), std.sync.Ordering.Relaxed)
}

/// Wait-free monotonic peak hold for non-negative linear amplitudes (>= 0.0).
/// Exploits IEEE-754 non-negative float bit order matching unsigned u32 order.
@inline(always) pub fn AtomicF32.update_peak(a: AtomicF32, sample_abs: f32) -> () {
    let clamped = if sample_abs >= 0.0f32 { sample_abs } else { 0.0f32 }
    let cand = clamped.to_bits()
    let cur = a.bits.load(std.sync.Ordering.Relaxed)
    if cand > cur {
        let _ = a.bits.compare_exchange(
            cur,
            cand,
            std.sync.Ordering.Relaxed,
            std.sync.Ordering.Relaxed,
        )
    }
}

/// Called once per UI frame: reads peak since last frame and resets to 0.0.
pub fn AtomicF32.take_peak(a: AtomicF32) -> f32 {
    std.f32.from_bits(a.bits.swap(0u32, std.sync.Ordering.Relaxed))
}
```

| Primitive | Direction | Semantics & Memory Ordering | Concrete Portfolio Use Cases |
|---|---|---|---|
| **`SpscRing<T>`** (`@align(128)` `head` / `tail`, power-of-2 `@overflow(wrap)` mask, pre-allocated in `prepare()`) | Audio → UI (drops newest if UI lags) **OR** UI → Audio (non-blocking `try_push`) | Wait-free `Acquire`/`Release`; cached peer index avoids cross-core cache misses | Time-domain oscilloscope streams; `spectral-afterimage` `Capture`/`Clear` commands; `awakth` on-screen keybed audition triggers; `linear` retired-asset reaper queue (Layer 2 RT safety!). |
| **`AtomicMeterBank<N>`** (`[AtomicF32; N]` + `Atomic<u64>` status/key bitmasks) | Audio → UI | Wait-free `Relaxed` monotonic peak CAS (`update_peak`) + UI-frame `take_peak` | Stereo/12-out peak meters (`nineohnine`), voice count, active key bitmask (`awakth`), step/tempo playhead, overload/fault diagnostics (`spectral-afterimage`). |
| **`TripleBuffer<T>`** (3 inline slots + `@align(128) Atomic<u8>` encoding `ready_idx \| DIRTY`) | Audio → UI **OR** UI → Audio (`nonRealtimeMutatable` pattern like `farbot::RealtimeObject`) | Wait-free `AcqRel` swap on RT side; zero tearing, zero locks on RT side | `spectral-afterimage` 160-band FFT spectrum + 8 voice levels; `awakth` live modulated filter curves; `nineohnine` live edited step patterns; compiled modulation matrix swaps. |

### 7.2 Out-of-Process & Web Dual Transport (`TelemetryTransport` Enum)

Because Blood has no `dyn Trait`, `TelemetryChannel` uses a closed 3-variant enum:
- **`TelemetryTransport.InProcess`:** Direct zero-copy pointer to shared `SpscRing` / `TripleBuffer` / `AtomicMeterBank` inside the plugin instance (used in CLAP, VST3 single-process, AUv2, LV2, Standalone).
- **`TelemetryTransport.Serialized`:** Periodically packs dirty `TripleBuffer` snapshots and queued `CommandChannel` messages using Blood's built-in **`bind.Pack`** into bounded byte packets transmitted over the format's native message pipe (VST3 `IConnectionPoint`/`IMessage`, LV2 `Atom` control ports, AUv3 property/state blocks, WCLAP `clap.webview/3` binary `send`/`receive`, or Blood `std.sys.Fs.mmap_shm_ro_fd` shared memory).
- **`TelemetryTransport.WebDual`:** On `wasm32-unknown` (`--format wasm` / `--format wam2`), `dsp.wasm` writes packed `bind.Pack` telemetry frames into a fixed pre-allocated linear-memory staging slice; `shims/web/runtime/` copies it zero-GC into a `SharedArrayBuffer` `Atomics` SPSC ring when `globalThis.crossOriginIsolated` is true, or transfers a ping-pong `ArrayBuffer` over `MessagePort` when COOP/COEP headers are absent (including Safari!). Plugin UI and DSP code remain **100% identical** across all three modes!

---

## 8. Unified `blood-dsp` Developer CLI (`tools/cli`)

Built in pure Blood using Blood `0.0.25`'s built-in **`@derive(cli.Command)`** (`std.cli`), `tools/cli` replaces ~1,500+ LOC of copy-pasted `CMakeLists.txt`, `justfile`, `patch_dpf.py`, `res2c.py`, `install.cmake`, and CI scripts with a single declarative manifest (`plugin.toml` or `plugin.blood`) and uniform CLI verbs:

### 8.1 CLI Command Specification

| Command | Purpose & Concrete Behavior | Replaces in Helge's Current Repos |
|---|---|---|
| **`blood-dsp new <name> --archetype <synth\|fx\|drum\|midi-fx\|spectral\|hw-editor>`** | Scaffolds a clean workspace member (`dsp/`, `ui/model.blood`, `ui/view.blood`, `plugin.blood`, `tests/`) with strict `caps: []` DSP separation, `UiModel` invariant test, and RT zero-alloc `@budget` test pre-wired. `--archetype hw-editor` also scaffolds `blood_dsp_hw` `DeviceProfile`, `SysExParamBinding`s, `PatchBrowser`, and a `MidiHardware.FakeSynth` test fixture! | Manual repo cloning + renaming across 6 repos |
| **`blood-dsp build [--formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap] [--web-ui cpu-canvas\|blood-web\|dom] [--release] [--universal] [--cpu generic\|native] [--no-simd128] [--deterministic-fp]`** | Compiles pure Blood DSP + UI (`BLOOD_CPU=generic` default for release x86-64, `--rt-prefix <plugin_slug>`, `--opt 3`, optional `-ffp-contract=off` for recursive reverbs like `reverberb`), builds native shims (`shims/{clap_entry,clap_wrapper,lv2,platform_view,midi_hw}` via Clang on macOS/Linux and **native MSVC** on Windows!), compiles embedded `.ttf`/`.png` assets into `.rodata` Blood modules, and auto-generates LV2 `manifest.ttl` + `<plugin>.ttl` (with configurable `rsz:minimumSize`), VST3 `Contents/Resources/moduleinfo.json`, and `plugin-meta.json`. For web formats (`wasm`/`wam2`/`wclap`), targets bare **`wasm32-unknown`** (never `wasm32-wasip1`), auto-detects Homebrew LLVM (`BLOOD_CC`) + `wasm-ld`, invokes the 2-line **`BLOOD_WASM_LD`** wrapper (`--export=clap_entry --export=malloc --export-table --growable-table`) for WCLAP32, builds split `dsp.wasm` + `ui.wasm`, and auto-generates WAM 2.0 **`descriptor.json`** (all 12 `WamIODescriptor` flags!). | `CMakeLists.txt` + `FetchContent` + `patch_dpf.py` + `res2c.py` + MinGW-w64 hacks + manual WAM/WASM build scripts |
| **`blood-dsp bundle [--formats ...] [--universal]`** | Stages clean OS-compliant bundles into `dist/`: native `.clap`, `.vst3`, `.component` (with clean minimal `Info.plist` honoring `HardwareTopology` `aumu`/`aumf`/`aumi` and zero spurious `resourceUsage`!), `.lv2`, Standalone app, plus web bundles (`dist/wasm/` ESM, `dist/wam2/` WAM 2.0, `dist/wclap/` `.wclap.wasm` / `.wclap.tar.gz` with optional `clap.webview/3` UI). Handles Blood `0.0.25`'s linkage matrix automatically: single-file `--emit staticlib` on `macos-arm64` / `linux-x64` / `linux-arm64`, or Universal2 (`lipo`) sibling `cdylib` loaded via `@loader_path/` on macOS desktop and sibling DLL inside `.vst3`/`.clap` bundle on Windows x64 (`01-abi-and-format-adapters.md`). Performs ad-hoc `codesign --force --sign - --timestamp=none` on macOS dev builds. | `CMakeLists.txt` bundle post-build rules + ad-hoc signing |
| **`blood-dsp test [--asan \| --tsan \| --ubsan] [--fuzz 30s] [--tier 1..5]`** | Runs Blood's native + VM test suites (DSP unit tests, `UiModel` geometry proofs, `blood_dsp_midi` Appendix-D/MPE/UMP/SMF tests, `blood_dsp_hw` `MidiHardware.FakeVirus` virtual-synth tests, `pkg/verify` linearizability/property tests, `@budget(max_heap_allocs: 0)` RT tests, offline WAV fixtures, and `blood profile --alloc --compare` regression gates) plus static lint checking zero `std.sync.Mutex`/`Channel`/`Barrier` references reachable from `process()`. | 55 scattered C++ test binaries + `tools/warnings.cmake` |
| **`blood-dsp bench [--save TAG] [--compare TAG]`** | Runs `blood bench` `-O3` microbenchmarks AND real-time-paced audio callback latency benchmarks (reporting median, p95, p99, worst-case % of 64-sample @ 48/96/192 kHz budget, and flagging macOS E-core spikes). | `spectral-afterimage/tools/benchmark.cpp`, `pathogen-fx/tools/dsp_benchmark.cpp` |
| **`blood-dsp preview [--web] [--port 8080] [--no-coep] [--signal <sine\|noise\|chord\|drums\|file.wav>] [--midi-in]`** | Launches the Native Standalone app **OR** (`--web`) a zero-config local HTTP dev server serving `COOP: same-origin` + `COEP: require-corp` (or `--no-coep` to test `MessagePort` fallback!), WebMIDI + Safari QWERTY keyboard fallback, `AudioContext` gesture unlock, and a built-in test signal/chord/MIDI generator (works even for `0→0` MIDI-only plugins like `PathogenArp` and `hw-editor` virtual synth testing — completely eliminating duplicate `*Preview` CMake targets!). | `*Standalone` + `*Preview` duplicate targets |
| **`blood-dsp screenshots [--scales 1,2] [--states default,active,hover] [--out dir] [--diff golden_dir]`** | Runs `blood_dsp_ui_cpu` headlessly to render bit-exact RGBA8 PNG captures at every scale factor and UI state (zero GPU, zero screen-recording permission) and optionally computes per-pixel diff PNGs against checked-in golden screenshots. | `*Capture` OpenGL `glReadPixels` targets + `screenshots.sh` |
| **`blood-dsp validate [--strict] [--web] [--vst-host ../vst-host]`** | Orchestrates external host validators against staged `dist/` bundles: `clap-validator validate --only-failed`, `pluginval --strictness-level 10 --validate-in-process`, `auval -v <type> <subt> <manu> -strict -real-time-safety` (automatically refreshing `AudioComponentRegistrar` and asserting warm open time `< 50 ms`!), `sord_validate` + `lv2lint`, binary LLVM `RTSan`/malloc-interposition check, Helge's Rust `../vst-host` scripted timeline + 10-instance stress test, AND (`--web`) Node v22 WASM parity/0-memory-growth check, WCLAP32 ABI + `wclap-bridge` check, and Playwright Chromium/WebKit `AudioWorklet` + WAM2 `descriptor.json` validation! | Per-repo `just validate`, `awakth/tools/host-test.sh`, `host_check.py` |
| **`blood-dsp install [--user \| --system]`** | Copies staged bundles to standard OS plugin directories (`~/Library/Audio/Plug-Ins/{CLAP,VST3,Components,LV2}`, `~/.clap`/`~/.vst3`/`~/.lv2`, `%CommonProgramFiles%\{CLAP,VST3}`). | `tools/install.cmake` + `justfile` install rules |
| **`blood-dsp sign --identity <id>` & `blood-dsp notarize --profile <keychain>`** | Signs all macOS bundles with Developer ID + hardened runtime (`--options runtime`), submits zips via `xcrun notarytool submit --wait`, and runs `xcrun stapler staple` (automatically skipping plain `.dylib` inside `.lv2` bundles, matching Helge's proven `nineohnine/justfile:118-143` recipe). | Duplicated `just sign` / `just notarize` scripts |

### 8.2 Declarative `cli.Command` Skeleton in Authentic Blood `0.0.25`

```blood
namespace blood_dsp_cli

@derive(cli.Command) pub enum Command {
    New { name: str, archetype: str = "fx" },
    Build { formats: str = "clap,vst3,auv2,lv2,standalone", web_ui: str = "cpu-canvas", release: bool = false, universal: bool = false, cpu: str = "generic", no_simd128: bool = false, deterministic_fp: bool = false },
    Bundle { formats: str = "clap,vst3,auv2,lv2,standalone", universal: bool = false },
    Test { tier: u8 = 5u8, asan: bool = false, tsan: bool = false, fuzz_secs: u64 = 0u64 },
    Bench { save: Option<str> = .None, compare: Option<str> = .None },
    Preview { web: bool = false, port: u16 = 8080u16, no_coep: bool = false, signal: str = "chord", midi_in: bool = true },
    Screenshots { scales: str = "1,2", out: str = "target/screenshots", diff: Option<str> = .None },
    Validate { strict: bool = true, web: bool = false, vst_host: Option<str> = .None },
    Install { system: bool = false },
    Sign { identity: str },
    Notarize { profile: str },
}
```

---

## 9. 6-Tier Automated Verification & CI Testing Harness (`blood_dsp_test`)

Every Blood DSP framework crate and every user plugin inherits a standardized **6-tier verification pyramid** designed so DSP bugs, RT-safety regressions, GUI layout overlaps, and host-format incompatibilities are caught automatically before a DAW is ever launched.

```mermaid
flowchart TB
    T1["Tier 1: Headless Unit, IR/FFT, UiModel, MIDI 2.0/MPE & FakeVirus HW Proofs\n(blood test + pkg/verify linearizability + MidiHardware.FakeVirus)"]
    T2["Tier 2: Aliasing, THD+N & MIDI 1.0/MPE/UMP/SysEx Fuzz Sweeps\n(1/10/15 kHz @ 44.1 kHz + blood test --fuzz --replay)"]
    T3["Tier 3: Block-Size Invariance, Scalar-vs-SIMD, Native-vs-WASM & Bypass Nulls\n({0,1,17,53,64,127,256,1000,4096} + Node v22 wasm32 parity < -120 dBFS)"]
    T4["Tier 4: Deterministic Golden WAV Fixtures & Offscreen PNG Captures\n(BS.1770-4 LUFS/peak/click check + bit-exact blood_dsp_ui_cpu PNG diff)"]
    T5["Tier 5: 4-Layer RT-Safety, WASM 0-Growth & Denormal Gate\n(needs {}, linear, @budget(0 alloc), --asan/--tsan, RTSan, 0 memory.grow)"]
    T6["Tier 6: Native & Web Format Validators, Multi-Instance Stress & Real Hosts\n(clap-validator, pluginval L10, auval, lv2lint, ../vst-host, Playwright WAM2/WCLAP)"]

    T1 --> T2 --> T3 --> T4 --> T5 --> T6
```

### 9.1 Detailed Specification of Each Tier

| Tier | Execution Engine & Speed | Mandatory Assertions & Failure Thresholds |
|---|---|---|
| **Tier 1: Pure Headless Unit, IR/FFT, `UiModel`, MIDI 2.0/MPE & `FakeVirus` Proofs** | `blood test` (sub-second, runs on every save) | - Analytical impulse-response FFT check across `44.1 / 48 / 96 / 192 kHz` (filter -3 dB cutoff ±0.1 dB, oversampler Nyquist stopband ≥ 90–120 dB, DC blocker 0 Hz < -60 dB).<br>- Parameter round-trip formatting & parsing across all params (`value_to_string` ↔ `string_to_value` matching `awakth/tests/vst3_host.cpp:126-175`).<br>- `assert_ui_model_invariants`: zero overlapping controls, full viewport containment across all scales/bounds, center-point hit-test round-trip, `ScrollAccumulator` proofs.<br>- `pkg/verify` finite-state **linearizability** & property proofs on `SpscRing<T>`, `TripleBuffer<T>`, and `VoiceManager` (`verify.spec` + `linearizable`).<br>- **`blood_dsp_midi` Protocol Suite:** Exhaustive `M2-115-U` Appendix-D bit-scaling (`0..127`, `0..16383`, `0..65535`, monotonicity + Note-On vel `0x0000..0x01FF -> 1` guard); Running Status + mid-SysEx `0xF8` interleaving; MPE `RPN 00 06` MCM collision matrix & Note-Off pitch-latching (zero swoop on channel reset); MIDI 2.0 `MT=0x4` Pitch 7.9 / Pitch 7.25 / Per-Note Pitch Bend (`00 07`) / Per-Note Management `Detach`/`Reset`; SMF `.mid` byte-exact golden (`NineOhNine`).<br>- **`blood_dsp_hw` Virtual-Synth Suite (`provide { MidiHardware.FakeVirus(...) }`):** Deterministic zero-hardware CI tests for Universal Identity Probe, 6-byte chunk alignment, 30–60 Hz Drag Coalescer final flush, 2-layer Echo-Loop Suppressor, `BulkTransferFsm` (ACK/NAK/WAIT/Timeout), SafeMode confirmation, `pkg/bsqlite` WAL librarian search/favorites, and unknown-byte round-trip preservation! |
| **Tier 2: Aliasing, THD+N & MIDI/SysEx Fuzzing** | `blood test --fuzz` (5–30 s per PR) | - Drive oscillators/waveshapers with pure `1 / 10 / 15 kHz` sines at `44.1 kHz`; assert aliased non-harmonic floor meets target (e.g., `< -70 dBFS` for ADAA2 + 2× HIIR).<br>- Fuzz random parameter jumps, MIDI 1.0 Running Status edge cases, rapid MPE zone reconfigurations, random UMP `MT=0x0..0xF` words, truncated/corrupt `.syx`/`.mid` bank dumps, corrupt state streams, and out-of-range sample rates (`8 kHz`, `384 kHz`) using `std.Tape` with reproducible `--replay bt1_...` tokens: assert zero NaN, zero Inf, zero traps, bounded output amplitude. |
| **Tier 3: Block-Size Invariance, Scalar-vs-SIMD, Native-vs-WASM & Bypass Null Tests** | `blood test --release` + `node v22` (1–5 s) | - Render identical musical timeline + mid-block sample-accurate automation + MIDI using (a) `1 × 4096`, (b) `128 × 32`, and (c) adversarial sequence `{0, 1, 17, 53, 64, 127, 256, 1000}`: subtract outputs and assert residual RMS `< -120 dBFS` (or exact `0.0` under `--deterministic-fp`).<br>- Scalar vs `simd<f32, 4>` cross-voice/cross-channel null test (`< -120 dBFS`).<br>- **Native vs. `wasm32-unknown` Parity Null Test (Node v22):** Render identical fixture through native CLAP and `dsp.wasm` (at 128-frame & variable `renderSizeHint` quanta) and assert residual RMS `< -120 dBFS` with zero hardware FTZ/DAZ (proving algorithmic `DENORM_BIAS` sufficiency!).<br>- Latency-compensated `SoftBypass` null test against dry signal delayed by `plugin.latency_samples()` (`< -120 dBFS`). |
| **Tier 4: Golden WAV Fixtures & Offscreen PNG Screenshots** | `blood-dsp test --tier 4` + `blood-dsp screenshots --diff` | - Render JSON/TOML musical fixtures to 32-bit float WAV; verify against golden baselines using Blood `pkg/audio`'s **BS.1770-4 LUFS**, true-peak, RMS, spectral centroid, and **click/seam detector** (zero unexpected discontinuities!).<br>- Render `blood_dsp_ui_cpu` offscreen PNGs at `1×` and `2×` across `default`, `hover`, `active-edit`, `live-telemetry`, and hardware-editor (`PatchBrowser`/`BulkTransferBar`) states; assert zero-pixel (or `< 0.01%` on font bumps) diff against checked-in goldens — zero GPU or display required! |
| **Tier 5: 4-Layer Real-Time Safety, WASM 0-Growth & Denormal Gate** | `blood-dsp test --tier 5` + `blood profile` + C RTSan + Node v22 | - **Layer 1 (Compile-time):** `process()` compiles with `needs {}` and empty `fails {}` (statically rejecting `Fs`, `Clock`, `Tasks`, `Libc`, `Arena`, `Unsafe`, `extern service`, **and `service MidiHardware`**!).<br>- **Layer 2 (Compile-time):** Swappable heap assets (`Wavetable`, `ImpulseResponse`, `PresetData`) are `linear` (`?Discard`), proving zero audio-thread deallocation.<br>- **Layer 3 (Blood Runtime):** Private test wrapper with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` passes across `44.1 / 48 / 96 / 192 kHz` + heavy automation + `CommandChannel`/`TelemetryBus` traffic (and on `blood_dsp_midi` parsers/encoders!); `blood test --asan`, `--tsan`, and `--ubsan` (verifying C/ObjC shims!) all pass; `blood profile --alloc --compare baseline` exits 0.<br>- **Layer 4 (Binary, WASM & Lint):** Static AST/dep lint confirms zero `std.sync.Mutex`/`Channel`/`Barrier` reachable from `process()`; C-host harness links/loads compiled `.clap`/`.vst3` under **LLVM `RTSan` (`-fsanitize=realtime`)** / `DYLD_INSERT_LIBRARIES` / `LD_PRELOAD` interposition (`0` violations); denormal injection test feeds `1e-40f` subnormals and asserts `MXCSR` (`0x8040`) / `FPCR.FZ` (`1<<24`) restored cleanly; Node v22 WASM runner verifies **0 WASM imports**, **0 `memory.grow` pages** during `bdsp_wasm_process()`, and clean JS `try/catch` silence-and-decode via `__blood_last_trap_ptr()` on injected trap. |
| **Tier 6: Native & Web Format Validators, Multi-Instance Stress & `../vst-host`** | `blood-dsp validate [--web]` (CI + pre-release) | - **CLAP:** `clap-validator validate --only-failed` (incl. `state-buffered-streams`, latency thread rules, multi-process isolation, all 4 `CLAP_NOTE_DIALECT_*` + SysEx).<br>- **VST3 (`3.8.1+`):** `pluginval --strictness-level 10 --validate-in-process` + Steinberg `validator` (incl. `IMidiMapping2` in Phase 2).<br>- **AUv2 (macOS):** `auval -v <type> <subt> <manu> -strict -real-time-safety` + `Info.plist` zero spurious `resourceUsage` check + **warm open-time budget `< 50 ms`** (guarding against 11,606-parameter startup regressions!).<br>- **LV2 (Linux/macOS):** `sord_validate` (standard LV2 schemas + valid `rsz:minimumSize`) + `lv2lint`.<br>- **Helge's `../vst-host` Integration:** Drive staged `.vst3` through `vst-host` scripted timelines (mid-block `set_parameter_at`, MPE `INoteExpressionController`, state round-trip, zero shutdown refcount leaks).<br>- **10-Instance Concurrent Editor Stress Test:** Spawn 10 instances (including mixed `.vst3` + `.clap` of the same plugin!), open/resize/scale-change/close all 10 editors repeatedly across 4 audio threads — assert zero crashes, zero leaks, and zero macOS Obj-C duplicate-class stderr warnings.<br>- **Web/WASM Validation (`--web`):** Playwright **Chromium & WebKit** tests loading `AudioWorklet` in **both** `crossOriginIsolated` (SAB) and non-isolated (`MessagePort`) modes, verifying `descriptor.json` schema + Shadow DOM `createGui()` canvas blit + Safari QWERTY fallback, plus WCLAP32 binary ABI verification (`clap_entry`, `malloc`, growable `__indirect_function_table`, `wclap-bridge` + `clap-validator`!). |

### 9.2 Authentic Blood `0.0.25` RT-Budget & `UiModel` Test Example

```blood
namespace blood_dsp_test.examples

/// Private test wrapper enforcing zero heap allocations and zero buffer copies.
/// Kept private & out of production hot paths because `@budget` disables inlining.
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
priv fn run_rt_block_guarded(
    mut dsp: MyPluginAudio,
    mut buf_l: [f32],
    mut buf_r: [f32],
) -> u32 {
    dsp.process_stereo(mut buf_l, mut buf_r)
}

test "rt_process_zero_alloc_across_block_sizes" {
    let dsp = MyPluginAudio.new()
    dsp.prepare(48000.0f64, 4096u32)

    let sizes: [u64; 6] = [1u64, 17u64, 64u64, 256u64, 1000u64, 4096u64]
    let buf_l = Vec.with_capacity<f32>(4096u64)
    let buf_r = Vec.with_capacity<f32>(4096u64)
    for _ in 0u64..4096u64 {
        buf_l.push(0.0f32)
        buf_r.push(0.0f32)
    }

    // Warm up once, then assert zero allocs & zero buffer copies across all block sizes.
    let before = std.perf.heap_allocs()
    for n in sizes {
        let sl_l = buf_l.slice_mut(0u64, n)
        let sl_r = buf_r.slice_mut(0u64, n)
        let _ = run_rt_block_guarded(mut dsp, mut sl_l, mut sl_r)
    }
    assert std.perf.heap_allocs() == before
}
```

### 9.3 3-OS GitHub Actions CI Matrix

A single reusable workflow template generated/maintained by `blood-dsp` runs on **`macos-15`** (Universal2 `arm64`+`x86_64`, `MACOSX_DEPLOYMENT_TARGET=14.4`), **`ubuntu-22.04`** (`BLOOD_CPU=generic`, minimal `libxcb1-dev libxcb-shm0-dev` — zero Mesa/OpenGL/GTK!), and **`windows-2022`** (**native MSVC**, zero MinGW-w64!):
1. **Every Push / PR:** Tiers 1–5 (`blood-dsp test`, `--asan`/`--tsan`/`--ubsan`, `blood profile --alloc --compare`, `blood-dsp screenshots --diff`) + `blood-dsp build --release` + `blood-dsp validate` (`clap-validator`, `pluginval`, `lv2lint`, `auval` on macOS, `../vst-host` smoke check).
2. **Release Tag (`vX.Y.Z`):** Verifies tag matches manifest version, builds Universal2 macOS + Linux + Windows MSVC bundles, runs Tier-6 full strict validation + 10-instance stress test, signs & notarizes macOS artifacts, and publishes GitHub Release archives.

---

## 10. Phased Milestone Alignment (`M0` → `M6`)

| Milestone | GUI, Tooling & Testing Deliverables | Verification Gate |
|---|---|---|
| **`M0`: Foundation Spike & CLAP Gain** | Bootstrap `tools/cli` (`blood-dsp build/test/bundle`), `blood_dsp_test` Tier-1 + Tier-5 `@budget(max_heap_allocs: 0)` harness, `HeadlessEditor`, and C-shim FTZ/DAZ guard + `clap-validator` CI job. | CLAP Gain passes `clap-validator` + `@budget(0)` + `--asan`/`--tsan`. |
| **`M1`: Core Model + All-4 Formats + WASM CI Guardrail + `blood_dsp_midi`** | Add `blood-dsp validate` running `clap-validator`, `pluginval` L10, `auval -strict -real-time-safety`, `sord_validate`, `lv2lint`, and `../vst-host`; add `TelemetryBus` (`@align(128)` `SpscRing`, `AtomicMeterBank`, `TripleBuffer`) + `pkg/verify` linearizability proofs; add **`wasm32-unknown` CI compile + Node v22 golden parity guardrail**; add `blood_dsp_midi` Appendix-D/MPE/UMP Tier-1 & Tier-2 fuzz tests. | All 4 native formats pass validators on macOS + Linux + Windows MSVC; `dsp.wasm` compiles with 0 imports & nulls `< -120 dBFS` vs native CLAP. |
| **`M2`: DSP Core + Tier-1 CPU GUI (`Reverberb` & `ThreeOhThree`)** | Ship `blood_dsp_ui` (`ui.Scene`/`FrameBuffers` + `RotaryKnob`, `ScrollAccumulator`, `NumericTextEntry`, `StepGrid`, `SpriteLayer`), `blood_dsp_ui_cpu` (SIMD rasterizer + 32×32 dirty tiles), `shims/platform_view/` (macOS `objc_allocateClassPair`+`CAMetalLayer`+`CADisplayLink`, Win32 PMv2+`BitBlt`, Linux X11+`MIT-SHM`+`posix-fd`), `blood-dsp preview`, and `blood-dsp screenshots --diff`. | `Reverberb` (sprite+vector, `--deterministic-fp`) and `ThreeOhThree` (step grid, discrete scales) pass Tiers 1–6 + 10-instance editor stress test + golden PNG diffs. |
| **`M3`: Sidechain, MIDI-Only, SysEx & Standalone Web (`PathogenFx` & `PathogenArp`)** | Add `ResponsePlot` (7 live processor curves), 68-item scrollable `DropdownMenu`, `blood-dsp preview --signal` built-in monitor for `0→0` MIDI-only plugins, **`--format wasm`** (Standalone `AudioWorklet` ESM + dual SAB/`MessagePort` + split `ui.wasm` Shadow DOM `<canvas>` + Safari QWERTY/unlock) + **`blood-dsp preview --web`**, plus `blood_dsp_midi.sysex` codecs & fuzz suite. | `PathogenFx` (4→2) & `PathogenArp` (0→0) pass all 4 native formats + Playwright Chromium/WebKit `AudioWorklet` (SAB + `MessagePort`) + zero duplicate preview targets. |
| **`M4`: Multi-Out, Spectral STFT, Full MPE/MIDI 2.0 & Hardware Editor Foundation (`NineOhNine` & `Spectral Afterimage`)** | Add 12-ch `PeakMeter`, `SpectrumWaterfall` (160-band decaying + Pivot/Bend drag), `FileBridge` (cross-platform `.mid` `SmfWriter` save & drag-out), responsive reflow `UiModel`, `TelemetryTransport.Serialized` out-of-process verification, and initial `blood_dsp_ui.hw_widgets` (`MidiPortPicker`, `MidiActivityLeds`, `BulkTransferBar`) backed by `blood_dsp_hw` + `MidiHardware.FakeVirus` CI tests. | `NineOhNine` (60 Hz playhead, byte-exact `.mid` drag-out) & `Spectral Afterimage` (out-of-process Capture/Clear + waterfall!) pass Tiers 1–6; `FakeVirus` suite passes headless. |
| **`M5`: Flagship Poly-Synth (`Awakth`), Hardware Editor (`examples/virus_editor/`) & WAM 2.0 / WCLAP32** | Add `PianoKeybed` + live key bitmask, `ContextMenu` (`QuickMod`), live modulated knob arcs & ghost filter curves, full `PatchBrowser` (`pkg/bsqlite` WAL + `pkg/fuzzy` + `pkg/watch`), `HwControlToolbar` (Compare/Section Presets/Safe Randomizer/Morph/Total Recall Sync Banner), `ActivePartStrip`, `blood-dsp bench` RT profiling, **`--format wam2`** (auto `descriptor.json` + zero-GC `BloodWamProcessor` + Shadow DOM `createGui()`), and **`--format wclap`** (`BLOOD_WASM_LD` WCLAP32 `.wclap.wasm`/`.wclap.tar.gz`). | `Awakth` passes `../vst-host` trance timeline + MPE/MIDI 2.0 + 10-instance stress; `examples/virus_editor/` passes `FakeVirus` + `< 50 ms` warm `auval`; WAM 2.0 & WCLAP32 pass Playwright + `wclap-bridge`/`clap-validator`. |
| **`M6`: AUv3, Tier-2 GPU, Opt-In WebView + `clap.webview/3` & Phase-2 Direct Adapters** | Ship `blood_dsp_ui_gpu` (Metal/D3D11/Vulkan over `FrameBuffers`), opt-in `blood_dsp_ui_webview` + WCLAP **`clap.webview/3`** GUI bundle + `--web-ui blood-web`/`dom`, `platform_view_wayland.c` (`xdg-foreign-v2` + CLAP token readiness), `blood-dsp sign/notarize` AUv3 `.appex`, and Tier-6 validation for Phase-2 Direct VST3 (`3.8.1+` `IMidiMapping2`) & AUv2 C-shim. | Zero UI code changes switching Tier-1 CPU ↔ Tier-2 GPU; AUv3 passes out-of-process telemetry check; WCLAP `clap.webview/3` runs in `browser-test-host` & `openDAW`. |

---

## Cross-References

- Master Architecture & Roadmap: [`00-blood-dsp-master-plan.md`](./00-blood-dsp-master-plan.md)
- C-ABI (`blood_dsp_v1`), Format Adapters & Packaging Matrix: [`01-abi-and-format-adapters.md`](./01-abi-and-format-adapters.md)
- DSP Stdlib (`blood_dsp_core`, `blood_dsp_params`, `blood_dsp_midi`, `blood_dsp_synth`, `blood_dsp_hw`) & 4-Layer RT-Safety: [`02-dsp-stdlib-and-rt-safety.md`](./02-dsp-stdlib-and-rt-safety.md)
- Research Foundations: [`01-local-plugins-audit.md`](../research/01-local-plugins-audit.md), [`02-blood-language-capabilities.md`](../research/02-blood-language-capabilities.md), [`05-gui-embedding-and-rt-dsp.md`](../research/05-gui-embedding-and-rt-dsp.md), [`06-web-audio-and-wasm.md`](../research/06-web-audio-and-wasm.md), [`07-midi-mpe-and-midi2.md`](../research/07-midi-mpe-and-midi2.md), [`08-sysex-and-hardware-editors.md`](../research/08-sysex-and-hardware-editors.md)
