# Cross-Format Plugin GUI Embedding, Real-Time Audio Safety & DSP Architecture for Blood DSP

> **Scope:** Primary-source engineering research on the hardest cross-platform challenges for **Blood DSP** — a single-codebase audio plugin framework in Anomaly's Blood language (`0.0.25`, re-verified on **`0.0.26`** `#26b18274`) targeting **CLAP, VST3, AUv2/AUv3, LV2, Standalone, and Web/WASM** across macOS, Windows, Linux, and browsers.
>
> **Primary sources audited:** `free-audio/clap` headers & issue `#474`, `steinbergmedia/vst3_pluginterfaces` (SDK `3.8.0` `iplugview.h`, `iplugviewcontentscalesupport.h`, `iwaylandframe.h`; **pin `3.8.1+`** for the `IMidiMapping2` cross-compiler ABI fix — see [./07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)), LV2 UI extension spec, `RustAudio/baseview`, `drobilla/pugl`, `VitalAudio/visage`, `Tremus/CPLUG`, `Tracktion/choc` (`choc_WebView.h`), `juce-framework/JUCE` (JUCE 8/9 WebView2, `ObjCClass`, `ScopedNoDenormals`), `robbert-vdh/nih-plug`, `Chowdhury-DSP/chowdsp_utils`, `surge-synthesizer/{surge, sst-voicemanager, sst-filters, sst-waveshapers}`, `Signalsmith-Audio/dsp`, `hogliux/farbot`, `hiir`, LLVM `RealtimeSanitizer` (RTSan), local Blood `0.0.25` / `0.0.26` toolchain guides + empirical probes (boards `#8`, `#37`), and Helge's 10 local audio repositories ([./01-local-plugins-audit.md](./01-local-plugins-audit.md), board `#6`).

---

## Executive Summary & Architectural Recommendations

1. **GUI Embedding — Native Child-View Shim + Pluggable `Editor` Trait:**
   - Every major plugin format converges on a single host-owned native handle model: **`NSView*`** (macOS), **`HWND`** with `WS_CHILD` (Windows), and **`X11 Window`** via XEmbed + host fd/timer reactor (Linux; native Wayland embedded plugin GUIs remain unstandardized across DAWs as of late 2026).
   - **Empirical Blood `0.0.25` finding:** Blood's built-in desktop `pkg/ui` shell (`WindowHost`: `shell_mac.m` / `shell_win.c` / `shell_linux.c`) **cannot embed inside DAW windows** — it owns `NSApp` delegate/menus/runloop, creates `WS_OVERLAPPEDWINDOW`, and caps at `UI_MAX_WINDOWS = 16`. **However**, `pkg/ui`'s pure-Blood scene/layout/kit/motion/hit-test engine (`ui.Scene` + `ui.engine.Backend`) is cleanly decoupled from `WindowHost` and emits pure `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `TextRun`, `ClipRect`) driven by pushed `HostEvent`s.
   - **Recommended Rendering Strategy:** Define a pluggable **`Editor` trait** (modeled on `nih-plug` + Blood `linear` handles) with **two first-party canvas backends over the same pure-Blood scene/canvas API**, plus optional third-party escape hatches:
     - **Default Tier-1 Backend:** Pure-Blood SIMD 2D software rasterizer + `pkg/ui` `FrameBuffers` blitted through a tiny per-OS native child-view shim (`CAMetalLayer` texture upload / `CGContext` on macOS, `CreateDIBSection`+`BitBlt` on Windows, `MIT-SHM` `XShmPutImage`/`XPutImage` on X11). This delivers **zero GPU driver crashes**, **100% multi-instance isolation**, **MSVC compatibility** (eliminating Helge's MinGW-w64 `GL/glext.h` workaround), **instant cold start (<5 ms)**, **tiny binaries**, and **bit-deterministic offscreen screenshot tests** (preserving Helge's `*Capture` workflow).
     - **Opt-In Tier-2 GPU Backend:** Thin native Metal / D3D11 / Vulkan instanced renderer consuming the exact same `FrameBuffers` (or C-ABI bridge to `Visage`) for shader-heavy 120 fps visualizers.
     - **Opt-In Tier-3 WebView Backend:** Separate opt-in package (`blood_dsp_ui_webview` over CHOC-style `WKWebView`/`WebView2`/`WebKitGTK`) — **never mandatory**, since Helge ships **zero WebViews** across all 6 production plugins and WebViews impose 50–150+ MB RAM overhead, WebView2 UDF locks, and Linux GTK3/GTK4 host symbol collisions.
   - **Mandatory Multi-Instance Rules:** Dynamic per-view Objective-C class registration (`objc_allocateClassPair` + unique suffix + `objc_disposeClassPair`), UUID-suffixed Win32 `WNDCLASSW` + `UnregisterClassW`, zero global mutable singletons, Blood `--rt-prefix <plugin_name>` runtime symbol isolation, and **zero raw pointer direct-access UI coupling** (replacing DPF's `DISTRHO_PLUGIN_WANT_DIRECT_ACCESS` with format-safe lock-free/message-channel telemetry — using our own pure lock-free `SpscU64Ring` + platform wake callback, as Blood `0.0.26` removed `ui.inbox` — so out-of-process sandboxed DAWs work identically to in-process DAWs).

2. **Real-Time Audio Safety — 4-Layer Defense-in-Depth Using Blood's Unique Type System:**
   - **Empirical Blood `0.0.25` finding:** Blood's empty effect row `needs {}` statically rejects `Fs`, `Clock`, `Tasks`, `Libc`, `Mem.Arena`, `Unsafe`, and `extern service` at compile time (`service_wiring`), **but does NOT statically forbid heap allocations (`Vec`/`Box`/`.clone()`) or `std.sync.Mutex`**.
   - **Blood's Unique Superpower (`linear` Reclamation Safety):** By wrapping hot-swappable heap-allocated DSP assets (presets, wavetables, IR buffers) in **`linear` (`?Discard`) types**, the Blood compiler **statically forbids dropping/freeing them on the audio thread** (`linear_not_consumed`), forcing `process()` to `move` retired assets into a lock-free SPSC garbage-return queue for background deallocation!
   - **4-Layer RT Contract:** (1) Compile-time `needs {}` + empty `fails {}`, (2) Compile-time `linear` asset retirement, (3) Blood `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` + `blood profile --alloc --compare TAG` regression gates, and (4) Binary-level LLVM RealtimeSanitizer (`RTSan`) / `malloc`-interposition CI checks + static lint banning `std.sync.Mutex` in `dsp/`.
   - **Three Empirically Verified Blood `0.0.25` Audio-FFI Traps to Guard Against:**
     1. **FTZ/DAZ LLVM Sinking:** Wrap hardware `MXCSR` (`0x8040` FTZ+DAZ) / `FPCR.FZ` (`1 << 24`) save/restore **outside** the Blood `process()` call in the thin C format shim so LLVM cannot sink pure `fmul` ops past restore.
     2. **In-Place Buffer Aliasing Trap:** `@export` slices `(in: [f32], mut out: [f32])` trap (`assertion_failed`) when hosts pass aliased `in == out` buffers — pass raw `Ptr<f32>`/`MutPtr<f32>` and branch to Clack-style `ChannelPair::InPlace(mut [f32])` vs `ChannelPair::Disjoint([f32], mut [f32])`.
     3. **`std.hot` Value-Move Trap:** Never store large DSP structs directly in `std.hot` via `try_with_box_mut` (which stack-copies `T` and re-hashes BLAKE3); store `Box<DspState>` (8B) via `try_box_lease` + `const BoxKey<T>` or pass an opaque instance `void*` from the C shim.

3. **Modular DSP Engine Architecture:**
   - Build directly on Blood `0.0.26`'s first-party `pkg/audio` — now strictly **`caps: []`** on both native and `wasm32-unknown` (`#37`), shipping `CytomicSvf`, ZDF `LadderFilter`/`Ladder2x`, 2×/4× `TapeSaturator`, true-stereo partitioned-FFT `StereoConvolver`, `AnalogPolySynth`, `FmVoice`, FDN reverb, `simd<f32, 4>` fast trig/tanh/denorm helpers, and BS.1770-4 LUFS verifier (empirically proven in `#10`/`#37` to compile to zero-bounds-check 2×-unrolled ARM64 NEON at **1.07 ns/sample**, with `bench_simd4_ops` improved to `312.2 ns/iter` in `0.0.26`) — into a cohesive, zero-alloc **`blood_dsp_core`** library with deinterleaved multi-bus buffers, CPLUG/`awakth`-style sample-accurate event-sliced block processing (`BLOCK_SIZE = 32|64`), `@align(128)` Apple-Silicon-safe SPSC rings & triple buffers, `@derive(std.SoA)` cross-voice SIMD polyphony (`sst-voicemanager` + CLAP poly-mod + MPE + MIDI 2.0 UMP — see [./07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)), HIIR/FIR `VariableOversampling`, ADAA1/ADAA2 waveshapers, and a 6-tier deterministic offline verification harness.

---

## Part 1: Cross-Format Plugin GUI Embedding

### 1.1 Native Host-Window Parenting Across Platforms & Formats

Unlike standalone desktop applications, an audio plugin does **not** own the OS application object (`NSApplication`), does **not** own the main event loop (`CFRunLoop` / Win32 `GetMessage` loop / X11/Wayland compositor loop), and must render cleanly inside a host-owned container window alongside potentially dozens of other plugin instances in the same process.

#### Cross-Format & Cross-Platform Parenting Matrix

| Dimension | CLAP (`include/clap/ext/gui.h`) | VST3 (`pluginterfaces/gui/iplugview.h`) | AUv2 (`AudioToolbox` / `AUCocoaUIBase`) | AUv3 (`CoreAudioKit`) | LV2 (`lv2plug.in/ns/extensions/ui`) |
|---|---|---|---|---|---|
| **macOS Handle** | `CLAP_WINDOW_API_COCOA` (`"cocoa"`), `clap_window.cocoa` = `NSView*` | `kPlatformTypeNSView` (`"NSView"`), `IPlugView::attached(parent, type)` = `NSView*` | `kAudioUnitProperty_CocoaUI` returns `AudioUnitCocoaViewInfo` → `AUCocoaUIBase` factory returns child `NSView*` | `AUViewController` (`NSViewController` / `UIViewController` inside `.appex` out-of-process) | `ui:CocoaUI`, parent `NSView*` passed via `LV2_UI__parent` feature; `instantiate()` returns child `NSView*` widget |
| **Windows Handle** | `CLAP_WINDOW_API_WIN32` (`"win32"`), `clap_window.win32` = `HWND` | `kPlatformTypeHWND` (`"HWND"`), `parent` = `HWND` | N/A | N/A | `ui:WindowsUI`, parent `HWND` via `LV2_UI__parent`; returns child `HWND` |
| **Linux X11 Handle** | `CLAP_WINDOW_API_X11` (`"x11"`), `clap_window.x11` = X11 `Window` (`unsigned long`, XEmbed) | `kPlatformTypeX11EmbedWindowID` (`"X11EmbedWindowID"`), `parent` = X11 `Window` (XEmbed) | N/A | N/A | `ui:X11UI`, parent X11 `Window` via `LV2_UI__parent`; returns child X11 `Window` |
| **Linux Wayland** | `CLAP_WINDOW_API_WAYLAND` (`"wayland"`): **floating only** (`embed is currently not supported`); active redesign in `#474` | SDK `3.8.0+` (Oct 2025; pin `3.8.1+`): `kPlatformTypeWaylandSurfaceID` + `IWaylandHost::openWaylandConnection()` (`wl_surface` subsurface) | N/A | N/A | No standard embedded Wayland UI class yet |
| **Coordinate Units** | macOS: **logical points** (do NOT call `set_scale`); Win32 & X11: **physical pixels** | macOS: **logical points**; Win32 & X11: **physical pixels** | macOS: **logical points** (`NSSize`) | macOS/iOS: **logical points** | macOS: **logical points**; Win32/X11: **physical pixels** (`ui:scaleFactor` option) |
| **DPI / Scale API** | `clap_plugin_gui::set_scale(double)` (Win/Linux only; never macOS) | `IPlugViewContentScaleSupport::setContentScaleFactor(float)` (Win/Linux) | Native `NSView` `backingScaleFactor` / `viewDidChangeBackingProperties` | Native AppKit/UIKit `backingScaleFactor` | `LV2_UI__scaleFactor` option (`float`) |
| **Plugin → Host Resize** | `clap_host_gui::request_resize(w, h)` (if `true`, host need not call `set_size`) | `IPlugFrame::resizeView(view, &rect)` (host synchronously calls `onSize`) | `[nsView setFrameSize:]` observed via `NSViewFrameDidChangeNotification` | `preferredContentSize` / Auto Layout | `LV2UI_Resize::ui_resize(handle, w, h)` |
| **Host → Plugin Resize** | `can_resize`, `get_resize_hints`, `adjust_size`, `set_size` | `canResize`, `checkSizeConstraint`, `onSize` | `NSView` autoresizing / frame change | Auto Layout constraints | `LV2UI_Resize` extension data `ui_resize` |
| **Host Event Loop / Idle Hook (Linux)** | `clap.posix-fd-support` (`register_fd` / `on_fd`, level-triggered) + `clap.timer-support` (`register_timer`, ≥30 Hz guaranteed) | `Steinberg::Linux::IRunLoop` (`registerEventHandler(handler, fd)` + `registerTimer(handler, ms)`) | Native `NSRunLoop` (main thread) | Native `NSRunLoop` | `ui:idleInterface` (`idle()` called ≥30 Hz on UI thread) |

---

#### 1.1.1 macOS (`NSView*`): Coordinate Systems, `CAMetalLayer`, Responder Chain & Shortcut Stealing

**1. Parenting & the AUv2 Inline-Bundle Trick:**
- In **CLAP** (`set_parent`), **VST3** (`IPlugView::attached`), and **LV2** (`LV2_UI__parent`), the host provides a parent `NSView*`; the plugin instantiates its child `NSView` subclass and attaches it via `[parentView addSubview:childView]` (as verified in `RustAudio/baseview/src/platform/macos/view.rs:45` and `drobilla/pugl/src/mac.m:1613`).
- In **AUv2**, the host queries `kAudioUnitProperty_CocoaUI` (`AudioUnitCocoaViewInfo`), loads the bundle URL, instantiates the Objective-C class implementing `@protocol AUCocoaUIBase`, and invokes `- (NSView*)uiViewForAudioUnit:(AudioUnit)inUnit withSize:(NSSize)inPreferredSize`. Apple's legacy docs recommend nesting a separate `.bundle` inside the `.component`, which complicates builds; production wrappers (`Tremus/CPLUG/src/cplug_auv2.c:783-793`, JUCE, iPlug2, DPlug) point `mCocoaAUViewBundleLocation` right back to the `.component` bundle itself via `CFBundleGetBundleWithIdentifier`.

**2. Coordinate Systems & Mixed-DPI Retina Scaling:**
- Cocoa's default `NSView` origin `(0, 0)` is **bottom-left**, whereas cross-platform 2D graphics, mouse coordinates, and Win32/X11 all expect **top-left**. Every plugin child `NSView` must override `- (BOOL)isFlipped { return YES; }` (`drobilla/pugl/src/mac.m:448-451`, `baseview/src/wrappers/appkit/view/implementation.rs:44`).
- **Empirical mixed-DPI horror story (from Helge's repos):** `nineohnine/tools/patch_dpf.py:8-29` documents four real bugs hit when dragging a plugin window between a 2× Retina MacBook display and a 1× external monitor:
  1. Querying `[NSScreen mainScreen]` instead of `view.window.screen` (or `view.window.backingScaleFactor`).
  2. Calling `convertRectFromBacking:` on an unrealized view before `viewDidMoveToWindow`, causing **quarter-size** or **2× clipped** rendering.
  3. Failing to override `- (void)viewDidChangeBackingProperties` (`baseview/src/wrappers/appkit/view/implementation.rs:88`) to update `layer.contentsScale`, framebuffer pixel size, and `CAMetalLayer.drawableSize`.
  4. Failing to override `- (BOOL)acceptsFirstMouse:(NSEvent*)event { return YES; }` (`baseview/.../implementation.rs:50`, `Tracktion/choc/choc/gui/choc_WebView.h:953`), causing the DAW to swallow the first click-and-drag whenever the user clicks a knob while another DAW window is key.
- Always compute physical backing dimensions via `[view convertSizeToBacking:view.bounds.size]` (or `bounds.size * backingScaleFactor`) after attachment and re-sync on `viewDidChangeBackingProperties` and `setFrameSize:`.

**3. `CAMetalLayer` Layer-Backed Rendering:**
- Modern macOS plugin views should avoid deprecated `NSOpenGLView` and use a layer-backed `NSView` hosting a `CAMetalLayer`:
  - Override `- (CALayer*)makeBackingLayer { return [CAMetalLayer layer]; }` and set `view.wantsLayer = YES;` (or set `layerContentsRedrawPolicy = NSViewLayerContentsRedrawDuringViewResize` to reduce flicker on live resize).
  - Configure `metalLayer.device`, `metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm`, `metalLayer.contentsScale = window.backingScaleFactor`, `metalLayer.drawableSize = backingSizePx`, `metalLayer.maximumDrawableCount = 3` (verified in `VitalAudio/visage/visage_graphics/gpu/gpu_metal.mm:37`), and `metalLayer.colorspace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB)` (or `kCGColorSpaceDisplayP3` if color-managed).
  - Keep `presentsWithTransaction = NO` during normal 60/120 fps animation (setting `YES` blocks the main thread waiting for `CATransaction` commit and kills throughput); only consider `presentsWithTransaction = YES` momentarily during live window resize if tearing at borders is visible.

**4. Responder Chain, Keyboard Focus & DAW Shortcut Stealing:**
- On macOS, keyboard events route from `window.firstResponder` → superview chain → `NSWindow` → `NSMenu` / `NSApplication`. When a plugin greedily grabs `firstResponder` and swallows `keyDown:` or `performKeyEquivalent:`, **DAW transport shortcuts (`Space` for Play/Stop, `Cmd+Z` Undo, `Delete`, `R` Record) stop working** — one of the most frequent user complaints in Logic Pro, Ableton Live, and REAPER.
- **Battle-tested focus protocol** (synthesized from `VitalAudio/visage/visage_windowing/macos/windowing_macos.mm:670-714`, `RustAudio/baseview/src/platform/macos/view.rs:738-746`, and JUCE's `performKeyEquivalent:` fixes):
  1. **Only consume keys the plugin actively handles:** In `keyDown:`, dispatch to the Blood UI engine; if the engine returns `EventStatus::Ignored` (e.g., no text field is focused and `Space`/`Delete` isn't mapped to an active piano keybed), **explicitly forward** via `[super keyDown:event]` (or `[[self nextResponder] keyDown:event]`).
  2. **Never swallow unhandled `Cmd+*` shortcuts in `performKeyEquivalent:`:** Return `NO` unless an internal text input (e.g., preset rename or numeric parameter entry like `awakth/plugin/EnvelopeEdit.hpp`) is actively focused and wants `Cmd+C`/`Cmd+V`/`Cmd+X`/`Cmd+A`.
  3. **Explicit text-input focus separation:** Distinguish *widget keyboard focus* (only grabbed when clicking an inline numeric field, search box, or explicitly enabling on-screen QWERTY audition) from ordinary mouse clicks on knobs/sliders. When the user hits `Enter` or `Escape` in a text box, immediately resign focus back to the host superview (`[window makeFirstResponder:self.superview]`).
  4. **Never set `NSApp.delegate` or touch `[NSApp mainMenu]`:** A plugin is a guest inside the DAW's `NSApplication`.

---

#### 1.1.2 Windows (`HWND`): `WS_CHILD`, Per-Monitor V2 DPI Awareness & Host Message Loops

**1. Win32 Child Window Creation & Message Loop Discipline:**
- Create the plugin view with `CreateWindowExW` using styles **`WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS`** (`drobilla/pugl/src/win.c:163-167`), passing the host's `HWND` as `hWndParent` (or attaching via `SetParent` as documented in `free-audio/clap/include/clap/ext/gui.h:54`).
- Store the per-instance pointer in `GWLP_USERDATA` (`SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)state)`) — never in a static global.
- **The DAW owns the Win32 message pump:** A plugin must NEVER run a blocking `GetMessage`/`DispatchMessage` loop on the UI thread (except inside short native modal dialogs). All painting, hit-testing, and input arrive synchronously via your `WndProc`.
- **Modal drag starvation trap:** While the user drags a DAW title bar or scrollbar, Windows enters an internal modal message loop where low-priority `WM_PAINT` and `WM_TIMER` messages can stall or coalesce; avoid relying exclusively on `WM_TIMER` for audio-critical state sync (timers are strictly for visual refresh).

**2. Per-Monitor V2 (PMv2) DPI Awareness & Mixed-Mode Hosting:**
- On Windows 10/11, a window's `DPI_AWARENESS_CONTEXT` is **permanently bound at the exact moment `CreateWindowExW` executes**, determined by the calling thread's current awareness context (`GetThreadDpiAwarenessContext()`).
- DAWs vary wildly: Ableton Live, Bitwig, Studio One, and modern REAPER run Per-Monitor V2, whereas older DAWs or bridged plugin wrappers may run System-Aware or DPI-Unaware (relying on OS bitmap virtualization).
- **Correct Win32 child-window DPI protocol** (verified in `RustAudio/baseview/src/platform/win/dpi.rs:19-68` and `VitalAudio/visage/visage_windowing/win32/windowing_win32.cpp:425-470, 1345-1355`):
  1. Dynamically resolve `GetWindowDpiAwarenessContext`, `GetThreadDpiAwarenessContext`, `SetThreadDpiAwarenessContext`, `GetDpiForWindow`, and `GetWindowDpiHostingBehavior` from `user32.dll` (graceful fallback on older Windows builds).
  2. Query the parent `HWND`'s DPI context and hosting behavior (`DPI_HOSTING_BEHAVIOR_MIXED`). **Never call `SetProcessDpiAwarenessContext` from a plugin DLL** — doing so mutates the entire DAW process! Instead, if mixed hosting is supported, wrap ONLY `CreateWindowExW` in a RAII `SetThreadDpiAwarenessContext` guard and immediately restore the host's prior thread context.
  3. **Critical OpenGL AMD/NVIDIA driver trap (`baseview/src/platform/win/dpi.rs:25-39`):** If a child window attaches an OpenGL context under a different DPI awareness context than the host process, AMD and NVIDIA Windows drivers corrupt the viewport / scissor region (citing `baseview#321`, JUCE forum `#41573`, NVIDIA forum `#79615`). Pure CPU blitting (`BitBlt`) and D3D11 swap chains do **not** suffer this OpenGL driver bug.
  4. **Tracking monitor DPI changes in a `WS_CHILD` window:** Standard `WM_DPICHANGED` is delivered **only to top-level windows**, NOT to `WS_CHILD` windows! Under Per-Monitor V2 hosts, child windows receive **`WM_DPICHANGED_BEFOREPARENT` (0x02E2)** (bottom-up) and **`WM_DPICHANGED_AFTERPARENT` (0x02E3)** (top-down), both with empty `wParam`/`lParam` — inside `WM_DPICHANGED_AFTERPARENT`, query `UINT dpi = GetDpiForWindow(hwnd)` and rescale to `dpi / 96.0f`. For non-PMv2 hosts, also honor format-level scale notifications (`clap_plugin_gui::set_scale`, VST3 `IPlugViewContentScaleSupport::setContentScaleFactor`) and optionally subclass the parent `HWND` via `SetWindowSubclass` (`visage/.../windowing_win32.cpp:1345-1355`, cleanly removed on `WM_NCDESTROY`) to catch parent `WM_DPICHANGED`.
  5. **Host physical-pixel sizing contract:** Both CLAP (`CLAP_WINDOW_API_WIN32`) and VST3 (`kPlatformTypeHWND`) exchange sizes in **physical pixels** on Windows; multiply logical editor dimensions by `scale_factor` when reporting `get_size()`/`getSize()` and when requesting host resizes.

---

#### 1.1.3 Linux: X11 Child Embedding & the 2026 Wayland DAW Reality

**1. X11 Embedding (`XCreateWindow` / `XReparentWindow` / XEmbed / `posix-fd`):**
- **32-bit Visual `BadMatch` Trap:** When creating a child X11 window (`XCreateWindow` / `xcb_create_window`) with a 32-bit ARGB visual inside a host parent window that has a 24-bit visual, X11 immediately throws a fatal `BadMatch` protocol error unless you explicitly supply BOTH a matching **`colormap`** AND **`border_pixel = 0`** (`RustAudio/baseview/src/platform/x11/xcb_window.rs:54-57`).
- **XEmbed & Drag-and-Drop Setup** (verified in `VitalAudio/visage/visage_windowing/linux/windowing_x11.cpp:1286-1305`):
  - Select `StructureNotifyMask` on `parent_handle` to track host container resizes.
  - Set `_XEMBED_INFO` property `{ 0 /* version */, 1 /* XEMBED_MAPPED */ }` (32-bit format) on the child window.
  - Set `XdndProxy` on both parent and child windows if supporting drag-and-drop.
  - Call `XReparentWindow(display, child, parent, 0, 0)`, select child input masks, `XMapWindow`, and `XFlush`.
- **Event Pumping Without Rogue Threads:** Linux has no universal OS-wide main-thread GUI message loop. Instead, plugins hook their X11 socket `int fd = ConnectionNumber(display)` (`drobilla/pugl/src/x11.c:478`) into the host's main-thread reactor:
  - **CLAP:** Query `CLAP_EXT_POSIX_FD_SUPPORT` and call `register_fd(host, fd, CLAP_POSIX_FD_READ)`. Remember `on_fd` is **level-triggered** (`free-audio/clap/include/clap/ext/posix-fd-support.h:24`): drain ALL queued X11 events (`while (XPending(display) > 0) { XNextEvent(...); }`) on each callback! Also register a periodic timer via `CLAP_EXT_TIMER_SUPPORT` for animations/meter ticks.
  - **VST3:** Query `Steinberg::Linux::IRunLoop` from `IPlugFrame` (or `IPluginFactory3::setHostContext`) and register `IEventHandler` on `fd` plus `ITimerHandler` (`iplugview.h:278-286`).
  - **LV2:** Implement `LV2UI_Idle_Interface::idle()` (`ui:idleInterface`) to drain `XPending(display)` and tick animations.
  - **Fallback when a buggy host omits `IRunLoop`/`posix-fd`:** Only then fall back to a per-instance background X11 event thread (as `baseview`'s `window_thread.rs` + `calloop` does, marshaling host calls back via `HostMainThreadCaller`). Note: call `XInitThreads()` or open a **separate `Display*` connection per plugin instance** so concurrent instances never corrupt Xlib's unsynchronized internal buffers.

**2. Wayland Reality in Linux DAWs Today (Late 2026):**
- Wayland's core security invariant forbids one client process from inspecting, positioning, or embedding another client's `wl_surface`. Every major Linux DAW and plugin standard is still navigating this transition:
  - **Bitwig Studio:** Runs plugins inside **out-of-process sandboxed plugin hosts** (crash isolation). Embedded plugin GUIs on Linux still rely on X11/XWayland; out-of-process sandboxing makes passing in-process `wl_display*` pointers impossible without a nested compositor or IPC proxy.
  - **REAPER:** Runs rock-solid on X11/XWayland; native Wayland support remains experimental and falls back to XWayland for embedded VST3/CLAP/LV2 plugin windows.
  - **Ardour:** Built on GTK2/X11, relying on XWayland under Wayland compositors; primarily hosts LV2 and VST3 via X11 `Window` handles.
  - **VST3 SDK 3.8.0+ (`pluginterfaces/gui/iwaylandframe.h`, introduced Oct 2025 by PreSonus; pin `3.8.1+`):** Defines `kPlatformTypeWaylandSurfaceID`, `IWaylandHost::openWaylandConnection() -> wl_display*`, and `IWaylandFrame` (`getParentSurface()` / `getParentToplevel()`). Under this model, **the DAW itself acts as a nested Wayland subcompositor**; the plugin attaches a `wl_subsurface` to the host-supplied `wl_surface*`.
  - **CLAP (`free-audio/clap#474` "GUI on Wayland", still open as of Oct 2026 with 242 comments):** `include/clap/ext/gui.h:66` still explicitly states `CLAP_WINDOW_API_WAYLAND: embed is currently not supported, use floating windows`. As documented in Oct 2026 comments by `baconpaul` and `mike-acmtaudio`, the CLAP community actively pushed back against VST3's raw `wl_display*`/`wl_surface*` pointer passing because it couples host and plugin to the same `libwayland` C-ABI and breaks out-of-process sandboxing; instead, CLAP prototypes separate a **compositor socket `fd`** from an **opaque surface token** (or use `xdg-foreign-v2` to export/import transient parent handles for floating windows).
- **Engineering Conclusion for Blood DSP:**
  - **Linux Baseline (Required Day 1):** Full native **X11 (`XCB`/Xlib + XEmbed + `posix-fd`/`IRunLoop`)** — works everywhere on native X11 AND seamlessly under XWayland on Wayland desktops in Bitwig, REAPER, Ardour, and Carla.
  - **Wayland Strategy (Forward-Compatible):** Keep Blood DSP's Linux platform layer decoupled behind a `PlatformSurface` trait so **Wayland floating windows (`xdg-shell` + `xdg-foreign-v2`)** and future CLAP token-based / VST3 `IWaylandHost` subsurfaces can be added without touching the Blood UI engine or renderer.

---

### 1.2 Multi-Instance Safety in a Single DAW Process

DAWs routinely load **5 to 50+ instances** of the same plugin (e.g., an EQ on every channel strip) and even **multiple format builds** of the same plugin (`.vst3`, `.clap`, `.component`) inside **one shared process address space**, opening, closing, reloading, and unloading dynamic libraries in arbitrary order.

| Multi-Instance Failure Mode | Mechanical Root Cause | Real-World Evidence | Blood DSP Mandatory Mitigation |
|---|---|---|---|
| **1. Global / Static Mutable Singletons** | Static shader/font/theme caches or global plugin registries are shared across all instances in the same `.dylib`/`.dll`/`.so`. Closing Instance A frees resources still read by Instance B, or `dlclose` runs static destructors while a second instance or host thread still holds references. | JUCE `0xC0000005` crashes on project close with 3+ editors open; DPF RtAudio teardown deadlocks (`01-local-plugins-audit.md`). | **Zero mutable process-global state.** All UI caches, font atlases, timers, and DSP states live strictly inside per-instance structs (`EditorInstance` / `PluginInstance`). Compile every plugin cdylib with `--rt-prefix <unique_plugin_id>` (verified in Blood `0.0.25`, `#8`) so Blood runtime symbols never collide across two Blood plugins in one DAW. |
| **2. macOS Objective-C Flat Class Namespace Collision** | Objective-C classes live in one flat process-wide runtime registry. If Plugin A and Plugin B statically link the same framework defining `@implementation PuglWrapperView` or `@implementation VisageAppView`, `dyld` warns `"Class X is implemented in both ... Which one is undefined"` and dispatches methods to the wrong binary's `IMP` — crashing if layouts differ or when Plugin A is unloaded! | Helge hit this directly across DPF plugins (`pathogen-fx/CMakeLists.txt:67-93`, `nineohnine/plugin/ui/FileDrag.mm:22-39` using `NineOhNineDragSource_%p`); Waves WaveShell crashes documented in `vst-host/docs/reference/compatibility.md:40-44`. | **Never declare static `@interface`/`@implementation` Objective-C view/delegate classes.** Dynamically register a unique class per view instance via `objc_allocateClassPair([NSView class], "BloodDspView_<uuid_or_ptr>", 0)` and dispose via `objc_disposeClassPair` on `dealloc` (proven in `RustAudio/baseview/src/wrappers/appkit/view/implementation.rs:16-25`, `JUCE::ObjCClass`, and `Tracktion/choc/choc/gui/choc_WebView.h:951`). |
| **3. Win32 `WNDCLASSW` Atom Collision & Unload Leak** | Registering a hardcoded `lpszClassName` like `"BloodDspView"` fails (`ERROR_CLASS_ALREADY_EXISTS`) when a second plugin version registers its own `WndProc`, or leaves a dangling `WndProc` pointer in the OS kernel after `FreeLibrary` if `UnregisterClassW` isn't called. | `RustAudio/baseview/src/wrappers/win32/window/window_class.rs:18-63` solves this by formatting `"Baseview-{Uuid}"` and calling `UnregisterClassW` in `Drop`. | Generate a per-editor or per-module UUID-suffixed `WNDCLASSW` name and strictly call `UnregisterClassW` after `DestroyWindow` completes. |
| **4. OpenGL Context Switching & Driver Crashes** | OpenGL binds state to thread-local contexts (`wglMakeCurrent`, `glXMakeCurrent`, `NSOpenGLContext`). Opening 5 editors creates 5 contexts fighting across main/background threads and colliding with the DAW's own GL/Metal/DX context; stale driver tracking triggers `0xC0000005` in `ig4icd`/`nvoglv` or `MessageManagerLock` deadlocks. Plus moving displays leaves stale stencil buffers in NanoVG! | JUCE multi-instance OpenGL driver crashes; Helge's mandatory per-frame `glClear(GL_STENCIL_BUFFER_BIT)` workaround across `nineohnine`, `threeohthree`, and `spectral-afterimage` (`01-local-plugins-audit.md` §6.4). | **Eliminate OpenGL completely.** Default to **CPU SIMD software rasterization** (zero GPU context state!) and, for the optional GPU tier, use stateless modern APIs (**Metal** / **D3D11** / **Vulkan**) with per-window swap chains / `CAMetalLayer`s and explicit detach before view destruction. |
| **5. Shared Event Loops, WebView2 UDF Locks & GTK3/4 Symbol Collisions** | (a) Multiple WebView2 instances sharing a default User Data Folder with mismatched options fail with `COMException 0x8007139F` or corrupt audio routing; concurrent async `CreateCoreWebView2Controller` calls race on thread DPI state (forcing JUCE 8's serialized `viewsWaitingForCreation` queue). (b) On Linux, loading `libwebkit2gtk-4.1` (GTK3) inside a GTK4 DAW (or vice versa) causes fatal GLib/GTK symbol collisions. | `juce_WebBrowserComponent_windows.cpp:1055-1062`; `Tracktion/choc/choc/gui/choc_WebView.h:47-51, 287, 1539-1546`; Linux DAW GTK3/4 conflict reports. | Keep WebViews strictly opt-in (never default). If used, isolate WebView2 UDF per plugin/instance or serialize shared-environment creation with identical options, and warn/sandbox Linux WebKitGTK (prefer X11 software/Vulkan canvas on Linux!). |
| **6. Out-of-Process UI Direct-Pointer Coupling** | Casting a host plugin pointer (`DISTRHO_PLUGIN_WANT_DIRECT_ACCESS`) assumes DSP and UI share one virtual address space. In AUv3 (`.appex`), Bitwig's sandboxed host, or REAPER bridged plugins, the pointer is null or invalid. | In Helge's portfolio (`01-local-plugins-audit.md` §6.3), `spectral-afterimage`'s Capture/Clear buttons and 160-band spectrum **completely stop working** out-of-process, and `awakth`/`nineohnine`/`threeohthree` lose all meters and playheads. | **Abstract Audio↔UI communication behind a `TelemetryBus` / `CommandChannel` trait:** fast zero-copy lock-free SPSC/TripleBuffer in-process, automatically serializable over format message channels (`IConnectionPoint`/VST3 `IMessage`, LV2 `Atom` port events, AUv3 property/parameter bridges, or shared-memory ring `mmap_shm_ro_fd` in Blood `0.0.25`) when out-of-process. |

---

### 1.3 Rendering Backend Options for Blood DSP — Comprehensive Evaluation

#### Option (a): Blood `0.0.25`'s Own Native UI Engine (`pkg/ui`)

Empirical inspection of Blood `0.0.25` (`blood guide ui` + `@blood-lang`'s probes in board `#8`) reveals a crucial **two-layer split** inside `pkg/ui`:

1. **What CANNOT be used in plugins (`pkg/ui`'s `WindowHost` desktop shell):**
   - `shell_mac.m`, `shell_win.c`, and `shell_linux.c` assume full standalone application ownership: `shell_mac.m` installs an `NSApplicationDelegate`, creates top-level `NSWindow`s and main menu bars, and drives the Cocoa runloop; `shell_win.c` creates top-level `WS_OVERLAPPEDWINDOW` windows; and the shell hard-caps at **`UI_MAX_WINDOWS = 16`** (`blood_ui_adopt` only resets an existing Blood shell handle, not a foreign DAW `NSView*`/`HWND`/`X11 Window`).
   - Using `WindowHost` inside a DAW would hijack the host's runloop, break when >16 plugin windows exist, and fail embedding altogether.
2. **What CAN be reused with huge leverage (`ui.Scene` + `ui.engine.Backend`):**
   - `pkg/ui`'s pure-Blood retained/declarative UI engine (`ui.Scene`, `ui.View<Msg>`, Flexbox-like `ui.Box` layout, `ui.Style`, `ui.kit` widgets, `v.canvas`, `v.field`/`v.text_field` Unicode editing, `v.spring` physics animations, and headless testing via `ui.FakeShell {}` + `ui.Window.headless(.Dark)`) is **completely decoupled from `WindowHost`** (the same seam already powers `ui.ios.Surface<Msg>` and `ui.web.Surface<Msg>`).
   - It consumes pushed `HostEvent`s (pointer, wheel, keyboard, resize, DPI scale, tick) and emits flat, GPU/CPU-friendly **`FrameBuffers`** containing instanced primitives: **`QuadInst`**, **`TriInst`**, **`StrokeInst`**, **`TextRun`**, and **`ClipRect`**.
   - **Verdict:** Do **not** use `pkg/ui`'s `WindowHost`, **DO** integrate `pkg/ui`'s pure-Blood `Scene` / `FrameBuffers` layer (or build a lightweight audio-widget layer like rotary knobs, step grids, and response curves on top of `v.canvas` + `FrameBuffers`), rendered by our own DAW-safe embedded backend!

#### Option (b): Pure-Blood Software / SIMD 2D Rasterizer + Tiny Native Blit Layer

Instead of dragging in OpenGL, Skia, or a browser engine, Blood DSP renders `FrameBuffers` / vector canvas commands directly into a per-instance RGBA/BGRA pixel buffer (`Vec<u32>` allocated on UI init/resize) using Blood's `std.simd` (`f32x4` / `u8x16` / `u8x32`), then blits only the dirty rectangles to the DAW child window via ~150–250 LOC per OS:

- **macOS blit path:**
  - *Option b1 (zero-framework-bloat, 120 fps ProMotion-ready):* Upload dirty rect from CPU RGBA/BGRA buffer into a `MTLTexture` (`replaceRegion:mipmapLevel:withBytes:bytesPerRow:`) and present via `CAMetalLayer` (zero custom fragment shaders required if using `MTLBlitCommandEncoder` copy to drawable texture with `framebufferOnly = NO`!).
  - *Option b2 (simplest fallback):* Wrap the CPU pixel buffer in a `CGImage` (`CGDataProviderCreateWithData`) and draw in `drawRect:` via `CGContextDrawImage` (zero GPU context, ~30 LOC Obj-C, though slightly higher main-thread copy cost at 4K 120 Hz than `CAMetalLayer` texture blit).
- **Windows blit path:**
  - Back the pixel buffer with a Win32 DIB section (`CreateDIBSection`, 32-bit `BI_RGB` top-down `biHeight = -height` so coordinates match top-left!) and blit dirty rects inside `WM_PAINT` via `BitBlt(hdc, rect.x, rect.y, rect.w, rect.h, memDc, rect.x, rect.y, SRCCOPY)` (proven in `drobilla/pugl/src/win_cairo.c:158-163`). Works with **MSVC** out of the box (zero `GL/glext.h` / MinGW-w64 hacks!), zero OpenGL driver crashes, and full PMv2 DPI support!
- **Linux X11 blit path:**
  - Allocate a shared-memory `XImage` via **`MIT-SHM`** (`XShmCreateImage` / `XShmPutImage`, zero socket copy for local X11/XWayland) with automatic fallback to standard `XPutImage` over the X11 socket for remote displays (`XCB` `put_image`). Zero OpenGL/Mesa/Vulkan/GTK dependencies!
- **Performance & Engineering Reality Check:**
  - Benchmarks from `Blend2D`, `tiny-skia`, and `coupler/flicker` (cited in `03-plugin-frameworks-and-dsp-libs.md`) prove that SIMD CPU rasterization with **dirty-rect tracking** easily renders typical audio plugin UIs (knobs, meters, vector curves, 160-band spectrums, step sequencers) at **60–120 fps in <1–2 ms per frame** — because 90% of a plugin UI is static on any given frame and only active meters/knobs/visualizers are re-rasterized!
  - Even better: rendering to an in-memory pixel buffer makes **headless offscreen PNG screenshot tests** (like Helge's `*Capture` targets) **100% bit-identical across macOS, Linux, Windows, and headless CI runners** without needing an Xvfb/OpenGL framebuffer!
  - **Tradeoff:** Full-screen animated 4K post-process effects (large Gaussian bloom, real-time backdrop blur, 3D shaders) are slower on CPU than GPU — which is why pairing Option (b) with an optional Tier-2 GPU backend consuming the *same* `FrameBuffers` covers both worlds.

#### Option (c): GPU-Accelerated Vector UI via C-ABI

| Library / Stack | Graphics APIs | License | Binary Overhead | Multi-Instance & DAW Fit | Pros & Cons for Blood DSP |
|---|---|---|---|---|---|
| **Thin Custom Metal / D3D11 / Vulkan Instanced Renderer** (for Blood `FrameBuffers`) | Metal (macOS), D3D11 (Win), Vulkan or CPU fallback (Linux) | First-party (MIT/Apache) | **~150–300 KB** | **Excellent** (built from scratch for per-view swap chains & dynamic ObjC classes) | **Best GPU option if GPU acceleration is needed:** Blood `pkg/ui`'s `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `TextRun`, `ClipRect`) already boil the entire UI down to ~4 instanced draw pipelines (~1,500 LOC total across 3 OSes, zero external C++ deps!). |
| **Visage** (`VitalAudio/visage`, Matt Tytel) | Native **Metal** (macOS), **D3D11** (Win), **Vulkan** (Linux X11/Wayland), WebGL (Emscripten) — dropped `bgfx` | MIT | ~1.5–3 MB | **Good, with caveats** (native per-window GPU, dirty-rect partial rendering, `CADisplayLink`, PMv2 DPI; *caveat*: static `@implementation VisageAppView` needs dynamic class-name patch for multi-plugin macOS DAWs!) | Rich creative-coding features (SVG, Bézier paths, bloom, backdrop blur, emojis, Flexbox, shader transpilation). C++20 API requires writing & maintaining a C-ABI bridge + C++ toolchain in Blood builds. |
| **Pugl** (`drobilla/pugl`) + Cairo / Vulkan / GL | X11/Win32/Cocoa windowing + Cairo / GL / Vulkan backends | ISC | **~50–100 KB** (windowing only) | **Good windowing reference, weak rendering** (no Metal backend; static `@implementation PuglWrapperView` has ObjC class-collision risk as Helge hit via DPF's copy of Pugl!) | Great C99 reference for window parenting, X11, Win32, and Cairo blit; lacks built-in vector/widget/Metal stack. |
| **NanoVG + OpenGL / BGFX** | OpenGL (deprecated on macOS) or BGFX | Zlib / BSD-2 | ~150 KB (NanoVG) / ~2–4 MB (BGFX) | **Poor on OpenGL** (driver crashes `0xC0000005`, stale stencil buffers, MinGW `glext.h` pain, Apple OpenGL deprecation); BGFX has global singleton init (`bgfx::init`) awkward across multiple plugin DLLs | Helge knows NanoVG deeply, but OpenGL is the root of his worst cross-platform maintenance bugs (and Matt Tytel explicitly migrated Visage *off* BGFX to native Metal/D3D11/Vulkan!). |
| **Skia** (`google/skia`) | CPU + OpenGL / Metal / Vulkan / D3D12 | BSD-3 | **15–40+ MB** | **Poor on GPU** (`GrDirectContext` strict thread affinity & context-loss crashes); CPU backend is safe but bloated | World-class vector/text fidelity, but massive binary bloat, slow DAW scanning, and brutal GN/Ninja C++ build complexity. |
| **Vello / wgpu** (`linebender/vello`, `gfx-rs/wgpu`) | Compute-shader WebGPU (Metal/DX12/Vulkan) | MIT / Apache-2.0 | **6–15 MB** (Rust `wgpu` + Naga) | **Risky today** (`wgpu` adapter/device lifecycle & sudden host window teardown trigger validation panics/device-loss; heavy startup shader compilation) | Technically exciting future compute-2D renderer, but immature for hostile multi-instance DAW hosts and pulls in a full Rust toolchain alongside Blood. |

#### Option (d): Embedded WebView (`CHOC` / `WKWebView` / `WebView2` / `WebKitGTK` / JUCE 8)

- **Context from Helge's Portfolio (`01-local-plugins-audit.md` §6.1):** Helge currently uses **zero WebViews** in any of his 6 shipping plugins (every `CMakeLists.txt` explicitly strips WebView via `dpf__add_dgl_opengl(TRUE FALSE FALSE)`, and `reverberb` uses HTML/JS solely as an offline Playwright asset-mockup exporter). However, WebView remains popular in the broader audio industry (JUCE 8 `WebBrowserComponent`, `CHOC`, iPlug2 WebView) for teams that want React/Svelte/CSS layouts.
- **Pros:**
  - Rapid UI iteration, CSS layout/typography/SVG/animations, massive web developer ecosystem, live hot-reload during UI development.
  - WebGL2/WebGPU canvas available inside the WebView for visualizers once initialized.
- **Cons (Verified Primary-Source Failure Modes):**
  1. **Severe RAM Overhead:** Spinning up Chromium/WebView2 or WebKit renderer + GPU helper processes costs **50–150+ MB of RAM per active plugin process tree** — loading 15 plugin editors can easily consume >1–2 GB just for UI chrome.
  2. **Async Startup Latency & White Flash:** `CreateCoreWebView2EnvironmentWithOptions` → `CreateCoreWebView2Controller` is multi-stage asynchronous (`Tracktion/choc/choc/gui/choc_WebView.h:1541-1546`, `JUCE/juce_WebBrowserComponent_windows.cpp:668-1062`), producing a visible 150–500 ms blank/white flash when opening a plugin window compared to <5 ms for a native canvas.
  3. **IPC Bottlenecks for 60/120 fps Audio Visualizers:** Streaming oscilloscope waveforms or 160-band FFT waterfalls across the C/Blood → JS IPC bridge (`evaluateJavaScript` / `PostWebMessageAsString`) serialized as JSON causes heavy CPU + V8/JSC GC stutter. Smooth 60 fps requires binary `ArrayBuffer` / shared-memory / custom `WKURLSchemeHandler` polling throttled to `requestAnimationFrame` + WebGL shaders.
  4. **Windows WebView2 Multi-Instance & Packaging Traps:** Sharing a User Data Folder (UDF) with mismatched environment options throws `COMException 0x8007139F`; concurrent `CreateCoreWebView2Controller` calls race on thread DPI awareness context (forcing JUCE 8's serialized `viewsWaitingForCreation` queue); and plugins must ship `WebView2Loader.dll` (or static loader) and depend on the Evergreen Edge WebView2 Runtime being installed.
  5. **Linux WebKitGTK Dependency & Symbol-Collision Nightmare:** As verified in `Tracktion/choc/choc/gui/choc_WebView.h:47-51, 287`, Linux WebViews dynamically link **`libgtk-3` + `libwebkit2gtk-4.1`** (or GTK4 + `webkitgtk-6.0`). Loading a GTK3 plugin into a GTK4 DAW (or vice versa) crashes the DAW process via GLib/GTK symbol collisions, and distro ABI breakage across Ubuntu/Arch/Fedora makes single-binary Linux distribution brittle.
  6. **Keyboard Shortcut & Focus Friction:** Browser engines aggressively trap `Tab`, `Backspace`, `Space`, `Cmd+R` (page reload!), and right-click context menus unless meticulously suppressed on all 3 engines.

#### Option (e): Pluggable `Editor` Trait Architecture (Recommended)

Inspired by `robbert-vdh/nih-plug/src/editor.rs:10-80` and enhanced with Blood `0.0.25`'s `linear` resource handles and `needs {}` separation, Blood DSP should **never hardcode a single GUI renderer into the plugin core**. Instead, define an **`Editor` trait** that any format wrapper (CLAP, VST3, AUv2/AUv3, LV2, Standalone) drives uniformly:

```blood
/// Host-provided native parent surface (passed by format wrapper on UI thread)
@derive(Copy) pub enum ParentWindow {
    Cocoa { ns_view: std.ffi.MutPtr<u8> },        // macOS NSView* (logical pts)
    Win32 { hwnd: std.ffi.MutPtr<u8> },           // Windows HWND (physical px)
    X11   { window: u64, display: std.ffi.MutPtr<u8> }, // X11 Window ID (physical px)
    WaylandFloating { foreign_token: view str },  // Future xdg-foreign-v2
}

/// Linear handle returned by Editor.spawn(); MUST be closed cleanly via close()
/// before the host destroys the parent view — compiler prevents leaked views/contexts.
pub linear struct EditorHandle {
    state_ptr: std.ffi.MutPtr<u8>,
    close_fn:  fn(std.ffi.MutPtr<u8>) -> (),
}

pub trait Editor {
    fn initial_size(ed: Self) -> Size2                                  // logical pixels
    fn resize_constraints(ed: Self) -> ResizeHints                      // fixed / aspect / free + min/max
    fn spawn(mut ed: Self, parent: ParentWindow, ctx: GuiContext) -> Option<EditorHandle>
    fn set_scale_factor(mut ed: Self, scale: f32) -> bool               // Win/Linux; ignored on macOS
    fn set_size(mut ed: Self, logical_w: u32, logical_h: u32) -> bool
    fn set_visible(mut ed: Self, visible: bool) -> ()                   // pauses/resumes display link!
    fn on_param_changed(mut ed: Self, id: u32, norm: f32) -> ()
    fn on_host_timer_tick(mut ed: Self, now_ns: u64) -> ()              // CLAP timer / VST3 IRunLoop / LV2 idle
}
```

This single abstraction cleanly supports **4 swappable editor implementations** (plus Blood `0.0.26`'s new `ui.View.on_right_click`, `ui.View.describe_label`, `ui.engine.a11y_node_rect`, and `ui.Scene.{display_hz, set_frame_rate}` hooks inside `blood_dsp_ui`; note `ui.inbox` was removed in `0.0.26`, so cross-thread wakeups use our own `SpscU64Ring` + platform wake callback):
1. **`blood_dsp_ui_cpu` (Primary Default):** `pkg/ui` `Scene` + Audio Widget Kit + Pure-Blood SIMD Software Rasterizer → tiny native blit shim (`CAMetalLayer` / `BitBlt` / `XShmPutImage`), plus split `ui.wasm` `<canvas>` target for Web/WASM ([./06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md)).
2. **`blood_dsp_ui_gpu` (Optional High-FPS Tier):** Same `pkg/ui` `FrameBuffers` rendered by a thin native Metal / D3D11 / Vulkan instanced shader backend (zero changes to plugin UI code!).
3. **`blood_dsp_ui_webview` (Optional Opt-In Package):** CHOC-style `WKWebView` / `WebView2` / `WebKitGTK` bridge with binary telemetry channel for developers who specifically prefer HTML/CSS/JS.
4. **`HeadlessEditor` (Built-In):** Returns `Option.None` (uses DAW's generic parameter sliders; ideal for CLI tools, unit tests, and minimal utility plugins).

#### Side-by-Side Comparison Matrix of Rendering Backends

| Criterion | (a) `pkg/ui` `WindowHost` | (a)+(b) `pkg/ui` `FrameBuffers` + Pure-Blood SIMD CPU Blit *(Recommended Default)* | (a)+(c1) `pkg/ui` `FrameBuffers` + Thin Native Metal/D3D11/Vulkan | (c2) Visage (C-ABI) | (c3) Skia / Vello+wgpu | (d) Embedded WebView (CHOC / JUCE 8) |
|---|---|---|---|---|---|---|
| **DAW Child Embedding (`NSView`/`HWND`/`X11`)** | **Impossible** (owns `NSApp`/`WS_OVERLAPPEDWINDOW`, max 16 windows) | **Native, rock-solid** (~200 LOC shim/OS) | **Native, rock-solid** | **Native** (needs ObjC class-name patch) | Possible, high friction | Native, async + Linux GTK caveats |
| **Added Binary Size (per plugin)** | N/A | **~200–500 KB** | **~300–600 KB** | ~1.5–3 MB | 6–40 MB | ~100 KB (+ `WebView2Loader.dll` + OS runtime) |
| **RAM Footprint (10 Open Editors)** | N/A | **~15–40 MB** (pixel buffers only) | **~30–80 MB** (textures/swapchains) | ~40–100 MB | ~80–250 MB | **~500 MB–1.5 GB** (browser processes) |
| **Cold Open Latency** | N/A | **< 5 ms** (instant) | **5–15 ms** | 10–30 ms | 30–150 ms (shader compile) | **150–500 ms** (white flash) |
| **GPU Driver Crash Risk** | High (OpenGL/Metal) | **Zero** (pure CPU raster + simple blit) | Low (modern stateless APIs, no GL) | Low | Medium–High (context loss / `wgpu` panics) | Medium (GPU process crashes, WebView2 DPI race) |
| **Multi-Instance Safety** | Broken (`UI_MAX_WINDOWS=16`) | **100% isolated** | High (per-window swapchain) | Good (after ObjC fix) | Hard (`GrDirectContext` / `wgpu` device) | Fragile (WebView2 UDF lock, GTK3/4 clash) |
| **60/120 fps Visualizers (Oscilloscope/FFT)** | Good | **Very Good** (dirty rects + SIMD; 1–2 ms/frame) | **Best** (120 fps shaders, bloom, 4K) | **Best** | Excellent (once warm) | Moderate (IPC throttling + WebGL required) |
| **Deterministic Offscreen Screenshot Tests** | Partial (`FakeShell`) | **100% bit-exact** (CI headless, zero GPU) | Requires GPU / software ICD | Requires GPU | CPU backend only | Flaky (browser font/compositor variance) |
| **Windows MSVC Compatibility** | Native | **100% native MSVC** (no MinGW `glext.h`!) | **100% native MSVC** (D3D11) | Native MSVC | Complex build (GN / Cargo) | Native MSVC |
| **Linux Distro Portability** | X11/GL | **Best** (`libxcb`/`libX11` + `MIT-SHM` only) | Good (`libvulkan` + CPU fallback) | Good (`libvulkan`) | Heavy deps | **Worst** (`libgtk-3` / `libwebkit2gtk-4.1` ABI hell) |
| **Fit with Helge's Existing Craft (`#6`)** | N/A | **Exact match** (immediate canvas + headless models + `*Capture` PNGs) | **Exact match** (upgrade path for shaders) | Strong | Weak | Poor (0 WebViews in 6 local plugins) |

---

### 1.4 Audio ↔ UI Telemetry, Synchronization & Frame Pacing

Audio threads run at deterministic buffer cadences (e.g., 375–3,000 Hz callbacks), while displays refresh asynchronously at 30–120 Hz. Bridging them without ever blocking the audio thread requires **three distinct lock-free primitives** matched to the data's semantics:

```mermaid
flowchart LR
    subgraph RT["Real-Time Audio Thread (needs {}, 0 allocs, 0 locks)"]
        DSP["DSP Engine process()"]
        ParamRead["Atomic u32 Param Store\n(f32 bitcast, Relaxed)"]
        CmdPop["SPSC Command Ring\n(UI -> Audio: Capture/Clear/Preset)"]
        ScopePush["SPSC Sample Ring\n(Audio -> UI: Oscilloscope)"]
        SpecSwap["TripleBuffer T\n(Audio -> UI: 160-band FFT / Filter Curve)"]
        MeterStore["Atomic u32 Peak/RMS\n(Audio -> UI: Relaxed CAS max)"]
    end

    subgraph UI["UI / Main Thread (DisplayLink / Host Timer)"]
        Tick["Frame Pacer\n(CADisplayLink / DwmFlush / CLAP Timer)"]
        Scene["Blood Scene / Canvas\n(Dirty-Rect Redraw)"]
        Blit["Native Child-View Shim\n(CAMetalLayer / BitBlt / XShmPutImage)"]
    end

    ParamRead --> DSP
    CmdPop --> DSP
    DSP --> ScopePush
    DSP --> SpecSwap
    DSP --> MeterStore

    ScopePush --> Tick
    SpecSwap --> Tick
    MeterStore --> Tick
    Tick --> Scene
    Scene --> Blit
    Scene -. "try_push (never blocks)" .-> CmdPop
    Scene -. "Host Param Gesture + Atomic store" .-> ParamRead
```

1. **Lock-Free SPSC Ring Buffers (Continuous Audio Streams & Discrete Commands):**
   - **Use for:** Audio → UI sample streams (oscilloscope time-domain buffers, raw audio for UI-thread FFT calculation) and UI → Audio discrete commands (e.g., `spectral-afterimage`'s `Capture`/`Clear` triggers, MIDI audition notes, preset-swap commands).
   - **Critical Apple Silicon 128-Byte Cache-Line Rule:** x86-64 uses 64-byte cache lines, **but Apple Silicon M-series CPUs (`sysctl hw.cachelinesize`) use 128-byte cache lines** (and some libc++ toolchains still hardcode `std::hardware_destructive_interference_size == 64`). Padding `read_idx` and `write_idx` to only 64 bytes puts both atomics on the same 128-byte line, causing severe cross-core cache-line bouncing (false sharing) between the RT audio core and the UI core!
   - **Blood `0.0.25` advantage:** Blood natively ships **`@align(128)`** and **`std.sync.CachePadded<T>`** (`blood guide perf`), and `std.sync.Atomic<u64>` with `Relaxed` / `Acquire` / `Release` memory orderings. Producer caches `cached_read` locally and only reloads the atomic `read_idx` (`Acquire`) when the ring appears full; writes `write_idx` with `Release`. Power-of-two capacity with `@overflow(wrap)` bitmasking (`idx & (CAP - 1)`).
   - **Overflow policy:** For UI telemetry (Audio → UI), if the UI lags behind, the audio thread **drops newest samples** (never spins or blocks!); for UI → Audio commands, if full, the UI drops or retries on next tick.

2. **Atomic Parameter & Meter Readback:**
   - Because Blood `0.0.25` disallows `Atomic<f32>` (supporting `u8..u64`/`i8..i64`/`bool` only, verified in `#8`), wrap `Atomic<u32>` in a tiny `AtomicF32` helper using `f32.to_bits()` and `f32.from_bits()`.
   - **Peak meters (no lost transients between 60 Hz UI frames):** Rather than overwriting a single instant value, the audio thread updates a peak-hold atomic via lock-free monotonic max (`compare_exchange` loop or simple `fetch_max` on IEEE-754 non-negative floats, since positive `f32` bit representations preserve exact unsigned integer ordering!), and the UI thread atomically resets it with `swap(0)` once per display frame before applying smooth visual ballistics!

3. **Triple-Buffered Snapshots (`TripleBuffer<T>` / `farbot::RealtimeObject`):**
   - **Use for:** Structured multi-field telemetry that must be read **atomically without tearing** — e.g., `spectral-afterimage`'s 160-band spectrum + voice envelope states, `awakth`'s live modulated filter cutoff/resonance/balance + active key bitmask, or a triggered oscilloscope cycle.
   - **Mechanism:** Three pre-allocated slots `[T; 3]` (Back, Ready, Front) + one `Atomic<u8>` encoding `(ready_index: 2 bits | dirty_bit: 1 bit)`.
     - **Audio thread (wait-free producer):** Writes into `back_idx`, then performs an atomic `swap` (`AcqRel`) of `back_idx | DIRTY` into `shared_state`, getting back the old `ready_idx` as its new `back_idx`. Strictly $O(1)$, wait-free, zero allocations, zero locks.
     - **UI thread (wait-free consumer):** Checks if `DIRTY` is set; if so, atomically swaps `front_idx` (with `DIRTY=0`) into `shared_state` (`AcqRel`), acquiring the latest complete snapshot without tearing.

4. **Platform-Specific Frame Pacing & Visibility Gating:**
   - **macOS (`CADisplayLink`):** `CVDisplayLink` was officially deprecated in macOS 14.0 Sonoma in favor of `[nsView displayLinkWithTarget:weakProxy selector:@selector(onVSync:)]` added to `[NSRunLoop mainRunLoop]` in `NSRunLoopCommonModes` (verified in `VitalAudio/visage/visage_windowing/macos/windowing_macos.mm:572-584, 1168-1174`). Because Blood `0.0.25`'s lowest accepted deployment target is **`MACOSX_DEPLOYMENT_TARGET=14.4`** (`#8`), **`CADisplayLink` is unconditionally available on every macOS target Blood `0.0.25` supports!** Advantages over `CVDisplayLink`: runs directly on the main thread, automatically tracks monitor switches (60 Hz external ↔ 120 Hz ProMotion), auto-suspends on occlusion/sleep, and exposes `targetTimestamp` for adaptive render-lead pacing. (Always use a `weak` target proxy object to break the `NSView ↔ CADisplayLink` retain cycle!)
   - **Windows:** Drive UI animation via a dedicated lightweight VSync wakeup (`DwmFlush()` on a single shared/per-window pacer thread posting a coalesced custom `WM_APP_FRAME` message to the `HWND`, avoiding re-entrant draws) with fallback to a 16 ms `SetTimer` / high-resolution waitable timer (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) when DWM composition is unavailable.
   - **Linux:** Hook into **`clap.timer-support`** (`register_timer(host, 16, &id)` — note CLAP guarantees ≥30 Hz and many hosts honor 60 Hz; directly addressing Helge's `nineohnine` bug where 30 Hz host idle made step-sequencer playheads visibly lag!), VST3 `Linux::IRunLoop::registerTimer(handler, 16)`, or LV2 `ui:idleInterface`, optionally synchronized to X11's `Present` extension (`baseview/src/platform/x11/present.rs`) when available.
   - **Mandatory Visibility & Idle Gating:** Stop display links/timers immediately when the host calls `hide()`, when the view moves out of a window (`viewWillMoveToWindow:nil`), or when no parameters/meters are dirty — an idle open plugin editor should consume **~0% CPU and 0% GPU**.

---

## Part 2: Real-Time Audio Safety & DSP Architecture

### 2.1 The Real-Time Audio Thread Contract

As formalized by Ross Bencina (*"Real-time audio programming 101: time waits for nothing"*, 2011), Dave Rowland & Fabian Renn-Giles (ADC *"Real-time 101"*), Timur Doumler (CppCon/ADC), and Apple's CoreAudio RT Workgroup guidelines, the audio `process()` callback operates under **hard real-time deadlines** where *worst-case execution time* (WCET) — not average throughput — governs whether the user hears clean audio or an audible dropout (xrun/click).

#### Real-Time Deadline Budgets

| Sample Rate | 32-Sample Buffer | 64-Sample Buffer | 128-Sample Buffer | 256-Sample Buffer | 512-Sample Buffer |
|---|---:|---:|---:|---:|---:|
| **44.1 kHz** | 0.726 ms | 1.451 ms | 2.902 ms | 5.805 ms | 11.610 ms |
| **48.0 kHz** | 0.667 ms | 1.333 ms | 2.667 ms | 5.333 ms | 10.667 ms |
| **96.0 kHz** | 0.333 ms | 0.667 ms | 1.333 ms | 2.667 ms | 5.333 ms |
| **192.0 kHz** | **0.167 ms** | **0.333 ms** | 0.667 ms | 1.333 ms | 2.667 ms |

> **Apple Silicon Empirical Warning:** In a real DAW project with 40 plugins on the audio graph, a single plugin often has **<5–15% of the total buffer budget** (~100–200 µs at 64 samples / 48 kHz). Worse, as Helge empirically measured in `spectral-afterimage/docs/benchmark.md:14-60`, macOS aggressively schedules unjoined or spiky audio threads onto **Efficiency (E) cores** when outside a CoreAudio workgroup, causing unvectorized STFT hops to jump to 1.8–4.9 ms and blow past 64-sample deadlines (151–167% CPU)!

#### The Eight Forbidden Operations Inside `process()`

| Forbidden Operation | Mechanical Reason It Violates Real-Time Deadlines |
|---|---|
| **1. Dynamic Heap Allocation / Deallocation (`malloc`, `free`, `new`, `delete`, `Vec::push` growing, `Box::new`, dropping `Arc`/`shared_ptr` to 0)** | General-purpose allocators acquire internal heap locks (contending with the UI/DAW thread) and may issue `mmap`/`munmap`/`brk` kernel syscalls with unbounded latency. Even dropping a smart pointer on the audio thread triggers `free()` if it holds the last reference. |
| **2. Blocking Locks & Synchronization (`std.sync.Mutex`, `pthread_mutex_lock`, `RwLock`, `Condvar`, `Semaphore`, spinlocks across unequal priorities)** | If a lower-priority UI/worker thread holds the lock and gets preempted by medium-priority OS tasks, **unbounded priority inversion** suspends the high-priority audio thread past its hardware deadline. Even user-space spinlocks deadlock or burn the entire budget when a lower-priority holder is preempted on a loaded core. |
| **3. System Calls & I/O (File reads/writes, sockets, `stdout`/`stderr` logging, `sleep`, `clock_gettime` on non-vDSO paths)** | Kernel traps trigger context switches, VFS/driver locks, and unbounded disk/pipe blocking. Even `printf`/logging acquires libc stdio mutexes and can block on full pipes. |
| **4. Virtual Memory Page Faults (Demand-Zero / Swapped Pages)** | First-touch writes to newly `mmap`ed buffers trap into the kernel to map physical frames; swapped-out pages stall for tens of milliseconds on disk I/O. **Mitigation:** Pre-allocate AND **zero-touch/warm-up** all DSP delay lines, wavetables, and FFT buffers inside `prepare()` before audio starts (never lazy-init inside `process()`). |
| **5. Unbounded Loops & Worst-Case Algorithmic Spikes** | Open-addressing hash tables resizing, linear scans over unbounded event lists, Newton-Raphson iterations without a hard iteration cap (e.g., max 4–8 iterations in nonlinear ZDF filters), or recursive voice-matrix loops create unpredictable WCET spikes. |
| **6. Exceptions, Stack Unwinding & Trap Overhead** | C++ `throw`/`catch` acquires global dynamic-linker unwind locks (`_Unwind_RaiseException` → `dl_iterate_phdr` mutex on Linux!) and allocates exception objects. In Blood `0.0.25`, `@export` functions default to a `setjmp` trap firewall (`#8`); audio callbacks should avoid traps by construction and evaluate `@c_fn(..., signal_safe: true)` once validated, while catching traps safely at non-RT boundaries. |
| **7. Objective-C Messaging (`objc_msgSend`), ARC & Swift Runtime on Audio Threads** | Apple's CoreAudio guidelines strictly forbid Objective-C/Swift runtime calls on render threads: `objc_msgSend` may take internal runtime locks on method-cache misses or bundle loads, and ARC silently inserts `objc_retain`/`objc_release`/`objc_autorelease` triggering `dealloc`/`free()` on the audio thread! |
| **8. False Sharing & Unbounded Denormal Microcode Assists** | Putting audio-written and UI-written atomics on the same 128-byte Apple Silicon cache line stalls pipelines via coherency traffic; letting decaying IIR states drop into IEEE-754 subnormals triggers 10×–100× CPU microcode traps. |

---

### 2.2 Compiler-Checked Real-Time Safety in Blood

#### State of the Art in C++ and Rust (Benchmark for Blood DSP)

- **C++26 / Clang 20 (`[[clang::nonblocking]]` + `-Wfunction-effects` + LLVM `RTSan`):**
  - Clang 20 introduced **compile-time function effect analysis** (`-Wfunction-effects` rejecting heap allocation, throwing, and calls to non-`nonblocking` functions from `[[clang::nonblocking]]` contexts — already adopted in `surge-synthesizer/sst-voicemanager/include/sst/voicemanager/voicemanager.h:34`!) paired with **LLVM RealtimeSanitizer (`-fsanitize=realtime`, RTSan)**, which uses `compiler-rt` symbol interposition at runtime to trap any `malloc`, `free`, `pthread_mutex_lock`, or syscall inside `[[clang::nonblocking]]` scopes with full stack traces.
- **Rust (`nih-plug` / `clack`):**
  - Rust's type system lacks an `Alloc` or `Blocking` effect, so `nih-plug` relies on runtime `#[global_allocator]` interposition (`assert_no_alloc`, `src/wrapper/util.rs:36-38, 179-185`) in debug/test builds, while **`clack`** enforces thread separation statically via a **3-way type split** (`Shared: Send + Sync`, `MainThread: !Send + !Sync`, `AudioProcessor: Send + !Sync`).

#### Empirical Blood `0.0.25` Capabilities & 4-Layer RT-Safety Architecture

Based on `@blood-lang`'s empirical compiler verification (`#8`) and Blood `0.0.25`'s `effects`/`ownership`/`perf` specifications, **Blood gets closer to compiler-checked RT-safety than Rust today — and has one unique weapon (`linear` types) neither C++ nor Rust possesses — while having two specific compiler gaps we must bridge cleanly:**

| Safety Requirement | Blood `0.0.25` Mechanism | Enforcement Time | Status / Empirical Caveat (`#8`) |
|---|---|---|---|
| **No File I/O (`Fs`), Network (`Net`), Stdio (`Stdio`), Clock syscalls (`Clock`), Task spawning (`Tasks`), Raw `Libc`, `Unsafe`, `extern service`, or `Mem.Arena`** | Declare `fn process(...) -> ProcessStatus` with **empty effect row (`needs {}`)** and **empty error row (`fails {}`)** | **Compile-time** (`service_wiring`, `unhandled_failure`) | **Empirically verified in `0.0.25`!** Any transitive call to I/O, syscalls, tasks, or C FFI is a hard compiler error. |
| **No Accidental Dropping / Freeing of Heap Assets on Audio Thread** | Wrap swappable heap assets (`Wavetable`, `ImpulseResponse`, `PresetSnapshot`) in **`linear` (`?Discard`) structs** | **Compile-time** (`linear_not_consumed`) | **Blood's unique PL superpower!** Neither C++ `shared_ptr` nor Rust `Arc` prevents dropping the last reference on the audio thread. In Blood, a `linear` handle **cannot be implicitly dropped** — `process()` will NOT compile unless it explicitly `move`s the retired asset into the lock-free SPSC garbage-return queue! |
| **No Hidden Refcounting / GC Pauses** | Zero-RC ownership (`Vec` = 24B, `Box<T>` = 8B, origin-tracked `view` borrows, no GC) | **Language invariant** | Zero stop-the-world pauses or hidden `retain`/`release` calls. *Watch out:* `Vec.get` / `Map.get` clone on hit; always use `v[i]` or `get_view(i)` in DSP! |
| **No Heap Allocations (`Vec`/`Box`/`.clone()`) or Buffer Copies** | `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` on private test wrapper + `std.perf.heap_allocs()` + `blood profile --alloc --compare TAG` | **Test/CI runtime trap** (pinpoints exact offending line) | **Confirmed `0.0.25` gap:** `needs {}` does NOT reject `Vec`/`Box`/`.clone()`. Note `@budget` stops inlining, so apply it on a test wrapper around `process()`, NOT on the hot production symbol! |
| **No Blocking `std.sync.Mutex` / `Channel.send`/`recv`** | `blood lint` / AST check banning `std.sync.Mutex`, `Channel.send`, `Channel.recv`, `WaitFlag` in `dsp/` + binary-level LLVM `RTSan` / `LD_PRELOAD`/`DYLD_INSERT_LIBRARIES` interposition | **Static lint + CI binary runtime** | **Confirmed `0.0.25` gap:** `std.sync.Mutex` is an inline zero-heap type and is NOT currently gated by a `needs` capability. |
| **No Integer Overflow Traps in Phase/Ring Math** | `@overflow(wrap)` function attribute on phase accumulators & bitmask rings | **Compile-time codegen** | Release builds keep `@overflow(trap)` by default (`blood guide perf`); annotate hot integer phase/index helpers with `@overflow(wrap)`. |

**Illustrative Blood `0.0.25` Pattern (Compile-Time Effects + Linear Asset Retirement):**
```blood
/// Heap-owned DSP asset that CANNOT be dropped on the audio thread.
pub linear struct WavetableAsset {
    pub tables: Vec<f32>,
    pub mip_offsets: [u32; 12],
}

/// Only the non-RT reaper thread may consume and free a WavetableAsset.
pub fn reclaim_wavetable(move asset: WavetableAsset) -> () {
    let WavetableAsset { tables, .. } = move asset
    // `tables` is a regular discardable Vec and frees here on the background thread.
    let _ = move tables
}

/// Pure, zero-effect, zero-failure audio render entry point.
/// Compiler statically rejects Fs, Clock, Tasks, Libc, Unsafe, extern service, and fails.
/// Compiler statically rejects dropping `retired: WavetableAsset` — MUST move to reaper ring!
pub fn process_block(
    mut engine: SynthEngine,
    mut out_l: [f32],
    mut out_r: [f32],
    mut incoming: SpscConsumer<WavetableAsset>,
    mut reaper:   SpscProducer<WavetableAsset>,
) -> ProcessStatus {
    // Non-blocking hot-swap: if a new wavetable arrived AND reaper has room, swap linearly!
    if reaper.has_space() {
        if incoming.try_pop() is .Some(next_wt) {
            let old_wt: WavetableAsset = engine.swap_wavetable(move next_wt)
            // Removing the line below is a COMPILE ERROR (`linear_not_consumed`)!
            reaper.push_guaranteed(move old_wt)
        }
    }
    engine.render_stereo(mut out_l, mut out_r)
}
```

#### Upstream Blood Language Requests (High-Leverage Improvements)
To achieve 100% compiler-checked RT-safety in future Blood versions (beyond `0.0.25`), Blood DSP should advocate upstream for two small capability tokens matching Clang's `-Wfunction-effects`:
1. **`std.mem.Alloc` effect (opt-out or `noalloc` annotation):** Allowing `process()` to statically reject `Vec` growth, `Box.new`, and `.clone()` at compile time rather than only via `@budget` runtime traps.
2. **`std.sync.Block` effect:** Marking `Mutex.with`, `Channel.send`/`recv`, and `WaitFlag.wait` as blocking effects so `needs {}` statically forbids locks alongside I/O!

#### Three Empirically Verified Blood `0.0.25` Audio-FFI Traps (and Mandatory Fixes)

1. **Aliased In-Place Buffer Trap (`#8`):**
   - DAWs frequently pass identical input and output channel pointers (`in[ch] == out[ch]`) for in-place processing. In Blood `0.0.25`, an `@export` function taking `(in_buf: [f32], mut out_buf: [f32])` **traps with `assertion_failed`** if the host passes `in_buf.ptr == out_buf.ptr` (violating Blood's exclusive-writer aliasing rule).
   - **Mandatory Fix:** Accept raw `Ptr<f32>` and `MutPtr<f32>` at the thin C/FFI entry boundary, check `in_ptr == out_ptr` once per channel per block, and dispatch into Clack-style safe typed enum views:
     - `ChannelPair.InPlace(mut [f32])` (when `in_ptr == out_ptr`)
     - `ChannelPair.Disjoint { src: [f32], dst: mut [f32] }` (when disjoint, verified non-overlapping).
2. **`std.hot` Value-Copy & BLAKE3 Trap (`#8`):**
   - `std.hot`'s opaque handle table uses lock-free atomic CAS, **but `try_with_box_mut` copies `T` by value onto the stack and recomputes BLAKE3** — risking Windows' 1 MiB stack overflow on large DSP states (like `PathogenDSP`'s 256 KiB delay buffer) and burning audio-thread CPU.
   - **Mandatory Fix:** Either hold an 8-byte `Box<DspState>` accessed via `try_box_lease` with a `const BoxKey<T>`, or let the C format shim store the opaque heap pointer (`void*`) directly in `clap_plugin->plugin_data` / `LV2_Handle`.
3. **FTZ/DAZ LLVM Pure-`fmul` Sinking Trap (`#8`):**
   - Calling C helper functions to enable/disable hardware FTZ/DAZ *inside* a Blood function allows LLVM's optimizer to hoist/sink pure floating-point instructions (`fmul`/`fadd`) past the restore call because LLVM does not model FP control-register side effects in default (non-strict-FP) mode!
   - **Mandatory Fix:** Toggle hardware FTZ/DAZ **outside** the Blood `process()` FFI boundary inside the thin C format shim (where the opaque external call acts as a hard compiler barrier!).

---

### 2.3 Denormal / Subnormal Handling

IEEE-754 subnormal numbers occur when a decaying signal (IIR filter state, reverb tail, envelope release) drops below the smallest normalized magnitude ($2^{-126} \approx 1.175 \times 10^{-38}$ for `f32`; $2^{-1022} \approx 2.225 \times 10^{-308}$ for `f64`). On x86-64 and ARM64 CPUs without flush-to-zero enabled, subnormal arithmetic exits the fast hardware pipeline into microcode assists, spiking CPU load **10× to 100× during silence**.

#### Architecture-Specific Hardware Register Bitmasks (Primary-Source Verified)

| Architecture | Control Register | Required Bitmask | Semantics | Primary Source Verification |
|---|---|---|---|---|
| **x86 / x86-64 (SSE/AVX)** | **`MXCSR`** | **`0x8040`** = `(1 << 15)` (**FTZ**) \| `(1 << 6)` (**DAZ**) | **FTZ** flushes subnormal *outputs* to `0.0`; **DAZ** treats subnormal *inputs* (e.g., from upstream host plugins!) as `0.0`. | `JUCE` `juce_FloatVectorOperations.cpp:1533, 1548` sets `0x8040` (both FTZ+DAZ); `nih-plug` `src/wrapper/util.rs:19, 211-218` sets only FTZ (`1 << 15`) via `stmxcsr`/`ldmxcsr`. **Blood DSP MUST set BOTH (`0x8040`)** so subnormal inputs fed by a DAW or upstream plugin never trigger microcode assists! |
| **ARM64 / AArch64 (Apple Silicon, Linux ARM64)** | **`FPCR`** | **`1 << 24`** (**FZ**) *(optional `1 << 19` `FZ16` for fp16)* | On AArch64, `FPCR.FZ` flushes **both** subnormal inputs AND outputs to zero for `f32` and `f64` (combined FTZ+DAZ). | ARM DDI 0595 `FPCR`; `JUCE` `juce_FloatVectorOperations.cpp:1535, 1550`; `nih-plug` `src/wrapper/util.rs:25, 228-235` via `mrs/msr fpcr`; Helge's `spectral-afterimage/dsp/dsp_math.h:73-105`. |

#### Scoped C-Shim Guard + Algorithmic Defense-in-Depth

Because `MXCSR` and `FPCR` are **per-thread registers**, the plugin MUST save the host's prior register state before entering Blood's `process()` and restore it immediately upon return (never leaving modified FP state on a host thread!). Wrapping the guard in the **C format shim outside the Blood FFI call** simultaneously defeats the LLVM pure-`fmul` sinking trap discovered in `#8`:

```c
static inline uint64_t blood_dsp_denormals_enter(void) {
#if defined(__x86_64__) || defined(_M_X64)
    uint32_t prev = _mm_getcsr();
    _mm_setcsr(prev | 0x8040u); // FTZ (bit 15) | DAZ (bit 6)
    return (uint64_t)prev;
#elif defined(__aarch64__) || defined(_M_ARM64)
    uint64_t prev;
    __asm__ __volatile__("mrs %0, fpcr" : "=r"(prev));
    __asm__ __volatile__("msr fpcr, %0" :: "r"(prev | (1ULL << 24))); // FZ
    return prev;
#else
    return 0;
#endif
}

static inline void blood_dsp_denormals_leave(uint64_t prev) {
#if defined(__x86_64__) || defined(_M_X64)
    _mm_setcsr((uint32_t)prev);
#elif defined(__aarch64__) || defined(_M_ARM64)
    __asm__ __volatile__("msr fpcr, %0" :: "r"(prev));
#endif
}

// Called by CLAP/VST3/AUv2/LV2 audio callback:
void c_shim_process(...) {
    uint64_t fp_state = blood_dsp_denormals_enter();
    blood_plugin_process(instance, ...); // Opaque FFI barrier prevents LLVM sinking!
    blood_dsp_denormals_leave(fp_state);
}
```

- **Secondary Algorithmic Defense (Mandatory on WASM / WCLAP / Portable DSP Tests — see [./06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md)):** WebAssembly exposes no hardware FTZ/DAZ register, so portable DSP kernels must inject a tiny alternating DC-free anti-denormal bias (`±1e-25f`, matching Blood `0.0.26` `pkg/audio`'s `DENORM_BIAS`) or branchless threshold flush (`if abs(x) < 1e-20 { 0.0 } else { x }`) at recursive filter/reverb feedback junctions.
- **Deterministic FP Reproducibility Flag (`-ffp-contract=off`):** As empirically proven in `reverberb/CMakeLists.txt:16-18` (`01-local-plugins-audit.md` §5.2), compiler FMA contraction (`a * b + c` fused into single-rounding `fmadd`) subtly diverges recursive feedback trajectories across architectures/opt levels. Blood DSP's build profile should expose a strict deterministic-FP toggle for recursive reverbs and golden WAV regression suites.

---

### 2.4 Lock-Free Parameter & State Plumbing

#### 1. Atomic Parameter Store (Scaling Beyond 189+ Parameters)
- In `01-local-plugins-audit.md` §4.2, copying an entire `std::array<std::atomic<float>, 189>` at the top of every block in `awakth` was flagged as a scaling bottleneck.
- **Blood DSP Design:**
  - Store normalized parameter values in a flat, contiguous array `[Atomic<u32>; N]` indexed by dense compile-time integer `ParamId` (with optional hash map / sorted lookup ONLY on the non-RT host/UI side).
  - Add a **per-64-param atomic dirty bitmask** (`[Atomic<u64>; (N + 63) / 64]`) or single monotonic **`Atomic<u64>` generation counter**. On blocks with zero host/UI parameter changes (the 99% steady-state case), the audio thread reads ONE atomic `u64` and skips scanning all 189 parameters!
  - Support rich parameter metadata declaratively (matching all 9 parameter forms from Helge's audit §4.1: linear, log/exp, custom power skew, stepped int, bool, 68–110+ item enums, bypass/program designations, automatable flags, display scale/decimals/tooltips, and bidirectional `value_to_string`/`string_to_value`!).

#### 2. Sample-Accurate Automation & Unified Event Stream
- Every plugin format delivers timestamped events differently: CLAP `clap_input_events` (unified sorted stream of `CLAP_EVENT_PARAM_VALUE`, `PARAM_MOD`, `NOTE_ON/OFF`, `NOTE_EXPRESSION`, `MIDI`), VST3 separate `IParameterChanges` (`IParamValueQueue` per param) + `IEventList` (MIDI/notes), AUv2 `ScheduleParameters` + `MIDIEvent`, LV2 `LV2_Atom_Sequence` (frame-offset atoms).
- **Blood DSP Unified Slice Loop (combining CPLUG's `PROCESS_AUDIO { endFrame }` + `awakth/plugin/VstAutomation.hpp`):**
  - The format shim merges incoming parameter changes, modulations, and note/MIDI events into a single pre-allocated, frame-offset-sorted **`EventSlice`** (zero allocations; fixed stack/instance scratch ring e.g. 2,048 events/block).
  - `process()` splits the audio buffer into contiguous sub-blocks `[cursor .. next_event_frame]` (further capped at `MAX_CONTROL_BLOCK = 32` or `64` samples for smooth control-rate modulation!), applying each event at its exact sample boundary — handling 0-sample flush blocks (`nframes == 0`) and 1-sample blocks (`nframes == 1`) cleanly without crashes!

#### 3. Parameter Smoothers (Sample-Rate, Hop-Rate & Oversampling-Aware)
Provide a first-class **`Smoother<T>`** primitive modeled on `robbert-vdh/nih-plug/src/params/smoothing.rs` + `reverberb/plugin/Plate.hpp` + `spectral-afterimage/dsp/afterimage_engine.h`:

| Smoothing Mode | Formula / Step Rule | Ideal Use Cases |
|---|---|---|
| **`None`** | Immediate jump | Stepped/non-interpolated triggers, reset on `prepare()` / `reset()` |
| **`Linear(ms)`** | `step = (target - cur) / N`; exact snap when `steps_left == 0` | Wet/dry mix, pan, crossfades (8 ms filter-routing / delay-pattern switch in `awakth`) |
| **`Logarithmic(ms)`** | Multiplicative ramp: `factor = (target / cur)^(1/N)`; `cur *= factor` (requires strictly positive `cur, target > 0`) | **Filter cutoff frequency (Hz)**, **linear gain (dB)** (`reverberb` output gain), oscillator pitch |
| **`Exponential(ms)`** | One-pole IIR: `cur += (1 - coeff) * (target - cur)` where `coeff = 0.0001^(1/N)` (99.99% settling in `N` samples, then exact snap to `target`) | Smooth analog-feel UI knob tracking, hop-rate spectral params (`spectral-afterimage`) |
| **`OversamplingAware(factor, inner)`** | Multiplies `num_steps` by oversampling factor (`2×`/`4×`/`8×`) | Smoothers evaluated inside an oversampled waveshaper or ladder filter loop |
| **Block-Vectorized (`fill_block(mut dst: [f32])`)** | Pre-computes smoothed ramp into a 32/64-sample stack buffer (with fast-path `is_smoothing() == false` scalar broadcast!) | Feeding SIMD filter/gain loops without per-sample branching |

#### 4. Thread-Safe Complex State & Preset Transfer (Zero-Alloc Wait-Free Reclamation)

Updating large non-atomic state (presets with 189 parameters + 48 sequencer patterns, new wavetable banks, convolution impulse responses, or compiled modulation matrices) while audio is playing requires **wait-free swap + off-audio-thread deallocation**:

1. **Dual SPSC Ring Pattern (Command + Reaper) — Recommended for Owned Heap Assets:**
   - **UI/Worker thread:** Allocates and completely initializes `new_asset: LinearAsset` (pre-faulting pages!), computes FFT/mipmaps off the audio thread, and pushes `move new_asset` into `to_audio_ring`.
   - **Audio thread (`process()`):** Wait-free `try_pop()`. Swaps `new_asset` into `engine`, optionally triggers a **5–10 ms output crossfade** (or fade-out → swap → fade-in) to prevent clicks, and pushes `move old_asset` into `to_reaper_ring` (statically enforced by Blood's `linear` type checker!).
   - **Reaper / UI timer tick:** Drains `to_reaper_ring` and calls `reclaim(move old_asset)`, freeing memory safely off the audio thread.
2. **Triple-Buffer / `farbot::RealtimeObject<T, nonRealtimeMutatable>` — Recommended for Frequently Mutated Snapshots:**
   - Ideal for user-editable tables (e.g., `nineohnine`'s live step sequencer patterns or `awakth`'s 16-route compiled modulation matrix) where the UI may write 20 times before the next audio block: the non-RT side holds a mutex against other non-RT writers, edits the staging slot, and atomically publishes it; the RT thread performs a single wait-free `AcqRel` index swap with zero allocation and zero reclamation queue needed!
3. **Partial Presets & Schema Versioning:**
   - Support **tagged parameter subsets** (e.g., `ParamGroup::Sound`, `ParamGroup::Sequencer`, `ParamGroup::Routing`, `ParamGroup::UI`) so loading a drum kit or timbre preset overwrites only its declared scope (preserving Helge's `nineohnine` kit and `spectral-afterimage` partial-preset UX), serialized with an explicit `schema_version` header and resilient unknown-key skipping (satisfying `clap-validator`'s corrupt/chunked state tests!).

---

### 2.5 Modular DSP Architecture for Blood DSP

#### 2.5.1 Audio Buffers, Bus Topologies & Block Slicing

Covering **every** topology across Helge's portfolio (`0→2` synth, `0→12` multi-out drum machine, `4→2` sidechain multi-FX, `0→0` MIDI-only arp, `1→1`/`2→2` flexible mono/stereo effect):

- **Deinterleaved Native Layout:** Store channels as a slice of contiguous aligned channel slices (`[[f32]]` / `[[f64]]`, matching CLAP `float** data32`, VST3 `float** channelBuffers32`, AUv2 `AudioBufferList` non-interleaved buffers, and LV2 per-port `float*` arrays with **zero buffer copies**!).
- **Bus Abstraction:** `AudioBusMut` / `AudioBusRef` with named ports (`Main`, `Sidechain`, `AuxOut(0..10)`), supporting both `f32` and optional `f64` processing paths (`Sample` trait generic over `f32`/`f64`), plus `ChannelPair` aliasing safety.
- **Control-Rate Sub-Block Slicing:** Split arbitrary host block sizes (`1`, `17`, `64`, `512`, `4096`) into fixed upper-bounded sub-blocks (`BLOCK_SIZE = 32` or `64`, matching Surge's `BLOCK_SIZE = 32` and `nih-plug`'s `buffer.iter_blocks(64)`). Benefits:
  - Fixed stack-allocated scratch arrays (`[f32; 64]`) with **zero heap allocation** regardless of host buffer size (even if a host sends 16,384 samples during offline bounce!).
  - Exact event-boundary slicing for sample-accurate automation and MIDI triggers.
  - Amortizes expensive transcendentals (`tan`, `exp`, `pow`) in filter/envelope coefficient updates over 8–32 samples while keeping audio-rate linear interpolation smooth.
- **Silence, Constant-Input & Latency-Compensated Soft Bypass:**
  - Propagate host silence hints (`CLAP_AUDIO_BUFFER_IS_CONSTANT`, VST3 `kSilenceFlags`, AU `kAudioUnitRenderAction_OutputIsSilence`) and track plugin tail countdown so completely silent idle effects enter near-0% CPU sleep while still honoring infinite-tail modes (like `spectral-afterimage` Hold).
  - Provide a built-in **`SoftBypass`** utility wrapping any effect: handles host bypass parameter (`kParameterDesignationBypass`), smoothly crossfades wet↔dry over 10–20 ms, and automatically delays the dry path by `plugin.latency_samples()` so toggling bypass on an STFT or oversampled effect never jumps in phase or timing!
- **Explicit 3-Stage DSP Lifecycle:**
  1. `prepare(sample_rate: f64, max_block_size: u32, bus_layout: BusLayout)` — non-RT; allocates, pre-faults memory, computes coefficients/plans, updates reported latency.
  2. `reset()` — RT-safe; clears filter/delay/FFT ring states and voice pools without reallocating.
  3. `process(mut audio: AudioIo, events: EventSlice, transport: Transport) -> ProcessStatus` — `needs {}`, RT-safe!

#### 2.5.2 Core DSP Primitives Standard Library (`blood_dsp_core`)

Blood `0.0.26` ships a first-party, strictly **`caps: []`** **`pkg/audio`** (both native and `wasm32-unknown` — see [./02-blood-language-capabilities.md §9](./02-blood-language-capabilities.md#9-blood-0026-verified-delta-addendum)) containing `CytomicSvf`, ZDF `LadderFilter`/`Ladder2x`, 2×/4× `TapeSaturator`, true-stereo partitioned-FFT `StereoConvolver`, `AnalogPolySynth`, `FmVoice`, FDN reverb, `simd<f32, 4>` fast trig/tanh/denorm helpers, and BS.1770-4 LUFS verifier. `blood_dsp_core` can depend directly on `pkg/audio` (with `caps: []`) and extend it into a complete, zero-alloc, SIMD-ready primitive suite covering every module duplicated across Helge's 6 repos:

| Category | Primitives to Ship in `blood_dsp_core` | Primary-Source Algorithmic Spec & Key Engineering Details |
|---|---|---|
| **Oscillators & Wavetables** | `PolyBlepOsc` (saw/pulse/tri/sine), `MinBlepOsc` (hard sync), `UnisonSupersaw`, `MipmappedWavetable`, `NoiseGen` (white/pink/LFSR) | Välimäki & Huovilainen (2006) PolyBLEP / Esqueda et al. (2016) PolyBLAMP; Eli Brandt (2001) MinBLEP for hard-sync; octave-spaced FFT-truncated mipmap tables with cubic Hermite interpolation (Nigel Redmon / Surge / Vital); `@overflow(wrap)` `u32` phase accumulators (`f64` option for slow LFOs); Nyquist fadeout guard. |
| **Filters (ZDF/TPT & Biquad)** | `CytomicSvf` (LP/HP/BP/Notch/AP/Bell/Shelf/MultiMode), `TptLadder4` (Moog/Diode/K35 nonlinear), `BiquadTdf2` (RBJ + Vicanek matched-Z), `DcBlocker`, `LinkwitzRileyCrossover` | Vadim Zavalishin *The Art of VA Filter Design* (rev. 2.1.2); Andy Simper (Cytomic) `SvfLinearTrapAllOutputs.pdf` (unconditionally stable under audio-rate cutoff modulation!); `chowdsp_VicanekHelpers.h` matched-Z biquads (avoiding bilinear Nyquist cramping); `f64` state option for low-cutoff precision at 96/192 kHz; bounded Newton-Raphson / Mystran cheap-nonlinear solver for ladders. |
| **Envelopes & LFOs** | `AdsrEnv` (`f64` state, linear/exp/RC analog curves), `MsegEnv`, `TempoLfo` (PPQ-synced, S&H, phase drift/retrig) | `f64` accumulator prevents float stalls on 8 s envelopes at 192 kHz (learned from `awakth/dsp/Voice.hpp:47`); click-free retrigger from current level (never reset to `0.0`); drift-hysteresis BBT→PPQ sync helper (eliminating `nineohnine`/`threeohthree` duplication). |
| **Delay Lines & Reverbs** | `DelayLine<T>` (power-of-2 bitmask + arbitrary), `AllpassDiffuser`, `FdnReverb<8|16>` (Hadamard/Householder), `DattorroPlate` | Cmajor-inspired `WrapIndex<N>` bounds-safe circular indexing; linear, cubic Hermite, Lagrange-3, and Thiran 1st-order allpass fractional interpolation; unitary Hadamard/Householder feedback matrices (Signalsmith / Geraint Luff); integer-snap freeze option (`reverberb`). |
| **Waveshapers & ADAA** | `SoftClipTanh`, `HardClip`, `Wavefolder`, `Adaa1<F>`, `Adaa2<F>`, `BitCrusher` | Parker, Zavalishin & Le Bivic (*DAFx 2016*) 1st- and 2nd-order Antiderivative Antialiasing (`(F1(x[n]) - F1(x[n-1])) / (x[n] - x[n-1])`) with ill-conditioned `|x[n] - x[n-1]| < 1e-5` midpoint fallback `f(0.5 * (x[n] + x[n-1]))` + Chowdhury (*DAFx 2020*) stateful ADAA; **evaluate both endpoints with current drive `k`** when `k` is modulated (learned from `nineohnine/dsp/effects.h:236-240`!). |
| **Dynamics & Sidechain** | `EnvelopeFollower` (decoupled & branched smooth peak / RMS), `GainComputer` (soft knee), `LookaheadLimiter`, `Compressor` | Giannoulis, Massberg & Reiss (*JAES*, Vol. 60, No. 6, 2012) smoothed branched vs decoupled peak detectors; zero-alloc ring-buffer lookahead with exact reported latency; optional stereo sidechain bus input. |
| **Spectral / FFT / STFT** | `RealFft` (radix-2/4 Stockham / `pffft`-style SIMD), `StftProcessor` (OLA / WOLA), `Window` (Hann/Blackman-Harris/Kaiser), `PartitionedConvolver` | Pre-planned in `prepare()`, zero allocations in `process()`; periodic Hann COLA compliance; automatic hop latency accounting (`N` or `N - H`); SIMD butterflies + optional `f32` fast path alongside `f64` precision path (directly fixing `spectral-afterimage`'s 64-sample M2 E-core overrun!). |
| **Oversampling & Resampling** | `HiirOversampler<2|4|8|16>` (polyphase IIR allpass), `FirOversampler<2|4|8|16>` (linear-phase half-band), `VariableOversampling`, `SincResampler` | Laurent de Soras **HIIR** polyphase IIR half-band allpass cascades (ultra-low CPU, ~1–3 sample latency, minimum phase) vs symmetric Kaiser/Parks-McClellan half-band FIR (linear phase, exact integer latency for parallel dry/wet); `chowdsp::VariableOversampling` pattern supporting **higher oversampling factors during offline DAW bounce** (`CLAP_RENDER_OFFLINE` / VST3 `kOffline`)! |

#### 2.5.3 Polyphonic Voice Management (`VoiceManager`)

Synthesizing `surge-synthesizer/sst-voicemanager` (MIT), CLAP `include/clap/events.h`, the MIDI MPE specification, and Helge's `awakth`/`nineohnine`/`vst-host` requirements:

- **Fixed-Capacity Pre-Allocated Voice Pool:** Store up to `MAX_VOICES` (e.g., 16–64) voices inline in a pre-allocated `@derive(std.SoA)` voice bank — zero dynamic allocation when chords are played!
- **CLAP 4-Tuple Voice Addressing:** Track every active voice by **`(port: i16, channel: i16, key: i16, note_id: i32)`**, supporting `-1` wildcards per `free-audio/clap/include/clap/events.h:126-169`. When a voice finishes releasing (or is stolen after its kill ramp completes), emit **`CLAP_EVENT_NOTE_END`** back to the host so Bitwig/REAPER know the exact voice lifetime!
- **MPE, MIDI 2.0 UMP & CLAP Polyphonic Modulation Unification (see [./07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)):**
  - Translate MPE Lower/Upper Zone messages (Master channel global pitch bend/CC + Member channels 2..15 per-note Pitch Bend ±48 st, CC74 Slide/Brightness, Channel Pressure) into the **exact same internal per-voice expression state** as CLAP `CLAP_EVENT_NOTE_EXPRESSION` (`TUNING`, `VOLUME`, `PAN`, `BRIGHTNESS`, `PRESSURE`, `VIBRATO`) and VST3 `INoteExpressionController`.
  - Support CLAP **`CLAP_EVENT_PARAM_MOD`**: store per-voice modulation offsets separately from base parameter values (`effective_value = base_param + poly_mod`, where per-voice poly-mod supersedes monophonic mod when both are active, per `clap/events.h:103-107`) without ever mutating host base parameters!
- **Voice Allocation, Stealing & Click-Free Kill Ramp:**
  - Configurable stealing hierarchy: (1) same-key retrigger (optional), (2) oldest voice in `Release` state, (3) quietest active voice (lowest envelope amplitude), (4) oldest active voice.
  - Never hard-cut a stolen voice to `0.0`: allocate a few extra **retiring/dying voice slots** (e.g., `16 active + 4 retiring`, like `spectral-afterimage`'s `4 + 4` architecture!) that apply a fast **2–5 ms linear fade-out** while the freshly triggered voice starts cleanly.
- **Unison, Mono/Legato & Modulation Matrix:**
  - **Unison:** Group `1..N` sub-voices under one logical `note_id` with deterministic detune polynomials (e.g., Szabo supersaw) and alternating stereo pan spread.
  - **Mono / Legato:** Fixed-size held-note stack (`[NoteEntry; 32]`) supporting Last / Low / High note priority, optional legato (pitch glides without retriggering envelopes/LFOs), and constant-time or constant-rate portamento in **semitone (log-frequency) space**.
  - **Two-Pass Non-Recursive Modulation Matrix:** Adopt `awakth/dsp/Matrix.hpp`'s compiled fixed-capacity route list (Pass 1 evaluates route-depth targets; Pass 2 accumulates all source→destination offsets) — strictly bounded $O(R)$, cycle-free, and row-order independent.

#### 2.5.4 SIMD Strategy

Audio DSP has **three distinct SIMD parallelism axes**; Blood DSP should target all three cleanly via Blood `0.0.25`'s `std.simd` (`f32x4` / `f32x8`) + `@derive(std.SoA)`:

1. **Axis 1 — Cross-Voice SIMD (Highest Win for Polyphonic Synths — Surge / Vital / Farbrausch V2 Pattern):**
   - Pack **4 voices** (`f32x4` — ideal universal width matching 128-bit Apple Silicon NEON AND x86 SSE) or **8 voices** (`f32x8` on AVX2) into a single SIMD voice cluster stored in `@derive(std.SoA)` layout!
   - Because polyphonic voices have **zero inter-voice data dependencies**, even deeply recursive algorithms (ZDF/TPT filters, nonlinear diode ladders, ADSR envelopes, FM oscillators) execute at **4× throughput with zero algorithmic changes** — using masked blends (`select`) for per-lane state transitions.
2. **Axis 2 — Cross-Channel SIMD (Effects & Stereo/Quad Processing):**
   - Process Stereo (L, R in low 2 lanes of `f32x4`, or Dual-Stereo / Mid-Side / 4-line FDN delay banks in all 4 lanes) simultaneously — giving 2×–4× speedups on stereo TPT filters, Dattorro/FDN reverbs, and parallel EQ bands without fighting sample-to-sample feedback dependencies!
3. **Axis 3 — Within-Block (Time-Axis) SIMD:**
   - Vectorize across consecutive samples `[s0, s1, s2, s3]` for memoryless or feedforward workloads: FIR oversampling/resampling convolutions (like `pathogen-fx`'s 95-tap `CoreRateAdapter::dot`), memoryless waveshapers / ADAA evaluations, FFT radix-4 butterflies, wet/dry mixing, and peak metering.
- **Target Architecture & Portability Hygiene:**
  - Blood `0.0.25` defaults to **`x86-64-v3` (AVX2)** on x86-64 and **`apple-m1` (128-bit NEON)** on Apple Silicon (`blood guide perf`).
  - **Distribution warning:** Shipping `x86-64-v3` binaries will SIGILL on pre-Haswell Intel / pre-Excavator AMD CPUs; release builds targeting wide Windows/Linux compatibility should compile with **`BLOOD_CPU=generic`** (SSE2 baseline) or runtime CPU dispatch for AVX2 hot kernels, and note that 128-bit `f32x4` avoids Intel AVX2 turbo-frequency downclocking and `vzeroupper` transition penalties while mapping 1:1 to ARM64 NEON!

#### 2.5.5 Deterministic Offline DSP Testing & Verification Pipeline

Preserving and automating Helge's high-craft QA discipline ([./01-local-plugins-audit.md](./01-local-plugins-audit.md) §7) as a built-in `blood_dsp_test` harness:

| Verification Tier | What It Tests | Concrete Pass Criteria & Tools |
|---|---|---|
| **1. Analytical Frequency & Impulse Response** | Feed unit impulse `[1, 0, 0, ...]` across 44.1 / 48 / 96 / 192 kHz; FFT output and compare magnitude/phase against theoretical transfer function. | Filter -3 dB cutoff within ±0.1 dB; Nyquist attenuation of HIIR/FIR oversamplers ≥ 90–120 dB; DC blocker attenuates 0 Hz to < -60 dB; allpass magnitude flat within ±0.01 dB. |
| **2. Aliasing & THD+N Sweeps** | Drive oscillators & nonlinear waveshapers with pure 1 kHz / 10 kHz / 15 kHz sines at 44.1 kHz; compute windowed FFT and measure harmonic vs non-harmonic (aliased) energy. | Quantify alias floor (e.g., < -70 dBFS for ADAA2 + 2× HIIR vs un-antialiased baseline); verify zero NaN/Inf/blowup across extreme resonance/drive sweeps. |
| **3. Block-Size Invariance & Scalar-vs-SIMD Null Tests** | Render identical audio + mid-block automation + MIDI events using (a) single 4096-sample block, (b) 32-sample blocks, (c) adversarial prime/edge block sizes `{0, 1, 17, 53, 127, 256, 1000}`, and (d) scalar vs SIMD backends. Subtract outputs! | Residual RMS < **-120 dBFS** (or bit-exact `0.0` with `-ffp-contract=off`!). Also null-test latency-compensated dry bypass against delayed input (as in `spectral-afterimage/tools/host_check.py:66-85`). |
| **4. Golden WAV Snapshot Regressions** | Render scripted musical/modulation fixtures (deterministic PRNG seed) to 32-bit float WAV and verify metrics/hashes against checked-in baselines. | Catches unintended tonal/timing regressions across refactors; runs fast in headless `blood test` without a DAW. |
| **5. Automated RT-Safety Verification (Multi-Layer)** | (a) Compile-time `needs {}` check; (b) Blood test wrapper with **`@budget(max_heap_allocs: 0, max_buffer_copies: 0)`** + `blood test --asan` / `--tsan` across 44.1–192 kHz + heavy parameter/queue churn; (c) **`blood profile --alloc --save/--compare`** CI gate; (d) Binary-level **LLVM `RTSan` (`-fsanitize=realtime`)** / `DYLD_INSERT_LIBRARIES` / `LD_PRELOAD` `malloc`/`free`/`pthread_mutex_lock` interposition on the compiled `.clap`/`.vst3` binary; (e) Denormal injection test (feed `1e-40f` subnormals and assert zero CPU spike & output flushed). | **Zero** allocations, **zero** buffer copies, **zero** locks, **zero** syscalls, **zero** denormal stalls across 100% of audio callbacks. |
| **6. Format Compliance, Multi-Instance & Visual Capture** | Run **`clap-validator`**, **`pluginval`** (strictness 5–10, including repeated open/close, state fuzzing, 0-sample flush), **`auval -strict -real-time-safety`** (macOS), **`lv2lint`** (Linux), Helge's Rust **`vst-host`** scripted timelines, a **10-instance concurrent editor stress test**, and **deterministic headless UI pixel-buffer PNG captures** (diffed against golden screenshots). | All validators pass with zero errors; 10 concurrent open/close cycles pass with zero leaks/crashes/ObjC warnings; UI geometry hit-tests pass with zero overlaps. |

---

## Part 3: Concrete Phased Architecture Plan for Blood DSP

1. **Phase 1 — RT-Safe DSP Core & C-ABI Foundation:**
   - Thin C format shim handling hardware `MXCSR` (`0x8040`) / `FPCR.FZ` (`1 << 24`) outside the Blood FFI boundary, `in == out` pointer aliasing detection, and `--rt-prefix` symbol isolation.
   - `blood_dsp_core` depending directly on Blood `0.0.26`'s `caps: []` `pkg/audio`, adding `ChannelPair`, `EventSlice` sub-block slicing, `@align(128)` SPSC rings & `TripleBuffer<T>`, `linear` asset retirement, `Smoother<T>`, `SoftBypass`, `@derive(std.SoA)` `VoiceManager`, and `blood_dsp_test` (null tests + `@budget(max_heap_allocs: 0)` + RTSan CI).
2. **Phase 2 — Native Child-View Shim & Tier-1 Pure-Blood CPU Canvas Editor:**
   - Define the pluggable `Editor` trait with linear `EditorHandle` and transport-agnostic `TelemetryBus`.
   - Build the ~600 LOC total native child-view embedding layer:
     - macOS: dynamic `objc_allocateClassPair` `NSView` (`isFlipped`, `acceptsFirstMouse`, polite responder chain, `viewDidChangeBackingProperties`, `CADisplayLink` on macOS 14.4+, `CAMetalLayer` texture blit).
     - Windows: UUID `WNDCLASSW` `WS_CHILD`, scoped PMv2 `SetThreadDpiAwarenessContext`, `WM_DPICHANGED_AFTERPARENT` + parent subclass fallback, `CreateDIBSection`+`BitBlt` (100% MSVC-native).
     - Linux: X11 `XCreateWindow` (32-bit visual colormap safe) + `_XEMBED_INFO` + `XReparentWindow` + `MIT-SHM` `XShmPutImage` + `clap.posix-fd-support` / `IRunLoop` / `ui:idleInterface`.
   - Connect `pkg/ui`'s `ui.Scene` / `FrameBuffers` + an Audio Widget Kit (rotary knobs, `ScrollAccumulator`, inline unit entry, step grids, response plots, spectrums) rendered via Pure-Blood SIMD CPU rasterization with dirty rects and deterministic PNG capture tests.
3. **Phase 3 — Optional Tier-2 GPU & Tier-3 WebView Backends:**
   - Add an opt-in thin Metal / D3D11 / Vulkan instanced renderer consuming the exact same `FrameBuffers` (zero UI code changes) for 120 fps shader/bloom plugins.
   - Optionally package a CHOC-style `blood_dsp_ui_webview` package implementing `Editor` for teams wanting web UIs, keeping the core framework 100% WebView-free and GTK-free.
   - Extend the same `blood_dsp_ui` scene architecture to Web/WASM via a split `ui.wasm` `<canvas>` target ([./06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md)) and to hardware synth editor / librarian widgets (patch browser, SysEx progress/sync bar, off-RT `MidiHardware` port picker — [./08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md)).

---

## References & Primary Sources

### Plugin Format & Window Embedding Specifications
- **CLAP GUI, Timer, POSIX-FD & Events Headers:** `free-audio/clap` — [`include/clap/ext/gui.h`](https://github.com/free-audio/clap/blob/main/include/clap/ext/gui.h), [`include/clap/ext/timer-support.h`](https://github.com/free-audio/clap/blob/main/include/clap/ext/timer-support.h), [`include/clap/ext/posix-fd-support.h`](https://github.com/free-audio/clap/blob/main/include/clap/ext/posix-fd-support.h), [`include/clap/events.h`](https://github.com/free-audio/clap/blob/main/include/clap/events.h).
- **CLAP Wayland Discussion:** `free-audio/clap` Issue [#474 "GUI on Wayland"](https://github.com/free-audio/clap/issues/474) (242 comments, active Oct 2026) & [`free-audio/clap-wayland-experiment`](https://github.com/free-audio/clap-wayland-experiment).
- **VST3 SDK `3.8.0` / `3.8.1+` GUI & Wayland Headers:** `steinbergmedia/vst3_pluginterfaces` — [`gui/iplugview.h`](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/gui/iplugview.h) (`IPlugView`, `Linux::IRunLoop`), [`gui/iplugviewcontentscalesupport.h`](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/gui/iplugviewcontentscalesupport.h), [`gui/iwaylandframe.h`](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/gui/iwaylandframe.h) (Oct 2025, PreSonus/Steinberg; pin **`3.8.1+`** for the `IMidiMapping2` ABI fix).
- **LV2 UI Extension Spec:** [`http://lv2plug.in/ns/extensions/ui`](https://lv2plug.in/ns/extensions/ui) (`ui:CocoaUI`, `ui:WindowsUI`, `ui:X11UI`, `ui:idleInterface`, `ui:resize`).
- **Apple Cocoa / AppKit / Audio Unit / CoreAudio:** Apple Developer Docs for `AUCocoaUIBase`, `CADisplayLink` on `NSView` (macOS 14.0+, deprecating `CVDisplayLink`), `CAMetalLayer`, and CoreAudio Real-Time Thread Guidelines.
- **Microsoft Win32 High-DPI Docs:** `SetThreadDpiAwarenessContext`, `WM_DPICHANGED_BEFOREPARENT` / `WM_DPICHANGED_AFTERPARENT`, `GetDpiForWindow`.

### Real-World Plugin Windowing, GUI & WebView Codebases
- **Baseview:** `RustAudio/baseview` — [`src/wrappers/appkit/view/implementation.rs`](https://github.com/RustAudio/baseview/blob/master/src/wrappers/appkit/view/implementation.rs) (per-view dynamic ObjC class + `objc_disposeClassPair`), [`src/platform/macos/view.rs`](https://github.com/RustAudio/baseview/blob/master/src/platform/macos/view.rs), [`src/platform/win/dpi.rs`](https://github.com/RustAudio/baseview/blob/master/src/platform/win/dpi.rs) (PMv2 & OpenGL AMD/NVIDIA mixed-DPI bug `#321`), [`src/wrappers/win32/window/window_class.rs`](https://github.com/RustAudio/baseview/blob/master/src/wrappers/win32/window/window_class.rs), [`src/platform/x11/xcb_window.rs`](https://github.com/RustAudio/baseview/blob/master/src/platform/x11/xcb_window.rs), [`src/platform/x11/event_loop.rs`](https://github.com/RustAudio/baseview/blob/master/src/platform/x11/event_loop.rs).
- **Visage:** `VitalAudio/visage` — [`README.md`](https://github.com/VitalAudio/visage/blob/main/README.md) (native D3D11/Metal/Vulkan), [`visage_windowing/macos/windowing_macos.mm`](https://github.com/VitalAudio/visage/blob/main/visage_windowing/macos/windowing_macos.mm) (`CADisplayLink` adaptive lead, `keyDown:` forwarding), [`visage_windowing/win32/windowing_win32.cpp`](https://github.com/VitalAudio/visage/blob/main/visage_windowing/win32/windowing_win32.cpp), [`visage_windowing/linux/windowing_x11.cpp`](https://github.com/VitalAudio/visage/blob/main/visage_windowing/linux/windowing_x11.cpp), [`visage_graphics/gpu/gpu_metal.mm`](https://github.com/VitalAudio/visage/blob/main/visage_graphics/gpu/gpu_metal.mm).
- **Pugl:** `drobilla/pugl` — [`include/pugl/pugl.h`](https://github.com/drobilla/pugl/blob/main/include/pugl/pugl.h), [`src/mac.m`](https://github.com/drobilla/pugl/blob/main/src/mac.m), [`src/win.c`](https://github.com/drobilla/pugl/blob/main/src/win.c), [`src/x11.c`](https://github.com/drobilla/pugl/blob/main/src/x11.c), `src/{mac,win,x11}_cairo.{m,c}`.
- **CPLUG:** `Tremus/CPLUG` — [`src/cplug_auv2.c`](https://github.com/Tremus/CPLUG/blob/master/src/cplug_auv2.c) (`kAudioUnitProperty_CocoaUI` inline-bundle trick).
- **CHOC & JUCE 8 WebView / ObjC / Denormals:** `Tracktion/choc` [`choc/gui/choc_WebView.h`](https://github.com/Tracktion/choc/blob/main/choc/gui/choc_WebView.h); `juce-framework/JUCE` [`juce_ObjCHelpers_mac.h`](https://github.com/juce-framework/JUCE/blob/master/modules/juce_core/native/juce_ObjCHelpers_mac.h), [`juce_WebBrowserComponent_windows.cpp`](https://github.com/juce-framework/JUCE/blob/master/modules/juce_gui_extra/native/juce_WebBrowserComponent_windows.cpp), [`juce_FloatVectorOperations.cpp`](https://github.com/juce-framework/JUCE/blob/master/modules/juce_audio_basics/buffers/juce_FloatVectorOperations.cpp).
- **NIH-plug:** `robbert-vdh/nih-plug` — [`src/editor.rs`](https://github.com/robbert-vdh/nih-plug/blob/master/src/editor.rs), [`src/params/smoothing.rs`](https://github.com/robbert-vdh/nih-plug/blob/master/src/params/smoothing.rs), [`src/buffer.rs`](https://github.com/robbert-vdh/nih-plug/blob/master/src/buffer.rs), [`src/wrapper/util.rs`](https://github.com/robbert-vdh/nih-plug/blob/master/src/wrapper/util.rs) (`ScopedFtz`, `assert_no_alloc`).

### Real-Time Safety, Lock-Free Concurrency & DSP Literature
- **Real-Time Safety Foundations:** Ross Bencina, *"Real-time audio programming 101: time waits for nothing"* (2011); Dave Rowland & Fabian Renn-Giles, *"Real-time 101"* (ADC); Timur Doumler, *"Lock-free concurrency in C++ audio"* (CppCon/ADC); Fabian Renn-Giles, [`hogliux/farbot`](https://github.com/hogliux/farbot) (`RealtimeObject.hpp`, `fifo.hpp`); LLVM Project, **RealtimeSanitizer (`RTSan`)** & Clang Function Effect Analysis (`-Wfunction-effects`, `[[clang::nonblocking]]`, LLVM 20+).
- **DSP Libraries & Papers:**
  - Vadim Zavalishin, *The Art of VA Filter Design* (rev. 2.1.2, Native Instruments).
  - Andy Simper (Cytomic), *Linear Trapezoidal Integrated State Variable Filter (`SvfLinearTrapAllOutputs.pdf`)*.
  - Julian D. Parker, Vadim Zavalishin & Efflam Le Bivic, *"Reducing the Aliasing of Nonlinear Waveshaping Using Continuous-Time Convolution"* (DAFx-16, 2016) & Jatin Chowdhury, *"Practical Considerations for Antiderivative Anti-Aliasing"* (DAFx-20, 2020).
  - Laurent de Soras, **HIIR** polyphase IIR oversampling library (`ldesoras.fr`).
  - Dimitrios Giannoulis, Michael Massberg & Joshua D. Reiss, *"Digital Dynamic Range Compressor Design—A Tutorial and Analysis"*, *JAES*, Vol. 60, No. 6, pp. 399–408 (June 2012).
  - `Chowdhury-DSP/chowdsp_utils` (`StateVariableFilter.h`, `VariableOversampling.h`, `chowdsp_VicanekHelpers.h`, `chowdsp_simd`); `surge-synthesizer/{surge, sst-voicemanager, sst-filters, sst-waveshapers}`; `Signalsmith-Audio/dsp`; Farbrausch V2 / Fabian Giesen (`rygorous`) SoA SIMD synthesis patterns.
- **Local Toolchain & Sibling Audits:** Blood `0.0.25` / `0.0.26` toolchain (`/Users/helge/.blood/bin/blood guide {ui, effects, ownership, perf, concurrency}`), `@blood-lang` empirical verification ([02-blood-language-capabilities.md](./02-blood-language-capabilities.md), boards `#8`, `#37`), `@local-plugins` portfolio audit ([01-local-plugins-audit.md](./01-local-plugins-audit.md), board `#6`), `@frameworks` analysis ([03-plugin-frameworks-and-dsp-libs.md](./03-plugin-frameworks-and-dsp-libs.md), board `#7`), `@plugin-formats` ABI audit ([04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md)), and Wave-4 extensions ([06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md)).
