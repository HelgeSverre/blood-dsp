# Audio Plugin Formats & C-ABI Specification Research for Blood DSP

> **Scope**: Primary-source technical, ABI, lifecycle, threading, packaging, validation, and licensing specification for **CLAP**, **VST3**, **Audio Unit (AUv2 & AUv3)**, **LV2**, and **Standalone**, followed by a cross-format impedance-mismatch matrix and architectural comparison of wrapping vs. direct-adapter strategies for **Blood DSP**.
>
> **Primary Sources Verified**:
> - CLAP `1.2.11` headers (`github.com/free-audio/clap`, `include/clap/**`)
> - Steinberg VST 3 SDK `v3.8.0_build_66` / `v3.8.1_build_84` (`github.com/steinbergmedia/vst3sdk`, `vst3_pluginterfaces`, `vst3_public_sdk`, `vst3_c_api`, `vst3_dev_portal`)
> - Apple macOS `26.2` SDK (`AudioToolbox.framework/Headers/{AudioComponent,AUComponent,AudioUnitProperties,MusicDevice,AUAudioUnit,AUAudioUnitImplementation,AUParameters}.h`, `CoreAudioKit.framework/Headers/AUViewController.h`), `auval 1.10.0`, and `github.com/apple/AudioUnitSDK`
> - LV2 `1.18.10` headers and ontologies (`/opt/homebrew/include/lv2/**`, `lv2core.ttl`, `lv2core.meta.ttl`, `lv2plug.in` FHS)
> - Reference adapters: `github.com/free-audio/clap-wrapper`, `github.com/Tremus/CPLUG`, `github.com/free-audio/clap-validator`, `github.com/Tracktion/pluginval`

---

## Executive Summary

| Dimension | CLAP (`1.2.11`) | VST3 (`3.8.1`) | AUv2 (`macOS 26.2 SDK`) | AUv3 (`macOS/iOS 26.2 SDK`) | LV2 (`1.18.10`) | Standalone |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Binary ABI** | Pure C99 structs + fn ptrs (`clap_entry`) | C++ COM vtables (`FUnknown`, `TUID`, `__stdcall` on Win32) | Pure C dispatch (`AudioComponentPlugInInterface`) + Obj-C UI | Obj-C/Swift (`AUAudioUnit` + `AUViewController` `.appex`) | Pure C99 structs (`LV2_Descriptor`, `lv2_descriptor`) | Native OS executable |
| **SDK License** | **MIT** | **MIT** *(since SDK 3.8.0, Oct 2025!)*; `vst3_c_api` **BSD-3** | Apple SDK headers; `apple/AudioUnitSDK` **Apache-2.0** | Apple SDK (macOS/iOS) | **ISC** (permissive) | Depends on I/O backend |
| **Static Discovery Metadata** | Optional `preset-discovery` factory; fast DSO scan | Optional `moduleinfo.json` (JSON5, 3.7.5+) | Mandatory `Info.plist` `AudioComponents` + FourCC | Mandatory `.appex` `Info.plist` `NSExtension` + `AudioComponents` | **Mandatory RDF/Turtle** (`manifest.ttl` + `<plugin>.ttl`) | N/A |
| **Parameter Value Domain** | Plain `double` (`[min, max]`) | Normalized `double` (`[0.0, 1.0]`) | Plain `Float32` (`[min, max]`) | Plain `AUValue` (`float`, `[min, max]`) | Plain `float` (ControlPort) or typed Atom (Patch) | Internal Blood model |
| **Automation Granularity** | Sample-accurate events + polyphonic mod | Sample-accurate queue (often ramp-interpolated) | Sample-accurate immediate + linear ramp | Sample-accurate `AURenderEvent` immediate + ramp | Block-rate (`ControlPort`) or sample-accurate (`Atom_Sequence`) | Direct / CLI / MIDI |
| **Polyphonic Modulation** | **First-class** (non-destructive per-`note_id`) | Limited (`INoteExpressionController` fixed + custom) | No (MPE / `StartNote` IDs only) | No (MIDI 2.0 UMP per-note controllers) | No standard (MIDI/Atom custom only) | Full internal |
| **Threading Rigor** | Explicit per-method annotations + `thread-check` | Implicit + split Processor/Controller intent | Weakly specified (`auval -real-time-safety`) | Explicit `CA_REALTIME_API` block; Swift disallowed on RT | Formal 3-class contract + `lv2:hardRTCapable` | Self-managed |
| **Primary Validation Tool** | `clap-validator` (multi-proc + fuzzer) | Steinberg `validator`, Tracktion `pluginval` | Apple `auval` (`-strict`, `-stress`, `-real-time-safety`) | Apple `auval` (`-oop`), Logic/GarageBand | `sord_validate`, `lv2lint`, `jalv` | Unit/offline DSP suite |

**Key Strategic Findings**:
1. **The VST3 Licensing Blocker Is Gone (Verified)**: On **October 20, 2025**, Steinberg released **VST 3 SDK v3.8.0** (`v3.8.0_build_66`, followed by `v3.8.1_build_84`) under the **MIT License** across `vst3sdk`, `vst3_pluginterfaces`, `vst3_base`, and `vst3_public_sdk`. Dual GPLv3 / signed Steinberg proprietary licensing is officially retired (`vst3sdk/README.md` §700). Blood DSP can freely target VST3 (via `clap-wrapper`, `vst3_c_api`, or direct COM adapters) with zero copyleft contamination and zero legal paperwork, subject only to optional trademark guidelines if displaying the "VST" mark/logo.
2. **AUv2 Is Still Undeprecated in macOS 26.2 SDK**: Direct inspection of Apple's macOS `26.2` SDK (`AudioComponent.h`, `AUComponent.h`) confirms `AudioComponentPlugInInterface` and `AudioComponentFactoryFunction` carry **no** `API_DEPRECATED` annotations, and `apple/AudioUnitSDK` (Apache-2.0) remains actively maintained into late 2026. Desktop macOS DAWs still depend heavily on AUv2, though Apple Silicon native (`arm64`) builds are essential as Rosetta 2 nears end-of-life post-Tahoe, and AUv3 is required for iOS/iPadOS and App Store sandboxed distribution.
3. **CLAP Is the Cleanest Superset Target**: Every other format is a lossy projection of CLAP's data model (plain values, stable `clap_id`, explicit thread classes, sample-accurate events, polyphonic modulation, clean C99 ABI). However, **LV2 is NOT supported by `clap-wrapper`** and requires declarative RDF/Turtle (`.ttl`) generation, making a direct LV2 adapter + TTL generator mandatory regardless of how VST3/AU are built.

---

## 1. CLAP (`free-audio/clap`, v1.2.11)

**License**: **MIT** (`free-audio/clap/LICENSE`, Copyright © 2021 Alexandre Bique). All strings are UTF-8 (`README.md`). ABI stability is guaranteed across all `1.x.y` releases (`clap_version_is_compatible(v)` checks `v.major >= 1`, `include/clap/version.h`).

### 1.1 Exact C99 Entry Points & Core Structs

A CLAP binary exports a **single** public C symbol: `clap_entry` (`include/clap/entry.h`, `include/clap/private/macros.h`):

```c
// Calling convention: __cdecl on Win32/Cygwin, default C ABI on macOS/Linux
// Export: __declspec(dllexport) on Win32, __attribute__((visibility("default"))) on Unix
CLAP_EXPORT extern const clap_plugin_entry_t clap_entry;

typedef struct clap_plugin_entry {
   clap_version_t clap_version;                           // CLAP_VERSION_INIT {1, 2, 11}
   bool        (CLAP_ABI *init)(const char *plugin_path); // Must be idempotent & ref-counted (CLAP 1.2.0+)
   void        (CLAP_ABI *deinit)(void);                  // Must match init() ref-count
   const void *(CLAP_ABI *get_factory)(const char *factory_id); // [thread-safe]
} clap_plugin_entry_t;
```

> **CLAP 1.2.0+ Idempotent `init`/`deinit` Requirement** (`include/clap/entry.h`): Prior to 1.2.0, hosts were required to call `init()` once. Because wrappers (like `clap-wrapper`) and hosts can load the same `.clap` DSO into one process simultaneously without coordinating, **CLAP 1.2.0+ makes it a hard plugin requirement** to guard non-trivial initialization with a mutex + atomic/locked reference counter so nested `init()`/`deinit()` pairs work safely. `init()` must be fast, non-interactive, and never open UI.

From `clap_entry.get_factory(CLAP_PLUGIN_FACTORY_ID)` (`"clap.plugin-factory"`, `include/clap/factory/plugin-factory.h`), the host obtains:

```c
typedef struct clap_plugin_factory {
   uint32_t                        (CLAP_ABI *get_plugin_count)(const struct clap_plugin_factory *factory); // [thread-safe]
   const clap_plugin_descriptor_t *(CLAP_ABI *get_plugin_descriptor)(const struct clap_plugin_factory *factory, uint32_t index); // [thread-safe]
   const clap_plugin_t            *(CLAP_ABI *create_plugin)(const struct clap_plugin_factory *factory,
                                                             const clap_host_t *host,
                                                             const char *plugin_id); // [thread-safe]
} clap_plugin_factory_t;
```

**Core Instance & Host Structs** (`include/clap/plugin.h`, `include/clap/host.h`):
- `clap_plugin_descriptor_t`: `clap_version`, mandatory reverse-DNS `id` (e.g., `"com.vendor.synth"`), mandatory `name`, optional `vendor`, `url`, `manual_url`, `support_url`, `version`, `description`, and NULL-terminated `const char *const *features` (standard tokens in `include/clap/plugin-features.h`: `"instrument"`, `"audio-effect"`, `"note-effect"`, `"analyzer"`, `"synthesizer"`, `"drum-machine"`, `"stereo"`, etc.).
- `clap_plugin_t`: `desc`, opaque `void *plugin_data`, and 10 function pointers: `init`, `destroy`, `activate`, `deactivate`, `start_processing`, `stop_processing`, `reset`, `process`, `get_extension`, `on_main_thread`.
- `clap_host_t`: `clap_version`, `void *host_data`, `name`/`vendor`/`url`/`version`, `get_extension` `[thread-safe]`, `request_restart` `[thread-safe]`, `request_process` `[thread-safe]`, `request_callback` `[thread-safe]` (schedules `plugin->on_main_thread()`, typically within ~33 ms / 30 Hz; note hosts may invoke synchronously if called on the main thread).
- `clap_process_t` (`include/clap/process.h`): `int64_t steady_time` (`-1` if unavailable), `uint32_t frames_count`, `const clap_event_transport_t *transport` (at sample 0; NULL if free-running), `const clap_audio_buffer_t *audio_inputs`, `clap_audio_buffer_t *audio_outputs`, counts, `const clap_input_events_t *in_events` (sample-sorted read-only), `const clap_output_events_t *out_events` (`try_push` copies event). Returns `clap_process_status`: `CLAP_PROCESS_ERROR` (0), `CONTINUE` (1), `CONTINUE_IF_NOT_QUIET` (2), `TAIL` (3), `SLEEP` (4).
- `clap_audio_buffer_t` (`include/clap/audio-buffer.h`): deinterleaved `float **data32` or `double **data64`, `uint32_t channel_count`, `uint32_t latency`, `uint64_t constant_mask` (per-channel silence/DC hint; checking is optional because buffers must still be filled with the constant value).

### 1.2 Lifecycle State Machine & Thread-Safety Annotations

CLAP defines **three symbolic execution contexts** (`include/clap/ext/thread-check.h`):
- **`[main-thread]`**: A single consistent OS thread for the plugin's lifetime (the UI/event-loop thread on macOS/Windows). Non-RT, but must stay responsive.
- **`[audio-thread]`**: A *symbolic* concurrency guard — the host may migrate `process()` across thread-pool OS threads from block to block, **never concurrently for the same instance**, and may even designate the main thread as the audio thread when offline. Must obey hard real-time constraints (no malloc/free, no blocking locks, no I/O) unless offline render mode is active.
- **`[thread-safe]`**: Callable concurrently from any thread unless qualified (e.g., `[thread-safe, !audio-thread]` on `clap_host_params.request_flush`).
- **Lifecycle Preconditions**: `[!active]`, `[being-activated]` (only valid *during* `activate()`), `[active]`, `[processing]`, `[!processing]`.

```
  create_plugin() [thread-safe, host callbacks FORBIDDEN]
        │
        ▼
      init()      [main-thread] ──(returns false)──▶ destroy()
        │ (true: Deactivated)
        ▼
    activate(sr, min_f, max_f) [main-thread & !active]  ◀──(host callbacks [being-activated])
        │ (Active & !Processing; latency & port layout frozen)
        ├──▶ start_processing() [audio-thread & active & !processing]
        │          │ (Active & Processing)
        │          ▼
        │       process() / reset() [audio-thread & active]
        │          │
        │          ▼
        │    stop_processing()  [audio-thread & active & processing]
        │
        ▼
    deactivate()  [main-thread & active]  (never overlaps audio-thread calls)
        │
        ▼
    destroy()     [main-thread & !active]
```

Hosts should implement `clap.thread-check` (`clap_host_thread_check_t`: `is_main_thread()`, `is_audio_thread()`, both `[thread-safe]`) so plugins can assert invariants in debug builds.

### 1.3 Essential CLAP Extensions

| Extension ID (`include/clap/ext/...`) | Plugin / Host Structs | Thread Rules & Core Capabilities |
| :--- | :--- | :--- |
| **`clap.audio-ports`** (`audio-ports.h`) | `clap_plugin_audio_ports` (`count`, `get`), `clap_host_audio_ports` (`is_rescan_flag_supported`, `rescan`) | `[main-thread]`, scanned `[!active]`. Port 0 = main (`CLAP_AUDIO_PORT_IS_MAIN`). Supports 32-bit (required) & 64-bit (`SUPPORTS_64BITS`, `PREFERS_64BITS`, `REQUIRES_COMMON_SAMPLE_SIZE`), `port_type` (`"mono"`, `"stereo"`, surround, ambisonic), explicit `in_place_pair` port ID (`CLAP_INVALID_ID` if unsupported). |
| **`clap.note-ports`** (`note-ports.h`) | `clap_plugin_note_ports` (`count`, `get`), `clap_host_note_ports` (`supported_dialects`, `rescan`) | `[main-thread]`, scanned `[!active]`. Bitfield dialects: `CLAP_NOTE_DIALECT_CLAP` (`1<<0`), `MIDI` (`1<<1`), `MIDI_MPE` (`1<<2`), `MIDI2` (`1<<3`) + `preferred_dialect`. |
| **`clap.params`** (`params.h`) | `clap_plugin_params` (`count`, `get_info`, `get_value`, `value_to_text`, `text_to_value`, `flush`), `clap_host_params` (`rescan`, `clear`, `request_flush`) | All methods `[main-thread]` **except** `flush` (`[active ? audio-thread : main-thread]`, never concurrent with `process`) and `request_flush` (`[thread-safe, !audio-thread]`). Plain finite `double` values `[min_value, max_value]`, slash-delimited `module` path (`"Osc/WT1"`), `void *cookie` O(1) fast-path pointer. |
| **`clap.state`** (`state.h`) & **`clap.state-context/2`** (`state-context.h`) | `clap_plugin_state` (`save`, `load`), `clap_host_state` (`mark_dirty`); `clap_plugin_state_context` (`save`, `load` with context) | `[main-thread]`. Streams (`clap_istream`/`clap_ostream`) may read/write partial chunks; plugins **must loop** until EOF (`0`) or error (`-1`). Contexts: `FOR_PRESET` (1), `FOR_DUPLICATE` (2), `FOR_PROJECT` (3). Plugins **must** persist parameter values inside state. |
| **`clap.gui`** (`gui.h`) | `clap_plugin_gui` (14 methods), `clap_host_gui` (5 methods) | Plugin methods `[main-thread]`; host callbacks (`resize_hints_changed`, `request_resize`, `request_show`, `request_hide`, `closed`) are `[thread-safe]`. |
| **`clap.timer-support`** (`timer-support.h`) | `clap_plugin_timer_support` (`on_timer`), `clap_host_timer_support` (`register_timer`, `unregister_timer`) | `[main-thread]`. Periodic host-driven timer; hosts should permit at least 30 Hz. Eliminates plugin-owned platform timers for UI polling. |
| **`clap.posix-fd-support`** (`posix-fd-support.h`) | `clap_plugin_posix_fd_support` (`on_fd`), `clap_host_posix_fd_support` (`register_fd`, `modify_fd`, `unregister_fd`) | `[main-thread]`. Hooks Linux/macOS fds (e.g., X11 connection socket!) into host `poll`/`epoll`/`kqueue`. **Level-triggered**: must clear `CLAP_POSIX_FD_WRITE` when done writing. |
| **`clap.latency`** (`latency.h`) | `clap_plugin_latency` (`get`), `clap_host_latency` (`changed`) | `get`: `[main-thread & (being-activated \| active)]`. `changed`: `[main-thread & being-activated]` **only**! If latency changes while active, plugin must call `host->request_restart()`, then call `latency->changed()` inside `activate()`. |
| **`clap.tail`** (`tail.h`) | `clap_plugin_tail` (`get`), `clap_host_tail` (`changed`) | `get`: `[main-thread, audio-thread]`; value `>= INT32_MAX` means infinite tail. `changed`: `[audio-thread]`. Works with `CLAP_PROCESS_TAIL`. |
| **`clap.voice-info`** (`voice-info.h`) | `clap_plugin_voice_info` (`get`), `clap_host_voice_info` (`changed`) | `get`: `[main-thread & active]`. Reports `voice_count`, `voice_capacity`, and `CLAP_VOICE_INFO_SUPPORTS_OVERLAPPING_NOTES` so host polyphonic modulators track plugin voice allocation. |
| **`clap.note-name`** (`note-name.h`) | `clap_plugin_note_name` (`count`, `get`), `clap_host_note_name` (`changed`) | `[main-thread]`. Names specific `(port, channel, key)` tuples (wildcards `-1`) for drum maps / keyswitches. |
| **`clap.render`** (`render.h`) | `clap_plugin_render` (`has_hard_realtime_requirement`, `set`) | `[main-thread]`. Switches `CLAP_RENDER_REALTIME` (0) vs `CLAP_RENDER_OFFLINE` (1) (e.g., higher oversampling offline). |
| **`clap.thread-pool`** (`thread-pool.h`) | `clap_plugin_thread_pool` (`exec(plugin, task_index)`), `clap_host_thread_pool` (`request_exec(host, num_tasks)`) | `request_exec`: `[audio-thread]`, blocks until all tasks finish (synchronous fork-join inside `process()`). Must fall back to local loop if host rejects (`false`) or omits extension. |
| **`clap.preset-load/2`** (`preset-load.h`) & **`clap.preset-discovery-factory/2`** (`factory/preset-discovery.h`) | `clap_plugin_preset_load` (`from_location`), `clap_host_preset_load` (`on_error`, `loaded`); factory returns `clap_preset_discovery_provider_t` | `[main-thread]` for load; discovery factory is `[thread-safe]` and designed to run out-of-process/background to index file or plugin-embedded presets into the DAW browser without instantiating DSP. |
| **`clap.track-info/1`** (`track-info.h`) | `clap_plugin_track_info` (`changed`), `clap_host_track_info` (`get`) | `[main-thread]`. Queries track name, color, channel count/type, and flags (`IS_FOR_RETURN_TRACK` -> init 100% wet, `IS_FOR_BUS`, `IS_FOR_MASTER`). |
| **`clap.tuning/2`** *(draft: `ext/draft/tuning.h`)* | `clap_plugin_tuning` (`changed`), `clap_host_tuning` (`get_relative`, `should_play`, `get_tuning_count`, `get_info`) | `get_relative` (semitones vs A4=440Hz) & `should_play`: `[audio-thread & in-process]`. Dynamic tuning switching via `clap_event_tuning_t` in custom event space from `clap.event-registry`. |

**Deep Notes on CLAP Parameters, Polyphonic Modulation, and GUI**:
- **Non-Destructive Polyphonic Modulation (`events.h`, `params.h`)**: Parameters advertise granular flags: `CLAP_PARAM_IS_STEPPED`, `IS_PERIODIC`, `IS_HIDDEN`, `IS_READONLY`, `IS_BYPASS`, `IS_AUTOMATABLE` (+ `_PER_NOTE_ID`, `_PER_KEY`, `_PER_CHANNEL`, `_PER_PORT`), `IS_MODULATABLE` (+ `_PER_NOTE_ID`, `_PER_KEY`, `_PER_CHANNEL`, `_PER_PORT`), `REQUIRES_PROCESS`, `IS_ENUM`.
  - Events target voices via the 4-tuple **PCKN** `(port_index, channel, key, note_id)` where `-1` is a wildcard.
  - `CLAP_EVENT_PARAM_VALUE` sets the base value; `CLAP_EVENT_PARAM_MOD` sets a non-destructive additive offset (`heard = param_value + param_mod`). When a polyphonic modulation is active for a voice, it overrides/includes the monophonic modulation.
  - Cooperative voice lifetime: the plugin emits `CLAP_EVENT_NOTE_END` back to the host when a voice's release tail finishes so the host can free its polyphonic modulator voice.
  - User UI edits emit `CLAP_EVENT_PARAM_GESTURE_BEGIN`, `CLAP_EVENT_PARAM_VALUE`, and `CLAP_EVENT_PARAM_GESTURE_END` during `process()` or `flush()` (triggered via `host_params->request_flush()`). Internal MIDI-CC-to-param mappings set `CLAP_EVENT_DONT_RECORD` to prevent double-recording conflicts.
- **GUI Windowing & Resizing (`ext/gui.h`)**:
  - Window APIs: `CLAP_WINDOW_API_COCOA` (`"cocoa"`, `NSView*`, **logical** pixels — do *not* call `set_scale`), `CLAP_WINDOW_API_UIKIT` (`"uikit"`, `UIView*`, **logical** pixels, added in CLAP 1.2.8), `CLAP_WINDOW_API_WIN32` (`"win32"`, `HWND`, **physical** pixels, `SetParent`), `CLAP_WINDOW_API_X11` (`"x11"`, `unsigned long` X11 Window ID, **physical** pixels, XEmbed), `CLAP_WINDOW_API_WAYLAND` (`"wayland"`, **physical** pixels, **embedded unsupported — floating only**).
  - Embedded open sequence: `is_api_supported` -> `create` -> `set_scale` (Win32/X11) -> `can_resize` -> `get_size` (or `set_size` if host recalls previous size) -> `set_parent` -> `show` -> (`hide`/`show`...) -> `destroy`.
  - Floating open sequence: `create(..., is_floating=true)` -> `set_transient` -> `suggest_title` -> `show`.
  - **Host-initiated resize**: host queries `can_resize()` & `get_resize_hints()` (`can_resize_horizontally`, `can_resize_vertically`, `preserve_aspect_ratio`, `aspect_ratio_width/height`), calls `adjust_size(&w, &h)` to snap to valid bounds, then calls `set_size(w, h)`.
  - **Plugin-initiated resize**: plugin calls `host_gui->request_resize(w, h)`. If `true` on main thread, the size is accepted and the host is *not* required to call `set_size()` back; if called off main thread, `true` means queued asynchronously and host calls `set_size()` if later rejected.

### 1.4 Packaging & Validation

- **Packaging**:
  - **macOS**: Standard Mach-O bundle directory `MyPlugin.clap/` (`Contents/MacOS/MyPlugin`, `Contents/Info.plist` with `CFBundlePackageType = BNDL`, `Contents/Resources/...`). Universal binary (`arm64` + `x86_64`).
  - **Linux**: ELF shared library renamed `MyPlugin.clap` (single `.so` file, **not** a directory).
  - **Windows**: PE DLL renamed `MyPlugin.clap` (single `.dll` file, **not** a directory).
- **Standard Search Paths** (`include/clap/entry.h`, searched recursively plus `CLAP_PATH` env var):
  - **macOS**: `/Library/Audio/Plug-Ins/CLAP`, `~/Library/Audio/Plug-Ins/CLAP`
  - **Linux**: `~/.clap`, `/usr/lib/clap`
  - **Windows**: `%COMMONPROGRAMFILES%\CLAP`, `%LOCALAPPDATA%\Programs\Common\CLAP`
- **Validation (`free-audio/clap-validator`)**:
  - Rust-based multi-process validator (`clap-validator validate /path/to/plugin.clap --only-failed`). Runs each test in an isolated child process by default so crashes don't abort the suite; supports `--in-process --include <regex>` + Perfetto `--trace` for debugging, `clap-validator.toml` per-test overrides, and a built-in parallel fuzzer (`clap-validator fuzz -j4 -d10m30s` with deterministic `--reproduce <seed>`). Tests verify descriptor validity, `init`/`deinit` idempotency, out-of-order/edge-case buffer sizes, parameter invariants, state round-trip reproducibility, note processing, and thread safety.

---

## 2. VST3 (Steinberg VST 3 SDK v3.8.0 / v3.8.1 & C-ABI Alternatives)

### 2.1 COM-Style Binary ABI & Platform Entry Points

VST3 uses a **Microsoft COM-inspired C++ binary ABI** (`steinbergmedia/vst3_pluginterfaces/base/funknown.h`):
- **Universal Base Interface `FUnknown`**: Every VST3 interface inherits from `FUnknown`, whose vtable starts with exactly three virtual methods:
  1. `tresult PLUGIN_API queryInterface(const TUID _iid, void** obj)`
  2. `uint32 PLUGIN_API addRef()`
  3. `uint32 PLUGIN_API release()`
- **Platform Calling Convention & COM ABI Traps** (`vst3_c_api.h`, `funknown.h`):
  - **Win32/Win64**: `PLUGIN_API` expands to `__stdcall` (`SMTG_STDMETHODCALLTYPE`), `SMTG_COM_COMPATIBLE = 1`.
  - **macOS/Linux**: `PLUGIN_API` is empty (System V C ABI), `SMTG_COM_COMPATIBLE = 0`.
  - **CRITICAL `TUID` Byte-Order Divergence**: Each interface/class has a 16-byte `TUID` (`char[16]`). On Windows (`SMTG_COM_COMPATIBLE=1`), `INLINE_UID(l1, l2, l3, l4)` encodes `l1` little-endian (4B), `l2` as two little-endian `uint16`s, and `l3`/`l4` big-endian — matching Win32 `GUID`! On macOS/Linux (`SMTG_COM_COMPATIBLE=0`), all four 32-bit words are encoded **big-endian**! Any cross-platform C/Blood binding *must* replicate this exact conditional byte layout or `queryInterface` will silently fail on one OS.
  - **CRITICAL `tresult` Value Divergence**: `kResultOk` (`0x00000000`) and `kResultFalse` (`0x00000001`) match across OSes, **but error codes differ**: e.g. `kNoInterface` is `0x80004002` (`E_NOINTERFACE`) on Win32 vs `0x80000004` on Unix; `kNotImplemented` is `0x80004001` vs `0x80000001`; `kInvalidArgument` is `0x80070057` vs `0x80000003` (`base/funknown.h`).
  - **Multiple Inheritance Vtable Pointer Adjustment**: When a single C++ object implements multiple COM interfaces (e.g., `IComponent` + `IAudioProcessor`), `queryInterface` returns pointers to distinct secondary vptr subobjects within the same allocation; C/Blood adapters emulate this by embedding one vptr-struct field per interface and using `offsetof` / container-of adjustment in thunks (exactly as `cplug_vst3.c` does).
- **OS Module Entry Points** (`vst3_public_sdk/source/main/{macmain,linuxmain,dllmain}.cpp`):
  - **All platforms**: `SMTG_EXPORT_SYMBOL IPluginFactory* PLUGIN_API GetPluginFactory()` (mandatory).
  - **macOS**: `bool bundleEntry(CFBundleRef)` and `bool bundleExit(void)` (ref-counted!).
  - **Linux**: `bool ModuleEntry(void* sharedLibraryHandle)` and `bool ModuleExit(void)` (ref-counted!).
  - **Windows**: `bool InitDll()` and `bool ExitDll()` (plus optional `DllMain`, ref-counted!).

### 2.2 Core VST3 Interfaces

| Interface (`vst3_pluginterfaces`) | Key Methods | Role & Contract |
| :--- | :--- | :--- |
| **`IPluginFactory` / `2` / `3`** (`base/ipluginbase.h`) | `getFactoryInfo`, `countClasses`, `getClassInfo`/`2`/`Unicode`, `createInstance`, `setHostContext` | Enumerates `Audio Module Class` (Processor) and `Component Controller Class` (Controller) CIDs (`PClassInfo2` adds subcategories like `"Fx\|Reverb"`, `"Instrument\|Synth"`, vendor, version, SDK version). |
| **`IPluginBase`** (`base/ipluginbase.h`) | `initialize(FUnknown* hostContext)`, `terminate()` | Base lifecycle for both `IComponent` and `IEditController`. `hostContext` can be queried for `IHostApplication` (`getName`, `createInstance` for `IMessage`/`IAttributeList`). |
| **`IComponent`** (`vst/ivstcomponent.h`) | `getControllerClassId`, `setIoMode`, `getBusCount`, `getBusInfo`, `getRoutingInfo`, `activateBus`, `setActive`, `setState`, `getState` | Processor identity, dynamic audio/event bus topology (`kAudio`, `kEvent`; `kMain`, `kAux` sidechain), processor binary state via `IBStream`. |
| **`IAudioProcessor`** (`vst/ivstaudioprocessor.h`) | `setBusArrangements`, `getBusArrangement`, `canProcessSampleSize`, `getLatencySamples`, `setupProcessing`, `setProcessing`, `process(ProcessData&)`, `getTailSamples` | Negotiates `SpeakerArrangement` bitmasks, `ProcessSetup` (`sampleRate`, `maxSamplesPerBlock`, `kSample32`/`kSample64`, `kRealtime`/`kPrefetch`/`kOffline`), RT audio `process()` with per-bus `silenceFlags` bitmask. `kInfiniteTail = 0xFFFFFFFF`. Companion `IProcessContextRequirements` declares needed transport fields. |
| **`IEditController` / `2`** (`vst/ivsteditcontroller.h`) | `setComponentState`, `setState`/`getState`, `getParameterCount`, `getParameterInfo`, `getParamStringByValue`, `getParamValueByString`, `normalizedParamToPlain`, `plainParamToNormalized`, `getParamNormalized`, `setParamNormalized`, `setComponentHandler`, `createView("editor")` | Owns parameter metadata (`ParameterInfo`: `ParamID`, UTF-16 `String128`, `stepCount`, `defaultNormalizedValue` `[0,1]`, `UnitID`, flags `kCanAutomate`/`kIsReadOnly`/`kIsList`/`kIsHidden`/`kIsBypass`/`kIsProgramChange`), UI-side normalized parameter cache, and `IPlugView` factory. Calls host `IComponentHandler` (`beginEdit`, `performEdit`, `endEdit`, `restartComponent(flags)`) & `IComponentHandler2` (`setDirty`, `startGroupEdit`, `finishGroupEdit`). |
| **`IPlugView`** (`gui/iplugview.h`) + **`IPlugViewContentScaleSupport`** (`gui/iplugviewcontentscalesupport.h`) | `isPlatformTypeSupported`, `attached(parent, type)`, `removed`, `onWheel`, `onKeyDown`/`Up`, `getSize`, `onSize`, `onFocus`, `setFrame(IPlugFrame*)`, `canResize`, `checkSizeConstraint`; `setContentScaleFactor(float)` | Native window types: `kPlatformTypeNSView` (**logical** coords), `kPlatformTypeHWND` (**physical**), `kPlatformTypeX11EmbedWindowID` (**physical**), `kPlatformTypeUIView` (iOS), and **`kPlatformTypeWaylandSurfaceID`** + `IWaylandHost`/`IWaylandFrame` (preview in SDK 3.8.0!). Linux `IPlugFrame` exposes `IRunLoop` (`registerEventHandler(fd)`, `registerTimer(ms)`). |
| **`IUnitInfo`** (`vst/ivstunits.h`) | `getUnitCount`, `getUnitInfo`, `getProgramListCount`, `getProgramListInfo`, `getProgramName`, `getSelectedUnit`, `selectUnit`, `getUnitByBus` | Hierarchical parameter grouping (`UnitID` tree) and factory program lists (linked to a `kIsProgramChange` parameter). |
| **`IMidiMapping`** (`vst/ivsteditcontroller.h`) & **`IMidiMapping2` / `IMidiLearn2`** (`vst/ivstmidimapping2.h`, SDK 3.8.0; **pin `3.8.1+`**) | `getMidiControllerAssignment(bus, ch, ctrlNum, &paramId)`; MIDI 2.0 `getMidi2ControllerAssignments` | **Major VST3 quirk**: VST3 does *not* deliver raw MIDI CC, Pitch Bend (`kPitchBend = 129`), or Channel Pressure (`kAfterTouch = 128`) as events in `IEventList`! Plugins must expose dummy hidden parameters and map all 16 channels × 130 CCs via `IMidiMapping` (`16 * 130 = 2080` virtual `ParamID`s, as seen in `cplug_vst3.c`!), so the host converts incoming MIDI CC/PB/AT into `IParameterChanges`. SDK 3.8.0 adds `IMidiMapping2`/`IMidiLearn2` for MIDI 2.0 UMP; **pin VST3 SDK `3.8.1+`** for the `Midi2Controller` cross-compiler ABI fix (see [./07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)). |
| **`IParameterChanges` / `IParamValueQueue`** (`vst/ivstparameterchanges.h`) | `getParameterCount`, `getParameterData(idx)` -> `getParameterId`, `getPointCount`, `getPoint(idx, &sampleOffset, &value)`, `addPoint` | Sample-accurate normalized `[0.0, 1.0]` parameter points passed into and out of `IAudioProcessor::process()`. Hosts also flush UI edits when transport is stopped by calling `process()` with `numSamples == 0` / null audio buffers (`vst3_dev_portal/FAQ/Communication.md`). |
| **`IEventList`** (`vst/ivstevents.h`) | `getEventCount`, `getEvent(idx, Event&)`, `addEvent(Event&)` | Delivers `kNoteOnEvent` (with `noteId`, `tuning`, float `velocity`), `kNoteOffEvent`, `kDataEvent` (SysEx), `kPolyPressureEvent`, `kNoteExpressionValueEvent`, `kNoteExpressionTextEvent`, `kChordEvent`, `kScaleEvent`, `kLegacyMIDICCOutEvent` (SDK 3.6.12, for MIDI CC *output* only!). |
| **`IConnectionPoint` / `IMessage`** (`vst/ivstmessage.h`) | `connect`, `disconnect`, `notify(IMessage*)`; `getMessageID`, `getAttributes` | Host-mediated asynchronous message bus between split Processor and Controller. |

### 2.3 `SingleComponentEffect` vs. Split Processor/Controller Architecture

VST3's signature architectural idea is separating `IComponent`/`IAudioProcessor` (DSP) from `IEditController` (GUI/metadata) into two distinct factory classes (`kDistributable` flag) communicating only via `IBStream` state dumps and `IConnectionPoint`/`IMessage`. Alternatively, a single class can implement both `IComponent`/`IAudioProcessor` and `IEditController` (Steinberg's `SingleComponentEffect`, introduced in SDK 3.0.2; note its C++ macro workaround `#define setState setEditorState` to resolve the method name collision between `IComponent::setState` and `IEditController::setState`, `vstsinglecomponenteffect.h`).

| Dimension | Split Processor / Controller | `SingleComponentEffect` (Combined) |
| :--- | :--- | :--- |
| **State & Parameter Sync** | Host calls `processor->getState()` -> passes stream to `controller->setComponentState()`. Audio-to-UI telemetry (meters/scopes) requires allocating/marshaling `IMessage` via `IConnectionPoint` (often non-RT-safe if misused!). | Shared instance memory: audio thread writes to lock-free SPSC ring buffers / atomics; UI reads directly at 60 fps with zero serialization overhead. |
| **Multi-Format Impedance** | High friction: CLAP, AUv2, AUv3, and LV2 (with instance-access/single-process UI) do not split DSP and Controller across separate factory objects. | Matches CLAP/AU directly — which is why **`free-audio/clap-wrapper`** (`src/wrapasvst3.h`), **JUCE** (`juce_VST3_Wrapper`), **NIH-plug**, and **CPLUG** (`cplug_vst3.c`, split-emulated via shared pointer or combined) predominantly avoid true `kDistributable` process isolation! |
| **Remote DSP / Network Audio** | Supported (if `kDistributable` is set and zero shared pointers exist). Rarely used in practice by mainstream DAWs. | Not distributable (`kDistributable` **must** be omitted). |
| **Complexity & Bug Surface** | High: state desync bugs, duplicate parameter tables, `IConnectionPoint` lifecycle races. | Low: single parameter store, single instance lifetime, trivial lock-free telemetry. |

**Real-World DAW Quirks**:
- **Cubase / Nuendo**: Strictest spec enforcement. Supports `SingleComponentEffect` since Cubase 4.2, provided `getControllerClassId()` returns `kNotImplemented` (or the same CID) and `kDistributable` is **not** advertised. Also enforces `ParamID` stability and `flush` (`process()` with 0 samples) cleanly.
- **Ableton Live**: Strictly maps VST3 parameters to Device Rack macros and Push; poorly wired `IConnectionPoint` handshakes in split plugins can cause automation blanking, whereas `SingleComponentEffect` avoids inter-component desync. Note: Ableton frequently emits automation points every ~8 samples (requiring efficient event processing or coalescing, as noted in `cplug_vst3.c`). Also, Ableton can reject pure MIDI/note-effect VST3s that don't expose expected audio buses or subcategories.
- **Studio One**: Very strict about threading violations; if a `SingleComponentEffect` accidentally touches UI/locks on the audio thread because everything lives in one struct, Studio One's performance monitor catches dropouts/freezes immediately.
- **FL Studio**: Known quirk documented in `cplug_vst3.c`: despite `ParamID` being `uint32_t`, FL Studio treats `ParamID` values with bit 31 set (`>= 0x80000000`) as negative signed integers and rejects them — **keep all VST3 `ParamID` values strictly in `[0, 0x7FFFFFFF]`!** Also tends to be more stable against parameter snap-back with `SingleComponentEffect`.
- **Bitwig Studio**: Sandboxes every plugin in an out-of-process host (`BitwigPluginHost`), isolating GUI crashes regardless of split vs. combined.
- **REAPER**: Very permissive loader; works reliably with both models (and supports `IReaperUIEmbedInterface` for embedded TCP/MCP UIs), so never treat "works in REAPER" as proof of VST3 spec compliance.

### 2.4 CRITICAL Licensing Analysis (Verified Primary Sources)

**1. Steinberg VST 3 SDK v3.8.0+ (October 20, 2025) — MIT License**:
Direct inspection of `github.com/steinbergmedia/vst3sdk` (`v3.8.0_build_66`, Oct 20, 2025; latest `v3.8.1_build_84`) and its core submodules (`vst3_pluginterfaces`, `vst3_base`, `vst3_public_sdk`) confirms **all four repositories are now exclusively under the MIT License** (`Copyright (c) 2026, Steinberg Media Technologies GmbH`).
- `vst3sdk/README.md` §700 explicitly states:
  - *"VST 3 SDK is under MIT license."*
  - *"Licensing under GPLv3 and the Steinberg proprietary license is no longer available."*
  - *"Code licensed under MIT license can be used, modified, and redistributed freely — including in commercial products — provided MIT license terms are followed."*
- *(Note on stale docs)*: Some legacy pages in `steinbergmedia/vst3_dev_portal` (e.g., `What+are+the+licensing+options.md`) and `steinbergmedia/vst3_c_api/Readme.md` still contain pre-3.8 wording mentioning the old dual-license. The actual `LICENSE.txt` files in the repositories govern:
  - `vst3sdk`, `vst3_pluginterfaces`, `vst3_base`, `vst3_public_sdk`: **MIT License**
  - `steinbergmedia/vst3_c_api/LICENSE.txt` (`(c) 2025`): **BSD-3-Clause License**
  - `steinbergmedia/vstgui/LICENSE`: **BSD-3-Clause License**
- **Trademark & Logo Usage (`vst3sdk/README.md` §700)**: Using the `"VST"` trademark or **VST Compatible Logo** is **optional** under MIT. If displayed (about box, splash screen, website, manual), developers must follow *Steinberg VST Usage Guidelines* (unaltered logo, never use `"VST"` or `"VSTi"` in company or product names, only on VST-compatible products). Crucially, Steinberg explicitly notes: *"Non-compliance with logo guidelines does not affect your MIT rights (but may result in trademark violations)."*
- **VST2 Remains Closed**: VST2 files remain under the proprietary Steinberg VST 2 license; Steinberg ceased accepting new VST2 license agreements on October 1, 2018. Blood DSP must **not** target VST2.

**2. Open C-ABI / Clean-Room Alternatives**:
- **`steinbergmedia/vst3_c_api`** (**BSD-3-Clause**, official auto-generated C99 header `vst3_c_api.h` from `vst3_c_api_generator`): Flattens all VST3 COM vtables into explicit C structs (`Steinberg_FUnknownVtbl`, `Steinberg_Vst_IComponentVtbl`, etc.) with exact `SMTG_STDMETHODCALLTYPE` and `SMTG_INLINE_UID` endianness handling. Because it is now BSD-3-Clause and the main SDK is MIT, there is **no longer any licensing need** to avoid official Steinberg headers!
- **`DISTRHO/DPF` `travesty`** (**ISC**, clean-room C99 VST3 ABI headers) & **`Tremus/CPLUG`** (`src/cplug_vst3.c`, ~115 KB C99 + `src/vst3_c_api.h`, derived from Filipe Coelho's DPF work): Prove a complete, DAW-tested VST3 plugin adapter can be implemented in pure C99 with zero C++ standard library or Steinberg C++ SDK build overhead. *(Note from Helge's local DPF audit in `01-local-plugins-audit.md`: avoid DPF's `cc == 130` `IMidiMapping` off-by-one assert, ensure `getTailSamples()` reports real/infinite tails, and implement sample-accurate `IParamValueQueue` block splitting rather than block-rate sampling.)*
- **`coupler-rs/vst3-rs`** (**MIT OR Apache-2.0**): Modern Rust COM bindings (pre-generated, no `libclang` required), superseding the legacy GPLv3 `RustAudio/vst3-sys`.
- **`free-audio/clap-wrapper`** (**MIT**, v0.14.0): Wraps a CLAP plugin into a full VST3 `SingleComponentEffect` using Steinberg's MIT-licensed `vst3sdk`, plus exposes `clapwrapper/vst3.h` CLAP extensions for deterministic VST3 CIDs and compatibility metadata.

### 2.5 Packaging, `moduleinfo.json`, and Validation

- **Bundle Layout** (`vst3_dev_portal/Locations+Format/Plugin+Format.md`; single-file `.vst3` DLL on Windows deprecated since 3.6.10):
  - **macOS**: `MyPlugin.vst3/Contents/MacOS/MyPlugin` (universal Mach-O), `Contents/Info.plist`, `Contents/Resources/moduleinfo.json`.
  - **Windows**: `MyPlugin.vst3/Contents/x86_64-win/MyPlugin.vst3` (and/or `arm64ec-win/MyPlugin.vst3` — Microsoft's recommended ARM64 ABI enabling x64+ARM64EC interop in-process), `Contents/Resources/moduleinfo.json`.
  - **Linux**: `MyPlugin.vst3/Contents/x86_64-linux/MyPlugin.so` (or `<uname -m>-linux/MyPlugin.so`, e.g., `aarch64-linux`), `Contents/Resources/moduleinfo.json`.
  - All three can coexist in a single **Merged Bundle**.
- **`moduleinfo.json`** (SDK 3.7.5+; moved from `Contents/` to `Contents/Resources/` in 3.7.8 for macOS code signing): JSON5 manifest describing `Factory Info`, `Classes` (CID, category, subcategories, flags, snapshots), and `Compatibility` (mapping old VST2/VST3 CIDs to new CIDs) so DAWs can scan without loading the binary. Generated/verified via `moduleinfotool` (`public.sdk/vst-utilities/moduleinfotool`).
- **Standard Install Paths** (`Plugin+Locations.md`):
  - **macOS**: `~/Library/Audio/Plug-Ins/VST3/`, `/Library/Audio/Plug-Ins/VST3/`
  - **Windows**: `%LOCALAPPDATA%\Programs\Common\VST3\`, `%COMMONPROGRAMFILES%\VST3\`
  - **Linux**: `~/.vst3/`, `/usr/lib/vst3/`, `/usr/local/lib/vst3/`
- **Validation**:
  - **Steinberg `validator`** (`vst3_public_sdk/samples/vst-hosting/validator`): Official CLI host testing factory, bus arrangements, state save/load, parameter automation, audio processing, silence flags, and editor view creation.
  - **Tracktion `pluginval`** (`github.com/Tracktion/pluginval`): Industry-standard cross-platform (macOS/Windows/Linux) out-of-process stress tester for VST3 and AU, supporting strictness levels 1–10 (level 5 = minimum commercial bar, level 8–10 = aggressive concurrency, random param fuzzing, variable block sizes, rapid open/close).

---

## 3. Audio Unit — AUv2 & AUv3 (Apple CoreAudio / AudioToolbox)

All details below are verified directly against Apple's **macOS 26.2 SDK** (`AudioToolbox.framework`, `CoreAudioKit.framework`), `auval 1.10.0`, and `github.com/apple/AudioUnitSDK`.

### 3.1 AUv2: Pure-C Component ABI, Cocoa UI, Packaging & Quirks

- **Entry Point & Dispatch Table** (`AudioComponent.h` lines 328–360):
  An AUv2 `.component` exports a C factory function named by `factoryFunction` in `Info.plist`:
  ```c
  typedef OSStatus (*AudioComponentMethod)(void *self, ...);

  struct AudioComponentPlugInInterface {
      OSStatus                        (*Open)(void *self, AudioComponentInstance mInstance);
      OSStatus                        (*Close)(void *self);
      AudioComponentMethod __nullable (* __nonnull Lookup)(SInt16 selector);
      void * __nullable               reserved; // MUST be NULL
  };

  typedef AudioComponentPlugInInterface * __nullable
      (*AudioComponentFactoryFunction)(const AudioComponentDescription *inDesc);
  ```
  `self` points to a plugin-allocated struct whose **first field** is `AudioComponentPlugInInterface`. When a host calls `AudioUnitRender()`, CoreAudio calls `Lookup(kAudioUnitRenderSelect)` (caching the returned function pointer) and invokes it with `self`.
- **Mandatory & Essential C Dispatch Selectors** (`AUComponent.h` lines 1787–1804, `MusicDevice.h` lines 369–375):
  - Core AU: `kAudioUnitInitializeSelect` (`0x0001`), `Uninitialize` (`0x0002`), `GetPropertyInfo` (`0x0003`), `GetProperty` (`0x0004`), `SetProperty` (`0x0005`), `GetParameter` (`0x0006`), `SetParameter` (`0x0007`), `Reset` (`0x0009`), `AddPropertyListener` (`0x000A`), `RemovePropertyListener` (`0x000B`), `RemovePropertyListenerWithUserData` (`0x0012`), `Render` (`0x000E`), `AddRenderNotify` (`0x000F`), `RemoveRenderNotify` (`0x0010`), `ScheduleParameters` (`0x0011`, `CA_REALTIME_API` — handles both `kParameterEvent_Immediate` and linear `kParameterEvent_Ramp` via `AudioUnitParameterEvent`!), `Process` (`0x0014`).
  - Instruments / MIDI-capable effects (`aumu` / `aumf` / `aumi`): `kMusicDeviceMIDIEventSelect` (`0x0101`), `kMusicDeviceSysExSelect` (`0x0102`), `kMusicDeviceStartNoteSelect` (`0x0105`), `kMusicDeviceStopNoteSelect` (`0x0106`), and **`kMusicDeviceMIDIEventListSelect` (`0x0107`)** (macOS 12+ / iOS 15+, delivers MIDI 1.0 UMP & **MIDI 2.0** `MIDIEventList`!).
- **Essential Properties** (`AudioUnitProperties.h` lines 894–952):
  - `kAudioUnitProperty_ClassInfo` (`0`, `CFDictionaryRef` plist for preset/project state — must include `"type"`, `"subtype"`, `"manufacturer"`, `"version"`, `"name"`, `"data"`), `ParameterList` (`3`, array of `AudioUnitParameterID`), `ParameterInfo` (`4`, `AudioUnitParameterInfo` with `minValue`/`maxValue`/`defaultValue` as `Float32`, `unit`, `flags`, `clumpID`), `StreamFormat` (`8`, `AudioStreamBasicDescription` — non-interleaved `Float32` canonical), `ElementCount` (`11`, bus counts for Input/Output/Global scopes), `Latency` (`12`, **`Float64` in seconds**), `SupportedNumChannels` (`13`, array of `AUChannelInfo{inChannels, outChannels}` where `-1` = any matching count, `-2` = any), `MaximumFramesPerSlice` (`14`, default `1156` in AU SDK), `ParameterValueStrings` (`16`, enum labels), `AudioChannelLayout` (`19`), `TailTime` (`20`, **`Float64` in seconds**), `BypassEffect` (`21`), `FactoryPresets` (`24`), `HostCallbacks` (`27`, `HostCallbackInfo` for tempo/beat/transport), `CocoaUI` (`31`, `AudioUnitCocoaViewInfo`), `PresentPreset` (`36`), `OfflineRender` (`37`), `MIDIOutputCallbackInfo` (`47`), `MIDIOutputEventListCallback` (`63`).
- **Cocoa UI (`AUCocoaUIView.h`)**:
  The plugin returns `AudioUnitCocoaViewInfo` containing the bundle `CFURLRef` and the Objective-C class name implementing `@protocol AUCocoaUIBase`:
  ```objc
  @protocol AUCocoaUIBase
  - (unsigned)interfaceVersion; // Return 0
  - (NSView * __nullable)uiViewForAudioUnit:(AudioUnit)inAudioUnit withSize:(NSSize)inPreferredSize;
  @end
  ```
  - Each call **must** return a unique `NSView*` with retain count 1, autoreleased.
  - **Objective-C Flat Class Namespace Hazard**: Because macOS loads multiple `.component` bundles into the same DAW process, two plugins (or two versions of a framework!) defining the same Obj-C class name (e.g. `BloodCocoaViewFactory`) cause undefined runtime collisions! Every plugin build **must** mangle/suffix its Obj-C class name uniquely per plugin + version (or register classes dynamically at runtime via `objc_allocateClassPair`, as `CPLUG` and JUCE do).
- **Packaging & FourCC Rules** (`AudioComponent.h` lines 70–165):
  - Bundle `MyPlugin.component` in `/Library/Audio/Plug-Ins/Components/` or `~/Library/Audio/Plug-Ins/Components/`.
  - `Info.plist` contains an `AudioComponents` array of dicts with:
    - `type`: FourCC (`'aufx'` effect, `'aumu'` instrument, `'aumf'` MIDI-controlled effect, `'augn'` generator, `'aumi'` MIDI processor)
    - `subtype`: 4-char ASCII code unique per product
    - `manufacturer`: 4-char ASCII code (**Apple requires at least one uppercase letter**; all-lowercase is reserved for Apple!)
    - `name`: `"Vendor: Plugin Name"` (colon-separated format parsed by Logic Pro for menu grouping!)
    - `version`: 32-bit integer (`0xMMMMmmrr` -> `(major << 16) | (minor << 8) | patch`)
    - `factoryFunction`: exported C symbol name
    - `sandboxSafe`: `<true/>` (required to load in sandboxed hosts like GarageBand/Logic without user security prompts or `resourceUsage` exceptions)
    - `tags`: standard Apple tags (`"Effects"`, `"Synthesizer"`, `"Equalizer"`, `"Dynamics"`, `"Reverb"`, etc.).
- **`auval` Strictness & Logic Pro / GarageBand Quirks**:
  - Logic Pro refuses to enable any AU that fails `auval -v <type> <subt> <manu> -strict`!
  - `auval` (`v1.10.0`) supports `-oop` (out-of-process), `-stress [N]` (multi-thread audio stress), and **`-real-time-safety`** (uses `dtrace` under `sudo` to fail on *any* blocking syscall/malloc/lock inside `Render`!).
  - **`AudioComponentRegistrar` Cache**: macOS caches scanned AU metadata aggressively. After reinstalling/rebuilding a `.component`, run `killall -9 AudioComponentRegistrar` (or `auval -a`) or Logic/GarageBand may silently keep loading stale descriptors.
  - **Real-world quirks**:
    - `auval` intentionally calls `Render` from non-audio threads, passes `ioActionFlags = kAudioUnitRenderAction_OutputIsSilence`, changes sample rates/channel counts, and verifies `ScheduleParameters` ramp output (`-strict_SP` is a hard failure).
    - Parameter IDs (`AudioUnitParameterID`, `UInt32`) must be immutable across versions or Logic automation lanes break; older hosts/wrappers also expect compact/non-negative IDs, and Logic treats `kAudioUnitParameterFlag_IsGlobalMeta` specially.
    - **Sidechain, Multi-Out & Asymmetric I/O in Logic vs. GarageBand**: Effects with sidechains expose 2 input buses (`ElementCount = 2` on `kAudioUnitScope_Input`, e.g., `4 -> 2` stereo + stereo sidechain), and multi-out drum machines (e.g., `0 -> 12`) require multiple output elements (`ElementCount = 6` stereo buses). As verified in Helge's local plugin portfolio (`01-local-plugins-audit.md`), simplistic AU wrappers that hardcode 1 output bus force multi-out instruments down to `0 -> 2`, and asymmetric channel layouts (`[1, 2]`, `[4, 2]`) trigger `kAudio_ParamError` unless `kAudioUnitProperty_SupportedNumChannels` (`AUChannelInfo`) and per-bus `StreamFormat` negotiation are implemented cleanly. GarageBand strips auxiliary bus routing, so plugins must gracefully tolerate unconnected/silent sidechain buses. Also avoid emitting spurious `resourceUsage` dictionaries in `Info.plist` when `sandboxSafe = true` (`AudioComponent.h` explicitly forbids combining both).
    - **No Module Unload Hook**: AUv2 provides no `deinit()` / `bundleExit()` equivalent; plugins must ref-count active instances (`Open`/`Close`) or intentionally leak process-global singletons so `dyld` teardown order does not crash hosts (explicitly documented in `clap-wrapper/src/wrapasauv2.cpp` and `cplug_auv2.c`).

### 3.2 AUv3: `AUAudioUnit`, `.appex`, Sandboxing & Apple's Deprecation Trajectory

- **Architecture** (`AUAudioUnit.h`, `AUAudioUnitImplementation.h`, `CoreAudioKit/AUViewController.h`):
  - Objective-C/Swift subclass of `AUAudioUnit` instantiated by a principal class conforming to `@protocol AUAudioUnitFactory` (`createAudioUnitWithComponentDescription:error:`).
  - **View**: `AUViewController` (subclasses `NSViewController` on macOS, `UIViewController` on iOS) returned asynchronously via `requestViewControllerWithCompletionHandler:`; supports multi-layout negotiation (`supportedViewConfigurations:` / `selectViewConfiguration:`).
  - **Parameters**: Hierarchical `AUParameterTree` (`AUParameterGroup` + `AUParameter` with 64-bit `AUParameterAddress`, `minValue`/`maxValue`, `implementorValueObserver`, `implementorValueProvider`, `implementorStringFromValueCallback`).
  - **Audio Buses & State**: `AUAudioUnitBusArray` (`inputBusses`, `outputBusses`), `allocateRenderResourcesAndReturnError:` / `deallocateRenderResources`, `maximumFramesToRender`, `canProcessInPlace`, `fullState` (`NSDictionary`), `supportsUserPresets`, `latency` / `tailTime` (`NSTimeInterval` seconds).
  - **Real-Time Render Block** (`AUAudioUnitImplementation.h` lines 196–203):
    ```objc
    typedef AUAudioUnitStatus (^AUInternalRenderBlock)(
        AudioUnitRenderActionFlags *actionFlags,
        const AudioTimeStamp *timestamp,
        AUAudioFrameCount frameCount,
        NSInteger outputBusNumber,
        AudioBufferList *outputData,
        const AURenderEvent * __nullable realtimeEventListHead, // Time-ordered linked list: Parameter, ParameterRamp, MIDI, SysEx, MIDIEventList (UMP)
        AURenderPullInputBlock __nullable __unsafe_unretained pullInputBlock) CA_REALTIME_API;
    ```
    > **Critical Apple SDK Warning**: In `AUAudioUnitImplementation.h` line 234, Apple explicitly annotates: `__SWIFT_UNAVAILABLE_MSG("Swift is not supported for use with audio realtime threads")`. Even in an AUv3 extension whose outer shell is Objective-C or Swift, the `internalRenderBlock` **must** capture only plain C/C++/Blood pointers and never invoke Objective-C messaging, ARC retain/release, or Swift runtime code on the audio thread.
- **Packaging, Sandboxing & Process Isolation**:
  - Distributed as an **App Extension (`.appex`) embedded inside a containing `.app`** (`MyApp.app/Contents/PlugIns/MyPlugin.appex` on macOS; flat `MyApp.app/PlugIns/MyPlugin.appex` on iOS). Installing/launching the containing `.app` registers the `.appex` with PlugInKit/AudioComponentRegistrar.
  - `Info.plist` sets `NSExtension.NSExtensionPointIdentifier` to `com.apple.AudioUnit-UI` (with GUI) or `com.apple.AudioUnit` (headless), `NSExtensionPrincipalClass`, and `NSExtensionAttributes.AudioComponents`.
  - **Bundle ID & Signing**: `.appex` bundle ID must strictly prefix-extend the host `.app` ID (e.g., `com.vendor.synth.auv3`), signed with the same Apple Developer team. macOS `.appex` requires explicit App Sandbox entitlement (plus App Groups if sharing presets with the host `.app`); iOS sandboxing is implicit and **forbids `dlopen` of external binaries** (everything must be statically linked into the `.appex`).
  - **Out-of-Process vs. In-Process**: Default is out-of-process XPC (`AUHostingService`, crash-isolated). On macOS only, hosts may opt into `kAudioComponentInstantiation_LoadInProcess` (`AudioComponent.h` line 243) if the `.appex` packages its factory inside a separate `AudioComponentBundle` (`AUAudioUnitImplementation.h`).
  - **AUv2 + AUv3 Coexistence**: Since macOS 10.12, if both AUv2 and AUv3 share the same `type/subtype/manufacturer/version`, the AUv3 wins for modern async instantiation while legacy synchronous `AudioComponentInstanceNew` falls back to AUv2 (`AUAudioUnitImplementation.h`).
- **Apple's AUv2 Deprecation Trajectory (Primary-Source Check on macOS 26.2 / Tahoe)**:
  - **Verified in `MacOSX26.2.sdk`**: Neither `AudioComponentPlugInInterface`, `AudioComponentFactoryFunction`, nor the `kAudioUnit*Select` dispatch APIs are marked `API_DEPRECATED` in macOS 26 (Tahoe). Moreover, Apple's official open-source AUv2 C++ SDK (`github.com/apple/AudioUnitSDK`, Apache-2.0) received active commits as recently as **September 2026**.
  - **Actual Squeeze — Rosetta 2 Sunset & Sandboxing**: macOS Sequoia (15) and macOS Tahoe (26) still run Intel-only AUv2 plugins via `AUHostingCompatibilityService` + Rosetta 2, but Apple's scheduled Rosetta 2 retirement post-Tahoe will terminate x86_64 AUv2 bridging. Meanwhile, native `arm64` AUv2 `.component` bundles remain the workhorse format for Logic Pro, Ableton Live, and REAPER on desktop macOS, while AUv3 is mandatory for **iOS/iPadOS** and recommended for long-term macOS sandboxing/crash isolation.

### 3.3 Comparing AU Implementation Options

| Approach | Language / Deps | Binary Size & Build | AUv2 | AUv3 (macOS + iOS) | Maintenance & Trade-offs |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **Direct AUv2 C-shim** (CPLUG pattern) | Pure C99 + ~150 lines Obj-C (`AUCocoaUIBase`) | Tiny (~63 KB C code); works with any CMake/CLI build | Yes | No | Zero C++ SDK dependency; full control over `auval` quirks, MIDI 2.0 UMP, and Obj-C class mangling; requires writing/maintaining AU property boilerplate (~1,500–2,000 LOC). |
| **Apple `AudioUnitSDK`** | C++20 (Apache-2.0) | Moderate; CMake or Xcode | Yes | No (needs separate `AUAudioUnit`) | Official Apple base classes (`AUBase`, `AUEffectBase`, `MusicDeviceBase`); battle-tested against `auval`, but drags C++ into the shim. |
| **`clap-wrapper` AUv2** | C++ + `AudioUnitSDK` (MIT) | Medium; CMake | Yes | No | Zero AUv2 code to write if plugin is CLAP-native; ships `clapwrapper/auv2.h` C extension for legacy AU FourCC IDs & Logic param ordering, and runs `auval` in CI. Known caveats: no AUv2 offline rendering flag forwarding yet, plus minor wrapper translation quirks (state restore ordering, MIDI note-ID mapping). |
| **`clap-wrapper` AUv3** | Obj-C++ (MIT) | Requires `-G Xcode` + host `.app` + static CLAP on iOS | No | **Yes (macOS + iOS!)** | Huge time-saver for macOS+iOS AUv3 `.appex` + standalone container app; requires `CLAP_WINDOW_API_UIKIT` on iOS and static linking of `clap_entry`. |
| **Direct Obj-C AUv3 shim** | Obj-C wrapping Blood C-ABI | Minimal Obj-C glue (~800 LOC); requires Xcode for `.appex` | No | Yes | Cleanest zero-overhead path directly into Blood's C-ABI (`internalRenderBlock` calls Blood `process()` directly); worth doing only if bypassing `clap-wrapper` entirely. |

---

## 4. LV2 (`lv2plug.in`, v1.18.10)

**License**: **ISC** across all LV2 core and extension headers (`/opt/homebrew/include/lv2/**`, Copyright David Robillard et al.). Completely permissive, zero copyleft, zero trademark restrictions.

### 4.1 Pure-C ABI, Lifecycle & Formal Threading Classes

An LV2 shared library exports a single C symbol (`lv2/core/lv2.h`):

```c
LV2_SYMBOL_EXPORT const LV2_Descriptor* lv2_descriptor(uint32_t index);

typedef struct LV2_Descriptor {
  const char* URI; // Globally unique RFC 3986 URI matching manifest.ttl
  LV2_Handle  (*instantiate)(const struct LV2_Descriptor* descriptor,
                             double sample_rate,
                             const char* bundle_path,
                             const LV2_Feature* const* features); // NULL-terminated
  void        (*connect_port)(LV2_Handle instance, uint32_t port, void* data_location);
  void        (*activate)(LV2_Handle instance);           // Optional (may be NULL); resets DSP history
  void        (*run)(LV2_Handle instance, uint32_t sample_count); // MUST handle sample_count == 0!
  void        (*deactivate)(LV2_Handle instance);         // Optional; must NOT wipe persistent state
  void        (*cleanup)(LV2_Handle instance);
  const void* (*extension_data)(const char* uri);         // Optional; returns static interface struct
} LV2_Descriptor;
```

- **Important Edge Cases** (`lv2/core/lv2.h`):
  - `sample_count == 0`: Hosts may call `run(instance, 0)` so plugins update instantaneous output ports (specifically the `lv2:latency` control output port during pre-roll). Plugins **must not crash** on 0 frames.
  - `connect_port()` may be called repeatedly, before or after `activate()`/`deactivate()`, and hosts may alias input and output buffers in-place unless the plugin requires `lv2:inPlaceBroken`.
  - **No Sample Rate Change Callback**: Sample rate is fixed at `instantiate()`. Changing sample rate requires host teardown and re-instantiation.
- **Formal Threading Classes** (`lv2core.meta.ttl` lines 57–91, `lv2/state/state.h`):
  - **Discovery**: `lv2_descriptor()`, `extension_data()` — never concurrent with *any* function in the same shared library.
  - **Instantiation**: `instantiate()`, `cleanup()`, `activate()`, `deactivate()`, `LV2_State_Interface::restore()`, `LV2_Options_Interface::{get,set}()` — never concurrent with *any* function on the same instance.
  - **Audio**: `run()`, `connect_port()`, `LV2_Worker_Interface::{work_response,end_run}()` — mutually non-concurrent per instance; different instances may run in parallel.
  - **State Save** (special class): `LV2_State_Interface::save()` never overlaps Instantiation/Discovery, **but MAY run concurrently with `run()`**! Plugins must use lock-free snapshots/atomics for dynamic state.
  - **`lv2:hardRTCapable`** (`lv2core.meta.ttl` lines 581–607): Guarantees `run()` and `connect_port()` perform zero `malloc`/`free`, zero blocking syscalls/I/O/locks, and execute in time bounded by `A + B * sample_count` independent of input signal or state.

### 4.2 Core LV2 Extensions

| Extension (URI prefix `http://lv2plug.in/ns/...`) | Key C Structs & Mechanisms | Usage & Real-World Notes |
| :--- | :--- | :--- |
| **`ext/urid`** (`urid.h`) | `LV2_URID_Map` (`map(handle, uri) -> uint32_t`), `LV2_URID_Unmap` (`unmap`) | Required by virtually all modern plugins. Maps URI strings to `uint32_t` integers once in `instantiate()` so `run()` never touches strings. |
| **`ext/atom`** (`atom.h`, `forge.h`) | `LV2_Atom` (`size`, `type`), `LV2_Atom_Event` (`int64_t frames` / `double beats` + `LV2_Atom`), `LV2_Atom_Sequence`, `LV2_Atom_Object`, `LV2_Atom_Property`, `LV2_Atom_Vector` | Typed, 64-bit-aligned self-describing binary messages passed over `atom:AtomPort`. Carries MIDI (`midi:MidiEvent`), transport (`time:Position`), Patch parameter messages, and arbitrary UI telemetry (waveforms/FFT). |
| **`ext/patch`** (`patch.h`) & **`ext/parameters`** (`parameters.h`) | `patch:Set`, `patch:Get`, `patch:Put`, `patch:property`, `patch:value`, `patch:writable`, `patch:readable`; standard param URIs (`param:gain`, `param:cutoffFrequency`, etc.) | **Patch over Atom vs. Legacy `lv2:ControlPort`**: `lv2:ControlPort` passes a single `float*` per block (block-rate only, static port indices, float-only). **Patch messages** over an `atom:AtomPort` allow sample-accurate timestamped parameter updates, strings/file paths/bools/doubles, and dynamic values without adding ports. **Practical caveat**: many Linux DAWs (Ardour, Carla, REAPER) still provide the best generic automation lanes for `lv2:ControlPort` numeric parameters, while using Atom+Patch for file paths, presets, MIDI, transport, and complex/non-float state! |
| **`ext/options`** (`options.h`) & **`ext/buf-size`** (`buf-size.h`) | `LV2_Options_Option` (`context`, `subject`, `key`, `size`, `type`, `value`), `LV2_Options_Interface` (`get`, `set`) | Passes host options at instantiation/runtime: `bufsz:minBlockLength`, `bufsz:maxBlockLength`, `bufsz:nominalBlockLength`, `bufsz:sequenceSize`. Plugins can require `bufsz:boundedBlockLength`, `fixedBlockLength`, or `powerOf2BlockLength` in TTL. |
| **`ext/worker`** (`worker.h`) | Host feature `LV2_Worker_Schedule::schedule_work(handle, size, data)` `[Audio]`; Plugin `LV2_Worker_Interface` (`work` `[non-RT]`, `work_response` `[Audio]`, `end_run` `[Audio]`) | Offloads non-RT tasks (loading samples/IRs, allocating buffers) requested from `run()` to a serialized background worker, returning results via `respond()` -> `work_response()`. **Crucial spec requirement**: During free-wheeling/offline export, hosts may invoke `work()` synchronously inside `schedule_work()`, so plugins must tolerate immediate synchronous delivery. |
| **`ext/state`** (`state.h`) | `LV2_State_Interface` (`save`, `restore`), flags (`IS_POD`, `IS_PORTABLE`, `IS_NATIVE`), `state:threadSafeRestore`, `LV2_State_Map_Path` (`abstract_path`, `absolute_path`), `LV2_State_Make_Path` (`path`), `LV2_State_Free_Path` (`free_path`) | Key-value persistence of non-control-port state (and file path portability across machines/project bundles). Paths returned by `mapPath`/`makePath` **must** be freed via `freePath` (not `free()`). |
| **`ext/time`** (`time.h`) | Atom `time:Position` objects delivered on the control `atom:AtomPort` (`lv2:designation lv2:control`) | Provides `time:beatsPerMinute` (float), `time:speed` (float; `0`=stopped, `1`=playing), `time:frame` (long), `time:bar` (long), `time:barBeat` (float), `time:beatsPerBar`, `time:beatUnit`. |
| **`ext/resize-port`** (`resize-port.h`) | `LV2_Resize_Port_Resize::resize(data, index, size)` `[Audio]`, TTL `rsz:minimumSize` | Dynamically grows output `AtomPort` buffers when sending large Atom messages (e.g., SysEx or UI state dumps). |
| **`ext/port-groups`** (`port-groups.h`) & **`lv2core`** designations | `pg:StereoGroup`, `pg:MonoGroup`, `pg:mainInput`, `pg:mainOutput`, `pg:sideChainOf`, `pg:left`, `pg:right`; `lv2:latency`, `lv2:enabled` | Groups mono `AudioPort`s into stereo/sidechain buses! Note: `lv2:reportsLatency` is **deprecated** in LV2 1.18 in favor of `lv2:designation lv2:latency` on an `lv2:OutputPort` `lv2:ControlPort` (with `lv2:integer`). Bypass uses `lv2:designation lv2:enabled` (`0` = bypassed, `1` = active — inverted vs. CLAP/VST3/AU bypass!). |
| **`extensions/ui`** (`ui.h`) | `LV2UI_Descriptor`, `lv2ui_descriptor(uint32_t index)`, `instantiate(..., write_function, controller, &widget, features)`, `cleanup`, `port_event`, `extension_data` | Native widget URIs: **`ui:CocoaUI`** (`NSView*`), **`ui:WindowsUI`** (`HWND`), **`ui:X11UI`** (`Window` XID cast to `LV2UI_Widget`). Host passes parent via `ui:parent` feature, DPI via `ui:scaleFactor` option, update rate via `ui:updateRate`. Essential UI interfaces/features: `LV2UI_Idle_Interface::idle()` (>=30 Hz host tick; return non-zero when closed), `LV2UI_Show_Interface::{show,hide}()` (fallback floating window), `LV2UI_Resize::ui_resize(w, h)` (bidirectional plugin/host resize), `LV2UI_Port_Map::port_index(symbol)`, `LV2UI_Touch::touch(port_index, grabbed)` (automation gesture begin/end!), `LV2UI_Port_Subscribe`. |

### 4.3 Declarative RDF/Turtle Metadata & Blood Auto-Generation

Unlike CLAP/VST3/AUv2 (where hosts can query plugin metadata by calling C functions at scan time), **LV2 strictly separates discovery from execution using RDF/Turtle files**:
1. **`manifest.ttl`**: Lightweight entry manifest parsed at DAW startup without loading `.so`/`.dylib`/`.dll`. Declares plugin URIs, `lv2:binary`, `rdfs:seeAlso <plugin.ttl>`, and UI declarations (`ui:X11UI` / `ui:CocoaUI` / `ui:WindowsUI` + `ui:binary`).
2. **`<plugin>.ttl`**: Complete declarative schema — every port's exact `lv2:index` (`0..N-1`), stable `lv2:symbol`, `lv2:name`, port class (`AudioPort`, `ControlPort`, `AtomPort`), direction (`InputPort`/`OutputPort`), `lv2:default`/`minimum`/`maximum`, `lv2:portProperty` (`lv2:integer`, `lv2:toggled`, `lv2:enumeration`, `pprops:logarithmic`), `pg:group` bus mappings, `lv2:requiredFeature`/`optionalFeature`, `lv2:extensionData`, and `patch:writable`/`readable` properties.

**Canonical Minimal Example**:
```turtle
# manifest.ttl
@prefix lv2:  <http://lv2plug.in/ns/lv2core#> .
@prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .
@prefix ui:   <http://lv2plug.in/ns/extensions/ui#> .

<https://example.org/plugins/blood-synth>
    a lv2:Plugin , lv2:InstrumentPlugin ;
    lv2:binary <blood_synth.so> ;
    rdfs:seeAlso <blood_synth.ttl> .

<https://example.org/plugins/blood-synth#ui>
    a ui:X11UI ;
    ui:binary <blood_synth.so> ;
    rdfs:seeAlso <blood_synth.ttl> .
```

**Why Hand-Maintaining `.ttl` Files Fails**: Because LV2 hosts allocate port arrays and connect pointers strictly according to `<plugin>.ttl`'s `lv2:index` numbers (`lv2/core/lv2.h`: *"The host MUST NOT try to connect a port index that is not defined in the plugin's RDF data"*), **any drift between compiled Blood parameter/bus definitions and `.ttl` files causes immediate memory corruption or crashes**.

**Auto-Generation Architecture for Blood DSP**:
A single-codebase Blood DSP framework should **never** hand-write `.ttl` files. Instead, adopt the proven build-time reflection pattern used by **DPF (`lv2_ttl_generator`)** and **JUCE (`juce_lv2_helper`)**:
1. Every Blood DSP plugin defines its metadata once in Blood (URI, name, vendor, audio/sidechain/multi-out buses, MIDI support, typed parameters with IDs/ranges/curves/enums/units, UI dimensions/resizability, state/worker needs).
2. The Blood LV2 adapter (or build CLI `blood-dsp bundle --format lv2`) either:
   - *(Compile-time / Metadata Export)* exports a deterministic C symbol (e.g., `blood_dsp_describe()`) returning the static plugin descriptor graph, which a tiny Blood/C bundler CLI loads (or runs natively via a build-host executable target) to deterministically emit `manifest.ttl` and `<plugin>.ttl` with guaranteed 1:1 port index alignment; **and**
   - Automatically maps platform-specific UI classes (`ui:CocoaUI` on macOS, `ui:WindowsUI` on Windows, `ui:X11UI` on Linux) and shared library extensions (`.dylib`, `.dll`, `.so`).
3. The bundler immediately runs `sord_validate` (RDF syntax/schema check) and `lv2lint` as post-build CI verification.

### 4.4 Packaging, Validation & Linux DAW Reality

- **Bundle Structure**: Directory `MyPlugin.lv2/` containing `manifest.ttl`, `MyPlugin.ttl`, and the shared library (`MyPlugin.so` / `.dylib` / `.dll`, optionally a separate UI binary).
- **Standard Install Paths** (`LV2_PATH` FHS, `lv2plug.in`):
  - **Linux**: `~/.lv2`, `/usr/local/lib/lv2`, `/usr/lib/lv2`
  - **macOS**: `~/Library/Audio/Plug-Ins/LV2`, `/Library/Audio/Plug-Ins/LV2`
  - **Windows**: `%APPDATA%\LV2`, `%COMMONPROGRAMFILES%\LV2`
- **Validation Toolchain**:
  - `sord_validate`: Validates Turtle syntax and RDF vocabulary compliance against installed LV2 ontology schemas (`sord_validate /usr/lib/lv2/*/*.ttl MyPlugin.lv2/*.ttl`).
  - `lv2lint`: Deep binary + metadata compliance suite (`lv2lint -Ewarn -Enote <URI>`) checking exported symbols, missing required features, port bounds, `run(0)`, state/worker/UI contracts, and RT rules.
  - `jalv` (`jalv.gtk3` / `jalv.qt5` / `jalv`): Lightweight reference host by the LV2 spec author (uses `lilv`) for live audio/MIDI/UI debugging.
- **DAW Quirks**:
  - **Ardour & Carla**: Native `lilv` hosts; gold-standard LV2 compliance including `ControlPort`, `Atom`/`Patch`, `Worker`, `State` path mapping, `PortGroups` (sidechain), and `ui:X11UI`/`ui:CocoaUI`.
  - **REAPER**: Cross-platform LV2 hosting (Linux/macOS/Windows); strong multi-channel & custom UI support.
  - **Bitwig Studio**: Supports LV2 on Linux inside its out-of-process sandbox (`BitwigPluginHost`), which enforces strict UI/audio separation and catches thread-safety bugs immediately.

---

## 5. Standalone Target

A Standalone target runs the exact same Blood DSP plugin core as an independent desktop application — vital for rapid DSP/UI iteration without launching a DAW, for shipping an AUv3 containing `.app` on macOS/iOS, and for deterministic headless/CLI offline audio testing.

- **Native Audio & MIDI I/O Backends**:
  - **macOS**: CoreAudio (`AudioUnit` HAL Output / `AudioObject` device enumeration) + CoreMIDI (`MIDIClientCreate`, `MIDIInputPortCreateWithProtocol` for MIDI 1.0/2.0 UMP).
  - **Windows**: WASAPI (shared + exclusive low-latency mode) + optional ASIO (note: Steinberg ASIO SDK remains separately licensed) + WinMM / Windows MIDI Services.
  - **Linux**: PipeWire (modern default, native JACK/ALSA compatibility), JACK, and ALSA (`snd_pcm`, `snd_seq`).
  - **Unified C Libraries** (if not writing OS audio shims in Blood directly): `miniaudio` (MIT-0 / Public Domain single-header C99 audio I/O) or `RtAudio` + `RtMidi` (MIT, used by `clap-wrapper` standalone!).
- **Host Emulation Layer**: Provides a simulated transport (play/stop/BPM/metronome), virtual MIDI keyboard, audio/MIDI device picker, state persistence to user config dir, and a native top-level window hosting the exact same embedded editor view (`NSView*` / `HWND` / `X11 Window`).
- **Offline CLI / Test Harness**: A headless standalone runner that loads the plugin core, feeds deterministic MIDI/automation/WAV inputs across variable block sizes (e.g., 1, 13, 64, 512, 4096 samples), verifies zero allocations on the audio thread (malloc interposition), and compares golden WAV outputs / impulse responses.
- **`clap-wrapper` Standalone vs. Custom Blood Standalone**: `clap-wrapper` ships a ready-made standalone executable (`src/wrapasstandalone*.cpp/.mm`) using RtAudio/RtMidi on desktop and AVAudioEngine/CoreMIDI on iOS (serving as the AUv3 container `.app`!). For desktop development and custom branding/CLI testing, either `clap-wrapper` standalone or a lightweight Blood+`miniaudio` host works cleanly.

---

## 6. Cross-Format Unification Analysis

### 6.1 Comprehensive Impedance-Mismatch & Compatibility Matrix

| Feature Area | CLAP (`1.2.11`) | VST3 (`3.8.1`) | AUv2 (`macOS 26.2`) | AUv3 (`macOS/iOS`) | LV2 (`1.18.10`) | Blood DSP Canonical Unification Rule |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Parameter IDs** | `uint32_t` (`clap_id`), stable | `uint32_t` (`ParamID`), **keep `< 0x80000000` for FL Studio!** | `UInt32` (`AudioUnitParameterID`), immutable | `uint64_t` (`AUParameterAddress`) | Sequential port index `0..N-1` + stable string `lv2:symbol` (or URI for Patch) | Use deterministic **31-bit hash / explicit `u32` (`< 2^31`)** + stable ASCII `symbol` string per parameter. Never reuse or renumber IDs. |
| **Parameter Domain & Skew** | Plain `double` `[min, max]` | Normalized `double` `[0.0, 1.0]` only | Plain `Float32` `[min, max]` + display flags (log/linear/indexed) | Plain `float` `[min, max]` + flags | Plain `float` `[min, max]` + `pprops:logarithmic` / `lv2:integer` / `lv2:toggled` | Store canonical plain `f64` + explicit **Parameter Range/Curve** (`Linear`, `Log`, `Skew`, `Stepped`, `Enum`, `Bool`) with exact bijective `to_normalized`/`from_normalized` + `format`/`parse`. |
| **Bypass Parameter** | `CLAP_PARAM_IS_BYPASS` (`0`=active, `1`=bypassed) | `ParameterFlags::kIsBypass` (`0`=active, `1`=bypassed) | `kAudioUnitProperty_BypassEffect` (`0`=active, `1`=bypassed) | `AUAudioUnit.shouldBypassEffect` (`BOOL`) | `lv2:designation lv2:enabled` (**INVERTED**: `1`=active, `0`=bypassed!) | Canonical boolean `bypass` (`false`=active, `true`=bypassed); LV2 adapter inverts polarity (`1.0 - bypass`). |
| **Automation & Gestures** | Sample-accurate events + `GESTURE_BEGIN/END` in `process()`/`flush()` | Sample-accurate `IParamValueQueue` + `beginEdit`/`performEdit`/`endEdit` on UI thread | `ScheduleParameters` (immediate + **linear ramp**) + `AUEventListener` begin/end gesture | `AURenderEvent` (immediate + **linear ramp**) + `AUParameter.setValue:originator:atHostTime:eventType:` (`Touch`/`Release`) | `ControlPort` (**block-rate only**) or `Patch` over `Atom_Sequence` (sample-accurate); gestures via `LV2UI_Touch` | Process all parameter changes as a **sample-sorted event queue** per block, supporting both step and ramp targets, with explicit gesture begin/end hooks. |
| **Modulation (Mono & Poly)** | First-class non-destructive `CLAP_EVENT_PARAM_MOD` (global + per-`note_id`/key/ch/port) + `NOTE_END` | Partial: `INoteExpressionController` (fixed set + custom per-note IDs) | None (MPE channel-per-note or `StartNote` `NoteInstanceID` only) | MIDI 2.0 UMP per-note controllers | None standard | Model polyphonic modulation natively in Blood DSP voice architecture (CLAP-native); other formats simply leave modulation offsets at `0.0` (or map VST3 NoteExpression / MPE / MIDI 2.0 to the same per-voice modulation lanes!). |
| **MIDI 1.0 / 2.0 / MPE / Notes** | `CLAP_EVENT_NOTE_*`, `NOTE_EXPRESSION`, `MIDI`, `MIDI_SYSEX`, `MIDI2` (4-tuple PCKN) | `NoteOn`/`Off`, `PolyPressure`, `Data` (SysEx), **NO raw MIDI CC/PB/AT in** (must map via `IMidiMapping`/`IMidiMapping2`!); `LegacyMIDICCOut` out | `MusicDeviceMIDIEvent`, `SysEx`, `StartNote`/`StopNote`, `MusicDeviceMIDIEventList` (MIDI 2.0 UMP) | `AURenderEventMIDI`, `MIDISysEx`, `MIDIEventList` (MIDI 2.0 UMP) | `LV2_MIDI__MidiEvent` inside `LV2_Atom_Sequence` (raw MIDI 1.0 bytes) | Unified internal **Note/Expression Event** stream (CLAP-style `(note_id, ch, key, vel)` + per-note pitch/pressure/timbre/pan/gain + raw MIDI 1.0/2.0 fallback). VST3 adapter synthesizes hidden `IMidiMapping` CC/PB/AT params automatically. |
| **Audio Buses, Sidechain & Multi-Out** | N input/output buses; port 0 = main; dynamic changes `[!active]` + `rescan` | N input/output buses (`kMain`/`kAux`), `SpeakerArrangement` bitmasks, `activateBus` | `ElementCount` per scope + `AUChannelInfo` array + `AudioChannelLayout`; GarageBand drops aux buses | `AUAudioUnitBusArray` (`inputBusses`, `outputBusses`), `AVAudioChannelLayout` | Flat mono `AudioPort`s grouped via `pg:StereoGroup`, `pg:mainInput/Output`, `pg:sideChainOf` in TTL | Declarative **Bus Layout Descriptor** (`MainIn`, `MainOut`, `AuxIn`/`Sidechain`, `AuxOut[]`, supported channel configs, `supports_in_place`). Each adapter projects to native bus/port-group structures. |
| **Sample Format & In-Place** | Deinterleaved `f32` (mandatory) & optional `f64`; explicit `in_place_pair` | Deinterleaved `f32` & optional `f64`; host may alias buffers | Non-interleaved `Float32` `AudioBufferList` (in-place common) | Non-interleaved `Float32` `AudioBufferList`; `canProcessInPlace` | Deinterleaved `float*` per channel; in-place allowed unless `lv2:inPlaceBroken` | Core DSP processes deinterleaved `&[&[f32]]` / `&mut [&mut [f32]]` (optional `f64`), always in-place-safe by default. |
| **State & Presets** | Binary stream (`clap_istream`/`ostream`) + `state-context` + `preset-discovery` | Processor `IBStream` + Controller `IBStream` + `.vstpreset` | `CFDictionaryRef` plist (`ClassInfo`) + `AUPreset` factory presets | `NSDictionary` (`fullState`) + `AUAudioUnitPreset` user/factory presets | Typed URID key-value store (`LV2_State_Interface`) + `mapPath`/`makePath` + `.ttl` preset bundles | Versioned, portable binary/structured **State Serializer** (explicit schema version + parameter map + custom chunks); wrapped in stream (CLAP/VST3), `CFData`/`NSData` blob inside plist (AUv2/AUv3), or `atom:Chunk` property (LV2). |
| **Latency & Tail** | `latency.get()` (samples, change only via `request_restart()` -> `activate()`); `tail.get()` (samples, `>= INT32_MAX` infinite) | `getLatencySamples()` (change via `restartComponent(kLatencyChanged)`); `getTailSamples()` (`0xFFFFFFFF` infinite) | `Latency` & `TailTime` in **`Float64` seconds** (notify via property listener!) | `latency` & `tailTime` in **`NSTimeInterval` seconds** (KVO-observable) | `lv2:OutputPort` `ControlPort` with `lv2:designation lv2:latency` (frames, updated even in `run(0)`); no standard tail port | Canonical `latency_samples: u32` & `tail_samples: u32` (`u32::MAX` = infinite); AU adapters divide by `sample_rate`; LV2 adapter writes latency output control port on every `run()`. |
| **GUI Parenting, HiDPI & Resizing** | `NSView*`/`UIView*` (logical), `HWND`/`X11` (physical), `Wayland` (floating); `set_scale`, `adjust_size`/`set_size`/`request_resize` | `NSView*` (logical), `HWND`/`X11` (physical), `Wayland` (3.8.0 preview); `setContentScaleFactor`, `checkSizeConstraint`/`onSize`/`IPlugFrame::resizeView` | `AUCocoaUIBase` -> `NSView*` (logical); host observes `NSViewFrameDidChangeNotification` | `AUViewController` (`NSViewController`/`UIViewController`, logical); `AUAudioUnitViewConfiguration` | `ui:CocoaUI` (`NSView*`), `ui:WindowsUI` (`HWND`), `ui:X11UI` (`Window`); `ui:parent`, `ui:scaleFactor`, `LV2UI_Resize`, `LV2UI_Idle_Interface` | Unified native child-view handle abstraction (`CocoaView`, `UIKitView`, `Win32Hwnd`, `X11Window`) with logical size + scale factor, bidirectional resize constraints, and host-driven/fallback timer ticks (30–60 Hz). |
| **Thread Safety & Background Work** | Explicit `[main-thread]`, `[audio-thread]`, `[thread-safe]`; `request_callback`, `thread-pool` | Processor RT vs Controller UI; `IRunLoop` on Linux | `Render`/`ScheduleParameters` RT; no formal worker API | `AUInternalRenderBlock` (`CA_REALTIME_API`); no Swift on RT | Formal Discovery / Instantiation / Audio / State-Save classes + **`LV2_Worker`** (sync during offline!) | Compiler-enforced RT-pure `process()` (see `@blood-lang` & `@gui-and-rt`); all audio↔UI comms via lock-free SPSC queues/atomics; background tasks via pluggable executor (uses LV2 Worker on LV2, plugin thread pool elsewhere). |

### 6.2 Grand Strategy Evaluation: Strategy A vs. Strategy B (Updated for Blood `0.0.25` ABI)

We evaluate the two primary architectures for **Blood DSP** specifically against the empirically verified capabilities and gaps of **Blood `0.0.25`** (see `02-blood-language-capabilities.md` / board `#8`):

- **Strategy A — CLAP-Native Core + `clap-wrapper` (VST3, AUv2, AUv3, Standalone) + Direct LV2 Adapter**
  - Blood DSP implements a first-class **CLAP 1.2.11** core plus a tiny ~25-LOC C entry shim (`clap_entry_shim.c` — **required** in Blood `0.0.25` because `@export const` cannot export a struct data symbol `const clap_plugin_entry_t clap_entry`), plus a direct **LV2 1.18** adapter + automatic `.ttl` generator.
  - VST3, AUv2, AUv3 (macOS + iOS), and Standalone targets are produced via `free-audio/clap-wrapper` (MIT, v0.14.0) alongside Steinberg's MIT `vst3sdk` and Apple's Apache-2.0 `AudioUnitSDK`.
  - **Blood `0.0.25` Linkage Constraint**: `blood build --emit staticlib` currently works **only on Apple `arm64` and Linux ELF (`x64`/`arm64`)** and is **refused on `macos-x64` and `windows-x64`**. Therefore:
    - On **Apple `arm64`** (including **iOS AUv3 `.appex`**, which mandates static linking!) and **Linux**, `clap-wrapper` statically links `libblood_plugin.a` (`STATICALLY_LINKED_CLAP_ENTRY=1`) cleanly.
    - On **`macos-x64`** (needed for universal2 fat bundles) and **`windows-x64`**, `clap-wrapper` cannot statically link a Blood `.a`/`.lib` until upstream Blood adds `staticlib` support for those targets — instead, `clap-wrapper` must dynamically load/link a sibling Blood `cdylib` (`@loader_path/lib<plugin>_core.dylib` inside macOS bundles, or sibling DLL inside Windows `.vst3` directory bundles; note single-file Windows `.clap` needs either a loader shim finding a companion DLL or upstream Windows `staticlib`!).
- **Strategy B — Unified Internal Blood/C-ABI Descriptor + Direct Format Adapters for All 4 (CLAP, VST3, AUv2/AUv3, LV2) + Standalone**
  - Blood DSP defines its own canonical internal descriptor/vtable (similar to `CPLUG`'s `cplug.h` / `NIH-plug`'s `Plugin` trait) and implements dedicated thin adapters directly against CLAP C headers (`clap_entry_shim.c`), `steinbergmedia/vst3_c_api` (BSD-3-Clause), Apple's pure-C AUv2 dispatch + Obj-C `AUCocoaUIBase`/AUv3, LV2 C headers + `.ttl` generator, and a `miniaudio`/native Standalone runner.
  - **Surprising Blood `0.0.25` Advantage for Direct Adapters**: Because **VST3 (`GetPluginFactory`)**, **AUv2 (`AudioComponentFactoryFunction`)**, and **LV2 (`lv2_descriptor`/`lv2ui_descriptor`)** all use **function-symbol entry points** rather than exported data structs (unlike CLAP's `clap_entry`), a single Blood `cdylib` (~122–132 KB, ~260 KB universal2!) can export LV2/AUv2/Unix-VST3 entry points directly (or link a tiny C99 shim for Win32 `__stdcall`, FTZ/DAZ bracketing, and `clap_entry`) with **zero C++ SDK dependencies**!

| Evaluation Criterion | Strategy A: CLAP-Native + `clap-wrapper` + Direct LV2 | Strategy B: Unified Internal ABI + 4 Direct Adapters |
| :--- | :--- | :--- |
| **Initial Engineering & Maintenance Cost** | **Low** (~1,500–2,500 LOC in Blood DSP: CLAP export + 25-LOC C `clap_entry` shim + LV2 adapter + TTL generator). Free upstream maintenance for VST3/AUv2/AUv3 DAW quirks from Bitwig/u-he/Surge/free-audio maintainers. | **High** (~6,000–10,000+ LOC across 5 format shims: CLAP ~35 KB, AUv2 ~65 KB, VST3 ~115 KB + 222 KB header, AUv3 Obj-C ~40 KB, LV2 ~50 KB + TTL gen). Every DAW quirk (Logic state/sidechain/multi-out, Ableton MIDI routing, FL Studio ParamIDs, Cubase bus negotiation) must be maintained in-house. |
| **Toolchain & Blood `0.0.25` Compatibility** | **Mixed**: Requires C++20 + CMake + `vst3sdk` + `AudioUnitSDK` (+ `-G Xcode` for AUv3). Static linking works today on **Apple `arm64` & Linux**, but **`macos-x64` & `windows-x64` require dynamic sibling-`cdylib` loading** until Blood adds `staticlib` there. | **Pure / Lean**: C99 (+ minimal Obj-C on macOS) or direct Blood `cdylib` (`~122 KB` per arch, `260 KB` universal2!). Works across **all 4 platforms** (`macos-arm64`, `macos-x64`, `linux`, `windows-x64`) today using `--emit cdylib` + sibling or C99-shim packaging (still needs Xcode for AUv3 `.appex` signing). |
| **Binary Footprint** | **Moderate (+0.5–1.5 MB per wrapped target)**: Pulls in C++ STL, `vst3_public_sdk` (`SingleComponentEffect`), `AudioUnitSDK`, and `clap-wrapper` proxy layer. | **Minimal (~150–300 KB total per plugin!)**: Blood `cdylib` is only `~122 KB` (links only `libSystem` on macOS!), and CPLUG proves format shims add only tens of kilobytes with zero C++ runtime bloat. |
| **DAW Compatibility (Day 1)** | **Very High**: `clap-wrapper` v0.14.0 is battle-tested in production (Surge XT, Six Sines, Odin 2) in Logic, Ableton, Cubase, Studio One, REAPER, FL Studio, Bitwig, and iOS AUv3 hosts (`auval` + VST3 `validator` in CI), with `clapwrapper/{vst3,auv2}.h` extensions for CIDs/FourCCs/Logic param order. | **Medium initially, Highest long-term**: Passing `auval -strict -real-time-safety`, `pluginval` level 10, Cubase, and Logic across all Helge plugin archetypes (`0->2`, `0->12`, `4->2`, `0->0` MIDI-only, `2->2`/`1->1` infinite-tail) requires rigorous testing; direct ownership gives total bug-fix control. |
| **Licensing** | **100% Permissive**: CLAP (MIT) + `clap-wrapper` (MIT) + VST3 SDK 3.8+ (MIT) + `AudioUnitSDK` (Apache-2.0) + LV2 (ISC). Zero GPL, zero commercial SDK fees. | **100% Permissive**: CLAP (MIT) + `vst3_c_api` (BSD-3-Clause) + Apple system headers + LV2 (ISC) + `miniaudio` (MIT-0/PD). Zero GPL, zero commercial SDK fees. |
| **Feature Fidelity** | **Excellent for CLAP/VST3/AUv2/AUv3**, with minor proxy gaps: double translation (Blood -> CLAP -> VST3/AU), no AUv2 offline rendering in `clap-wrapper` yet, VST3 note-effect host edge cases, and dynamic latency/tail translation quirks. Native CLAP gets 100% fidelity (poly mod, thread-pool, preset-discovery). | **100% Direct Fidelity Everywhere**: Zero double-translation; direct exposure of VST3 `IUnitInfo`/MIDI 2.0 `IMidiMapping2`/Wayland `IWaylandFrame`, native AUv2/AUv3 `AudioUnitParameterEvent` ramps & offline rendering, native `moduleinfo.json` generation, and custom Blood RT diagnostics. |
| **LV2 Support** | Still requires a **direct LV2 adapter + `.ttl` generator** (because `clap-wrapper` does not support LV2). | First-class peer alongside CLAP, VST3, AUv2, AUv3. |

### 6.3 Architectural Recommendation: Phased Hybrid ("CLAP-Superset Internal ABI, Pluggable Adapters")

**Do NOT couple Blood DSP's public user API to `clap-wrapper` internals.** Instead, design **Blood DSP's internal plugin trait and C-ABI descriptor (`blood_dsp_v1`) as a CLAP-superset model** (plain `f64` parameters + curve metadata, 31-bit stable IDs + LV2 symbols, declarative bus layouts covering `0->2`, `0->12`, `4->2` sidechain, `0->0` MIDI-only, and `1->1`/`2->2`, sample-accurate events + polyphonic modulation, RT-pure `process()`, versioned state, native child-view editor handle), and roll out format targets in **two clean phases**:

1. **Phase 1 (Fastest Path to Production All-4 Formats + iOS/Standalone — Strategy A)**:
   - Build the canonical **Blood DSP Core** + **Native CLAP 1.2.11 Exporter** (Blood vtables via `@c_symbol`/`CFn<F>` + tiny 25-LOC C `clap_entry_shim.c` that also brackets `process()` with an external FTZ/DAZ guard).
   - Integrate **`free-audio/clap-wrapper` v0.14.0** (using `clapwrapper/{vst3,auv2}.h` extensions for stable CIDs/FourCCs/Logic param ordering) to ship production-grade, `auval`/`validator`/`pluginval`-passing **VST3, AUv2, AUv3 (macOS + iOS), and Standalone** binaries immediately — using `--emit staticlib` on Apple `arm64`/Linux and dynamic sibling `cdylib` loading on `macos-x64`/Windows until Blood adds `staticlib` there.
   - Build a **Direct LV2 1.18 Adapter + Automatic `.ttl` Generator** directly over Blood DSP's canonical descriptor (validating automatically with `sord_validate` and `lv2lint`), since `clap-wrapper` does not cover LV2.
2. **Phase 2 (Zero-C++ / Zero-Wrapper Upgrade — Strategy B per format)**:
   - Because Blood DSP's internal plugin descriptor is format-agnostic, swap in direct C99/Blood adapters for **VST3** (via `steinbergmedia/vst3_c_api.h` + `moduleinfo.json` generator) and **AUv2** (via a CPLUG-style C99 dispatch shim + dynamically registered Obj-C `AUCocoaUIBase` class with per-plugin mangled name) whenever ultra-tiny `~260 KB` universal2 binaries, AUv2 offline rendering, native MIDI 2.0 `IMidiMapping2`, or a zero-C++ toolchain become priorities — without changing a single line of user plugin code!

### 6.4 Adapter Architecture Surface — Verified Against Blood `0.0.25` / `0.0.26` C-ABI (`@blood-lang` #8, #37)

Empirical testing on local **Blood `0.0.25`** ([02-blood-language-capabilities.md](./02-blood-language-capabilities.md), board `#8`) — and **re-verified unchanged on Blood `0.0.26`** (`#26b18274`, board `#37`, where `pkg/audio` is now strictly `caps: []` on native + `wasm32-unknown` and Clang 22 / `23.1.8+` is recommended over Clang `23.1.1`; see [02-blood-language-capabilities.md §9](./02-blood-language-capabilities.md#9-blood-0026-verified-delta-addendum)) — locks down **eight concrete ABI rules** that every Blood DSP format adapter must follow:

1. **Thin C Entry Shim Is Mandatory for CLAP (and Recommended for All Targets)**:
   - Blood `0.0.25` supports `@export` / `@c_fn` function exports and bidirectional C function pointers (`@c_symbol("...")` -> `std.ffi.CFn<F>` to populate `@repr(C)` vtables; `@indirect` inside `extern service` to call host C vtables like `in_events->get`, `out_events->try_push`, `urid_map->map`).
   - **Blocker**: `@export const` only permits scalar `bool`/`int` literals (emitted as C `#define`, never as a linker data symbol), and `--emit cdylib` hides non-`@export` symbols from bundled `Ffi.c_sources`. Thus CLAP's `CLAP_EXPORT extern const clap_plugin_entry_t clap_entry;` **must** live in a ~25-LOC C shim forwarding into Blood `@export` functions. By contrast, function-entry formats (`lv2_descriptor`, `AudioComponentFactoryFunction`, `GetPluginFactory`) *can* be exported directly by Blood, though a tiny C shim is still strictly beneficial for rules #2 and #3 below!
2. **CRITICAL — Bracket FTZ/DAZ Outside Blood `process()` in the C Shim**:
   - Calling C `fpcr`/`mxcsr` enter/leave intrinsics from *inside* a Blood function allows LLVM to sink pure `fmul` instructions past `leave()`. Every format adapter (CLAP `process`, VST3 `process`, AUv2 `Render`, AUv3 `internalRenderBlock`, LV2 `run`) **must** set/restore hardware FTZ/DAZ (`FPCR.FZ` on ARM64, `MXCSR` FTZ/DAZ on x86_64) **in the outer C/Obj-C shim immediately around the Blood `process()` call** (supplemented by `pkg/audio`'s `DENORM_BIAS` where needed).
3. **CRITICAL — Handle In-Place Buffer Aliasing (`in == out`) Before Passing Slices to Blood**:
   - In Blood `0.0.25`, passing aliased buffers to an `@export` function taking `(in: [f32], mut out: [f32])` **traps with `assertion_failed`**! Yet CLAP (`in_place_pair`), VST3, AUv2/AUv3 (`canProcessInPlace`), and LV2 (unless `lv2:inPlaceBroken`) routinely pass `in[ch] == out[ch]`.
   - **Mandatory Adapter Pattern**: Cross the FFI boundary using raw `Ptr`/`MutPtr` (`*const f32`, `*mut f32`), or check channel pointer equality in the adapter and dispatch in-place channels to a single `mut [f32]` Blood entry point (mirroring Clack's `ChannelPair` pattern).
4. **Unique `--rt-prefix <plugin_slug>` Per Plugin Build (Multi-Plugin DAW Safety)**:
   - `blood build --emit cdylib --emit-header out.h --rt-prefix <name>` exports only `@export`/`@c_fn` symbols plus 5 `<prefix>_*` runtime hooks (`~122–132 KB`, linking only `libSystem` on macOS). Passing a unique `--rt-prefix` per plugin guarantees that loading 10 different Blood DSP plugins simultaneously in the same DAW process never causes dynamic-linker symbol collisions (analogous to macOS Obj-C class-name mangling for `AUCocoaUIBase`).
5. **Staticlib vs. Cdylib Matrix Across Targets**:
   - `--emit staticlib` is verified on **Apple `arm64`** (enabling single-binary `.clap` and **iOS AUv3 `.appex`**, where `dlopen` is forbidden) and **Linux ELF (`x64`/`arm64`)**, but is **refused on `macos-x64` and `windows-x64`** in Blood `0.0.25`.
   - Until upstream Blood enables `staticlib` on `macos-x64` and `windows-x64`, universal2 macOS bundles and Windows `.vst3`/`.lv2` bundles package the tiny C entry/wrapper binary alongside the Blood `cdylib` inside the bundle directory (`@loader_path/` on macOS; sibling DLL inside `Contents/x86_64-win/` on Windows).
6. **Foreign DAW Threads, Trap Firewall & Handle Storage**:
   - Empirically verified safe in Blood `0.0.25`: foreign OS audio `pthread`s, concurrent multi-instance execution, and repeated `dlopen`/`dlclose`/re-`dlopen` cycles (DAW scanning).
   - Blood's `setjmp` FFI trap firewall catches traps safely (returning `0` + `blood_last_trap_code()`, preventing DAW crashes); hot-path RT entry points can opt into `@c_fn(..., signal_safe: true)` to eliminate `setjmp` overhead once verified trap-free via `@budget(max_heap_allocs: 0)` and `auval -real-time-safety`.
   - Store plugin instances as a raw `Box<PluginInstance>` pointer (`void*` in `clap_plugin.plugin_data`, `LV2_Handle`, AU/VST3 instance structs) rather than `std.hot::try_with_box_mut` (which copies `T` by value onto the stack and recomputes BLAKE3).
7. **Deployment Targets & CPU Baselines**:
   - Blood `0.0.25` enforces a **macOS deployment floor of `14.4`** (`MACOSX_DEPLOYMENT_TARGET=14.4`; default `15.0`, older values like `11.0` are silently clamped to `15.0`) — record this explicitly in `.clap`/`.vst3`/`.component` `Info.plist` (`LSMinimumSystemVersion`).
   - On x86-64, Blood defaults to `x86-64-v3` (AVX2); release builds targeting broader studio hardware **must** pass `BLOOD_CPU=generic` (or ship explicit SIMD dispatch).
8. **GUI Embedding Alignment (`pkg/ui`)**:
   - Because Blood's built-in `pkg/ui` desktop `WindowHost` owns `NSApp`/runloops and cannot embed into a DAW's `NSView*`/`HWND`/`X11 Window`, format GUI adapters (`clap.gui`, VST3 `IPlugView`, AUv2 `AUCocoaUIBase`, AUv3 `AUViewController`, LV2 `ui:*`) will host a thin native child-view renderer shim consuming `pkg/ui`'s decoupled `ui.Scene` `FrameBuffers` (`QuadInst`, `TriInst`, `StrokeInst`, `TextRun`, `ClipRect`) driven by pushed `HostEvent`s and host timers (`clap.timer-support`, VST3 `IRunLoop`, `LV2UI_Idle_Interface`, `CVDisplayLink`).

---

## 7. Primary Source References

- **CLAP (`1.2.11`)**: `https://github.com/free-audio/clap` — `LICENSE` (MIT), `include/clap/{version,entry,plugin,host,process,events,audio-buffer,stream,plugin-features}.h`, `include/clap/factory/{plugin-factory,preset-discovery}.h`, `include/clap/ext/{audio-ports,note-ports,params,state,state-context,gui,timer-support,posix-fd-support,latency,tail,voice-info,note-name,render,thread-pool,thread-check,preset-load,track-info}.h`, `include/clap/ext/draft/tuning.h`.
- **CLAP Validator & Wrapper**: `https://github.com/free-audio/clap-validator`, `https://github.com/free-audio/clap-wrapper` (v0.14.0, `LICENSE` [MIT], `README.md`, `docs/ios.md`, `src/wrapas{vst3,auv2,auv3,standalone}.*`, `include/clapwrapper/{vst3,auv2}.h`).
- **Steinberg VST 3 SDK (`v3.8.0_build_66` / `v3.8.1_build_84`)**: `https://github.com/steinbergmedia/vst3sdk` (`LICENSE.txt` [MIT], `README.md` §700), `vst3_pluginterfaces` (`LICENSE.txt` [MIT], `base/{funknown,ipluginbase}.h`, `gui/{iplugview,iplugviewcontentscalesupport,iwaylandframe}.h`, `vst/{ivstcomponent,ivstaudioprocessor,ivsteditcontroller,ivstunits,ivstparameterchanges,ivstevents,ivstmessage,ivstmidicontrollers,ivstmidimapping2}.h`), `vst3_public_sdk` (`LICENSE.txt` [MIT], `source/vst/vstsinglecomponenteffect.h`, `source/vst/moduleinfo/moduleinfo.h`, `source/main/{macmain,linuxmain,dllmain}.cpp`), `vst3_c_api` (`LICENSE.txt` [BSD-3-Clause], `vst3_c_api.h`), `vst3_dev_portal` (`Plugin+Format.md`, `Plugin+Locations.md`, `ModuleInfo-JSON.md`, `Validator.md`, `FAQ/Communication.md`).
- **Open VST3/Multi-Format C/Rust References**: `https://github.com/Tremus/CPLUG` (`src/cplug_{vst3,auv2,clap}.c`, `src/vst3_c_api.h`), `https://github.com/DISTRHO/DPF` (`travesty` ISC VST3 headers, `lv2_ttl_generator`), `https://github.com/coupler-rs/vst3-rs`, `https://github.com/Tracktion/pluginval`.
- **Apple Audio Units (AUv2 & AUv3)**: macOS `26.2` SDK (`/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk/System/Library/Frameworks/{AudioToolbox,CoreAudioKit}.framework/Headers/`), `auval 1.10.0`, and `https://github.com/apple/AudioUnitSDK` (`LICENSE.txt` [Apache-2.0]).
- **LV2 (`1.18.10`)**: `https://lv2plug.in/` (FHS specification), local LV2 `1.18.10` headers and ontologies (`/opt/homebrew/include/lv2/{core/lv2,urid/urid,atom/atom,options/options,buf-size/buf-size,worker/worker,state/state,time/time,resize-port/resize-port,parameters/parameters,patch/patch,port-groups/port-groups,midi/midi,ui/ui}.h`, `core.lv2/{lv2core.ttl,lv2core.meta.ttl}` — SPDX `ISC`), `sord_validate`, `lv2lint`, `jalv`.
- **Sibling Research Cross-References**: [01-local-plugins-audit.md](./01-local-plugins-audit.md), [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [03-plugin-frameworks-and-dsp-libs.md](./03-plugin-frameworks-and-dsp-libs.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), [06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md).
