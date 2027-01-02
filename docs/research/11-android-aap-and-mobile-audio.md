# Android Audio Plugins (AAP), Oboe/AAudio & Mobile Audio Feasibility for Blood DSP

> **Scope & Evidence Standard:** Primary-source technical evaluation and hands-on toolchain feasibility study for GitHub issue [#27](https://github.com/HelgeSverre/blood-dsp/issues/27) (*Android audio plugin target: AAP adapter & NDK `aarch64-linux-android` build path*). Every claim is tagged as **Empirically Verified** (compiled with local `blood 0.0.28` + Android NDK r28c/r27b and inspected with `llvm-readelf` / `llvm-nm` / `llvm-objdump`), **Primary Source** (cited verbatim from upstream `atsushieno/aap-core` `v0.13.0`, `google/oboe` `1.11.2`, and local Android NDK r28c sysroot headers), or **Ecosystem Audit** (cross-checked against upstream host lists and commercial DAW documentation).
>
> **Research Date:** January 2, 2027 | **Toolchain Verified:** `blood 0.0.28` (`#43475fb3`, store vintage `#b6a0044a`), Android NDK `28.2.13676358` (r28c, Clang 19.0.1) & `27.1.12297006` (r27b, Clang 18.0.2)
>
> **Companion Reports:** [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md)

---

## Executive Summary & Decision

**Recommendation: Postpone shipping a production Android AAP adapter (`shims/aap/` and CLI Android plugin packaging) until concrete ecosystem and stability triggers are met. Keep this report as the verified architectural blueprint for when Android becomes high-leverage.**

### Headline Findings

1. **Blood `0.0.28` ALREADY cross-compiles pure-Blood DSP + Canvas2D plugins to Android `arm64-v8a` `.so` (`cdylib`) cleanly with zero code changes (Empirically Verified):**
   - `blood build <entry> --release --target android-arm64 --emit cdylib` compiles `gain_entry` (**202 KB**), `vitriol_entry` (**269 KB**, full 4× oversampled diode-ladder synth + Canvas2D UI), and `bloody_entry` (**399 KB**, multi-FX + Canvas2D UI) cleanly on both **NDK r28c** and **NDK r27b**.
   - Produced ELF64 AArch64 shared objects link **only `libc.so` and `libdl.so`**, emit vectorized ARM64 NEON code, pass **16 KB ELF page alignment (`Align 0x4000`)** out of the box (compliant with Android 15+ / Google Play's 16 KB page mandate), and preserve the exact 64-bit `blood_dsp_v1.h` / `blood_dsp_ui_v1.h` ABI plus `blood_rt_guard.h` (`FPCR.FZ` `mrs`/`orr`/`msr`).
2. **Three Concrete Blood `0.0.28` Android Toolchain Gaps (Empirically Verified):**
   - **No `--emit staticlib` on Android:** Refused with `error: --staticlib is supported for arm64 Apple and Linux ELF targets only; 'aarch64-unknown-linux-android28' is not supported` (confirmed in `blood guide ffi`). Android adapters must dynamically link a sibling `lib<slug>_core.so` packaged in `jniLibs/arm64-v8a/` rather than statically linking `lib<slug>_core.a` like iOS AUv3.
   - **No `x86_64-linux-android` target:** `x86_64-linux-android`, `x86_64-unknown-linux-android`, `x86_64-unknown-linux-android28`, and `android-x64` are all rejected (`error: unrecognized target`). Only `android-arm64` (`aarch64-unknown-linux-android28`, API 28 floor) is supported — compatible with Apple Silicon ARM64 AVDs (`arm64-v8a`) and physical Android devices, but unable to run on x86_64 Linux CI emulator runners without ARM64 runners.
   - **`BLOOD_CC` Override Pitfall:** Blood auto-detects the NDK via `ANDROID_NDK_HOME` or `ANDROID_HOME` **only when `BLOOD_CC` is unset**. When `BLOOD_CC` points to host Homebrew `llvm@22` (Blood DSP's desktop default in `justfile`), `ld.lld` fails missing `crtbegin_so.o` and `libclang_rt.builtins.a`.
3. **Why AAP (`atsushieno/aap-core` `v0.13.0`) Is Not Worth Shipping Today (Primary Source):**
   - **Zero mainstream commercial DAW host adoption:** FL Studio Mobile, Steinberg Cubasis 3, Audio Evolution Mobile, n-Track Studio, BandLab, and Koala Sampler do **not** host AAP plugins — all use closed/proprietary internal ecosystems or direct vendor partnerships. Active AAP hosts are limited to small open-source projects (`uapmd` 51★, `greenhouse` 9★, experimental JUCE sample hosts).
   - **Pre-1.0 unstable API/ABI:** `atsushieno/aap-core` (`v0.13.0`, Dec 25, 2026, MIT, 158★) explicitly warns in `README.md` and `docs/DEVELOPERS.md`: *"We don't really treat our API as stable until AAP 1.0 Stable is released."* Service intent discovery (`AudioPluginService.V4`) broke `< 0.11.0` plugins.
   - **Structural RT-safety ceiling (Binder IPC):** Android's sandbox forces out-of-process `AudioPluginService` execution via synchronous `NdkBinder` transactions per audio block without guaranteed real-time priority inheritance. Upstream `docs/design/REALTIME_SAFETY.md` explicitly notes *"in theory impossible to get AAP to process audio in truly realtime manner"* and marks RT-safe audio processing as unsupported (`-`) in its status matrix.
   - **Upstream headers are NOT valid ISO C11 (Empirically Verified):** Compiling `aap-core/include/aap/android-audio-plugin.h` + `ext/{midi,parameters,state,presets}.h` with NDK r28c `clang -std=c11` fails on C++11 `{0}` member initializers inside `extern "C"`, missing `struct`/`enum` tags, `[[clang::annotate]]` macros, and file-scope `const` definitions; they compile cleanly only as **C++17+** (`clang++ -std=c++17`).
4. **Standalone Android Apps (Oboe + AAudio + AMidi) Are Already Viable Today:**
   - Unlike AAP, an in-process standalone Android app (e.g., standalone synth or USB-C hardware editor like JT-4000) avoids Binder IPC completely, gets **AAudio MMAP Exclusive** low-latency audio via **Oboe `1.11.2`**, **ADPF (`APerformanceHintManager`)** audio workgroups, native **AMidi MIDI 2.0 UMP** (API 33+/35+), and links `lib<slug>_core.so` directly from Blood `0.0.28` today.

---

## 1. Hands-On Blood `0.0.28` + Android NDK Toolchain Probe

All probes below were executed on macOS (Apple Silicon) against Blood `0.0.28` (`#43475fb3`) using unmodified Blood DSP example entry packages (`examples/gain_entry`, `examples/vitriol_entry`, `examples/bloody_entry`) into temporary scratch outputs in `/tmp/` (deleted afterward; no emulator left running).

### 1.1 Blood `0.0.28` Target & Emit Matrix (Empirically Verified)

Running `blood build --target bogus-target-triple` reports Blood `0.0.28`'s exact target list:

```text
supported: macos-arm64, macos-x64, linux-x64, linux-arm64, windows-x64, windows-arm64,
           wasm32-unknown, wasm32-wasi, ios-arm64, ios-sim-arm64, maccatalyst-arm64,
           tvos-arm64, tvos-sim-arm64, visionos-arm64, visionos-sim-arm64,
           watchos-arm64, watchos-sim-arm64, android-arm64
           (or an LLVM triple such as x86_64-unknown-linux-musl)
```

| Probe | Target | `--emit` | Compiler / Env | Result | Exact Behavior / Artifact |
|---|---|---|---|---|---|
| 1 | `android-arm64` | `staticlib` | Host `llvm@22` or NDK r28c | **Refused** | `error: --staticlib is supported for arm64 Apple and Linux ELF targets only; 'aarch64-unknown-linux-android28' is not supported` |
| 2 | `aarch64-linux-android` | `staticlib` | NDK r28c `aarch64-linux-android29-clang` | **Refused** | Resolves to `aarch64-unknown-linux-android28`; same staticlib refusal |
| 3 | `android-arm64` | `cdylib` | `BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang` (with or without `ANDROID_NDK_HOME`) | **Link Failed** | `BLOOD_CC` overrides `ANDROID_NDK_HOME`; `ld.lld` cannot find `crtbegin_so.o` or `libclang_rt.builtins.a` |
| 4 | `android-arm64` | `cdylib` | `env -u BLOOD_CC ANDROID_NDK_HOME=$NDK28` | **Pass** | Auto-detects NDK r28c Clang -> `202 KB` (`206,840 B`) ELF64 AArch64 `.so` |
| 5 | `android-arm64` | `cdylib` | `env -u BLOOD_CC ANDROID_HOME=$SDK` | **Pass** | Auto-detects NDK under `$ANDROID_HOME/ndk/` -> `202 KB` `.so` |
| 6 | `android-arm64` | `cdylib` | `BLOOD_CC=$NDK28/.../aarch64-linux-android28-clang` | **Pass** | `libgain_ndkcc.so`: `202 KB`, 16 KB aligned, `DT_NEEDED: [libdl.so, libc.so]` |
| 7 | `android-arm64` | `cdylib` | `BLOOD_CC=$NDK27/.../aarch64-linux-android28-clang` | **Pass** | `libgain_ndk27.so`: `215 KB` (NDK r27b Clang 18.0.2), 16 KB aligned |
| 8 | `aarch64-linux-android34` | `cdylib` | `BLOOD_CC=$NDK28/.../aarch64-linux-android34-clang` | **Pass** | Explicit API-level triple accepted -> `202 KB` `.so` |
| 9 | `android-arm64` | `cdylib` | `BLOOD_CPU=generic` + `ANDROID_NDK_HOME=$NDK28` | **Pass** | `202 KB` `.so` (safe baseline ARMv8-A without host-specific ISA features) |
| 10 | `x86_64-linux-android` / `x86_64-unknown-linux-android` / `x86_64-unknown-linux-android28` / `android-x64` | `cdylib` or `staticlib` | NDK r28c `x86_64-linux-android28-clang` | **Refused** | `error: unrecognized target '...'` on all four variants |
| 11 | `android-arm64` | `cdylib` | `vitriol_entry` (DSP + Canvas2D UI) | **Pass** | `269 KB` `.so`, zero code changes; exports all `blood_dsp_v1_*` + `blood_dsp_v1_gui_*` + `bloodvitriol_*` |
| 12 | `android-arm64` | `cdylib` | `bloody_entry` (multi-FX + Canvas2D UI) | **Pass** | `399 KB` `.so`, zero code changes; `DT_NEEDED: [libdl.so, libc.so]` |

### 1.2 ELF Inspection, 16 KB Page Alignment, NEON & FTZ Verification (Empirically Verified)

- **16 KB Page Size Compliance (Android 15+ / Google Play Nov 1, 2025 Requirement):**
  Inspecting every compiled `.so` with NDK r28c `llvm-readelf -l` confirmed all four `LOAD` segments already carry **`Align 0x4000`** (16,384 bytes) on both NDK r28c and NDK r27b, with non-executable `GNU_STACK` (`RW`):
  ```text
  Type           Offset   VirtAddr           PhysAddr           FileSiz  MemSiz   Flg Align
  LOAD           0x000000 0x0000000000000000 0x0000000000000000 0x009ce8 0x009ce8 R   0x4000
  LOAD           0x009d00 0x000000000000dd00 0x000000000000dd00 0x038620 0x038620 R E 0x4000
  LOAD           0x042320 0x000000000004a320 0x000000000004a320 0x000330 0x000ce0 RW  0x4000
  LOAD           0x042650 0x000000000004e650 0x000000000004e650 0x000340 0x0007f0 RW  0x4000
  GNU_STACK      0x000000 0x0000000000000000 0x0000000000000000 0x000000 0x000000 RW  0x0
  ```
  Android NDK r28+ defaults to 16 KB alignment (`-Wl,-z,max-page-size=16384`); any C/C++ shim compiled with NDK r27 or older must explicitly pass `-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384` ([Android Developers: Support 16 KB page sizes](https://developer.android.com/guide/practices/page-sizes)).
- **Minimal Dynamic Dependencies & Clean Symbol Visibility:**
  `llvm-readelf -d` shows only `NEEDED: [libdl.so]` and `[libc.so]` (no `libc++_shared.so`, no `libm.so` dependency leak, `BIND_NOW` enabled). `llvm-nm -D --defined-only` shows only the plugin's `@export` `blood_dsp_v1_*` entrypoints and the 5 `--rt-prefix`-namespaced trap/thread hooks (`<pfx>_thread_enter`, `<pfx>_thread_leave`, `<pfx>_last_trap_code`, `<pfx>_last_trap_msg`, `<pfx>_cdylib_last_trap`).
- **C-ABI Header & `BloodFtzGuard` Verification with NDK r28c Clang 19.0.1:**
  `--emit-header` on `android-arm64` produces identical 64-bit struct layouts matching `shims/include/blood_dsp_v1.h` (`BloodInstanceHandlesV1` 16 B, `BloodChannelPairConfigV1` 8 B, `BloodEventV1` 88 B, `BloodAudioBusPtrsV1` 48 B, `BloodStreamV1` 24 B). Compiling a C11 shim TU including `blood_dsp_v1.h`, `blood_dsp_ui_v1.h`, and `blood_rt_guard.h` with `aarch64-linux-android28-clang -std=c11 -O2 -Wall -Wextra -Werror` and linking against `libgain_ndkcc.so` succeeds with zero warnings, and `llvm-objdump -d` confirms exact AArch64 `FPCR.FZ` guarding around `blood_dsp_v1_process`:
  ```asm
  c: d53b4413  mrs x19, FPCR
  10: b2680268 orr x8, x19, #0x1000000    ; FPCR.FZ (bit 24)
  14: d51b4408 msr FPCR, x8
  18: 94000000 bl  <blood_dsp_v1_process> ; outer guard prevents LLVM fmul sinking
  1c: d51b4413 msr FPCR, x19
  ```
- **ARM64 NEON Codegen:** `llvm-objdump -d` on `libvitriol_android.so` confirms active AArch64 SIMD vector emission (`fsub`/`fmul`/`fadd v*.2d`, `dup`/`uzp1 v*.4s`).
- **Blood `0.0.28` Built-In `ui.android` Inspection:** `pkg.sig` in Blood `0.0.28` exposes `ui.android.Surface<Msg>` (wrapping `ui.ios.Surface<Msg>`) and `extern service ui.AndroidViewHost` (`blood_android_set_wake_delay`, `blood_android_set_frame_rate`), covering Android accessibility actions, IME follow/spans, and predictive back gestures. Just like desktop `pkg/ui`, it requires `WindowHost` / `AndroidViewHost` FFI authority and stays quarantined from `caps: []` Blood DSP plugin crates.

### 1.3 Local Developer Environment Audit (Jan 2027)

| Component | Local Status | Exact Path / Version |
|---|---|---|
| Android SDK | Installed (`ANDROID_HOME` not exported in shell) | `/Users/helge/Library/Android/sdk` |
| Android NDK | 2 versions installed (Darwin `darwin-x86_64` prebuilt) | `28.2.13676358` (r28c, Clang 19.0.1), `27.1.12297006` (r27b, Clang 18.0.2) |
| SDK Platforms & Build-Tools | Installed | Platforms `android-31`..`37.2`; build-tools `34.0.0`, `35.0.0`, `35.0.1`, `36.0.0`; CMake `3.22.1` |
| Emulator & System Images | Installed; **0 AVDs configured** | `emulator` `37.3.10.0`; images `android-35/default/arm64-v8a` (GPU), `android-37.0/google_apis_playstore` |
| `adb` / Java / Gradle | Installed | `adb` (`/opt/homebrew/bin/adb`), OpenJDK `23.0.1`, `gradle` (`/opt/homebrew/bin/gradle`) |
| `android` CLI / Device Hub | Not installed / not running | `android` binary not in `PATH`; no Device Hub sidecar log |

---

## 2. Android Audio Plugin (AAP) Deep Dive (`atsushieno/aap-core` `v0.13.0`)

Verified directly from [`atsushieno/aap-core`](https://github.com/atsushieno/aap-core) (`v0.13.0`, published Dec 25, 2026, MIT license, 158 stars).

### 2.1 Process Model, Discovery & IPC Architecture

Android's application sandbox prevents a DAW APK from calling `dlopen()` on native `.so` libraries packaged inside another third-party APK. AAP therefore adopts an **out-of-process service architecture** analogous to iOS AUv3 extensions, but without first-party OS hosting support:

```mermaid
flowchart LR
    subgraph HostAPK["DAW / Host APK Process"]
        PM["PackageManager.queryIntentServices\nAudioPluginService.V4\nloadXmlMetaData(aap_metadata.xml)"]
        Oboe["Oboe / AAudio Callback\n(RT Audio Thread)"]
        HostClient["aap::PluginClient\nRemotePluginInstance::process()"]
        HostUI["Host SurfaceView\n(AudioPluginSurfaceControlClient)"]
    end

    subgraph IPC["Android Cross-Process Boundary"]
        Ashmem["ASharedMemory (ashmem)\nAudio + MIDI2 UMP Port Buffers"]
        Binder["NdkBinder Synchronous IPC\nAudioPluginInterface.aidl (API 29+)"]
        SCVH["SurfaceControlViewHost\nSurfacePackage + Messenger (API 30+)"]
    end

    subgraph PluginAPK["Plugin APK Process (AudioPluginService)"]
        Service["org.androidaudioplugin.AudioPluginService\nlibandroidaudioplugin.so"]
        Factory["GetAndroidAudioPluginFactory()\nAndroidAudioPlugin::process()"]
        BloodCore["lib<slug>_core.so\nblood_dsp_v1_process()"]
        PluginUI["AudioPluginViewService\nAudioPluginViewFactory -> View"]
    end

    PM -. "Zero-process scan" .-> PluginAPK
    Oboe --> HostClient
    HostClient <-- "Shared float[] + UMP" --> Ashmem
    HostClient -- "Sync Binder transact()" --> Binder
    Binder --> Service
    Service --> Factory
    Factory --> BloodCore
    HostUI <-- "Remote Surface + Touch" --> SCVH
    SCVH --> PluginUI
```

- **Discovery (`AndroidManifest.xml` + `res/xml/aap_metadata.xml`):**
  Plugin APKs export `<service android:name="org.androidaudioplugin.AudioPluginService">` with intent action `org.androidaudioplugin.AudioPluginService.V4` and `<meta-data android:name="org.androidaudioplugin.AudioPluginService.V4#Plugins" android:resource="@xml/aap_metadata" />`. Hosts read `aap_metadata.xml` via `PackageItemInfo.loadXmlMetaData()` without launching the plugin process (which is why AAP uses Android binary-compiled XML rather than JSON; `docs/design/OVERVIEW.md`).
- **Minimum API Levels:**
  - **API 29 (Android 10):** Hard floor for `NdkBinder` (`libbinder_ndk.so`) and `ASharedMemory` (direct `/dev/ashmem` access prohibited on API 29+).
  - **API 30 (Android 11):** Hard floor for embedded native UI via `SurfaceControlViewHost`.
  - **API 35 (Android 15):** Required for virtual inter-app MIDI 2.0 via `MidiUmpDeviceService` (API 23+ for legacy `MidiDeviceService`).

### 2.2 Core Plugin ABI & Extensions (`AAPXS`)

From `include/aap/android-audio-plugin.h` and `include/aap/ext/*.h` (`v0.13.0`):

| Surface | Primary Symbol / URI | Mapping to `blood_dsp_v1` | Notes / Caveats |
|---|---|---|---|
| Entrypoint | `AndroidAudioPluginFactory* GetAndroidAudioPluginFactory()` | `blood_dsp_v1_module_init` / `create` / `destroy` | Optional `entrypoint` attr in `aap_metadata.xml` |
| Lifecycle | `prepare(plugin, sr, buf)`, `activate`, `process(plugin, buf, frames, timeoutNs)`, `deactivate` | `activate`, `process`, `deactivate` | `aap_buffer_t` exposes flattened ports or optional multi-bus `get_audio_channels`/`get_event_buffer` |
| Parameters | `urn://androidaudioplugin.org/extensions/parameters/v4` | `blood_dsp_v1_param_*` | `int16_t stable_id` restricted to **`0..16383`** (14-bit NRPN/ACC compatibility — narrower than Blood DSP's 31-bit `ParamID`!) |
| MIDI 2.0 / Events | `urn://androidaudioplugin.org/extensions/midi2/v3` | `BloodEventV1` (`BLOOD_EVT_MIDI2_UMP`) | Native UMP buffer (`AAPMidiBufferHeader`, 8 KiB default); parameter updates arrive as UMP SysEx8 (`5g 0F 00 7E 7F 00 00 ch ...`) or mapped CC/ACC |
| State | `urn://androidaudioplugin.org/extensions/state/v4` | `blood_dsp_v1_state_{save,load}` | `get_state_size` / `get_state` / `set_state` (`RT_UNSAFE`, serialized via Binder when inactive or async SysEx8 when active) |
| Presets | `urn://androidaudioplugin.org/extensions/presets/v4` | `BloodPresetMeta` | Read-only preset index (`get_preset_count`, `get_preset`, `set_preset_index`) |
| Latency / Tail | `.../latency/v1`, `.../tail/v1` | `blood_dsp_v1_{latency,tail}_samples` | `latency_in_samples` (`int32_t`); `tail_length_in_seconds` (`double`, `INFINITY` = unknown) |
| Offline | `.../offline-rendering/v2` | `blood_dsp_v1_set_render_mode` | `AAP_OFFLINE_RENDERING_MODE_{REALTIME,OFFLINE}`; must only be called while inactive |
| Buses | `include/aap/ext/buses.h` | `BloodAudioBusMeta` | Dynamic bus activation & channel count inspection via `aap_buffer_t` |
| GUI | `urn://androidaudioplugin.org/extensions/gui/v4` | `blood_dsp_v1_gui_*` | Header explicitly warns C struct is **not authoritative** for Android `SurfaceControlViewHost` (`AudioPluginViewService` Kotlin Messenger protocol) |

### 2.3 Confirmed Technical Pitfalls & Structural Constraints

1. **Upstream C Headers Fail ISO C11 Compilation (Empirically Verified):**
   Compiling upstream `aap-core` `v0.13.0` headers (`android-audio-plugin.h`, `plugin-meta-info.h`, `ext/{midi,parameters,state,presets}.h`) with NDK r28c `aarch64-linux-android28-clang -std=c11` fails immediately on:
   - Unqualified `enum` parameter types in `plugin-meta-info.h:24–25` (`aap_port_direction`, `aap_content_type` without `enum` keyword),
   - Self-referential typedefs inside `typedef struct aap_buffer_t { int32_t (*num_frames)(aap_buffer_t* self); ... } aap_buffer_t;` (`android-audio-plugin.h:36`),
   - C++11/C23 attribute macros `#define RT_SAFE [[clang::annotate("AAP_RT_SAFE")]]`,
   - File-scope `const int32_t AAP_MAX_PLUGIN_ID_SIZE = 1024;` (external linkage in C),
   - C++11 default member initializers `int32_t time_options{0};` (`ext/midi.h:18`) and `int32_t id{0};` (`ext/presets.h:61`) inside `extern "C"` blocks.
   The exact same file compiles with exit code `0` under `aarch64-linux-android28-clang++ -std=c++17`. Any future `shims/aap/` using upstream headers should therefore be a C++17 translation unit (matching `shims/auv3/*.mm`) rather than strict `-std=c11`.
2. **Real-Time Audio Ceiling Over Binder IPC (Primary Source):**
   In `v0.13.0`, `docs/realtime-processing.md` documents substantial RT improvements inside `libandroidaudioplugin`: lock-free 64-record queues, zero C++ heap allocations during `process()`, and an `eventfd`/`ppoll`-driven non-RT extension worker thread for async AAPXS SysEx8 replies. However, the cross-process audio call itself **still executes a synchronous `NdkBinder` transaction per block without guaranteed real-time priority inheritance** (`docs/realtime-processing.md`: *"Android Binder processing still uses its existing synchronous transaction... This change does not provide realtime priority inheritance through Binder."* and `docs/design/REALTIME_SAFETY.md`: *"it is in theory impossible to get AAP to process audio in truly realtime manner... We will be suffered from its mutex locks."*).
3. **API/ABI Churn & Packaging Overhead:**
   `aap-core/README.md` explicitly states the native and Kotlin APIs are unstable until AAP 1.0 Stable and advises developers to port via `aap-lv2` (MIT, 12★) or `aap-juce` (AGPL-3.0, 24★) rather than writing direct AAP plugins yet. Furthermore, each AAP plugin must be shipped as a full Gradle-built Android APK/AAB with Kotlin/Java `AudioPluginService` boilerplate and `androidaudioplugin.aar` Maven dependencies — a far heavier packaging surface than Blood DSP's zero-Gradle desktop/WASM bundles.

---

## 3. Android Native Audio Stack: Oboe, AAudio, ADPF & AMidi

For standalone Android apps (or future AAP host harnesses), Android's native NDK audio stack is mature and well-documented. All signatures and API levels below are verified directly against local Android NDK r28c (`28.2.13676358`) sysroot headers and [`google/oboe`](https://github.com/google/oboe) (`v1.11.2`, Nov 23, 2026, Apache-2.0, 4,153 stars).

### 3.1 AAudio & Oboe (`v1.11.2`)

- **Why Oboe over raw AAudio:** AAudio (`<aaudio/AAudio.h>`) was introduced in API 26 (Android 8.0), but API 26 shipped a `RefBase` close-crash bug, API 28–29 had MMAP headset-disconnect regressions, API 30 (`RQ1A`) returned `AAUDIO_ERROR_TIMEOUT` instead of `AAUDIO_ERROR_DISCONNECTED` on headset unplug, and Android 17 introduces stream rerouting on legacy paths (`oboe/docs/AndroidAudioHistory.md`, `v1.11.2` release notes). **Oboe `1.11.2`** wraps AAudio (API 27+) and OpenSL ES fallback with automatic device workarounds, lock-free AAudio data callbacks (restored in `1.11.2` after a `1.11.0` regression), and optional compile-time exclusion of FlowGraph (~50% smaller binary since `1.10.0`).
- **Low-Latency MMAP Path:** Request `PerformanceMode::LowLatency` + `SharingMode::Exclusive` (`AAUDIO_PERFORMANCE_MODE_LOW_LATENCY` + `AAUDIO_SHARING_MODE_EXCLUSIVE`), `Format::Float`, and query `AAudioStream_getFramesPerBurst()` to size the ring/double-buffer cleanly. When granted, MMAP writes directly into shared hardware DSP memory, bypassing AudioFlinger's mixer IPC.
- **Spatialization Control (API 32+):** Oboe `1.11.2` changed the default to `SpatializationBehavior::Auto` (for Android XR 2D panels). Pro-audio/DAW/synth apps should explicitly set `SpatializationBehavior::Never` (`AAudioStreamBuilder_setSpatializationBehavior(..., AAUDIO_SPATIALIZATION_BEHAVIOR_NEVER)`) to avoid OS head-tracking/binaural coloring of studio output.
- **Real-Time Rules on AAudio Callbacks:** Never attach the audio callback thread to `JavaVM` / `JNIEnv` (GC safepoints and Dalvik mutexes break RT deadlines). Call `BLOOD_RT_THREAD_ENTER()` once on thread init, wrap `blood_dsp_v1_process()` in `blood_ftz_enter()`/`blood_ftz_leave()`, and communicate with the UI thread via lock-free atomics/SPSC rings.

### 3.2 ADPF (`APerformanceHintManager`) & Audio Workgroups

On heterogeneous ARM64 big.LITTLE / DynamIQ mobile SoCs, audio glitches frequently stem from CPU frequency down-clocking or thread migration onto efficiency cores during low-average-load callbacks. Android's **ADPF (`<android/performance_hint.h>`)** is the Android counterpart to Apple's `os_workgroup_t` / Audio Workgroups:

| Android API Level | NDK C API (`<android/performance_hint.h>`) | Role in Real-Time Audio |
|---|---|---|
| **API 33 (Android 13)** | `APerformanceHint_getManager()`, `createSession()`, `updateTargetWorkDuration()`, `reportActualWorkDuration()` | Registers the audio callback thread (`gettid()`) with target buffer period (ns) and reports measured callback duration each cycle so the scheduler keeps clocks and core placement adequate. |
| **API 34 (Android 14)** | `APerformanceHint_setThreads(session, tids, count)` | Dynamically updates the thread group (main audio thread + parallel DSP worker threads) sharing the same deadline — closest Android analog to Apple Audio Workgroups. |
| **API 35 (Android 15)** | `AWorkDuration_*`, `APerformanceHint_reportActualWorkDuration2()`, `setPreferPowerEfficiency()` | Reports structured start timestamp + CPU/GPU/total durations; disables power-efficiency bias for pro-audio sessions. |
| **API 36 (Android 16)** | `APerformanceHint_notifyWorkloadIncrease()` / `notifyWorkloadSpike()` / `notifyWorkloadReset()` (wrapped by Oboe `1.10.0+` `AdpfWrapper`) | Proactive advance hint before sudden polyphony/voice/FX spikes (e.g., dense chord note-on), subject to per-app rate limiting. |

### 3.3 Native MIDI 1.0 & MIDI 2.0 UMP (`<amidi/AMidi.h>`)

Verified directly from NDK r28c `<amidi/AMidi.h>`:
- **API 29+:** Native C `AMidiDevice`, `AMidiInputPort`, `AMidiOutputPort` (`libamidi.so`) allow polling/sending MIDI directly on native threads without JNI callbacks on the RT path.
- **API 33 (Android 13):** Added native USB MIDI 2.0 UMP via `AMidiDevice_Protocol` (`AMIDI_DEVICE_PROTOCOL_UMP_USE_MIDI_CI = 0`, `UMP_MIDI_1_0_UP_TO_64_BITS = 1`, `UMP_MIDI_2_0`, `UMP_MIDI_2_0_AND_JRTS`), with 4-byte-aligned UMP packets mapping 1:1 onto Blood DSP's `BLOOD_EVT_MIDI2_UMP` (`packages/blood_dsp_midi`).
- **API 35 (Android 15):** Extended UMP to virtual inter-app MIDI (`MidiUmpDeviceService`), enabling standalone Blood DSP synths or hardware editors on Android 15+ to interoperate with other MIDI 2.0 apps without needing AAP at all.

---

## 4. Android UI Embedding & `BloodDrawCmdV1` Canvas2D Rendering Options

Blood DSP plugins emit a 22-opcode vector command list (`BloodDrawCmdV1` + `BloodPathSegV1` + UTF-8 text buffer, `shims/include/blood_dsp_ui_v1.h`), already rendered natively on macOS (CoreGraphics/Metal), Windows (Direct2D), Linux (Cairo), Web (HTML5 Canvas2D), and iOS/iPadOS (`shims/auv3/BloodAuv3View_iOS.mm`, UIKit + CoreGraphics + CoreText + dirty-rect diffing).

### 4.1 Hosting Context Comparison: Standalone vs. AAP Remote UI

| Embedding Mechanism | Min API | Where Plugin UI Runs | Pros | Known Risks / Limitations |
|---|---|---|---|---|
| **In-process `SurfaceView` / `View`** (Standalone Oboe app) | API 28 | Same process as DSP | Zero IPC latency, native touch/IME/gestures, direct shared-memory telemetry with `blood_dsp_v1_gui_*` | Standalone app only (not hosted inside third-party DAWs) |
| **AAP `SurfaceControlViewHost`** (`AudioPluginViewService`) | API 30 (Android 11) | Plugin APK process, composited into host `SurfaceView` | Crash isolation; supports native Android `View` / Jetpack Compose | **Cross-process IME / soft keyboard focus frequently breaks**; touch routing requires `InputTransferToken` IPC; host-side viewport negotiation lives in Kotlin `Messenger` protocol outside `ext/gui.h`; even JUCE 8.0 struggles on pure `View` embedding (`aap-core/docs/design/GUI.md`) |
| **AAP WebView** (`androidaudioplugin-ui-web`) | API 29 (Android 10) | **Host DAW process** via `ContentProvider` `web-ui.zip` | Broadest API coverage; reuses web UI assets | Cannot directly access plugin local files/state; JS `AAPInterop` bridge is minimal and unidirectional for port reads (`docs/design/GUI.md`) |

### 4.2 Rendering Backend Trade-Offs for `BloodDrawCmdV1` on Android

| Backend Option | Binary Overhead | Fidelity vs. Desktop/iOS | Complexity & Fit for Blood DSP |
|---|---|---|---|
| **Option A — `blood_dsp_ui_cpu` -> `ANativeWindow` / `AndroidBitmap`** | ~50 KB (pure Blood, already in repo) | **100% pixel-identical** to web/headless CPU rasterizer | **Lowest friction**; works identically inside standalone `SurfaceView` OR AAP `SurfaceControlViewHost` `View` (`AndroidBitmap_lockPixels` or `ANativeWindow_lock` RGBA8888 + `AChoreographer` vsync); zero GPU driver bugs or bundled Skia bloat. |
| **Option B — Android `android.graphics.Canvas` (System HWUI/Skia)** | ~0 KB (system library) | Native vector AA + system font shaping (mirrors `BloodAuv3View_iOS.mm` CoreGraphics/CoreText) | Cleanest hardware-accelerated path for AAP `SurfaceControlViewHost` `View`s (replays `BloodDrawCmdV1` over JNI or batch-decoded ByteBuffer into `Canvas` + `Paint` + `Path` + `Typeface` with dirty-rect clipping; zero bundled Skia). |
| **Option C — Direct `ANativeWindow` + Vulkan (`VkSurfaceKHR`)** | Moderate (Vulkan pipeline + SPIR-V shaders + font atlas) | Matches macOS Metal backend (`blood_ui_metal.m`) | Highest engineering cost; driver fragmentation across Adreno/Mali/PowerVR/Xclipse GPUs; overkill for 2D vector knob/meter UIs unless targeting 120 Hz shader-heavy visuals. |
| **Option D — Bundled C++ Skia** | +5–10 MB per ABI | Excellent | Unacceptable bloat relative to Blood DSP's `202–399 KB` `.so` cores. |

**Recommended UI Strategy (When Android Is Implemented):** Start with **Option A (`blood_dsp_ui_cpu` -> `ANativeWindow` / `AndroidBitmap`)** for instant pixel-identical bring-up and deterministic emulator verification, with **Option B (`android.graphics.Canvas` HWUI/Skia replay)** as the lightweight GPU-accelerated upgrade matching `shims/auv3/BloodAuv3View_iOS.mm`.

---

## 5. Android DAW & Host Ecosystem Reality vs. iOS AUv3

### 5.1 Android DAW Hosting Audit (Jan 2027)

| Android DAW / Host | Category | AAP Host Support | Plugin / Expansion Model |
|---|---|---|---|
| **FL Studio Mobile** (Image-Line) | Commercial DAW | **No** | Closed proprietary internal instruments/FX + IAP packs (same across Android/iOS). |
| **Cubasis 3** (Steinberg) | Commercial DAW | **No** | Closed internal/in-app shop on Android (supports **AUv3** on iOS/iPadOS, no third-party plugin standard on Android). |
| **Audio Evolution Mobile** (eXtream) | Commercial DAW | **No** | Direct native partnerships (ToneBoosters IAP, Neural Amp Modeler, internal Evolution One synth). |
| **n-Track Studio** | Commercial DAW | **No** (not mainstream) | Built-in cross-platform effects/instruments and proprietary IAP add-ons. |
| **BandLab / Koala Sampler / G-Stomper** | Commercial Mobile | **No** | Self-contained closed apps (MIDI/audio export interop only). |
| **`atsushieno/uapmd`** (51★, MIT) | OSS Host | **Yes (`0.13.0`)** | Reference ImGui multi-format host + MIDI 2.0 virtual device host (author's flagship test host). |
| **`atsushieno/uapmd-kmp`** (0★) | OSS Host | **Experimental (`0.13.0`)** | Compose Multiplatform port; repo description explicitly labels it an early experiment. |
| **`meteaurestudios/greenhouse`** (9★, Apache-2.0) | OSS Host | **Yes (`0.12.3`)** | Community OSS Android AAP host app. |
| **`aap-juce-simple-host`** / **`aap-juce-helio`** | OSS Host | **Reference / Broken** | `aap-core` wiki describes `simple-host` as *"normative, but super hacky"* and notes `aap-juce-helio` *"seems to freeze at startup"*. |

*Distribution Reality:* Per `atsushieno/aap-core/README.md`, most AAP plugins and hosts are distributed as GitHub Release APKs installed via **Obtainium / ObtainX** rather than Google Play Store due to ongoing Play Store review/policy friction for service-only plugin APKs ([atsushieno Nov 2026 write-up](https://atsushieno.github.io/2026/11/27/aap-project-and-google-play-store-releases.html)).

### 5.2 Side-by-Side: iOS/iPadOS AUv3 (Shipped in Blood DSP) vs. Android AAP

| Dimension | iOS / iPadOS AUv3 (`shims/auv3/`, `blood-dsp auv3 --ios`) | Android AAP (`atsushieno/aap-core` `v0.13.0`) |
|---|---|---|
| **Platform Governance** | First-party Apple OS framework (`AudioToolbox`, `CoreAudioKit`) | Community OSS project (primarily single maintainer, pre-1.0) |
| **Commercial Host Adoption** | **Broad & mature:** Logic Pro for iPad, GarageBand, AUM, Cubasis 3, Drambo, Loopy Pro, BeatMaker 3 | **None** (OSS/reference hosts only) |
| **Blood `0.0.28` Linking** | `--emit staticlib` (`ios-arm64` + `ios-sim-arm64`) linked directly into `.appex` | `--emit cdylib` (`android-arm64` only; no `staticlib`, no `x86_64-linux-android`) |
| **Real-Time Audio Path** | In-process AUv3 render block (`internalRenderBlock`), `os_workgroup_t` RT scheduling | Out-of-process synchronous `NdkBinder` IPC per block, no RT priority inheritance |
| **UI Embedding** | Native `AUViewController` + `UIView` (CoreGraphics/CoreText in `BloodAuv3View_iOS.mm`) | `SurfaceControlViewHost` (API 30+, IME focus bugs) or host-process `WebView` |
| **Distribution** | Standard App Store `.app` + embedded `.appex` | Separate APK/AAB per plugin; Google Play friction for headless service APKs |

---

## 6. Deferred Architecture Blueprint & Concrete Revisit Triggers

### 6.1 Two Distinct Android Paths

1. **Path 1 — Standalone Android App (Oboe + AMidi + `lib<slug>_core.so` + Canvas2D View):**
   - **Ready today** on Blood `0.0.28` + NDK r28c with zero AAP/Binder compromises.
   - Highest practical value for Blood DSP: portable **USB-C hardware synth editors** (e.g., `jt4000_editor` over `AMidi` / Android USB Host) or standalone playable synths/FX using `Oboe 1.11.2` (MMAP Exclusive + ADPF) + `lib<slug>_core.so` (`android-arm64`) + `blood_dsp_ui_cpu` -> `ANativeWindow`.
2. **Path 2 — AAP Plugin Target (`shims/aap/` + `blood-dsp aap`):**
   - **Postponed.** When triggered, implement as:
     - `shims/aap/blood_aap_shim.cpp` (C++17 TU wrapping `android-audio-plugin.h` + `ext/{parameters,midi,state,presets,buses,latency,tail,offline-rendering}.h` -> `blood_dsp_v1_*`, enforcing `BloodFtzGuard`, 14-bit `stable_id` validation, and dynamic linking to sibling `lib<slug>_core.so`),
     - `blood-dsp gen-meta --emit-aap` generating `res/xml/aap_metadata.xml` + `AndroidManifest.xml` service declarations from `plugin.json`,
     - `shims/aap/BloodAapView` (Kotlin `AudioPluginViewFactory` + JNI bridge to `blood_dsp_ui_cpu` / HWUI `Canvas`),
     - `arm64-v8a` Android emulator CI smoke harness (running on macOS ARM64 or Linux ARM64 runners using `adb`).

### 6.2 Concrete Revisit Triggers for Issue #27 (AAP Target)

Re-open implementation of `shims/aap/` when **at least two** of the following become true:

1. **Real-World Host Adoption:** At least one major commercial Android DAW (e.g., Cubasis, Audio Evolution Mobile, n-Track Studio, FL Studio Mobile, or an official Android DAW from a desktop vendor) ships production AAP hosting — **or** Google/AOSP introduces a first-party Android audio plugin standard.
2. **AAP 1.0 API/ABI Freeze:** `atsushieno/aap-core` reaches **v1.0 Stable** with a frozen native plugin ABI (ideally C11-clean) and a stabilized, IME-reliable embedded UI contract.
3. **Toolchain & CI Ergonomics (Optional Accelerator):** Blood adds `--emit staticlib` for `android-arm64` (unifying packaging with iOS AUv3) and/or `x86_64-linux-android` (or Blood DSP adopts ARM64 CI runners for `arm64-v8a` emulator verification).

---

## Primary Sources

- **Anomaly Blood `0.0.28`** (`#43475fb3`, local empirical probes & `blood guide ffi`, `pkg.sig` `ui.android.*`).
- **AAP Core (`atsushieno/aap-core` `v0.13.0`, Dec 25, 2026, MIT):**
  - Repository & releases: https://github.com/atsushieno/aap-core/releases/tag/v0.13.0
  - Native plugin & extension headers: `include/aap/android-audio-plugin.h`, `include/aap/plugin-meta-info.h`, `include/aap/ext/{parameters,midi,state,presets,gui,buses,latency,tail,offline-rendering,plugin-info}.h`
  - Architecture, RT safety & UI docs: `README.md`, `docs/DEVELOPERS.md`, `docs/design/OVERVIEW.md`, `docs/design/GUI.md`, `docs/design/REALTIME_SAFETY.md`, `docs/realtime-processing.md`
  - Ecosystem status wikis: [List of AAP plugins and hosts](https://github.com/atsushieno/aap-core/wiki/List-of-AAP-plugins-and-hosts), [Are We Audio Plugin Format Yet?](https://github.com/atsushieno/aap-core/wiki/Are-We-Audio-Plugin-Format-Yet%3F)
  - Companion repos: [`atsushieno/aap-lv2`](https://github.com/atsushieno/aap-lv2) (MIT), [`atsushieno/aap-juce`](https://github.com/atsushieno/aap-juce) (AGPL-3.0), [`atsushieno/uapmd`](https://github.com/atsushieno/uapmd) (MIT), [`meteaurestudios/greenhouse`](https://github.com/meteaurestudios/greenhouse) (Apache-2.0)
- **Google Oboe (`google/oboe` `1.11.2`, Nov 23, 2026, Apache-2.0):**
  - Repository & releases: https://github.com/google/oboe/releases/tag/1.11.2
  - Primary docs & ADPF wrapper: `README.md`, `docs/AndroidAudioHistory.md`, `src/common/AdpfWrapper.h`
- **Android NDK r28c (`28.2.13676358`) Sysroot Headers & Official Android Documentation:**
  - Local sysroot headers: `aaudio/AAudio.h`, `amidi/AMidi.h`, `android/performance_hint.h`, `android/surface_control.h`, `android/bitmap.h`, `android/native_window.h`
  - 16 KB ELF page alignment: https://developer.android.com/guide/practices/page-sizes
  - AAudio & MIDI 2.0 UMP: https://developer.android.com/ndk/guides/audio/aaudio/aaudio, https://developer.android.com/media/midi
  - ADPF Performance Hint Manager: https://developer.android.com/ndk/reference/group/a-performance-hint
- **Blood DSP Reference Baselines (this repository):**
  - [`shims/auv3/BloodAuv3AudioUnit.mm`](../../shims/auv3/BloodAuv3AudioUnit.mm), [`shims/auv3/BloodAuv3View_iOS.mm`](../../shims/auv3/BloodAuv3View_iOS.mm), [`shims/include/blood_dsp_v1.h`](../../shims/include/blood_dsp_v1.h), [`shims/include/blood_dsp_ui_v1.h`](../../shims/include/blood_dsp_ui_v1.h), [`shims/include/blood_rt_guard.h`](../../shims/include/blood_rt_guard.h)
