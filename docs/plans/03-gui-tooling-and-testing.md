# Blood DSP Plan 03: GUI Architecture, Developer Tooling & 6-Tier Verification Harness

> **Status:** Wave 5B Architecture Plan (pinned to **Blood `0.0.26`** `#26b18274`; companion to [`00-blood-dsp-master-plan.md`](./00-blood-dsp-master-plan.md), [`01-abi-and-format-adapters.md`](./01-abi-and-format-adapters.md), and [`02-dsp-stdlib-and-rt-safety.md`](./02-dsp-stdlib-and-rt-safety.md)).
>
> **Evidence Hygiene Notice:** This repository is currently at the planning stage. All validator passes, sanitizer/linearizability proofs, RT-budget/zero-free gates, and DPF-regression resolutions specified below are **re-runnable acceptance gates** enforced across `M0`–`M6` (with probe sources, compiler flags, pinned SDK revisions, and expected fixtures checked into `tests/probes/` and `tests/fixtures/`), not pre-claimed runtime passes.
>
> **Scope:** Authoritative design specification for:
> 1. The pluggable **`Editor` trait**, **`linear struct EditorHandle`**, **`GuiContext`** (incl. host context menus), and headless-testable **`UiModel`** + **Accessibility (`A11yNode`)** pattern (`blood_dsp_plugin`, `blood_dsp_ui`).
> 2. **`blood_dsp_ui`** (`caps: []`): pure zero-FFI `FrameBuffers`/`HostEvent`/`A11yNode` schema mirror (aligned with Blood `0.0.26` without pulling top-level `pkg/ui`'s native `WindowHost` FFI) + the reusable **Audio Widget Kit** (covering all 6 local plugins in `01-local-plugins-audit.md` §6, Undo/Redo, Preset Clipboard, Non-Modal DSP Fault Banner, opt-in `LicenseStatus`) + **Hardware Synth Editor Widgets** (MIDI Port Picker, TX/RX/SysEx LEDs, Bulk Progress Bar, `PatchBrowser` backed by desktop `blood_dsp_hw_librarian`, Compare/Morph/Sync Toolbar, Active-Part/Macro Strip driving `blood_dsp_hw`).
> 3. **`blood_dsp_ui_cpu`** (`caps: []`): Tier-1 Pure-Blood SIMD 2D software rasterizer + tile dirty-rect compositor + bit-exact offscreen screenshot renderer (compiling to both native desktop AND zero-import `ui.wasm`!).
> 4. **`shims/platform_view/`** (~650 LOC total): multi-instance-safe native child-view embedding + A11y bridges for macOS (`NSView*` + `CAMetalLayer` + `CADisplayLink` + `NSAccessibilityElement`), Windows (`HWND` `WS_CHILD` + PMv2 DPI + `BitBlt` + `WM_GETOBJECT` UIA), and Linux (`X11` XEmbed + `MIT-SHM` + `posix-fd`/`IRunLoop` + Wayland readiness).
> 5. **Split 2-WASM Browser GUI (`shims/web/`)** (`ui.wasm` Tier-1 `blood_dsp_ui_cpu` → Shadow DOM `<canvas>` + semantic ARIA mirror + `--web-ui blood-web`/`dom` opt-ins + WebMIDI `{ sysex: false }` default + Safari QWERTY/`AudioContext` unlock), plus **Tier-2 Opt-In GPU** (`blood_dsp_ui_gpu`) and **Tier-3 Opt-In WebView** (`blood_dsp_ui_webview` + WCLAP `clap.webview/3`).
> 6. **Out-of-Process-Safe Audio↔UI Telemetry & Commands** (eliminating DPF's `DISTRHO_PLUGIN_WANT_DIRECT_ACCESS`, supporting `InProcess`, `Serialized`, and `WebDual` `SharedArrayBuffer`/`MessagePort`).
> 7. **Unified `blood-dsp` Developer CLI** (`tools/cli`) covering native + web formats (`--formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap`, `--format` alias), staging in `output/`, multi-plugin suites (`--suite`), `--web-ui`, `--max-memory`, `preview --web`, `lint-rt`, `bench` (`os_workgroup_join`), `package --installer pkg|dmg|inno|msi|deb|rpm|tarball`, auto-generated WAM 2.0 `descriptor.json` & WCLAP32 `BLOOD_WASM_LD`, and LV2 `.ttl` / VST3 `moduleinfo.json`.
> 8. **6-Tier Automated Verification & CI Pipeline** (`blood_dsp_test`), integrating `../vst-host`, `clap-validator`, `pluginval`, `auval`, `sord_validate`, `lv2lint`, LLVM `RTSan`, Node/Playwright WASM parity, `MidiHardware.FakeVirus` virtual-synth CI tests, MIDI 2.0 Appendix-D & MPE fuzzing, and deterministic PNG/WAV golden checks.
>
> **Language Ground Truth:** All Blood code listings strictly obey empirically verified **Blood `0.0.26`** syntax (`02-blood-language-capabilities.md`): no `dyn Trait`, no associated types on traits, no generic trait methods, no `+ - * /` operator overloading on user structs, no `as` casts, no `import` statements, no `Atomic<f32>`, no removed `ui.inbox`, and dot-qualified paths throughout. Note that in `0.0.26`, `pkg/audio` is now strictly `caps: []` on both native and `wasm32-unknown`, and `BLOOD_CC` should use **Clang 22 or Clang 23.1.8+** (avoiding Clang 23.1.1's loop-vectorization miscompile).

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
        MODEL["Plugin UiModel + A11yNode Tree\n(Layout rects, Hit-test, ScrollAccumulator, Unit parse)"]
        UI["blood_dsp_ui\n(Zero-FFI FrameBuffers Mirror + Audio & HW Editor Widget Kit)"]
        CPU["blood_dsp_ui_cpu\n(SIMD 2D Rasterizer + 32x32 Dirty Tiles -> RGBA8 / ui.wasm)"]
        TELEM["TelemetryBus & CommandChannel\n(@align(128) SPSC + Atomic u32 Meters + TripleBuffer T)"]
        HW["blood_dsp_hw (Off-RT Worker, caps: [], needs { MidiHardware })\nTX Pacer + Drag Coalescer + Echo Guard + pkg/fuzzy"]
    end

    subgraph DESKTOP_LIB["Desktop Storage Package (caps: [.Clock, .Env, .Fs, .Stdio])"]
        HWLIB["blood_dsp_hw_librarian\npkg/bsqlite (WAL) + pkg/watch (.syx/.mid folder sync)"]
    end

    FMT -->|"open/resize/scale/hide/close"| SHIM
    PARENT -->|"child attach / Shadow DOM"| SHIM
    SHIM -->|"HostEvent\n(mouse/key/wheel/resize/tick)"| UI
    UI <--> MODEL
    UI -->|"FrameBuffers + A11yNode\n(Quad/Tri/Stroke/Text/Image/Clip)"| CPU
    CPU -->|"RGBA8 + DirtyRects"| SHIM
    AUDIO_T <-->|"InProcess / FormatMessage /\nSAB SPSC + MessagePort"| TELEM
    TELEM <--> UI
    HW <-->|"SpscU64Ring + Wake / ParamStore\n(never on RT thread!)"| UI
    HW <-->|"Optional desktop persistence"| HWLIB
    HW <-->|"shims/midi_hw/ (CoreMIDI/WinMIDI2/ALSA/WebMIDI)"| HOST
```

### 1.2 Why This Eliminates Every GUI Failure in Helge's Existing Portfolio

Direct mapping from the empirical DPF/Pugl/NanoVG bugs cataloged in [`01-local-plugins-audit.md`](../research/01-local-plugins-audit.md) (§6.3–6.4, §8.1) to Blood DSP's **architectural requirements and re-runnable acceptance gates** (verified via Tiers 1–6 across `M0`–`M6`):

| Empirical DPF / Pugl / NanoVG Pain Point | Structural Fix in Blood DSP |
|---|---|
| **macOS Obj-C class collisions** across two DPF plugins in one DAW (`pathogen-fx/CMakeLists.txt:67-93`, `FileDrag.mm:22-39`) | Zero static `@implementation` classes. `platform_view_macos.m` creates a unique runtime class per view via `objc_allocateClassPair` + UUID/pointer suffix and destroys it via `objc_disposeClassPair` on `dealloc` (proven in `baseview` and `JUCE::ObjCClass`). |
| **macOS mixed-DPI quarter-size / stale backing / swallowed first click** (`nineohnine/tools/patch_dpf.py:8-29`) | Always query `view.window.backingScaleFactor` after `viewDidMoveToWindow`, override `isFlipped -> YES`, `acceptsFirstMouse: -> YES`, and `viewDidChangeBackingProperties` syncing `CAMetalLayer.contentsScale` & `drawableSize`. |
| **NanoVG stale OpenGL stencil buffer** across display switches (`glClear(GL_STENCIL_BUFFER_BIT)` hack) + Windows OpenGL AMD/NVIDIA mixed-DPI crash (`baseview#321`) + Windows MSVC unsupported (`GL/glext.h` forcing MinGW-w64) | **Zero OpenGL anywhere in Blood DSP.** Tier-1 renders in pure Blood SIMD CPU buffers blitted via `CAMetalLayer` / `CreateDIBSection`+`BitBlt` / `MIT-SHM` `XShmPutImage` — 100% MSVC-native on Windows, zero GPU driver crashes, zero stencil artifacts. |
| **30 Hz host idle causing late sequencer playheads** (`nineohnine/plugin/NineOhNineUI.cpp:71-74`) | Native display-synced frame pacing: `CADisplayLink` on macOS (unconditionally available on Blood `0.0.26`'s `14.4` floor!), `DwmFlush`/waitable timer on Windows, 16 ms (60 Hz) host timer via `clap.timer-support` / `IRunLoop` on Linux — paused immediately on `hide()`. |
| **`DISTRHO_PLUGIN_WANT_DIRECT_ACCESS` breaking out-of-process UIs** (`spectral-afterimage` Capture/Clear buttons & spectrum failing in sandboxed hosts) | Replaced with transport-agnostic `TelemetryBus` + `CommandChannel` (`InProcess` lock-free atomics/SPSC/TripleBuffer OR `FormatMessage` / `mmap_shm` serialized via `bind.Pack`). |
| **4× duplicated `UIComponents.hpp` / `UIInteraction.hpp` + Python `res2c.py` font embedding** | Single reusable `blood_dsp_ui` Audio Widget Kit + built-in compile-time Blood byte-array asset embedding in `blood-dsp` CLI. |
| **OpenGL `glReadPixels` `*Capture` fragility across GPUs/CI** | `blood_dsp_ui_cpu` renders directly to an in-memory `RgbaBuffer`, giving 100% bit-exact headless PNG screenshots on macOS, Linux, and Windows CI with zero GPU/Xvfb. |

---

## 2. Pluggable `Editor` Trait, `linear struct EditorHandle` & Headless `UiModel`

### 2.1 Authentic Blood `0.0.26` `Editor` Contract (`blood_dsp_plugin`)

Because Blood `0.0.26` has **no `dyn Trait`**, **no associated types on traits**, and **no generic trait methods** (`02-blood-language-capabilities.md` §5.3), Blood DSP achieves pluggable GUI backends cleanly via:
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
    /// Invokes native DAW right-click menu (`clap.context-menu/1` / VST3 `IComponentHandler3`)
    /// at logical `(x, y)` for `param_id` (`0xFFFF_FFFF` for non-parameter background).
    /// Returns `true` if the host displayed a native menu, `false` to show plugin `ContextMenu`.
    pub popup_host_context_menu_fn: fn(std.ffi.MutPtr<u8>, u32, i32, i32) -> bool,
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
/// or HeadlessEditor. Uses only Blood 0.0.26-verified trait features.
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

### 2.2 Headless-Testable `UiModel` & Semantic Accessibility (`A11yNode`) Separation

Following the pattern proven across all 6 of Helge's repos (`NineOhNineUIModel.hpp`, `PathogenUIModel.hpp`, `AfterimageUIModel.hpp`, `awakth/plugin/Layout.hpp`), every Blood DSP plugin UI splits cleanly into:
1. **`UiModel` (`caps: []`, pure deterministic math):**
   - Computes exact logical bounding rects (`Rect { x, y, w, h }`) for every control given `(viewport: Size2, scale: f32)`.
   - Performs deterministic z-ordered hit testing (`hit_test(x, y) -> HitTarget`), cursor mapping (`cursor_for(target) -> CursorKind`), tooltip lookup, and explicit **Tab-order keyboard focus ring**.
   - Exports a flat **`Vec<A11yNode>`** semantic tree (`id`, `parent`, `role` [`Slider`/`Button`/`Toggle`/`ComboBox`/`TextField`/`Group`/`Region`], `rect`, `label`, `formatted_value`, `norm_value`, `flags` [`Focusable`, `Disabled`, `Expanded`]) aligned with Blood `0.0.26`'s `ui.engine.A11yNode` / `a11y_node_rect` layout — making Tier-1 `blood_dsp_ui_cpu` bitmap editors natively navigable by VoiceOver (`NSAccessibilityElement`), NVDA/JAWS (`WM_GETOBJECT` UIA), Orca (AT-SPI), and Browser Screen Readers (ARIA mirror)!
   - Implements full keyboard control on every focused widget: `Tab` / `Shift+Tab` (traverse), `Up`/`Right` & `Down`/`Left` (1% coarse or 1 discrete step; `Shift+Arrow` = 0.1% fine), `PageUp`/`PageDown` (10% jump), `Home`/`End` (min/max), `Enter`/`Space` (activate toggle/button or open inline `NumericTextEntry`), `Escape` (cancel & return focus to DAW).
   - Owns interaction helpers (`DragSession`, `ScrollAccumulator`, `InlineEditState`) so dragging, fine Shift scaling, double-click reset, smooth-trackpad wheel quantization, and physical unit text parsing (`"1.2k"` → `1200.0`, `"250 ms"` → `0.25`, `"-6,5 dB"` → `-6.5`) are 100% unit-tested in `blood test` without ever opening a window!
2. **`UiView` (visual rendering):**
   - Reads `UiModel` rects + live `TelemetrySnapshot` + parameter values + active theme tokens (including **WCAG AA contrast-verified**, **High-Contrast**, and **Color-Blind-Safe** Okabe-Ito/Viridis indicator palettes — never encoding bypass/mute/clip/modulation state by red/green hue alone!) and emits `FrameBuffers` primitives.

`blood_dsp_test` provides a reusable **`assert_ui_model_invariants(model, test_sizes)`** verifier that checks across every resize preset and min/max bound:
- Every interactive control rect lies fully inside `[0, w] × [0, h]`.
- Zero pairwise overlaps among interactive hitboxes on the same z-layer.
- Center-point hit-test round-trip: `model.hit_test(rect.cx(), rect.cy()) == expected_target`.
- Every control meets minimum click-target dimensions (≥ 16×16 logical pt), every interactive widget emits a non-empty `A11yNode` label, and `Tab` traversal visits every enabled interactive control in a cycle without dead ends.

---

## 3. `blood_dsp_ui` (`caps: []`): Zero-FFI `FrameBuffers` Engine + Audio Widget Kit

### 3.1 Pure Zero-FFI `FrameBuffers` Architecture (Aligned with Blood `0.0.26` `pkg/ui`)

As empirically verified in [`02-blood-language-capabilities.md`](../research/02-blood-language-capabilities.md) §6 (and re-verified on Blood `0.0.26`, `#37`):
- **Never use `pkg/ui`'s desktop `WindowHost`** (`shell_mac.m`, `shell_win.c`, `shell_linux.c`) in plugins — it hijacks `[NSApp setDelegate:]`, creates `WS_OVERLAPPEDWINDOW`, requires patched `wgpu-native` on Linux, and hard-caps at `UI_MAX_WINDOWS = 16`.
- **Strict Zero-FFI `caps: []` Boundary:** Because top-level `pkg/ui/package.blood` still bundles native `WindowHost` `ffi` in Blood `0.0.26` (`allow_ffi: true`, `allow_callbacks: ["blood_ui_live_relayout_cb"]`), **`blood_dsp_ui` does NOT depend directly on top-level `pkg/ui`**. Instead, `blood_dsp_ui` owns a **pure, zero-FFI `caps: []` scene, layout, and `@repr(C)` draw-list engine (`FrameBuffers`, `HostEvent`, `A11yNode`)** that is **wire-compatible with Blood `0.0.26`'s `ui.engine` schema** (adopting `0.0.26`'s `a11y_node_rect`, `on_right_click`, and `display_hz` semantics), while isolating top-level `pkg/ui` / `pkg/ui/web` strictly to opt-in adapter packages (`--web-ui blood-web`).
  - The native/web child-view shim converts OS/DOM events into `HostEvent { kind: u32, mods: u32, a: i32, b: i32, t_ns: u64 }` and pushes them into the Blood editor instance.
  - Blood runs `UiModel` layout, focus, text editing, spring animations, and plugin `draw()`, emitting flat `@repr(C)` `FrameBuffers`:
    - `quads: Vec<QuadInst>` — rounded rects, squircles, borders, linear gradients, shadows, glows, frosted layers.
    - `strokes: Vec<StrokeInst>` — quadratic Bézier & arc strokes with feathering, caps, and dashes (ideal for 270° knob arcs & filter response curves; note Blood `0.0.26` culls non-finite strokes cleanly!).
    - `tris: Vec<TriInst>` — per-vertex colored triangles (ideal for filled EQ curves, 160-band spectral waterfalls, and vector artwork!).
    - `runs: Vec<TextRun>` + `glyphs: Vec<GlyphInst>` + `text: Vec<u8>` — embedded-font text rendering.
    - `images: Vec<ImageInst>` — pre-rendered PNG sprites (`reverberb` comic layers) and dynamic pixel-canvas textures.
    - `clips: Vec<ClipRect>` — axis-aligned and rounded-corner clip regions.
    - `a11y: Vec<A11yNode>` — semantic accessibility tree pushed incrementally to native/web A11y bridges.
  - **No 256-stroke / 128-triangle ceiling:** Unlike `pkg/ui`'s `v.canvas` node cap (`02-blood-language-capabilities.md` §6.2), `blood_dsp_ui.VectorCanvas` appends `TriInst` and `StrokeInst` directly into `FrameBuffers` (or dedicated `ImageInst` pixel surfaces) so dense 160-band decaying waterfalls (`spectral-afterimage`), 512-point oscilloscopes, and 7-unit filter plots (`pathogen-fx`) render without truncation.

### 3.2 Embedded Fonts, UTF-8 / CJK Glyph Fallback & Sprite Assets

All 6 local plugins embed OFL `.ttf` fonts (and PNG sprites in `reverberb`) directly into the binary so UIs render identically across macOS, Windows, and Linux with zero OS font fallback drift. Rather than duplicating Python `res2c.py` or CMake `file(READ ... HEX)` scripts:
- `blood-dsp` CLI provides a built-in `assets` step (`package.blood` / `plugin.toml` asset manifest) generating deterministic `.blood` modules with `pub const FONT_INTER_REGULAR: [u8; N] = [...]` stored directly in `.rodata` (Blood `0.0.26` reads large `const` byte arrays straight from `.rodata` with zero stack copy — `02-blood-language-capabilities.md` §3.1!).
- **UTF-8, Extended-Latin & CJK Glyph Fallback:** Hardware patch banks (`PatchBrowser`) and user presets regularly contain accented Latin, Cyrillic, Greek, mathematical symbols (`±`, `∞`, `Ω`, `µ`), and CJK characters. `blood_dsp_ui`'s per-instance R8 glyph atlas (never a process-global static atlas!) resolves glyphs via an ordered chain: (1) primary embedded UI `.ttf`, (2) compact embedded symbol/Latin-Extended fallback `.ttf`, (3) optional non-RT OS system-font glyph lookup callback via `shims/platform_view/` (CoreText / DirectWrite / Fontconfig) when rendering arbitrary user/hardware UTF-8 patch names, and (4) clean tofu box `□` (never silent truncation or crash on invalid UTF-8!).
- PNG sprite decoding uses Blood's `pkg/image` at editor spawn time.

### 3.3 Reusable Audio Widget Kit (`blood_dsp_ui.widgets`)

Directly unifies the ~3,000+ LOC of duplicated NanoVG widget code across `awakth`, `nineohnine`, `pathogen-fx`, `threeohthree`, `reverberb`, and `spectral-afterimage`:

| Widget / Helper | Required Behaviors (Verified from `01-local-plugins-audit.md` §6.2) |
|---|---|
| **`RotaryKnob`** | 270° swept arc (`StrokeInst`) + pointer tick; unipolar or bipolar (center-origin) fill; optional live modulation arc overlay (`awakth` poly/LFO mod); vertical + horizontal drag; `Shift` fine-adjustment (0.1× sensitivity); double-click or right-click reset to default; hover & keyboard focus rings; dimmed/disabled state; emits `begin_edit` / `set_param_norm` / `end_edit` host automation gestures. |
| **`ScrollAccumulator`** | Accumulates fractional macOS smooth-trackpad scroll deltas (`f32`) with configurable detent threshold (`±1.0`), emitting crisp integer steps for stepped/enum params and smooth scaled increments for continuous knobs (preventing trackpad stall/skip bugs). |
| **`NumericTextEntry`** | Inline editing overlay triggered by double-click or `Enter` on any focused knob/label; parses physical units (`Hz`/`kHz`, `ms`/`s`, `dB`, `%`, `ct`, `st`, `BPM`, `×`) via `blood_dsp_params` bidirectional parser (locale-independent `,` and `.` decimal handling); `Enter` commits + resigns focus back to host DAW; `Escape` cancels + resigns focus. |
| **`DropdownMenu` & `ContextMenu`** | Overlay popup clamped inside viewport bounds; supports 68–110+ item enums (`pathogen-fx` Chorus Shape, `awakth` Mod Destinations) with scrollable list & type-to-filter; right-clicking any knob calls `GuiContext.popup_host_context_menu_fn` first (`clap.context-menu/1` / VST3 `IComponentHandler3` for Bitwig/Cubase/Studio One native automation & MIDI-learn menus!) and cleanly appends/falls back to plugin `ContextMenu` (`awakth` `QuickMod`, reset, lock). |
| **`StepGrid`** | Configurable rows × steps (e.g., 11×16 for `nineohnine`, 16-step pitch/accent/slide lanes for `threeohthree`); click-drag painting, right-click accent/flam toggle, live playhead column highlight & hit lamps driven by `TelemetryBus`. |
| **`ResponsePlot`** | Shared-math 2D coordinate plot (`x`: log Hz or linear ms/dB; `y`: dB or amplitude) emitting anti-aliased polyline `StrokeInst` + shaded fill `TriInst`; supports dual static + live-modulated ghost curves (`awakth` filter, `pathogen-fx` 7-unit plots). |
| **`SpectrumWaterfall` & `Oscilloscope`** | 64–256 band log-frequency spectrum + decaying waterfall (`spectral-afterimage`) with optional interactive 2D drag handle (Pivot/Bend); zero-crossing-triggered time-domain oscilloscope pulling from `SpscRing<f32>`. |
| **`PeakMeter`** | Stereo or multi-bus (up to 12-ch for `nineohnine`) segmented/smooth bar meter with peak-hold tick, clip indicator latch, and `dt`-normalized visual decay (`CADisplayLink` 60/120 Hz invariant!). |
| **`PianoKeybed`** | On-screen interactive octave-scrollable keyboard emitting UI→Audio audition notes via `CommandChannel` + highlighting live active MIDI keys via `u64`/`[u64; 2]` key bitmask; supports optional QWERTY keyboard audition in Standalone/Preview mode. |
| **`SpriteLayer`** | Composites pre-rendered PNG layers (`ImageInst`) with live vector overlays and parameter-driven transforms (`reverberb` animated comic art). |
| **`Tooltip`, `PresetBar` & `FileBridge`** | Hover-delayed viewport-clamped tooltip bar/popover from `ParameterSpec.tooltip`; **`PresetBar`** with built-in **Undo / Redo** buttons (wired to `blood_dsp_params.undo` `UndoStack`, coalescing each knob drag `GestureBegin..GestureEnd`, preset load, or step edit into 1 transaction!), **A/B Compare**, and **Clipboard Copy/Paste** (portable Base64/JSON preset strings matching `awakth/plugin/Editor.cpp:45-46`); cross-platform `FileBridge` (`save_file_dialog`, `open_file_dialog`, `begin_file_drag` for `.mid`/`.wav`/`.syx` drag-out to DAW timeline — generalizing `nineohnine/plugin/ui/FileDrag.mm` across macOS/Win/Linux!). |
| **`FaultBanner` & `LicenseBanner`** *(Built-In / Opt-In)* | **`FaultBanner`:** Non-modal top strip triggered whenever the native trap fault-latch (`<prefix>_last_trap_code()`/`msg()`) or WASM `__blood_last_trap_ptr()` fires — displays *"DSP fault caught safely — DAW unaffected"* with **`[Reset DSP]`** and **`[Export Bug Bundle]`** (writes redacted zip containing plugin/OS/DAW/SR/block/last-trap/redacted-state/MIDI-port-fingerprint). **`LicenseBanner` (strictly opt-in; core is 100% DRM-free):** Reads an atomic `LicenseStatus` (`Licensed`/`Trial`/`Unlicensed`) populated off-RT by `service LicenseVerifier` so commercial plugins can render trial/activation sheets cleanly without touching the audio thread. |

### 3.4 Hardware Synth Editor & Librarian Widget Suite (`blood_dsp_ui.hw_widgets`)

Grounded in the read-only architectural findings on AURA Plugins (`Access Virus Editor` / `Roland JP-80x0 Editor`), `sysex-util`, and `virooos` ([`08-sysex-and-hardware-editors.md`](../research/08-sysex-and-hardware-editors.md) §1, §6), `blood_dsp_ui` provides a first-class set of pure-Blood UI widgets bound to **`packages/blood_dsp_hw`** (`caps: []`) via our lock-free **`SpscU64Ring` + platform wake callback** *(replacing `ui.inbox`, removed in Blood `0.0.26`)* and `TelemetryBus`, with optional desktop persistence backed by **`packages/blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`):

| Hardware Editor Widget | State Binding & UX Behavior |
|---|---|
| **`MidiPortPicker`** | Paired Hardware MIDI **Input** + **Output** + **Device ID** + **Channel** selector with 3-tier port fingerprint matching (survives USB re-enumeration), hot-plug device refresh, active protocol badge (`MIDI 1.0`, `MPE`, `MIDI 2.0 UMP`), and explicit **Direct OS MIDI** vs **Host SysEx** toggle (defaulting to Direct OS MIDI because Ableton/Logic/Cubase strip or throttle host SysEx). |
| **`MidiActivityLeds`** | Low-latency independent `TX`, `RX`, `SysEx`, `Clock (0xF8)`, and `Echo Suppressed` activity LEDs driven by lock-free `Atomic<u32>` event counters (decayed smoothly on the 60/120 Hz UI frame tick with zero polling lock contention). |
| **`BulkTransferBar`** | Non-modal status strip displaying `BulkTransferFsm` phase (`ProbingIdentity`, `StreamingPackets`, `Waiting [WAIT]`, `Retrying`, `Completed`, `Failed`), progress bar + packet/byte counter, `[Cancel]` button, and a mandatory **SafeMode Confirmation Modal** whenever `SysExParamBinding.is_destructive == true` (e.g., Flash bank overwrite or firmware update like `jt4000`). |
| **`PatchBrowser`** | Virtualized scrollable bank/patch librarian powered by pure `blood_dsp_hw` + `pkg/fuzzy` in-memory search and (on desktop) **`packages/blood_dsp_hw_librarian`** (`pkg/bsqlite` WAL + `pkg/watch`, zero external `@rpath/libsqlite.dylib`!): fuzzy instant search, category/model/favorite filter chips (favorites keyed by content hash + path/slot so DB rebuilds never lose stars), virtual search banks matching hardware RAM/ROM bank cursor UX, arrow-key live Edit-Buffer auditioning (never clobbering hardware Flash!), and drag-and-drop `.syx`/`.mid` bank import/export. |
| **`HwControlToolbar`** | Unified top bar providing: **A/B Compare & Revert**, **Init Patch**, **`ParamScope` Section Presets** menu (load/save Osc, Filter, Env, LFO, FX, or Mod Matrix individually), **Safe Smart Randomizer** (per-section Lock mask, randomization amount `0..100%`, automatic exclusion of Master Volume/Pan/MIDI Channel/Routing), **Patch Morph A↔B** slider (driving 30 Hz coalesced TX), **Total Recall Sync Banner** (`AskUser` safe default with write permission stored **locally per installation + endpoint** — imported projects NEVER auto-transmit to hardware without local endpoint authorization and verified volatile edit-buffer command inspection: `[Send to Synth] [Pull from Synth] [Keep Offline]`), and a one-click **Hardware Audio Bridge Latency Ping** button (measuring MIDI-out → DAC → ADC round-trip PDC!). |
| **`ActivePartStrip`** | Compact 16-part multitimbral selector + **32–64 Assignable Automation Macro Slot** mapper implementing the tiered parameter exposure strategy (`08-sysex-and-hardware-editors.md` §6.6) — giving full 16-part DAW automation while meeting our **`< 5 ms` target / `< 15 ms` CI gate** (`< 50 ms` hard fail) warm open-time budget (avoiding AURA Virus Editor's empirical 11,606-parameter `1,399.8 ms` cold / `595.8 ms` warm `auval` tax!). |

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
- **Monotonic Resource & Viewport Generation Counters:**
  - `viewport_epoch: u64` — incremented on every `set_size` or `set_scale` (clearing/rebuilding `prev_tile_hashes` on physical dimension or DPI scale change).
  - `glyph_atlas_gen: u64` — incremented whenever a glyph page/slot is rasterized, evicted, or replaced in the per-instance R8 glyph atlas.
  - `image_gens: Vec<u64>` — per-`image_id` generation counter incremented whenever an `ImageInst`'s pixel buffer is created, mutated in place (e.g., live waveform/waterfall upload), or replaced under the same resource ID.
- **`tile_grid: TileCache`** dividing the physical pixel buffer into **`32 × 32` pixel tiles** (`tiles_x = ceil(w / 32)`, `tiles_y = ceil(h / 32)`):
  1. **Binning & Per-Tile Command + Generation Hash:** Each frame, seed every tile's fast 64-bit FNV/xxHash with `viewport_epoch`, then iterate emitted `FrameBuffers` primitives (`QuadInst`, `TriInst`, `StrokeInst`, `GlyphInst`, `ImageInst`), clip to `ClipRect`, bin primitive indices into intersecting 32×32 tiles, and mix `(clip, primitive_bytes)` **plus** `glyph_atlas_gen` (for `GlyphInst`) and `image_gens[img.id]` (for `ImageInst`) into each intersecting tile's hash (alternatively, explicitly invalidate intersecting tiles on resource mutation, resize, or DPI scale change). This guarantees mutating atlas or image pixels under an unchanged resource ID always invalidates affected tiles.
  2. **Dirty-Tile Culling:** Compare each tile's hash against `prev_tile_hashes[tile_idx]`. **Unchanged tiles are skipped completely** (on an idle or single-knob-drag frame, 85–98% of tiles do zero raster work!).
  3. **SIMD Tile Rasterization (`simd<f32, 4>`):** For each dirty tile, process 4 horizontal pixels per iteration:
     - **`QuadInst`:** Analytical signed-distance field (SDF) for rounded rectangles & squircles (`r_tl, r_tr, r_br, r_bl`), smooth 1-pixel analytical anti-aliasing (`clamp(0.5 - sdf, 0.0, 1.0)`), inner border stroke, linear gradient interpolation, and analytical Gaussian box-shadow approximation (Evan Wallace / *MadeByEvan* `erf`-based fast box shadow — zero multi-pass blur buffer!).
     - **`StrokeInst`:** Analytical capsule / quadratic Bézier / circular-arc distance evaluation with round/butt caps, dash phase, and anti-aliased feathering — crisp 270° rotary knob arcs and smooth EQ curves at any Retina DPI!
     - **`TriInst`:** Half-space edge-function triangle rasterizer (4 pixels in parallel via `simd<f32, 4>` edge stepping, 4×4 or analytical edge coverage AA, per-vertex linear color interpolation).
     - **`GlyphInst` / `ImageInst`:** Subpixel-positioned R8 glyph atlas alpha blending (`src_alpha * glyph_cov`) and bilinear/nearest premultiplied RGBA sprite blitting.
     - **Premultiplied `source-over` sRGB/linear blend:** Vectorized 4-pixel-at-a-time blending (`out = src + dst * (1 - src_a)`).
  4. **Coalesced Dirty-Rect Present:** Merge dirty tiles into 1–8 bounding `DirtyRect`s and hand `(color_buf.ptr, stride, dirty_rects)` to `shims/platform_view/` for minimal-bandwidth blit!

---

## 5. Minimal Native Child-View Shim (`shims/platform_view/`, ~650 LOC Total)

### 5.1 Unified C-ABI Surface (`shims/platform_view/blood_view.h`)

All three OS shims implement one tiny C header (~85 LOC) invoked from `blood_dsp_cabi`, including a compact semantic `BloodA11yNode` sync hook and a cross-thread `blood_view_wake()` trigger (replacing `0.0.25`'s removed `ui.inbox`):

```c
typedef struct BloodDirtyRect { uint32_t x, y, w, h; } BloodDirtyRect;

typedef struct BloodA11yNode {
    uint64_t id;
    uint32_t role;           // 1=Slider, 2=Button, 3=Toggle, 4=ComboBox, 5=TextField, 6=Group
    uint32_t flags;          // bit0=Focusable, bit1=Disabled, bit2=Focused
    float    x, y, w, h;     // Logical bounds (matching Blood 0.0.26 a11y_node_rect)
    float    norm_value;
    const char* label_utf8;
    const char* value_utf8;
} BloodA11yNode;

typedef struct BloodHostEvent {
    uint32_t kind;   // Matches Blood blood_dsp_ui HostEvent exactly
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
    void (*on_a11y_action)(void* user_data, uint64_t node_id, uint32_t action, float arg);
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
void blood_view_wake(BloodPlatformView* view); // Thread-safe wake for off-RT worker/HW updates
void blood_view_sync_a11y(BloodPlatformView* view, const BloodA11yNode* nodes, uint32_t count);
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

### 5.2 macOS (`shims/platform_view/platform_view_macos.m`, ~250 LOC)

- **Zero Objective-C Class Collisions:** On `blood_view_create`, dynamically allocate a unique `NSView` subclass via `objc_allocateClassPair([NSView class], "BloodDspView_<16hex>", 0)` and a weak display-link proxy class (similarly unique), attach methods via `class_addMethod`, store `BloodPlatformView*` in an ivar/associated object, and call `objc_disposeClassPair` inside `dealloc` after `[super dealloc]` (or on final release). Two different Blood plugins (and VST3 + CLAP + AUv2 builds of the *same* plugin) loaded in Logic Pro / Ableton / REAPER can **never** collide.
- **Coordinate System & Mixed-DPI Perfection:**
  - `isFlipped` → `YES` (top-left origin).
  - `acceptsFirstMouse:` → `YES` (first click on inactive plugin window acts immediately).
  - `preservesContentInLiveResize` → `NO`.
  - After `[parentView addSubview:childView]`, query `childView.window.backingScaleFactor` (falling back to `NSScreen.mainScreen.backingScaleFactor` only if unrealized) and override `viewDidMoveToWindow` + `viewDidChangeBackingProperties` to fire `cbs->on_scale_changed` and update `metalLayer.contentsScale` + `metalLayer.drawableSize`.
- **Polite Responder Chain & Undo/Redo Arbitration (Zero DAW Shortcut Stealing):**
  - `acceptsFirstResponder` → `YES` (so clicking an inline text box or focused knob can receive keys), **but** in `keyDown:` and `performKeyEquivalent:`:
    - Call `int handled = cbs->on_event(user_data, &key_ev)`.
    - **Undo/Redo (`Cmd+Z` / `Cmd+Shift+Z`) Arbitration:** By default, Blood DSP passes `Cmd+Z` / `Cmd+Shift+Z` straight through (`handled == 0`) to the host DAW (exposing plugin-local Undo/Redo via `PresetBar` toolbar buttons and optional `Cmd+Opt+Z`, or capturing `Cmd+Z` ONLY while an inline `NumericTextEntry` is actively open or if the user enables *"Plugin Captures Undo"*).
    - If `!handled`, **always** forward: `[super keyDown:event]` (for `keyDown:`) or `return NO` (for `performKeyEquivalent:`). Transport `Space`, `Cmd+Z`, `Delete`, and `R` flow uninterrupted to the DAW unless explicitly claimed!
  - Implement minimal `NSTextInputClient` hooks (`insertText:replacementRange:`) for Unicode/dead-key input inside text fields, and expose `accessibilityChildren` returning lightweight `NSAccessibilityElement` proxies synced from `blood_view_sync_a11y()` so macOS **VoiceOver** reads/adjusts every knob and button natively!
- **`CAMetalLayer` Zero-Shader Blit + `CADisplayLink` Frame Pacing:**
  - Override `makeBackingLayer` returning `[CAMetalLayer layer]` with `wantsLayer = YES`, `pixelFormat = MTLPixelFormatBGRA8Unorm`, `framebufferOnly = NO`, `maximumDrawableCount = 3`, `presentsWithTransaction = NO`.
  - On `blood_view_present_bgra`: upload only `dirty_rects` into a per-view `MTLTexture` (`MTLStorageModeShared`, zero-copy unified memory on Apple Silicon!) via `replaceRegion:mipmapLevel:withBytes:bytesPerRow:`, then `MTLBlitCommandEncoder copyFromTexture:` into `nextDrawable.texture` and `presentDrawable:`. (Automatic `CGContextDrawImage` fallback if `MTLCreateSystemDefaultDevice()` is nil in a headless VM!)
  - Because Blood `0.0.26` floors at **`MACOSX_DEPLOYMENT_TARGET=14.4`**, use **`[childView displayLinkWithTarget:weakProxy selector:@selector(onDisplayLink:)]`** added to `[NSRunLoop mainRunLoop]` in `NSRunLoopCommonModes` unconditionally — automatic ProMotion 120 Hz / 60 Hz tracking, automatic sleep/occlusion pause, and explicit `[link setPaused:YES]` on `blood_view_set_visible(view, 0)` or `viewWillMoveToWindow:nil`. `blood_view_wake()` dispatches a coalesced `dispatch_async_f(dispatch_get_main_queue(), ...)` tick.

### 5.3 Windows (`shims/platform_view/platform_view_win32.c`, ~220 LOC)

- **100% MSVC-Native, Zero OpenGL, Zero Class Collisions:**
  - Generate a unique `WNDCLASSW` name `"BloodDspView-<guid>"` via `CoCreateGuid`, call `RegisterClassW`, create the child window with `CreateWindowExW(0, atom, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, phys_w, phys_h, parent_hwnd, NULL, hinst, view)`, store `view` in `GWLP_USERDATA`, and strictly call `DestroyWindow` → `UnregisterClassW` on `blood_view_destroy`.
- **Per-Monitor V2 (PMv2) DPI Discipline:**
  - Dynamically load `GetWindowDpiAwarenessContext`, `GetThreadDpiAwarenessContext`, `SetThreadDpiAwarenessContext`, `GetDpiForWindow`, and `GetWindowDpiHostingBehavior` from `user32.dll`.
  - **Never call `SetProcessDpiAwarenessContext`** inside a plugin DLL. Query the parent's DPI awareness context; if mixed hosting is supported, scope `SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` strictly around `CreateWindowExW` and restore the previous thread context immediately afterward.
  - Handle **`WM_DPICHANGED_AFTERPARENT` (0x02E3)** by querying `GetDpiForWindow(hwnd) / 96.0f` and notifying Blood (`cbs->on_scale_changed`). Also install a safe `SetWindowSubclass` on `parent_hwnd` (removed on `WM_NCDESTROY` or `blood_view_destroy`) to catch top-level `WM_DPICHANGED` in non-PMv2 hosts.
- **Zero-Glitch Blit, Frame Pacing & UIA Accessibility:**
  - Allocate a top-down 32-bit `CreateDIBSection` (`biHeight = -(LONG)phys_h`, `BI_RGB` = native BGRA8 matching `blood_dsp_ui_cpu`!) selected into a per-view memory `HDC`. Copy `dirty_rects` directly into the DIB bits and call `InvalidateRect` + `BitBlt` inside `WM_PAINT` (zero flicker, `WM_ERASEBKGND` returns `1`).
  - Drive 60/120 Hz pacing via a lightweight per-editor waitable timer / `DwmFlush` wakeup posting a coalesced `WM_APP + 1` frame message (guarded by an `InterlockedExchange` pending flag so messages never queue up during modal drag loops!), stopped immediately on `blood_view_set_visible(view, 0)`. `blood_view_wake()` posts the same coalesced `WM_APP + 1` wakeup safely from any off-RT worker thread.
  - Handle **`WM_GETOBJECT`** (`UiaReturnRawElementProvider`) returning a minimal `IRawElementProviderFragmentRoot` backed by `BloodA11yNode` so **NVDA / Narrator / JAWS** inspect and adjust controls directly!
- **Keyboard Focus & Undo Arbitration:** Forward unhandled `WM_KEYDOWN` / `WM_KEYUP` (including default `Ctrl+Z` unless an inline text entry is open) to `parent_hwnd` (via `PostMessageW` / `DefWindowProcW`).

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

### 6.1 Split 2-WASM Browser GUI Architecture (`shims/web/`, `--formats wasm,wam2,wclap`)

Empirically verified on local **Blood `0.0.26`** (`--target wasm32-unknown --emit cdylib`, [`06-web-audio-and-wasm.md`](../research/06-web-audio-and-wasm.md) §2–4 & `#37`), Blood DSP compiles desktop DSP (now directly depending on `caps: []` `pkg/audio` at `7,737 B` / `0` imports, and `3,401 B` / `0` imports for WCLAP32!) and UI to the browser with **zero Emscripten, zero WASI-SDK, and zero WASM host imports**, splitting audio and UI cleanly into **two separate `.wasm` modules**:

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
  1. **`--web-ui cpu-canvas` *(Default)*:** Compiles Tier-1 `blood_dsp_ui_cpu` into `ui.wasm` (~40–90 KB gzipped, 0 imports, SIMD128) mounted inside a **Shadow DOM** `<canvas>` — delivering **100% pixel-identical desktop parity** across Standalone ESM, WAM 2.0 `createGui()` hosts (`sequencer.party`, `wam-studio`, Amped Studio), and WCLAP `clap.webview/3` (`get_resource()`). Uses `ResizeObserver` (`devicePixelContentBoxSize` + `dpr`), `PointerEvent.setPointerCapture` for off-knob drags, wheel `ScrollAccumulator`, a positioned transparent `<input>` popover for `NumericTextEntry` physical-unit editing, AND a lightweight **visually-hidden ARIA DOM mirror** (`role="slider"` / `aria-valuetext` / `tabindex`) synchronized from `UiModel`'s `A11yNode` list so screen readers and keyboard `Tab`/arrow navigation work identically in browsers!
  2. **`--web-ui blood-web` *(Opt-In)*:** Compiles Blood `0.0.26`'s first-party **`pkg/ui/web`** (`ui.web.Surface<Msg>`, empirically verified in Probe 4 at `272 KB` gzipped, 0 imports) with WebGPU (`ui.wgsl`) primary + Canvas 2D fallback + full semantic DOM `A11yNode` / IME mirror *(with Shadow-DOM scoping wrapper for multi-instance WAM hosts)*.
  3. **`--web-ui dom` *(Opt-In Lightweight Auto-GUI)*:** Zero-WASM `<blood-dsp-controls>` Web Component auto-generated from `plugin-meta.json` (`ParamSpec[]`) for minimal headless/WCLAP bundles.
- **Browser-Specific Mandatory Ergonomics (`shims/web/runtime/midi-unlock.js`) & `0→0` MIDI-Only Clocking:**
  - **`0→0` MIDI-Only Web Target Audio Clock (`PathogenArp` & MIDI FX):** The Web Audio API specification rejects constructing an `AudioWorkletNode` with zero inputs and zero outputs (`numberOfInputs: 0, numberOfOutputs: 0`), and a worklet callback requires a live output buffer both to stay scheduled by the audio graph and to read the quantum length (`outputs[0][0].length`). Therefore, for plugins declaring `0` logical DSP audio buses (`PathogenArp`, MIDI utilities), `shims/web/` MUST instantiate `AudioWorkletNode` with a connected silent dummy mono output (`numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [1]`, zero-filling `outputs[0][0]` unless the user explicitly enables optional Preview audio) routed to `audioContext.destination`, while keeping **0 logical DSP audio buses** inside Blood (`dsp.wasm` receives only the frame count `outputs[0][0].length` + MIDI/transport events).
  - **WebMIDI `{ sysex: false }` Default Discipline & Safari QWERTY Fallback:** Normal synths and effects call `navigator.requestMIDIAccess({ sysex: false })` by default (avoiding Chrome 124+'s elevated SysEx permission prompt!), reserving `{ sysex: true }` strictly for `hw-editor` / SysEx-enabled plugins (`08-sysex-and-hardware-editors.md` §4.1). Because Safari (macOS & iOS) lacks native Web MIDI API support (`06-web-audio-and-wasm.md` §1.4), web previews and instrument bundles always pair optional WebMIDI with clickable `PianoKeybed` / QWERTY keyboard input and WAM2 `wam-midi`/`wam-mpe` routing.
  - **`AudioContext` Autoplay Gesture Unlock:** Automatically detects `audioContext.state === 'suspended'` and binds a one-shot `pointerdown`/`keydown` listener (plus optional unobtrusive click-to-enable audio pill in Standalone preview) calling `await audioContext.resume()`.
  - **`COOP`/`COEP` Resilience:** Because Safari lacks `COEP: credentialless`, `shims/web/runtime/` never assumes `SharedArrayBuffer` exists — automatically using `SabRingTransport` when `crossOriginIsolated === true` (`COOP: same-origin` + `COEP: require-corp`) and falling back transparently to ping-pong transferable `MessagePortTransport` otherwise.

### 6.2 Optional Native Tier-2 GPU & Tier-3 WebView Backends (`M6`)

Because every plugin editor implements the same `Editor` trait and `blood_dsp_ui` emits pure `FrameBuffers`, upgrading a plugin from Tier-1 CPU to Tier-2 GPU requires **zero changes to plugin UI code**:

1. **Tier-2 GPU Backend (`blood_dsp_ui_gpu`, Milestone `M6`):**
   - Consumes the exact same `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `GlyphInst`, `ImageInst`, `ClipRect`) using Blood `0.0.26`'s built-in **`@derive(abi.Metal)` / `@derive(abi.Wgsl)` / `@derive(abi.Hlsl)`** struct headers!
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

All concurrently touched atomic indices are padded with Blood `0.0.26`'s **`@align(128)`** / **`std.sync.CachePadded<T>`** so Apple Silicon's 128-byte cache lines (`sysctl hw.cachelinesize == 128`) never suffer false sharing between the RT audio core and UI core:

```blood
namespace blood_dsp_core.rt_sync

/// Atomic f32 wrapper over Blood 0.0.26's Atomic<u32> (Atomic<f32> is unsupported).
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

/// Lock-free monotonic peak hold for non-negative linear amplitudes (> 0.0).
/// Exploits IEEE-754 positive float bit order matching unsigned u32 order.
/// Uses `> 0.0f32` (not `>=`) so `-0.0f32` (`0x8000_0000`) and `NaN` normalize to `+0.0f32`.
///
/// Concurrency note: Single audio producer + single UI consumer (`take_peak` swaps `0`
/// once per 60/120 Hz frame). Retrying on CAS failure prevents an interleaved
/// `0.3 -> UI swap(0) -> audio CAS 0.9` sequence from silently discarding `0.9`.
/// Qualified honestly as **lock-free** (bounded to <=1 retry per UI frame in normal
/// operation) rather than strictly wait-free; plugins requiring strictly O(1) wait-free
/// RT writes may alternatively carry a failed maximum forward in producer-local state.
@inline(always) pub fn AtomicF32.update_peak(a: AtomicF32, sample_abs: f32) -> () {
    let clamped = if sample_abs > 0.0f32 { sample_abs } else { 0.0f32 }
    let cand = clamped.to_bits()
    let cur = a.bits.load(std.sync.Ordering.Relaxed)
    while cand > cur {
        let (actual, ok) = a.bits.compare_exchange(
            cur,
            cand,
            std.sync.Ordering.Relaxed,
            std.sync.Ordering.Relaxed,
        )
        if ok { return }
        cur = actual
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
| **`AtomicMeterBank<N>`** (`[AtomicF32; N]` + `Atomic<u64>` status/key bitmasks) | Audio → UI | **Lock-free** `Relaxed` monotonic peak CAS retry loop (`update_peak`, bounded to ≤1 retry per UI `take_peak` frame; or wait-free single-producer carry-forward variant) + UI-frame `take_peak` | Stereo/12-out peak meters (`nineohnine`), voice count, active key bitmask (`awakth`), step/tempo playhead, overload/fault diagnostics (`spectral-afterimage`). |
| **`TripleBuffer<T>`** (3 inline slots + `@align(128) Atomic<u8>` encoding `ready_idx \| DIRTY`) | Audio → UI **OR** UI → Audio (`nonRealtimeMutatable` pattern like `farbot::RealtimeObject`) | Wait-free `AcqRel` swap on RT side; zero tearing, zero locks on RT side | `spectral-afterimage` 160-band FFT spectrum + 8 voice levels; `awakth` live modulated filter curves; `nineohnine` live edited step patterns; compiled modulation matrix swaps. |

### 7.2 Out-of-Process & Web Dual Transport (`TelemetryTransport` Enum)

Because Blood has no `dyn Trait`, `TelemetryChannel` uses a closed 3-variant enum:
- **`TelemetryTransport.InProcess`:** Direct zero-copy pointer to shared `SpscRing` / `TripleBuffer` / `AtomicMeterBank` inside the plugin instance (used in CLAP, VST3 single-process, AUv2, LV2, Standalone).
- **`TelemetryTransport.Serialized`:** Periodically packs dirty `TripleBuffer` snapshots and queued `CommandChannel` messages using Blood's built-in **`bind.Pack`** into bounded byte packets transmitted over the format's native message pipe (VST3 `IConnectionPoint`/`IMessage`, LV2 `Atom` control ports, AUv3 property/state blocks, WCLAP `clap.webview/3` binary `send`/`receive`, or Blood `std.sys.Fs.mmap_shm_ro_fd` shared memory).
- **`TelemetryTransport.WebDual`:** On `wasm32-unknown` (`--formats wasm` / `--formats wam2`), `dsp.wasm` writes packed `bind.Pack` telemetry frames into a fixed pre-allocated linear-memory staging slice; `shims/web/runtime/` copies it zero-GC into a `SharedArrayBuffer` `Atomics` SPSC ring when `globalThis.crossOriginIsolated` is true, or transfers a ping-pong `ArrayBuffer` over `MessagePort` when COOP/COEP headers are absent (including Safari!). Plugin UI and DSP code remain **100% identical** across all three modes!

---

## 8. Unified `blood-dsp` Developer CLI (`tools/cli`)

Built in pure Blood using Blood `0.0.26`'s built-in **`@derive(cli.Command)`** (`std.cli`), `tools/cli` replaces ~1,500+ LOC of copy-pasted `CMakeLists.txt`, `justfile`, `patch_dpf.py`, `res2c.py`, `install.cmake`, and CI scripts with a single declarative manifest (`plugin.toml` or `plugin.blood`) and uniform CLI verbs. *(All commands standardize on **`--formats`** — accepting **`--format`** as a convenience alias — and stage build outputs under **`output/`**.)*

### 8.1 CLI Command Specification

| Command | Purpose & Concrete Behavior | Replaces in Helge's Current Repos |
|---|---|---|
| **`blood-dsp new <name> --archetype <fx\|synth\|drum\|midi-fx\|spectral\|hw-editor>`** | Scaffolds a clean workspace member (`dsp/`, `ui/model.blood`, `ui/view.blood`, `plugin.blood`, `tests/`) with strict `caps: []` DSP separation, `UiModel` invariant test, and RT zero-alloc `@budget` test pre-wired. `--archetype hw-editor` also scaffolds `blood_dsp_hw` `DeviceProfile`, `SysExParamBinding`s, `PatchBrowser` (+ desktop `blood_dsp_hw_librarian` wiring), and a `MidiHardware.FakeSynth` test fixture! | Manual repo cloning + renaming across 6 repos |
| **`blood-dsp build [PATH] [--formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap] [--web-ui cpu-canvas\|blood-web\|dom] [--release] [--universal] [--cpu generic\|native] [--no-simd128] [--max-memory <mib>] [--deterministic-fp]`** | Keeps user plugin packages strictly `caps: []` with zero `ffi`/`@export`, automatically generating a tiny FFI entry package (`target/entry/package.blood` declaring `ffi: Ffi { symbols: ["blood_dsp_v1_*"] }` and wiring the pure plugin + `blood_dsp_cabi`). Compiles pure Blood DSP + UI (`BLOOD_CPU=generic` default for release x86-64, `--rt-prefix <plugin_slug>`, `--opt 3`, optional `-ffp-contract=off` for recursive reverbs like `reverberb`), builds native shims (`shims/{clap_entry,clap_wrapper,lv2,platform_view,midi_hw}` via **Clang 22 or 23.1.8+** on macOS/Linux — avoiding Clang 23.1.1's vectorization bug — and **native MSVC** on Windows!), verifies C-vs-Blood `_Static_assert(sizeof/offsetof)` ABI parity on both 64-bit and `wasm32`, compiles embedded `.ttf`/`.png` assets into `.rodata` Blood modules, and auto-generates LV2 `manifest.ttl` + `<plugin>.ttl` (with framing-aware `rsz:minimumSize`), VST3 `Contents/Resources/moduleinfo.json`, and `plugin-meta.json`. For web formats (`wasm`/`wam2`/`wclap`), targets bare **`wasm32-unknown`** (never `wasm32-wasip1`), auto-detects Homebrew LLVM (`BLOOD_CC`, recommending `llvm@22` or `23.1.8+`) + `wasm-ld`, invokes the 2-line **`BLOOD_WASM_LD`** wrapper (`--export=clap_entry --export=malloc --export-table --growable-table` plus optional `--max-memory=<bytes>` e.g. `256 MiB` for iOS Safari!) for WCLAP32, builds split `dsp.wasm` + `ui.wasm`, and auto-generates WAM 2.0 **`descriptor.json`** (all 12 `WamIODescriptor` flags!). | `CMakeLists.txt` + `FetchContent` + `patch_dpf.py` + `res2c.py` + MinGW-w64 hacks + manual WAM/WASM build scripts |
| **`blood-dsp bundle [PATH] [--formats ...] [--release] [--universal] [--suite]`** | Stages clean OS-compliant bundles into **`output/`**: native `.clap`, `.vst3`, `.component` (with clean minimal `Info.plist` honoring `HardwareTopology` `aumu`/`aumf`/`aumi` and zero spurious `resourceUsage`!), `.lv2`, Standalone app, plus web bundles (`output/<plugin>/wasm/` ESM, `output/<plugin>/wam2/` WAM 2.0, `output/<plugin>/wclap/` `.wclap.wasm` / `.wclap.tar.gz` with optional `clap.webview/3` UI). **`--suite`** packs multi-plugin suites (e.g., `PathogenFx` + `PathogenArp`) into one shared factory binary with multi-entry AUv2 `AudioComponents[]`, multi-class VST3 `moduleinfo.json`, and multi-plugin LV2 `manifest.ttl` → N `<plugin_i>.ttl`. Handles Blood `0.0.26`'s linkage matrix automatically (`staticlib` on `macos-arm64`/`ios-arm64`/Linux, Universal2 sibling `cdylib` via `@loader_path/` on macOS desktop, sibling DLL inside bundle on Windows x64) and performs ad-hoc `codesign --force --sign - --timestamp=none` on macOS dev builds. | `CMakeLists.txt` bundle post-build rules + ad-hoc signing |
| **`blood-dsp test [--asan \| --tsan \| --ubsan] [--fuzz 5s\|30s] [--tier 1..5]`** | Runs Blood's native + VM test suites (DSP unit tests, `UiModel` + `A11yNode` proofs, `AtomicF32` peak interleaving, `blood_dsp_midi` Appendix-D/MPE/UMP/SMF tests, `blood_dsp_hw` `MidiHardware.FakeVirus` virtual-synth tests, `pkg/verify` linearizability/property tests, full-path `@budget(max_heap_allocs: 0)` RT tests, offline WAV fixtures, and `blood profile --alloc --compare` regression gates). **CLI invariant (verified on Blood `0.0.26`):** Sanitizers are mutually exclusive and MUST run as separate invocations (`blood test --asan`, `blood test --tsan`, `blood test --ubsan` — never combined `--asan --tsan`), and `--fuzz` ALWAYS passes an explicit count/duration budget (e.g., `blood test --fuzz 5s` / `--fuzz 30s`, never bare `--fuzz`). | 55 scattered C++ test binaries + `tools/warnings.cmake` |
| **`blood-dsp lint-rt [PATH]`** | Static Layer-4 RT-safety verifier scanning `blood map --deps` / AST reachability from `AudioProcessor.process()` to reject any transitive call to `std.sync.Mutex`, `Channel.send`/`recv`, `Barrier`, `Latch`, `WaitFlag`, `std.hot.box_retire`, nested `.Claimed((lease, boxed))` patterns, or silent-clone collection methods (`Vec.get`/`slice`, `Map.get`) inside `dsp/`. | Manual code review + C++ warning gates |
| **`blood-dsp bench [--save TAG] [--compare TAG] [--workgroup]`** | Runs `blood bench` `-O3` microbenchmarks AND real-time-paced audio callback latency benchmarks (joining **Apple Audio Workgroups (`os_workgroup_join`)** on macOS via `--workgroup` alongside unjoined E-core comparison, reporting median/p95/p99/% of 64-sample @ 48/96/192 kHz budget!). | `spectral-afterimage/tools/benchmark.cpp`, `pathogen-fx/tools/dsp_benchmark.cpp` |
| **`blood-dsp preview [PATH] [--web] [--port 8080] [--no-coep] [--signal <sine\|noise\|chord\|impulse-chord\|drums\|file.wav>] [--midi-in]`** | Launches the Native Standalone app **OR** (`--web`) a zero-config local HTTP dev server serving `COOP: same-origin` + `COEP: require-corp` (or `--no-coep` to test `MessagePort` fallback!), WebMIDI (`{ sysex: false }` default, `{ sysex: true }` for `hw-editor`) + Safari QWERTY keyboard fallback, `AudioContext` gesture unlock, and a built-in test signal/chord/impulse-chord/MIDI generator (works even for `0→0` MIDI-only plugins like `PathogenArp` via the connected silent dummy `AudioWorkletNode` output + optional toggleable preview audio, and `hw-editor` virtual synth testing — completely eliminating duplicate `*Preview` CMake targets!). | `*Standalone` + `*Preview` duplicate targets |
| **`blood-dsp screenshots [--scales 1,2] [--states default,active,hover] [--out dir] [--diff golden_dir]`** | Runs `blood_dsp_ui_cpu` headlessly to render bit-exact RGBA8 PNG captures at every scale factor and UI state (zero GPU, zero screen-recording permission) and optionally computes per-pixel diff PNGs against checked-in golden screenshots. | `*Capture` OpenGL `glReadPixels` targets + `screenshots.sh` |
| **`blood-dsp validate [PATH] [--strict] [--web] [--vst-host ../vst-host]`** | Orchestrates external host validators against staged `output/` bundles: `clap-validator validate --only-failed`, `pluginval --strictness-level 10 --validate-in-process`, `auval -v <type> <subt> <manu> -strict -real-time-safety` (automatically refreshing `AudioComponentRegistrar` and enforcing **`< 5 ms` target / `< 15 ms` CI gate / `< 50 ms` hard fail** warm open time!), `sord_validate` + `lv2lint`, binary LLVM `RTSan`/malloc-interposition check, Helge's Rust `../vst-host` scripted timeline + 10-instance stress test, AND (`--web`) Node v22 WASM parity/0-memory-growth check, WCLAP32 ABI + `wclap-bridge` check, and Playwright Chromium/WebKit `AudioWorklet` + WAM2 `descriptor.json` validation! | Per-repo `just validate`, `awakth/tools/host-test.sh`, `host_check.py` |
| **`blood-dsp install [--user \| --system]`** | Copies staged `output/` bundles to standard OS plugin directories (`~/Library/Audio/Plug-Ins/{CLAP,VST3,Components,LV2}`, `~/.clap`/`~/.vst3`/`~/.lv2`, `%CommonProgramFiles%\{CLAP,VST3}`). | `tools/install.cmake` + `justfile` install rules |
| **`blood-dsp sign --identity <id>` & `blood-dsp notarize --profile <keychain>`** | Signs macOS bundles with Developer ID + hardened runtime (`--options runtime`) or Windows binaries/bundles via **Authenticode (`signtool` / Azure Trusted Signing)**; submits macOS zips via `xcrun notarytool submit --wait` and runs `xcrun stapler staple` (automatically skipping plain `.dylib` inside `.lv2` bundles, matching Helge's proven `nineohnine/justfile:118-143` recipe). | Duplicated `just sign` / `just notarize` scripts |
| **`blood-dsp package [PATH] --installer <pkg\|dmg\|inno\|msi\|deb\|rpm\|tarball>`** | Generates end-user distribution installers from signed `output/` bundles + SHA-256 checksums: **macOS** per-format selectable `.pkg` (`pkgbuild` + `productbuild` + `productsign` + notarization) & `.dmg`; **Windows** Inno Setup (`.exe`) or WiX (`.msi`) with Authenticode signing; **Linux** `.deb`, `.rpm`, and `.tar.zst` archive (plus optional Standalone AppImage). | Manual release zipping / ad-hoc installer scripts |

### 8.2 Declarative `cli.Command` Skeleton in Authentic Blood `0.0.26`

```blood
namespace blood_dsp_cli

@derive(cli.Command) pub enum Command {
    New { name: str, archetype: str = "fx" },
    Build { path: str = ".", formats: str = "clap,vst3,auv2,lv2,standalone", web_ui: str = "cpu-canvas", release: bool = false, universal: bool = false, cpu: str = "generic", no_simd128: bool = false, max_memory: u32 = 0u32, deterministic_fp: bool = false },
    Bundle { path: str = ".", formats: str = "clap,vst3,auv2,lv2,standalone", release: bool = false, universal: bool = false, suite: bool = false },
    Test { tier: u8 = 5u8, asan: bool = false, tsan: bool = false, ubsan: bool = false, fuzz_secs: u64 = 0u64 },
    LintRt { path: str = "." },
    Bench { save: Option<str> = .None, compare: Option<str> = .None, workgroup: bool = true },
    Preview { path: str = ".", web: bool = false, port: u16 = 8080u16, no_coep: bool = false, signal: str = "chord", midi_in: bool = true },
    Screenshots { scales: str = "1,2", out: str = "output/screenshots", diff: Option<str> = .None },
    Validate { path: str = "output", strict: bool = true, web: bool = false, vst_host: Option<str> = .None },
    Install { system: bool = false },
    Sign { identity: str },
    Notarize { profile: str },
    Package { path: str = "output", installer: str = "pkg" },
}
```
*(Note: The CLI parser maps `--format` as an alias for `--formats` so single-format invocations like `blood-dsp build --format wasm` work seamlessly alongside `--formats clap,vst3`. When multiple sanitizer flags are passed to `blood-dsp test`, the CLI invokes `blood test --asan`, `blood test --tsan`, and `blood test --ubsan` as **separate sequential subprocesses** — never combining sanitizer flags in one `blood test` command — and passes `--fuzz <N>s` whenever `fuzz_secs > 0`.)*

---

## 9. 6-Tier Automated Verification & CI Testing Harness (`blood_dsp_test`)

Every Blood DSP framework crate and every user plugin inherits a standardized **6-tier verification pyramid** designed so DSP bugs, RT-safety regressions, GUI layout overlaps, and host-format incompatibilities are caught automatically before a DAW is ever launched.

> **Evidence & Reproducibility Hygiene:** All validator passes, sanitizer (`--asan`/`--tsan`/`--ubsan`) and `pkg/verify` linearizability proofs, zero-alloc/zero-free RT gates, and the 15 cataloged DPF bug resolutions are **re-runnable acceptance gates**, never one-off claims. Every empirical probe source (native `std.hot` lease/trap/retire probes, `wasm32-unknown` ABI layout checks, `AtomicF32` interleaving test, dirty-tile resource-mutation fixture), exact compiler flags (`BLOOD_CC`, `BLOOD_CPU`, `--opt`, `--rt-prefix`, `--max-memory`), pinned SDK/wrapper revisions (`clap`, `clap-wrapper`, `vst3sdk`, `lv2`), and expected golden outputs MUST be committed under `tests/probes/` and `tests/fixtures/` alongside `M0`–`M6` so future Blood compiler or SDK upgrades automatically re-verify all assumptions in CI.

```mermaid
flowchart TB
    T1["Tier 1: Headless Unit, IR/FFT, UiModel, Peak Interleave, MIDI 2.0/MPE & FakeVirus Proofs\n(blood test + pkg/verify linearizability + MidiHardware.FakeVirus)"]
    T2["Tier 2: Aliasing, THD+N & MIDI 1.0/MPE/UMP/SysEx Fuzz Sweeps\n(1/10/15 kHz @ 44.1 kHz + blood test --fuzz 5s..30s --replay)"]
    T3["Tier 3: Block-Size Invariance, Scalar-vs-SIMD, Native-vs-WASM & Bypass Nulls\n({0,1,17,53,64,127,256,1000,4096} + Node v22 wasm32 parity < -120 dBFS)"]
    T4["Tier 4: Deterministic Golden WAV Fixtures, Offscreen PNGs & Dirty-Tile Invalidation\n(BS.1770-4 LUFS/peak/click check + bit-exact blood_dsp_ui_cpu PNG & resource-gen diff)"]
    T5["Tier 5: 4-Layer RT-Safety, Zero-Free Interposition, Trap Unstrand & WASM 0-Growth Gate\n(needs {}, linear/ReaperCap, full-path @budget(0 alloc), separate --asan/--tsan/--ubsan, 0 frees/RTSan, 0 memory.grow)"]
    T6["Tier 6: Native & Web Format Validators, Multi-Instance Stress & Real Hosts\n(clap-validator, pluginval L10, auval, lv2lint, ../vst-host, Playwright SAB+MessagePort/PathogenArp/WCLAP)"]

    T1 --> T2 --> T3 --> T4 --> T5 --> T6
```

### 9.1 Detailed Specification of Each Tier

| Tier | Execution Engine & Speed | Mandatory Assertions & Failure Thresholds |
|---|---|---|
| **Tier 1: Pure Headless Unit, IR/FFT, `UiModel`, MIDI 2.0/MPE & `FakeVirus` Proofs** | `blood test` (sub-second, runs on every save) | - Analytical impulse-response FFT check across `44.1 / 48 / 96 / 192 kHz` (filter -3 dB cutoff ±0.1 dB, oversampler Nyquist stopband ≥ 90–120 dB, DC blocker 0 Hz < -60 dB).<br>- Parameter round-trip formatting & parsing across all params (`value_to_string` ↔ `string_to_value` matching `awakth/tests/vst3_host.cpp:126-175`), plus `UndoStack` gesture coalescing and preset clipboard round-trip.<br>- `assert_ui_model_invariants`: zero overlapping controls, full viewport containment across all scales/bounds, center-point hit-test round-trip, `ScrollAccumulator` proofs, and `A11yNode` label + `Tab`-cycle completeness.<br>- **`AtomicF32.update_peak` Interleaving & Edge-Case Proof:** Deterministically force the `0.3 -> UI take_peak() swap(0) -> audio CAS 0.9` interleaving and assert Frame 1 observes `0.3` and Frame 2 observes `0.9` (zero lost peak!), plus verify `-0.0f32` and `NaN` normalize cleanly to `+0.0f32`.<br>- `pkg/verify` finite-state **linearizability** & property proofs on `SpscRing<T>`, `TripleBuffer<T>`, and `VoiceManager` (`verify.spec` + `linearizable`).<br>- **`blood_dsp_midi` Protocol Suite:** Exhaustive `M2-115-U` Appendix-D bit-scaling (`0..127`, `0..16383`, `0..65535`, monotonicity + Note-On vel `0x0000..0x01FF -> 1` guard); Running Status + mid-SysEx `0xF8` interleaving; MPE `RPN 00 06` MCM collision matrix & Note-Off pitch-latching (zero swoop on channel reset); MIDI 2.0 `MT=0x4` Pitch 7.9 / Pitch 7.25 / Per-Note Pitch Bend (`00 07`) / Per-Note Management `Detach`/`Reset`; SMF `.mid` byte-exact golden (`NineOhNine`).<br>- **`blood_dsp_hw` & `blood_dsp_hw_librarian` Virtual-Synth Suite (`provide { MidiHardware.FakeVirus(...) }`):** Deterministic zero-hardware CI tests for Universal Identity Probe, 6-byte chunk alignment, 30–60 Hz Drag Coalescer final flush, 2-layer Echo-Loop Suppressor, `BulkTransferFsm` (ACK/NAK/WAIT/Timeout), SafeMode confirmation, `blood_dsp_hw_librarian` (`pkg/bsqlite` WAL + `pkg/watch`) search/favorites, and unknown-byte round-trip preservation! |
| **Tier 2: Aliasing, THD+N & MIDI/SysEx Fuzzing** | `blood test --fuzz 5s` (dev) / `blood test --fuzz 30s` (PR; explicit duration/count budget required by Blood CLI) | - Drive oscillators/waveshapers with pure `1 / 10 / 15 kHz` sines at `44.1 kHz`; assert aliased non-harmonic floor meets target (e.g., `< -70 dBFS` for ADAA2 + 2× HIIR).<br>- Fuzz random parameter jumps, MIDI 1.0 Running Status edge cases, rapid MPE zone reconfigurations, random UMP `MT=0x0..0xF` words, truncated/corrupt `.syx`/`.mid` bank dumps, corrupt state streams, and out-of-range sample rates (`8 kHz`, `384 kHz`) using `std.Tape` with reproducible `--replay bt1_...` tokens: assert zero NaN, zero Inf, zero traps, bounded output amplitude. |
| **Tier 3: Block-Size Invariance, Scalar-vs-SIMD, Native-vs-WASM & Bypass Null Tests** | `blood test --release` + `node v22` (1–5 s) | - Render identical musical timeline + mid-block sample-accurate automation + MIDI using (a) `1 × 4096`, (b) `128 × 32`, and (c) adversarial sequence `{0, 1, 17, 53, 64, 127, 256, 1000}`: subtract outputs and assert residual RMS `< -120 dBFS` (or exact `0.0` under `--deterministic-fp`).<br>- Scalar vs `simd<f32, 4>` cross-voice/cross-channel null test (`< -120 dBFS`).<br>- **Native vs. `wasm32-unknown` Parity Null Test (Node v22):** Render identical fixture through native CLAP and `dsp.wasm` (at 128-frame & variable `renderSizeHint` quanta) and assert residual RMS `< -120 dBFS` with zero hardware FTZ/DAZ (proving algorithmic `DENORM_BIAS` sufficiency!).<br>- Latency-compensated `SoftBypass` null test against dry signal delayed by `plugin.latency_samples()` (`< -120 dBFS`). |
| **Tier 4: Golden WAV Fixtures, Offscreen PNG Screenshots & Dirty-Tile Correctness** | `blood-dsp test --tier 4` + `blood-dsp screenshots --diff` | - Render JSON/TOML musical fixtures to 32-bit float WAV; verify against golden baselines using Blood `pkg/audio`'s **BS.1770-4 LUFS**, true-peak, RMS, spectral centroid, and **click/seam detector** (zero unexpected discontinuities!).<br>- Render `blood_dsp_ui_cpu` offscreen PNGs at `1×` and `2×` across `default`, `hover`, `active-edit`, `live-telemetry`, and hardware-editor (`PatchBrowser`/`BulkTransferBar`) states; assert zero-pixel (or `< 0.01%` on font bumps) diff against checked-in goldens — zero GPU or display required!<br>- **Dirty-Tile Invalidation Acceptance Check:** Replace pixel content of an `ImageInst` and mutate a glyph atlas slot under **unchanged resource IDs**, plus resize the viewport and cycle DPI scale factors (`1× → 2× → 1.5× → 1×`); assert **0-pixel difference** between incremental dirty-tile rendering and a forced full-frame redraw. |
| **Tier 5: 4-Layer Real-Time Safety, Zero-Free Counting, Trap Recovery, WASM 0-Growth & Denormal Gate** | `blood-dsp test --tier 5` + `blood profile` + C RTSan / `malloc`+`free` hook + Node v22 | - **Layer 1 (Compile-time):** `process()` compiles with `needs {}` and empty `fails {}` (statically rejecting `Fs`, `Clock`, `Tasks`, `Libc`, `Arena`, `Unsafe`, `extern service`, **and `service MidiHardware`**!).<br>- **Layer 2 (Compile-time + Worker-Gated Reclamation):** Swappable heap assets (`Wavetable`, `ImpulseResponse`, `PresetData`) are compact movable `linear` (`?Discard`) records stored directly in `std.hot` (never `Box.new`, which requires `Discard`). The audio thread swaps displaced `linear` assets into **pre-allocated reusable return slots** (never calling `std.hot.box_retire`, which calls `_free` on the audio thread!), and worker reclamation (`reclaim_*`) requires a module-private **`ReaperCap { priv _seal: u8 }`** token statically unreachable from `AudioProcessor.process()`.<br>- **Layer 3 (Blood Runtime — Full FFI Entry Path):** Private test wrapper with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` MUST wrap the **entire exported FFI callback path** (scoped unwindable `std.hot.try_with_box_mut` — or explicit-move `.Claimed(pair) => { let (lease, boxed) = move pair; ... }` / `try_box_ticket`+`box_open` on non-unwound worker slots, banning nested `.Claimed((lease, boxed))` which allocates 2×/call on `0.0.26`! — plus event conversion + `process()` + restore) operating on **heap-backed DSP state** (e.g., `Vec.filled<f32>(16384u64, 0.0f32)`, never an empty struct) across `44.1 / 48 / 96 / 192 kHz` + heavy automation + `CommandChannel`/`TelemetryBus` traffic (and on `blood_dsp_midi` parsers/encoders!). Run `blood test --asan`, `blood test --tsan`, and `blood test --ubsan` as **separate mutually exclusive passes** (verifying C/ObjC shims!), plus `blood profile --alloc --compare baseline`.<br>- **Layer 4 (Binary, Zero-Free Interposition, Trap/Teardown, WASM & Lint):** Static AST/dep lint confirms zero `std.sync.Mutex`/`Channel`/`Barrier`/`box_retire`/nested-lease patterns reachable from `process()`. C-host harness links/loads compiled `.clap`/`.vst3` under **LLVM `RTSan` (`-fsanitize=realtime`)** AND **`malloc`/`calloc`/`realloc`/`free` interposition** (`DYLD_INSERT_LIBRARIES` / `LD_PRELOAD` / CRT hook), asserting **`0` allocations AND `0` `_free`/deallocations** on the audio thread across steady-state rendering, **steady-state hot asset swaps**, **stalled reaper thread**, **full-queue shutdown**, and 33+ simultaneous note / 2,049-event burst / full host output-queue stress. **Trap & Lifecycle Fault-Injection Gate:** Inject a mid-callback trap while holding `try_with_box_mut`, verify failed init + retry (init count incremented only after verified non-trap success), verify non-zero success contract + immediate `<prefix>_last_trap_code()` check on the calling thread, and run 20× trap → same-thread 0-alloc/0-free `blood_dsp_v1_unstrand_after_trap` (`try_box_put` sentinel) → cross-thread main `destroy()` → recreate cycles while a second concurrent instance renders cleanly! Denormal injection test feeds `1e-40f` subnormals and asserts `MXCSR` (`0x8040`) / `FPCR.FZ` (`1<<24`) restored cleanly. Node v22 WASM runner verifies **0 WASM imports**, **0 `memory.grow` pages** during `bdsp_wasm_process()`, and clean JS `try/catch` silence-and-decode via `__blood_last_trap_ptr()` on injected trap. |
| **Tier 6: Native & Web Format Validators, Multi-Instance Stress & `../vst-host`** | `blood-dsp validate [--web]` (CI + pre-release) | - **CLAP:** `clap-validator validate --only-failed` (incl. `state-buffered-streams`, latency thread rules, multi-process isolation, all 4 `CLAP_NOTE_DIALECT_*` + SysEx, `clap.preset-discovery-factory/2`).<br>- **VST3 (`3.8.1+`):** `pluginval --strictness-level 10 --validate-in-process` + Steinberg `validator` (incl. mapped MIDI 2.0 via `IMidiMapping2` in Phase 2, FL Studio variable block sizes `{1, 7, 31, 93, 187}`, Cubase `process(0)` flush, Ableton 128-param ordering check, and the ported `../awakth/tests/vst3_host.cpp` mid-block automation dip test sending one parameter at frames `0 / 64 / 128` with middle value `0.0` through the **packaged `.vst3`**!).<br>- **AUv2 (macOS):** `auval -v <type> <subt> <manu> -strict -real-time-safety` + `Info.plist` zero spurious `resourceUsage` check + **warm open-time budget (`< 5 ms` target / `< 15 ms` CI gate / `< 50 ms` hard fail)** guarding against 11,606-parameter startup regressions!<br>- **LV2 (Linux/macOS):** `sord_validate` (standard LV2 schemas + valid `rsz:minimumSize`) + `lv2lint`.<br>- **Helge's `../vst-host` Integration:** Drive staged `.vst3` through `vst-host` scripted timelines (mid-block `set_parameter_at`, MPE `INoteExpressionController`, state round-trip, zero shutdown refcount leaks).<br>- **10-Instance Concurrent Editor Stress Test:** Spawn 10 instances (including mixed `.vst3` + `.clap` of the same plugin!), open/resize/scale-change/close all 10 editors repeatedly across 4 audio threads — assert zero crashes, zero leaks, and zero macOS Obj-C duplicate-class stderr warnings.<br>- **Web/WASM Validation (`--web`):** Playwright **Chromium & WebKit** tests loading `AudioWorklet` in **both** `crossOriginIsolated` (SAB) and non-isolated (`MessagePort`) modes, verifying `descriptor.json` schema + Shadow DOM `createGui()` canvas blit + ARIA mirror + Safari QWERTY fallback, **`PathogenArp` (`0→0` MIDI-only) running with Preview audio disabled in both SAB and `MessagePort` modes asserting regular timestamped MIDI output and strictly silent audio (`0.0f32` RMS) on the dummy clock output**, plus WCLAP32 binary ABI verification (`clap_entry`, `malloc`, growable `__indirect_function_table`, `wclap-bridge` + `clap-validator`!). |

### 9.2 Authentic Blood `0.0.26` Full-Path RT-Budget & Peak-Interleaving Test Examples

```blood
namespace blood_dsp_test.examples

/// Realistic heap-backed DSP state (16,384-element preallocated Vec<f32>, never an empty struct).
pub struct HeapBackedDsp {
    pub gain: f32,
    pub delay_line: Vec<f32>,
    pub write_pos: u64,
    pub scratch_l: Vec<f32>,
    pub scratch_r: Vec<f32>,
}

pub fn HeapBackedDsp.new() -> HeapBackedDsp {
    HeapBackedDsp {
        gain: 0.5f32,
        delay_line: Vec.filled<f32>(16384u64, 0.0f32),
        write_pos: 0u64,
        scratch_l: Vec.filled<f32>(4096u64, 0.25f32),
        scratch_r: Vec.filled<f32>(4096u64, -0.25f32),
    }
}

pub fn HeapBackedDsp.process_stereo(mut d: HeapBackedDsp, n: u64) -> u32 {
    let mask = 16383u64
    let i = 0u64
    while i < n {
        let idx = d.write_pos & mask
        let prev = d.delay_line[idx]
        d.delay_line[idx] = d.scratch_l[i]
        d.scratch_l[i] = (d.scratch_l[i] + prev * 0.25f32) * d.gain
        d.scratch_r[i] = d.scratch_r[i] * d.gain
        d.write_pos = d.write_pos + 1u64
        i = i + 1u64
    }
    n.to_u32()
}

/// Private full-path RT test wrapper covering the entire exported FFI callback pattern:
/// scoped unwindable handle lease (`std.hot.try_with_box_mut`, avoiding both nested-pattern
/// `.Claimed((lease, boxed))` 2x allocs AND manual-lease trap stranding!), event application,
/// stereo DSP over heap-backed state, and handle restoration.
/// Kept private & out of production hot paths because `@budget` disables inlining.
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
priv fn run_rt_ffi_path_guarded(handle: u64, param_gain: f32, n: u64) -> i32 {
    let res = std.hot.try_with_box_mut<HeapBackedDsp, i32>(handle, |mut dsp| {
        dsp.gain = param_gain
        dsp.process_stereo(n).to_i32()
    })
    match res {
        .Some(done) => done
        .None => -1
    }
}

test "rt_full_ffi_path_zero_alloc_across_block_sizes" {
    let state = HeapBackedDsp.new()
    let handle = match std.hot.try_box_new_shared(move state) {
        .Ok(h) => h
        .Err(s) => {
            let _ = move s
            0u64
        }
    }
    assert handle != 0u64

    let sizes: [u64; 6] = [1u64, 17u64, 64u64, 256u64, 1000u64, 4096u64]
    let before = std.perf.heap_allocs()
    for n in sizes {
        let rc = run_rt_ffi_path_guarded(handle, 0.75f32, n)
        assert rc == n.to_i32()
    }
    assert std.perf.heap_allocs() == before

    assert std.hot.try_box_drop<HeapBackedDsp>(handle)
}
```
*(Note: Whenever manual `std.hot.try_box_lease` is used outside `process()` — e.g., on pre-allocated reusable worker return slots — always destructure with explicit move `.Claimed(pair) => { let (lease, boxed) = move pair; ... }` or use `try_box_ticket` + `box_open`, because nested `.Claimed((lease, boxed))` allocates 2×/call on Blood `0.0.26`!)*

### 9.3 3-OS GitHub Actions CI & Distribution Release Workflow

A single reusable GitHub Actions workflow template generated/maintained by `blood-dsp` runs on **`macos-15`** (Universal2 `arm64`+`x86_64`, `MACOSX_DEPLOYMENT_TARGET=14.4`, `BLOOD_CC` pinned to Clang 22 or 23.1.8+ — never 23.1.1!), **`ubuntu-22.04`** (`BLOOD_CPU=generic`, minimal `libxcb1-dev libxcb-shm0-dev` — zero Mesa/OpenGL/GTK!), and **`windows-2022`** (**native MSVC**, zero MinGW-w64!):
1. **Every Push / PR:** Tiers 1–5 (`blood-dsp test`, `blood-dsp lint-rt`, **separate** `blood test --asan`, `blood test --tsan`, and `blood test --ubsan` passes, `blood test --fuzz 30s`, `blood profile --alloc --compare`, C `malloc`/`free` interposition + LLVM `RTSan`, checked-in `tests/probes/` regression suite, and `blood-dsp screenshots --diff`) + `blood-dsp build --release` + `blood-dsp validate` (`clap-validator`, `pluginval`, `lv2lint`, `auval` on macOS, `../vst-host` smoke check, Node v22 WASM parity).
2. **Release Tag (`vX.Y.Z`):** Verifies tag matches manifest version, builds Universal2 macOS + Linux + Windows MSVC + Web bundles into `output/`, runs Tier-6 full strict validation + 10-instance stress test, signs & notarizes macOS artifacts (`sign`/`notarize`) and Authenticode-signs Windows DLLs/bundles, runs **`blood-dsp package --installer pkg|dmg|inno|msi|deb|rpm|tarball`** to produce signed end-user installers + SHA-256 checksums, and publishes GitHub Release assets.

---

## 10. Phased Milestone Alignment (`M0` → `M6`)

| Milestone | GUI, Tooling & Testing Deliverables | Verification Gate (Re-Runnable Acceptance Criteria) |
|---|---|---|
| **`M0`: Foundation Spike & CLAP Gain** | Bootstrap `tools/cli` (`blood-dsp build/test/bundle/lint-rt`), `blood_dsp_test` Tier-1 + Tier-5 full-path `@budget(max_heap_allocs: 0)` harness over heap-backed state + C `malloc`/`free` interposition & trap-unstrand probes in `tests/probes/`, `HeadlessEditor`, and C-shim FTZ/DAZ guard + `clap-validator` CI job. | CLAP Gain passes `clap-validator` + full-path `@budget(0)` + `0` alloc & `0` `_free` across swap/stalled-reaper/shutdown + 20× trap→unstrand→destroy cycles + separate `--asan`, `--tsan`, and `--ubsan` passes. |
| **`M1`: Core Model + All-4 Formats + WASM CI Guardrail + `blood_dsp_midi`** | Add `blood-dsp validate` running `clap-validator`, `pluginval` L10, `auval -strict -real-time-safety`, `sord_validate`, `lv2lint`, and `../vst-host`; add `TelemetryBus` (`@align(128)` `SpscRing`, `AtomicMeterBank`, `TripleBuffer`) + `pkg/verify` linearizability proofs; add **`wasm32-unknown` CI compile + Node v22 golden parity guardrail** (with `caps: []` `pkg/audio` on Blood `0.0.26`!); add `blood_dsp_midi` Appendix-D/MPE/UMP Tier-1 & Tier-2 (`--fuzz 30s`) tests. | All 4 native formats pass validators on macOS + Linux + Windows MSVC; `dsp.wasm` compiles with 0 imports & nulls `< -120 dBFS` vs native CLAP. |
| **`M2`: DSP Core + Tier-1 CPU GUI (`Reverberb` & `ThreeOhThree`)** | Ship `blood_dsp_ui` (zero-FFI `FrameBuffers`/`A11yNode` + `RotaryKnob`, `ScrollAccumulator`, `NumericTextEntry`, `StepGrid`, `SpriteLayer`, `PresetBar` Undo/Redo + Clipboard, `FaultBanner`), `blood_dsp_ui_cpu` (SIMD rasterizer + 32×32 dirty tiles with resource/viewport generation hashing + UTF-8 fallback), `shims/platform_view/` (macOS `objc_allocateClassPair`+`CAMetalLayer`+`CADisplayLink`+`NSAccessibilityElement`, Win32 PMv2+`BitBlt`+`WM_GETOBJECT` UIA, Linux X11+`MIT-SHM`+`posix-fd`), `blood-dsp preview`, and `blood-dsp screenshots --diff`. | `Reverberb` (sprite+vector, `--deterministic-fp`) and `ThreeOhThree` (step grid, discrete scales) pass Tiers 1–6 + `AtomicF32` peak-interleave test + dirty-tile unchanged-ID mutation/resize/scale 0-px diff + A11y Tab-cycle proofs + 10-instance editor stress test + golden PNG diffs. |
| **`M3`: Sidechain, MIDI-Only, Multi-Plugin Suites, SysEx & Standalone Web (`PathogenFx` & `PathogenArp`)** | Add `ResponsePlot` (7 live processor curves), 68-item scrollable `DropdownMenu`, `blood-dsp bundle --suite` (multi-plugin factory), `blood-dsp preview --signal` built-in monitor for `0→0` MIDI-only plugins, **`--formats wasm`** (Standalone `AudioWorklet` ESM + connected silent dummy output clock for `0→0` MIDI-only targets + dual SAB/`MessagePort` + split `ui.wasm` Shadow DOM `<canvas>` + ARIA mirror + WebMIDI `{ sysex: false }` default + Safari QWERTY/unlock) + **`blood-dsp preview --web`**, plus `blood_dsp_midi.sysex` codecs & `--fuzz 30s` suite. | `PathogenFx` + `PathogenArp` suite passes all 4 native formats + Playwright Chromium/WebKit `AudioWorklet` (SAB + `MessagePort`, incl. `PathogenArp` preview-disabled regular timestamped MIDI + silent audio) + zero duplicate preview targets. |
| **`M4`: Multi-Out, Spectral STFT, Full MPE/MIDI 2.0 & Hardware Editor Foundation (`NineOhNine` & `Spectral Afterimage`)** | Add 12-ch `PeakMeter`, `SpectrumWaterfall` (160-band decaying + Pivot/Bend drag), `FileBridge` (cross-platform `.mid` `SmfWriter` save & drag-out), responsive reflow `UiModel`, `TelemetryTransport.Serialized` out-of-process verification, `blood-dsp bench --workgroup` (`os_workgroup_join`), and initial `blood_dsp_ui.hw_widgets` (`MidiPortPicker`, `MidiActivityLeds`, `BulkTransferBar`) backed by `blood_dsp_hw` + `SpscU64Ring` wake + `MidiHardware.FakeVirus` CI tests. | `NineOhNine` (60 Hz playhead, byte-exact `.mid` drag-out) & `Spectral Afterimage` (out-of-process Capture/Clear + waterfall!) pass Tiers 1–6; `FakeVirus` suite passes headless. |
| **`M5`: Flagship Poly-Synth (`Awakth`), Hardware Editor (`examples/virus_editor/`) & WAM 2.0 / WCLAP32** | Add `PianoKeybed` + live key bitmask, `ContextMenu` (`QuickMod` + `popup_host_context_menu_fn`), live modulated knob arcs & ghost filter curves, full `PatchBrowser` (`blood_dsp_hw` `pkg/fuzzy` + desktop **`blood_dsp_hw_librarian`** `pkg/bsqlite` WAL/`pkg/watch`), `HwControlToolbar` (Compare/Section Presets/Safe Randomizer/Morph/Total Recall Sync Banner), `ActivePartStrip`, **`--formats wam2`** (auto `descriptor.json` + zero-GC `BloodWamProcessor` + Shadow DOM `createGui()`), and **`--formats wclap`** (`BLOOD_WASM_LD` + `--max-memory` WCLAP32 `.wclap.wasm`/`.wclap.tar.gz`). | `Awakth` passes `../vst-host` trance timeline + MPE/MIDI 2.0 + 10-instance stress; `examples/virus_editor/` passes `FakeVirus` + `< 15 ms` CI gate (`< 5 ms` target) warm `auval`; WAM 2.0 & WCLAP32 pass Playwright + `wclap-bridge`/`clap-validator`. |
| **`M6`: AUv3, Tier-2 GPU, Opt-In WebView + `clap.webview/3`, Installers & Phase-2 Direct Adapters** | Ship `blood_dsp_ui_gpu` (Metal/D3D11/Vulkan over `FrameBuffers`), opt-in `blood_dsp_ui_webview` + WCLAP **`clap.webview/3`** GUI bundle + `--web-ui blood-web`/`dom`, opt-in `LicenseBanner` (`service LicenseVerifier`), `platform_view_wayland.c` (`xdg-foreign-v2` + CLAP token readiness), **`blood-dsp package --installer pkg\|dmg\|inno\|msi\|deb\|rpm\|tarball`** + Authenticode + `sign`/`notarize` AUv3 `.appex`, and Tier-6 validation for Phase-2 Direct VST3 (`3.8.1+` `IMidiMapping2`) & AUv2 C-shim. | Zero UI code changes switching Tier-1 CPU ↔ Tier-2 GPU; AUv3 passes out-of-process telemetry check; WCLAP `clap.webview/3` runs in `browser-test-host` & `openDAW`; signed installers verify cleanly on 3 OSes. |

---

## Cross-References

- Independent Architecture Review (Empirical Findings #1–#16 & Focused Verification Corrections): [`codex-astra-review.md`](../codex-astra-review.md)
- Master Architecture & Roadmap: [`00-blood-dsp-master-plan.md`](./00-blood-dsp-master-plan.md)
- C-ABI (`blood_dsp_v1`), Format Adapters & Packaging Matrix: [`01-abi-and-format-adapters.md`](./01-abi-and-format-adapters.md)
- DSP Stdlib (`blood_dsp_core`, `blood_dsp_params`, `blood_dsp_midi`, `blood_dsp_synth`, `blood_dsp_hw`, `blood_dsp_hw_librarian`) & 4-Layer RT-Safety: [`02-dsp-stdlib-and-rt-safety.md`](./02-dsp-stdlib-and-rt-safety.md)
- Research Foundations: [`01-local-plugins-audit.md`](../research/01-local-plugins-audit.md), [`02-blood-language-capabilities.md`](../research/02-blood-language-capabilities.md), [`05-gui-embedding-and-rt-dsp.md`](../research/05-gui-embedding-and-rt-dsp.md), [`06-web-audio-and-wasm.md`](../research/06-web-audio-and-wasm.md), [`07-midi-mpe-and-midi2.md`](../research/07-midi-mpe-and-midi2.md), [`08-sysex-and-hardware-editors.md`](../research/08-sysex-and-hardware-editors.md)
