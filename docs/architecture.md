# Blood DSP Architecture

Blood DSP compiles a single pure Blood (`caps: []`) plugin package into **CLAP**, **VST3**, **AUv2**, **AUv3** (macOS & iOS/iPadOS), **LV2**, **Standalone**, **Web AudioWorklet ESM**, **WAM 2.0**, and **WCLAP32** without requiring C++ or hand-written FFI in user plugins.

## 1. Layered Design & Capability Boundaries

Blood DSP enforces a strict three-layer boundary checked by `blood check` and `blood-dsp lint-rt`:

```mermaid
flowchart LR
    subgraph Pure["1. Pure Blood Core (caps: [], zero Unsafe, zero FFI)"]
        Plugin["Plugin Package\nShared + Audio + optional Canvas2D UI\n+ plugin.json"]
        Core["blood_dsp_core · blood_dsp_params\nblood_dsp_midi · blood_dsp_synth\nblood_dsp_plugin · blood_dsp_hw\nblood_dsp_ui · blood_dsp_ui_cpu · blood_dsp_ui_gpu"]
        Plugin --> Core
    end

    subgraph Quarantine["2. FFI & Export Quarantine"]
        Entry["Auto-generated <slug>_entry\n(blood-dsp gen-entry)\n@export blood_dsp_v1_* + --rt-prefix"]
        Cabi["blood_dsp_cabi\n@repr(C) structs, BDSP framing, event decode"]
        Lib["blood_dsp_hw_librarian (off-RT desktop)\ncaps: [.Clock, .Env, .Fs, .Stdio] · pkg/bsqlite"]
        Entry --> Plugin
        Entry --> Cabi
    end

    subgraph Shims["3. Thin Platform Shims (shims/)"]
        Native["CLAP · VST3 (clap-wrapper & Direct C11)\nAUv2 (clap-wrapper & Direct C11) · AUv3 (macOS/iOS)\nLV2 (+ auto .ttl & CocoaUI/X11UI/WindowsUI) · Standalone\nMetal GPU / CG / Direct2D / Cairo / NSAccessibility / UIA / AT-SPI"]
        Web["Zero-import wasm32-unknown\nAudioWorklet ESM (SAB + MessagePort + rt-blob)\nWAM 2.0 · WCLAP32 · HTML5 Canvas2D + ARIA"]
    end

    Entry --> Native
    Entry --> Web
```

### Why the Quarantine Matters

- **Capability isolation (`caps: []`):** Pure library and plugin packages explicitly declare `caps: []` and have no `ffi:` block. Blood statically prevents them from touching the filesystem, network, clocks, stdio, `std.Unsafe`, or C symbols.
- **Zero-FFI authoring:** `blood-dsp gen-entry` (invoked automatically by `blood-dsp bundle`) inspects a plugin's `plugin.json` and pure Blood types (`create_pair`, `param_spec_of`, `prepare`, `process_stereo` / `render_stereo`, optional `Canvas2D` hooks) and synthesizes a thin `<slug>_entry` crate holding all `@export("blood_dsp_v1_*")` symbols.
- **Symbol isolation (`--rt-prefix <slug>`):** Every compiled plugin receives a unique Blood runtime symbol prefix (e.g. `bloodbdy`, `bloodrack`, `bloodawkt`) and exports only the host format entry point (`_clap_entry`, `_lv2_descriptor`, `_GetPluginFactory`, etc.), so loading multiple Blood plugins in the same DAW never collides.

---

## 2. Three-Domain Concurrency Model

Every plugin splits state across three explicit ownership domains:

| Domain | Thread | Lifetime & Synchronization |
| :--- | :--- | :--- |
| **Shared (`<Plugin>Shared`)** | Main / GUI / Audio (read-only/atomic) | Holds `std.sync.Shared<ParamStore>`, lock-free `AtomicF32` meters, `TripleBuffer` / `Snapshot<T>` telemetry, and SPSC command queues. |
| **Audio (`<Plugin>Audio`)** | Exclusive audio thread | Stored in a `std.hot` handle slot (`linear struct` when owning heap buffers). Accessed via scoped `std.hot.try_with_box_mut`, guaranteeing exclusive mutable access with zero heap allocations. |
| **UI / Editor** | Main / GUI thread | Reads `Shared` state, pushes parameter edits + host automation gestures (`GESTURE_BEGIN` / `VALUE` / `GESTURE_END`), emits `Canvas2D` vector commands (`BloodDrawCmdV1`), and drains GUI MIDI/SysEx queues. |

---

## 3. Four-Layer Real-Time Safety

Real-time safety is enforced across compile time, test time, static analysis, and runtime:

1. **Layer 1 — Typed Effects (`needs {}`):** DSP processing functions carry empty `needs {}` and empty `fails {}`, statically forbidding I/O, clocks, tasks, `std.Unsafe`, C FFI, and off-RT services such as `MidiHardware`.
2. **Layer 2 — Linear Types & `ReaperCap`:** Heap assets swapped onto the audio thread (`IrAsset`, `TuningTable`, linear audio states) are `linear` (`?Discard`) structs. Reclaiming them requires a `blood_dsp_core.rt_sync.ReaperCap` token constructible only off-RT, preventing accidental audio-thread frees (`_free`).
3. **Layer 3 — Allocation budgets and audio tests.** `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` checks hot paths. The [release tests](framework-development.md#release-gates) compare native and hosted audio sample by sample. Run `just sanitizers` locally for the sanitizer passes. `packages/blood_dsp_test/measure.blood` supplies deterministic audio metrics and hardware FTZ test scopes.
4. **Layer 4 — Static RT Linter, Hardware FTZ/DAZ & Trap Firewall:**
   - `blood-dsp lint-rt` audits all pure packages (block-comment/raw-string aware) to ban qualified `std.sync.Mutex`/`Channel`/`Barrier`/`Latch`/`WaitFlag`, `box_retire`, `@export`, and heap-allocating calls inside audio functions.
   - `shims/include/blood_rt_guard.h` brackets every native `blood_dsp_v1_process` call with hardware flush-to-zero (`FPCR.FZ` on ARM64, `MXCSR 0x8040` FTZ+DAZ on x86-64). On WebAssembly (which has no FTZ register), `blood_dsp_core.math.flush_denormal_f32` / `DENORM_BIAS` protects feedback loops algorithmically.
   - **Non-zero success contract:** `BLOOD_OK == 1`; `0` (`BLOOD_TRAP_OR_FAULT`) is reserved exclusively for caught `@export` traps. On a trap, the outer C shim latches fault state and calls `blood_dsp_v1_unstrand_after_trap(audio_handle)` on the same thread so `destroy()` remains leak-free without crashing the DAW.
   - **Pairwise buffer aliasing check:** `blood_dsp_core.buffers.check_any_cross_alias` and `has_overlapping_outputs` detect swapped/aliased in-place buffers (e.g. LV2 `out[0] == in[1]`) and route safely through pre-allocated scratch buffers.

---

## 4. C-ABI & Format Adapters (`shims/`)

All native, mobile, and Web targets bind to the single canonical ABI in `shims/include/blood_dsp_v1.h` (verified via `_Static_assert` on both 64-bit native and 32-bit `wasm32`):

| Format | Adapter Implementation | Key Details |
| :--- | :--- | :--- |
| **CLAP 1.2** | `shims/clap_entry/clap_entry_shim.c` | Supports multi-plugin factories, audio/note ports, `CLAP_EXT_PARAMS`, `CLAP_EXT_GUI` (0.6×–1.6× proportional zoom + bidirectional gestures), `CLAP_EXT_CONTEXT_MENU`, `CLAP_EXT_REMOTE_CONTROLS`, `CLAP_EXT_PRESET_DISCOVERY_FACTORY`, `CLAP_EXT_PRESET_LOAD`, `CLAP_EXT_RENDER`, `CLAP_EXT_LATENCY`, `CLAP_EXT_TAIL`, `CLAP_EXT_VOICE_INFO`, `CLAP_EXT_TUNING`, `CLAP_EXT_THREAD_POOL`. |
| **VST3 3.8.1+** | `shims/clap_wrapper/` (Phase 1) & `shims/direct_vst3/` (Phase 2) | Phase 1 applies 11 tracked patches to `clap-wrapper` (preserving all intermediate `IParamValueQueue` points, fixed note pool, MIDI/SysEx out, multi-bus, main-thread tail/restart handling). Phase 2 is a zero-C++ pure C11 VST3 adapter with `moduleinfo.json`, multi-plugin factory, `IPlugView` + gestures + zoom + file drop, main-thread latency/tail notifications (`blood_main_timer.h` / Linux `IRunLoop`), and `IMidiMapping2` (`pluginval` L10). |
| **AUv2** | `shims/clap_wrapper/` (Phase 1) & `shims/direct_auv2/` (Phase 2) | Clean `sandboxSafe = 1` plist (no `resourceUsage`), multi-out (`0→12`) & sidechain (`4→2`). Phase 2 is a zero-C++ C11 AUv2 adapter with `MIDIEventList` UMP + SysEx + native `AUCocoaUIBase` + `AUEventListener` + runtime latency/tail notifications (`auval -strict`). |
| **AUv3 (macOS & iOS)** | `shims/auv3/` | Out-of-process macOS `.appex` (`auval -oop -strict`) and real `arm64` `aarch64-apple-ios` iOS/iPadOS `.appex` + container `.app` (`iPhoneOS26.2.sdk`) with UIKit `AUViewController`, `CADisplayLink` (60/120 Hz ProMotion), and self-contained CoreGraphics/CoreText touch view (`BloodAuv3View_iOS.mm`). |
| **LV2 1.18** | `shims/lv2/lv2_adapter.c`, `lv2_ui_{macos.m,linux.c,win32.cpp}` | Direct C11 LV2 adapter (vendored ISC LV2 1.18 headers in `shims/vendor/lv2/include`) + build-time auto-generated `manifest.ttl` / `<plugin>.ttl` (`blood-dsp gen-meta`) + out-of-process `ui:CocoaUI`, `ui:X11UI`, & `ui:WindowsUI`, validated with `sord_validate`, `lv2lint -Ewarn`, and live Win32 HWND probe. |
| **Standalone** | `shims/standalone/` | Native on macOS, Linux, and Windows via `blood-dsp bundle` (`miniaudio` audio, CoreMIDI/ALSA/WinMM hardware MIDI, file drop/open dialog, QWERTY keybed, and deterministic headless CLI automation: `--snapshot`, `--bench`, `--click`, `--double` (macOS), `--drag`, `--scroll`, `--hover`, `--leave`, `--key`, `--type`, `--note`, `--midi`, `--audio`, `--file`). |
| **Web (ESM / WAM 2.0 / WCLAP32)** | `shims/web/` | Bare `--target wasm32-unknown --emit cdylib` with **0 WASM imports** (zero Emscripten/WASI-SDK). `AudioWorklet` automatically picks lock-free `SharedArrayBuffer` seqlocks + SPSC rings when `crossOriginIsolated` and falls back to `MessagePort` otherwise. WCLAP32 reuses `clap_entry_shim.c` via `wasm-ld`. |

---

## 5. Two-Tier GUI & Accessibility Pipeline

Plugins author UI logic once in pure `caps: []` Blood (`blood_dsp_ui`), never calling platform GUI APIs directly:

### Tier-2 Native Vector Canvas (`blood_dsp_ui.canvas` — Active Default)

1. Pure Blood emits a flat, pointer-free command stream of 72-byte `BloodDrawCmdV1` commands (22 opcodes `0..21`: save/restore, rounded-rect clip/fill/stroke incl. bottom-only corners, circles, lines, arcs, cubic/quadratic Bezier paths, shadows, 2D affine transforms, group opacity layers, tiled procedural patterns, tinted PNG/JPEG images from plugin-embedded assets, CoreText/DirectWrite/Pango/Web text across 10 embedded SIL OFL font files mapping to 11 font slots + 4 user font slots), 28-byte `BloodPathSegV1` path segments, and a UTF-8 text buffer.
2. Platform backends replay the identical command stream at native HiDPI/Retina resolution:
   - **macOS Metal GPU (default):** `shims/ui_native/blood_ui_metal.{h,m}` + `blood_ui_shaders.metal` (`CAMetalLayer`, analytical SDF instanced shaders, 2048×2048 glyph atlas, 4096×4096 128-row best-fit shelf-packed Bezier path atlas, `1` draw call per frame: `1.12–3.35 ms` at 2× Retina). Set `BLOOD_UI_BACKEND=cg` (or nil Metal device) for automatic **CoreGraphics + CoreText** fallback (`blood_ui_macos.m`).
   - **iOS / iPadOS:** `shims/auv3/BloodAuv3View_iOS.mm` (UIKit + CoreGraphics + CoreText + touch scaling).
   - **Windows:** `shims/ui_native/blood_ui_win32.cpp` + `shims/clap_entry/blood_clap_gui_win32.cpp` + `shims/clap_entry/blood_clap_a11y_win32.h` (Direct2D + DirectWrite `IDWriteFactory5` embedded OFL fonts + UIA accessibility, MSVC `/W3 /WX` native).
   - **Linux:** `shims/ui_native/blood_ui_linux.c` + `shims/clap_entry/blood_clap_gui_linux.c` + `shims/clap_entry/blood_clap_a11y_linux.h` (X11 + Cairo + Pango + keyboard & AT-SPI2/D-Bus accessibility, verified under Ubuntu 24.04 Docker + UBSan).
   - **Web:** `shims/web/runtime/blood-canvas2d.js` (HTML5 Canvas2D at native `devicePixelRatio` with live bidirectional `AudioWorklet` param/state/MIDI/`rt-blob` sync).
3. All macOS views allocate unique `NSView` / `NSTimer` / `NSAccessibilityElement` classes via `objc_allocateClassPair` at load time (zero static `@implementation` classes), eliminating multi-plugin Objective-C class collisions inside DAWs.

### Tier-1 Software Rasterizer (`blood_dsp_ui_cpu`) & GPU Batcher (`blood_dsp_ui_gpu`)

- `packages/blood_dsp_ui_cpu/` provides a pure-Blood 32×32 dirty-tile BGRA software rasterizer + PNG encoder for headless/minimal targets (`shims/platform_view/`).
- `packages/blood_dsp_ui_gpu/` compiles `Canvas2D` streams in pure Blood into 128-byte `@repr(C)` `GpuInstance` arrays and Z-ordered `DrawRun`s for GPU backends.

### Accessibility (`blood_dsp_ui.a11y`)

- Pure-Blood `A11yTree` + 6 WCAG 2.1 AA / color-blind palettes (`DefaultDark`, `HighContrastDark`, `HighContrastLight`, `DeuteranopiaSafe`, `ProtanopiaSafe`, `TritanopiaSafe`) and 80-byte C-ABI (`shims/include/blood_dsp_a11y_v1.h`).
- **Native macOS (`shims/clap_entry/blood_clap_a11y_macos.h`):** Exposes every parameter as a dynamic `NSAccessibilityElement` (`Slider`/`CheckBox`) with live `blood_dsp_v1_param_format` descriptions, increment/decrement/press/set-value host automation gestures, and `Tab`/`Shift+Tab` focus cycling (verified live in Bitwig Studio, Ableton Live 12, and FL Studio 2026).
- **Web (`shims/web/runtime/blood-a11y.js`):** Mounts a visually-hidden `.blood-a11y-sr-only` (visible on `:focus-visible`) semantic ARIA mirror (`role="slider"`, `role="checkbox"`, `aria-valuetext`, `aria-live="polite"`) synced directly to `BloodCanvas2DHost` and the plugin's WASM parameter formatter.

---

## 6. State, Telemetry & Hardware Synth Editors

- **Versioned State Framing:** `blood_dsp_params.state` wraps payloads in a CRC-32-checked `"BDSP"` frame (`schema_ver` + `payload_len` + `crc32` + `"ENDS"`). Structured plugin state uses the `"BDPB"` count-tolerant param+blob codec (atomic validation on decode, safe across parameter-count upgrades) with optional legacy DPF key-value fallback.
- **Live RT → GUI Telemetry:** Lightweight plugins use packed 64-bit `rt_status` + 32-bit hit masks; complex plugins (such as `Rack`'s 256 display slots) use the variable-length **8 KB `rt-blob`** channel (`BLOOD_RT_BLOB_MAX_BYTES = 8192`) transferred lock-free over a `SharedArrayBuffer` seqlock on the web (with `MessagePort` fallback) and directly in native shared memory.
- **Hardware Synth Editors (`blood_dsp_hw` + `blood_dsp_hw_librarian` + `shims/midi_hw/`):** Hardware MIDI port I/O is isolated behind Blood's typed `service MidiHardware` (statically inaccessible from RT `process()` and 100% mockable in CI via `VirtualSynthState`), paired with 6-byte-aligned DIN TX pacing, drag coalescing, 2-layer echo suppression, bulk transfer FSM, local-authorized total recall, and an off-RT `pkg/bsqlite` WAL patch librarian.
