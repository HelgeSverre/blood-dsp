# Web Audio, WebAssembly (WASM), WAM 2.0 & WCLAP Packaging Research for Blood DSP

> **Scope & Evidence Standard:** This report evaluates established standard approaches for compiling and packaging audio plugins and DSP into **WebAssembly (WASM)** for the web — specifically **WAM 2.0 (Web Audio Modules v2)**, **WCLAP (WebAssembly CLAP)**, and **Direct Web Audio `AudioWorklet` + WASM ESM** packages — alongside browser GUI strategies (including Anomaly Blood `0.0.25`/`0.0.26`'s first-party `pkg/ui/web` surface). Every Blood WASM claim is tagged as **Empirically Verified** (compiled with local `blood`, disassembled with `wasm-tools`, and executed live on `node v22.22.3` from isolated scratch probes outside this repository), **Primary Source** (quoted directly from upstream specs, TypeScript/C headers, and `anomalyco/blood` tags `v0.0.25`/`v0.0.26`), or **Confirmed Gap / Gotcha** (with exact compiler/runtime error text and verified workaround).
>
> **Blood `0.0.26` Empirical Update (`#26b18274`, store vintage `#33f2e756`):** Re-verified on Blood `0.0.26`: **`pkg/audio` is now strictly `caps: []`** (retiring `0.0.25` gotcha `G6` below!) — compiling `probe_audio_v26` (`caps: []` + `pkg/audio` `CytomicSvf` + `DENORM_BIAS` + `@derive(Copy, std.SoA)`) to `wasm32-unknown --emit cdylib` produces **`7,737 B`** with **`imports: []`**, and `probe_wclap_v26` (`caps: []` + `pkg/audio` + C `clap_entry` + Blood `@indirect` + `BLOOD_WASM_LD`) produces a **`3,401 B`** zero-import WCLAP32 binary with growable `__indirect_function_table` executing cleanly in Node v22. Note: `0.0.26` emits a loop-vectorization warning for Clang `23.1.1` — use **Clang 22 or Clang 23.1.8+** for `BLOOD_CC`.
>
> **Prerequisite Baseline:** Builds directly on [02-blood-language-capabilities.md](./02-blood-language-capabilities.md) (§1, §5, §6, §7.2), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), and [00-blood-dsp-master-plan.md](../plans/00-blood-dsp-master-plan.md).

---

## Executive Summary

**Verdict: Blood `0.0.26` (baseline probes verified on `0.0.25` and re-verified on `0.0.26`) is exceptionally well-suited for WebAssembly audio DSP and can target all three web standards — Standalone `AudioWorklet` ESM (`--formats wasm`), WAM 2.0 (`--formats wam2`), and WCLAP32 (`--formats wclap`) — from the exact same single Blood plugin codebase with zero Emscripten or WASI-SDK dependency.**

### Headline Empirical Findings (`blood 0.0.25 --target wasm32-unknown --emit cdylib`)

1. **Zero-Import, Tiny, SIMD128-Accelerated Binaries (Empirically Verified):**
   - A 4-lane SIMD biquad + gain kernel using `simd<f32, 4>`, `std.hot` generation-tagged handles, `Box<DspState>`, `std.sync.Atomic<u32>`, and `std.ffi.Ptr`/`MutPtr` compiles to **`15,098` bytes raw (`6,405` bytes gzipped)** with **zero WASM host imports (`imports: []`)**, **87 SIMD128 instructions** (`v128.store`, `f32x4.mul`, `f32x4.add`, `f32x4.sub`), **zero linear-memory growth during `process()`**, exact numerical output for both disjoint and in-place (`in == out`) buffers, and executes in **Node v22 (V8)** at **`3.68 ns/sample`** (`4.71 ms` for `10,000 × 128` frames = **`0.018%` real-time CPU load @ 48 kHz**).
   - Blood's first-party **`pkg/audio`** (`audio.CytomicSvf`, 4-stage nonlinear ZDF `audio.LadderFilter`, `audio.tanh7`, `audio.DENORM_BIAS`) compiles cleanly to **`17,016` bytes raw (`7,297` bytes gzipped)** with **zero WASM imports** and executes cleanly in Node v22.
2. **Native WCLAP32 ABI Compliance Proven Without WASI-SDK or Emscripten (Empirically Verified):**
   - Blood's freestanding `wasm32-unknown` runtime **already defines `malloc` internally**. Linking Blood + a ~25-LOC C `clap_entry_shim.c` via a 2-line `BLOOD_WASM_LD` wrapper adding `--export=clap_entry --export=malloc --export-table --growable-table` emits a **`2,652`-byte raw (`1,415`-byte gzipped)**, **zero-import** `.wasm` module exporting `memory`, `clap_entry` (WASM `i32` global pointing to `clap_plugin_entry_t`), `malloc`, and a growable `__indirect_function_table`.
   - Blood's `@indirect` in `extern service` compiles to WASM `call_indirect` and was empirically verified calling a function dynamically inserted into `__indirect_function_table` via `table.grow(1)` — proving full bidirectional WCLAP32 host/guest ABI support for both browser hosts (`wclap-host-js`, `openDAW`) and sandboxed native desktop DAWs (`wclap-bridge` / Wasmtime).
3. **Browser GUI Path — Pixel-Identical Desktop Parity via `blood_dsp_ui_cpu` + Optional `pkg/ui/web`:**
   - Direct inspection and compilation of Blood `0.0.25`'s built-in **`pkg/ui/web`** (`ui.web.Surface<Msg>`) reveals a zero-import, 12-plane frame snapshot engine backed by a **WebGPU (`ui.wgsl`) primary + Canvas 2D fallback** JS renderer and a semantic DOM accessibility/IME mirror — compiling to **`752,575` bytes raw (`272,007` bytes gzipped)**.
   - For Blood DSP plugins, compiling our **Tier-1 `blood_dsp_ui_cpu` SIMD software rasterizer** into a separate lazy-loaded main-thread `ui.wasm` (~40–80 KB gzipped) blitting dirty rectangles to `<canvas>` delivers **100% pixel-identical parity** with macOS/Windows/Linux desktop plugins, zero WebGPU dependency, zero weight inside the `AudioWorklet`, and clean embedding in Standalone ESM, WAM 2.0 Shadow DOM (`createGui()`), and WCLAP `clap.webview/3`.
4. **Critical Confirmed Gotchas for Web/WASM:**
   - **No `setjmp` trap firewall on `wasm32`:** Unlike native `cdylib` (which catches traps and returns `0`), a WASM trap (including `in == out` slice aliasing) throws `WebAssembly.RuntimeError: unreachable`, records diagnostics at `__blood_last_trap_ptr()`, and **poisons the instance** — mandating raw `Ptr`/`MutPtr` entry plus a JS `try/catch` silence-and-recover wrapper in `AudioWorkletProcessor.process()`.
   - **No hardware FTZ/DAZ register in WebAssembly:** Subnormal flushing MUST be algorithmic (`DENORM_BIAS = 1.0e-18f32` / feedback flush) inside Blood DSP kernels.
   - **Safari lacks BOTH `COEP: credentialless` AND native Web MIDI API:** Cross-browser `SharedArrayBuffer` requires `COEP: require-corp` or a transparent **`MessagePort` fallback**; instruments must provide on-screen/WAM2 MIDI fallback alongside WebMIDI.
   - **Single-threaded WASM in Blood `0.0.25`:** `Tasks.width() == 1`, `PoolTasks` runs inline, no `wasm32-threads` shared linear memory — ideal for `AudioWorklet` (DSP runs on a single RT thread while JS `SharedArrayBuffer` rings bridge Main <-> Worklet threads).

---

## 1. Established Web Audio Plugin Standards & Packaging Approaches

### 1.1 Side-by-Side Comparison Matrix: WAM 2.0 vs. WCLAP vs. Standalone `AudioWorklet` ESM

| Dimension | **Standalone `AudioWorklet` + WASM ESM** (`--formats wasm`) | **WAM 2.0 (Web Audio Modules v2)** (`--formats wam2`) | **WCLAP (WebAssembly CLAP)** (`--formats wclap`) |
|---|---|---|---|
| **Primary Spec / Governance** | W3C Web Audio API 1.0 / 1.1 (`AudioWorkletNode`, `AudioWorkletProcessor`) | `webaudiomodules/api` v2 (`2.0.0`, MIT; Michel Buffa, Tom Burns, Shihong Ren, Jari Kleimola, Oliver Larkin, et al.) | `WebCLAP/*` (`wclap-host-cpp`, `wclap-host-js`, `wclap-bridge`, MIT; Geraint Luff / Signalsmith Audio + `free-audio/clap-wrapper`) |
| **Core Purpose** | Embeddable DSP library / standalone web app / custom web audio graph node | "VSTs for the Web" — dynamically loadable URI-addressed browser plugins & inter-plugin event routing | Universal sandboxed CLAP binary running in **both** browser `AudioWorklet`s AND native desktop DAWs (via Wasmtime) |
| **Host Adoption (2026)** | **Universal** (any web page, React/Vue/Svelte app, Electron, PWA, Chrome/Firefox/Safari) | **Web DAWs:** `sequencer.party`, `wam-studio`, Amped Studio, WAM Community Gallery, Faust/iPlug2/Cmajor WAM2 exports | **Emerging / High-Leverage:** `WebCLAP/browser-test-host`, `openDAW`, and **any native CLAP/VST3 desktop DAW** via `wclap-bridge` |
| **Audio Routing** | Arbitrary multi-bus Web Audio `AudioNode` (`numberOfInputs`/`numberOfOutputs`/`channelCount`) | Standard `AudioNode` (`WamNode extends AudioWorkletNode`) with `WamIODescriptor` flags | Full CLAP multi-bus audio (`clap.audio-ports`, sidechain, multi-out, flexible mono/stereo) |
| **Automation & Timing** | Custom (SAB SPSC ring or `MessagePort` + `AudioParam` or sample-offset event queue) | First-class `wam-automation` events with `WebAudio` clock timestamps + `WamGroup` audio-thread routing | Full **CLAP sample-accurate** `clap_event_param_value_t`, gestures, and **non-destructive per-`note_id` `PARAM_MOD`** |
| **MIDI / MPE / Transport** | Custom (WebMIDI on main thread -> SAB/`MessagePort`) | Built-in `WamEvent` types: `wam-midi`, `wam-sysex`, `wam-mpe`, `wam-osc`, `wam-transport`, `wam-info` | Full CLAP Note (`NOTE_ON`/`OFF`/`CHOKE`/`END`), MIDI 1.0 & MIDI 2.0, Note Expression, Transport (`clap_event_transport_t`) |
| **State / Presets** | Custom `getState()` / `setState()` (`Uint8Array` / JSON) | Standard async `WamNode.getState()` / `setState()` (JSON or binary blob) | Full CLAP `clap_plugin_state_t` (`save`/`load` streams) + optional WASI VFS (`/presets/`, `/plugin/`) |
| **GUI Story** | Full control (`<canvas>` SIMD rasterizer, WebGPU, Web Component, React, etc.) | Standardized `createGui() -> Promise<Element>` / `destroyGui(el)` (DOM Element / Shadow DOM / Web Component) | **CLAP Draft Webview (`clap.webview/3`)** (`get_uri`, `get_resource`, `receive`/`send` binary messages); **limited native DAW host support today** |
| **`SharedArrayBuffer` / COOP-COEP** | **Optional** (dual transport: SAB ring when `crossOriginIsolated`, `MessagePort` fallback otherwise) | **Optional** (WAM SDK supports `useSab: true` with automatic `MessagePort` fallback; `useSab` defaults to `false`) | **Optional** for single-threaded WCLAP (`MessagePort` in `clap-audionode`); **Required** for WASI threads (`wasi-threads`) |
| **Packaging & Discovery** | NPM / ESM (`index.js` + `worklet.js` + `dsp.wasm` + `index.d.ts`) | Static URL / CDN / NPM with mandatory `descriptor.json` + default-export `WebAudioModule` ESM | Single `Plugin.wclap.wasm` or bundle `Plugin.wclap/module.wasm` (+ resources / `.wclap.tar.gz`) |
| **Licensing** | 100% Permissive (W3C standard; first-party MIT/Apache-2.0) | **MIT** (`@webaudiomodules/api`, `@webaudiomodules/sdk`) | **MIT** (`clap`, `clap-wrapper`, `wclap-host-*`, `wclap-bridge`) |
| **Blood `0.0.25` Fit** | **10/10 — Trivial, zero-import `wasm32-unknown`, ~15–60 KB gzipped** | **10/10 — Thin ~250 LOC JS adapter over exact same `dsp.wasm`** | **9.5/10 — Empirically verified! Reuses `shims/clap_entry` + 2-line `BLOOD_WASM_LD` flags, zero imports** |

---

### 1.2 WAM 2.0 (Web Audio Modules v2) — Primary-Source Architecture

Verified directly from `webaudiomodules/api` (`v2` branch, `src/types.d.ts`), `webaudiomodules/sdk` (`src/WebAudioModule.js`, `src/WamNode.js`, `src/WamProcessor.js`, `src/WamEventRingBuffer.js`), and `webaudiomodules/sdk-parammgr`:

#### Core Component Model & Lifecycle

```mermaid
flowchart LR
    subgraph Host["WAM 2.0 Host (sequencer.party, wam-studio, Amped Studio)"]
        Load["Dynamic ESM import(uri)\n+ fetch('descriptor.json')"]
        Group["initializeWamGroup(groupId, groupKey)"]
        GuiSlot["Host UI Container\n(appends Element from createGui())"]
    end

    subgraph MainThread["Main Thread (ESM Module)"]
        Wam["WebAudioModule (default export)\ncreateInstance() -> initialize()"]
        Node["WamNode extends AudioWorkletNode\ngetParameterInfo / get|setParameterValues\ngetState / setState / scheduleEvents"]
        Gui["GUI Element (Shadow DOM / Canvas)\nSubscribes to WamNode events & telemetry"]
    end

    subgraph Worklet["AudioWorkletGlobalScope (Audio Thread)"]
        Env["globalThis.webAudioModules (WamEnv)\nWamGroup (inter-WAM event routing)"]
        Proc["WamProcessor extends AudioWorkletProcessor\nprocess(inputs, outputs) -> Blood dsp.wasm"]
        Peer["Downstream WamProcessor\n(e.g., Synth receiving Arbiter MIDI)"]
    end

    Load --> Wam
    Group -.-> Env
    Wam --> Node
    Wam -- "createGui() / destroyGui()" --> Gui
    Gui --> GuiSlot
    Node <-- "SAB WamEventRingBuffer (if crossOriginIsolated)\nor MessagePort RPC fallback" --> Proc
    Proc -- "emitEvents(...) via WamGroup\n(Zero main-thread hop!)" --> Env
    Env --> Peer
```

1. **`descriptor.json` (`WamDescriptor` + `WamIODescriptor`):**
   Every WAM 2.0 plugin ships a static JSON manifest next to its ESM entry point so hosts can catalog and filter plugins without executing plugin JS:
   ```json
   {
     "identifier": "com.blooddsp.reverberb",
     "name": "Reverberb",
     "vendor": "Blood DSP",
     "description": "Morphing plate reverb compiled from Blood to WebAssembly",
     "version": "1.0.0",
     "apiVersion": "2.0.0",
     "thumbnail": "./thumbnail.png",
     "keywords": ["reverb", "plate", "effect", "blood-dsp"],
     "isInstrument": false,
     "website": "https://example.com/reverberb",
     "hasAudioInput": true,
     "hasAudioOutput": true,
     "hasMidiInput": false,
     "hasMidiOutput": false,
     "hasSysexInput": false,
     "hasSysexOutput": false,
     "hasMpeInput": false,
     "hasMpeOutput": false,
     "hasOscInput": false,
     "hasOscOutput": false,
     "hasAutomationInput": true,
     "hasAutomationOutput": false
   }
   ```
   All 12 `has{Audio|Midi|Sysex|Osc|Mpe|Automation}{Input|Output}` booleans are typed by `WamIODescriptor` in `@webaudiomodules/api`.

2. **`WebAudioModule` (ESM `export default`):**
   - Static properties: `isWebAudioModuleConstructor = true`, `createInstance(groupId, audioContext, initialState?)`.
   - Instance lifecycle: `initialize(initialState?)` calls `createAudioNode(initialState)` (loading the `AudioWorklet` script and compiling/transferring `dsp.wasm`), stores `this.audioNode`, and sets `this.initialized = true`.
   - GUI hooks: `async createGui(): Promise<Element>` returns a self-contained DOM `Element` (best practice: a Custom Element or `<div>` hosting a **Shadow DOM** root so host CSS never bleeds into the plugin UI, and plugin styles never pollute the host); `destroyGui(gui: Element)` tears down animation frames, listeners, and main-thread UI WASM instances.

3. **`WamNode` (Main Thread, `extends AudioWorkletNode`):**
   - Standard Web Audio `AudioNode` graph connectivity (`connect`/`disconnect`), plus:
     - `getParameterInfo(...ids) -> Promise<WamParameterInfoMap>`
     - `getParameterValues(normalized?, ...ids) -> Promise<WamParameterDataMap>`
     - `setParameterValues(values: WamParameterDataMap) -> Promise<void>`
     - `getState() -> Promise<any>` / `setState(state: any) -> Promise<void>`
     - `getCompensationDelay() -> Promise<number>` *(Spec quirk verified in `api/src/types.d.ts`: `WamNode.getCompensationDelay()` JSDoc says "in samples", whereas `WamProcessor.getCompensationDelay()` JSDoc says "in seconds" — Blood DSP must document and match the host convention cleanly, returning integer samples as standard WAM2 SDK plugins do.)*
     - `scheduleEvents(...events: WamEvent[])`, `clearEvents()`, `connectEvents(toId, output?)`, `disconnectEvents(toId?, output?)`, `addEventListener`/`removeEventListener` for all `WamEventMap` keys, and `destroy()`.

4. **`WamProcessor` (`AudioWorkletGlobalScope`, `extends AudioWorkletProcessor`):**
   - Registers itself with `globalThis.webAudioModules.addWam(this)` (`WamEnv`).
   - **Important:** `WamProcessor.process(inputs, outputs, parameters)` explicitly ignores the Web Audio `parameters` (`AudioParam`) map (`types.d.ts:154`) and drives all parameter changes through `WamEvent` (`wam-automation`) + internal smoothing/interpolation.
   - **`WamGroup` Inter-WAM Event Routing:** Multiple WAMs sharing a `groupId` (authenticated via `groupKey`) can connect event streams (`connectEvents`) directly inside `AudioWorkletGlobalScope`. When an arpeggiator like **`PathogenArp`** calls `this.emitEvents({ type: 'wam-midi', time, data: { bytes: [0x90, note, vel] } })`, `WamGroup` calls `targetWam.scheduleEvents(...)` **synchronously on the audio thread** with zero main-thread jitter!

5. **Parameters (`WamParameterInfo`, `WamParameterData`) & All 7 `WamEvent` Types:**
   - `WamParameterConfiguration`: `{ label, type: 'float'|'int'|'boolean'|'choice', defaultValue, minValue, maxValue, discreteStep, exponent, choices, units }`. `WamParameterInfo` exposes `normalize(v)`, `denormalize(vNorm)`, `valueString(v)`.
   - All 7 `WamEvent` payloads (`{ type, data, time? }` where `time` is in `AudioContext.currentTime` seconds):
     - `'wam-automation'`: `{ id: string, value: number, normalized: boolean }`
     - `'wam-transport'`: `{ currentBar, currentBarStarted, tempo, timeSigNumerator, timeSigDenominator, playing }`
     - `'wam-midi'`: `{ bytes: [number, number, number] }`
     - `'wam-sysex'`: `{ bytes: Uint8Array }`
     - `'wam-mpe'`: `{ bytes: [number, number, number] }`
     - `'wam-osc'`: `{ bytes: Uint8Array }`
     - `'wam-info'`: `{ instanceId: string }`
   - In `webaudiomodules/sdk/src/WamEventRingBuffer.js`, the SAB binary wire encoding uses compact fixed-header frames (`13 B` base: `u32 size + u8 type + f64 time`; `24 B` automation; `36 B` transport; `16 B` MIDI/MPE).

6. **`sdk-parammgr` vs. Direct WASM `WamProcessor`:**
   - `@webaudiomodules/sdk-parammgr` (`ParamMgrFactory.create`) is designed to wrap composite Web Audio node graphs (e.g., mapping one exposed WAM parameter to multiple native `GainNode.gain` / `BiquadFilterNode.frequency` `AudioParam`s via `paramsMapping` `sourceRange`/`targetRange`).
   - **Blood DSP should NOT use `sdk-parammgr`:** Blood DSP runs the entire DSP engine in one WASM `AudioWorkletProcessor`. Moreover, direct inspection of `@webaudiomodules/sdk/src/WamProcessor.js` reveals that the default SDK `_getProcessingSlices()` allocates fresh JS objects and arrays (`eventsBySampleIndex = {}`, `Object.keys(...)`, `processingSlices.push(...)`) on every 128-sample quantum. Blood DSP should implement the `@webaudiomodules/api` v2 contract directly in a **zero-GC `BloodWamProcessor`** that writes incoming `WamEvent`s straight into a pre-allocated WASM linear-memory event buffer and lets Blood's own `EventSlice` sub-blocker handle sample-accurate splitting!

7. **Packaging & Real-World WAM 2.0 Hosts:**
   - Distributed as standard CORS-enabled ESM + `descriptor.json` over HTTPS CDN (jsDelivr/Cloudflare/GitHub Pages) or NPM (`@scope/plugin-wam`).
   - Real-world hosts: **`sequencer.party`** (multiplayer browser DAW loading arbitrary WAM2 URIs), **`wam-studio`** (multi-track open-source web DAW), **Amped Studio** (commercial browser DAW/PWA), and **`WebAudio-Controls`** / WAM Community Gallery.

---

### 1.3 WCLAP (WebAssembly CLAP) — Primary-Source Specification & Dual Value

Verified directly from `WebCLAP/wclap-host-cpp` (`README.md`), `geraintluff/wclap-cpp` (`README.md`), `WebCLAP/wclap-host-js` (`es6/wclap.mjs`, `es6/wclap-plugin.mjs`), `WebCLAP/wclap-bridge` (`README.md`), `WebCLAP/browser-test-host` (`clap-audionode/*`), `free-audio/clap/include/clap/ext/draft/webview.h`, and `free-audio/clap-wrapper/cmake/{wrap_wclap.cmake,make_clapfirst.cmake}`:

#### Exact Binary ABI (`wclap32` / `wclap64`)

A **WCLAP** is a standard CLAP plugin compiled to `wasm32` (universal today; `wclap64` exists in headers for `wasm64` but lacks broad browser/engine support). A conformant `.wclap` binary **MUST**:

1. **Export `clap_entry`** — a WASM `i32` (for `wclap32`) or `i64` (for `wclap64`) **global** whose integer value is the linear-memory byte address of `const clap_plugin_entry_t clap_entry`.
2. **Export `malloc`** — `(i32) -> i32` (`void *malloc(size_t)`), used by the host to allocate `MemoryArena` regions inside guest linear memory for passing `clap_host_t`, `clap_process_t`, audio buffers, and event lists.
3. **Export OR Import `memory`** — single-threaded WCLAPs export linear `memory`; multi-threaded (`wasi-threads`) WCLAPs import shared `memory` (if a binary both imports and exports memory, hosts ignore the export). `wclap-host-js` honors declared maximum memory pages (`maximumMemoryPages`, defaulting to 32,768 pages = 2 GiB, configurable down e.g. to 256 MiB for iOS Safari!).
4. **Export a growable `__indirect_function_table`** (`--export-table --growable-table`) — essential so the host can inject host-callback function pointers into the guest's `funcref` table before calling `clap_entry.init()`.
5. **Optionally export `_initialize` (WASI Reactor) or `__wasm_call_ctors`** — `wclap-host-js`'s `init32()` calls `_initialize()` if exported.
6. **WASI Preview 1 (`wasi_snapshot_preview1`) is OPTIONAL:**
   - If the plugin needs read-only bundle assets or persistent preset/cache storage, it may import `wasi_snapshot_preview1` (`wclap-bridge` and `wclap-host-js` mount a sandboxed virtual FS: `/plugin/...` read-only bundle dir, `/presets/`, `/var/`, `/cache/`).
   - If the plugin needs no filesystem (the common case for pure Blood DSP plugins!), **zero-import bare `wasm32-unknown-unknown` is 100% valid WCLAP32** — avoiding all WASI shim overhead and working cleanly in minimal hosts!
7. **Bundle Formats (`free-audio/clap-wrapper/cmake/wrap_wclap.cmake`):**
   - Without resources: single flat file `YourPlugin.wclap.wasm`.
   - With resources (presets, IRs, `clap.webview/3` HTML/JS/WASM GUI assets): bundle directory `YourPlugin.wclap/module.wasm` + resources, archived as `YourPlugin.wclap.tar.gz` for single-request HTTP download (unpacked in-memory by `wclap-host-js/es6/targz.mjs`).

#### How Host/Guest Callbacks & `wclap-js` AudioWorklet Bridging Work

```mermaid
flowchart TB
    subgraph Browser["Browser Host (browser-test-host / openDAW)"]
        Main["Main Thread: ClapAudioNode\nfetch & compile host.wasm + plugin.wclap.wasm\nCBOR RPC over MessagePort"]
        Iframe["Sandboxed iframe / WebView\nclap.webview/3 (get_uri / get_resource)\nBinary ArrayBuffer postMessage <-> receive/send"]
    end

    subgraph Worklet["AudioWorkletGlobalScope (Audio Thread)"]
        AWP["ClapAudioWorkletProcessor"]
        HostWasm["host.wasm (C++ wclap-host-cpp + wclap-js-instance)\nTranslates structs via wclap32::Pointer<T> & Function<Sig>\nOwns per-plugin MemoryArena inside guest RAM"]
        Glue["wclap-js bridge\nregisterHost32() -> table.grow(1)\n+ generate-forwarding-wasm.mjs trampolines"]
        PluginWasm["BloodPlugin.wclap.wasm (Blood 0.0.25)\nExports: memory, clap_entry, malloc,\n__indirect_function_table"]
    end

    subgraph NativeDAW["Native Desktop DAW (Bitwig, REAPER, Ableton, Logic)"]
        Bridge["wclap-bridge (.clap / .vst3)\nWasmtime C API + WASI VFS\nPrefixes IDs 'wclap:' & names '[WCLAP]'"]
    end

    Main <-- "MessagePort (CBOR)" --> AWP
    Main <--> Iframe
    AWP --> HostWasm
    HostWasm <--> Glue
    Glue <--> PluginWasm
    PluginWasm -. "Same exact .wclap binary!\nRuns sandboxed on macOS/Win/Linux" .-> Bridge
```

- **Struct & Pointer Translation (`wclap-host-cpp`):** Because guest pointers are 32-bit offsets into guest linear memory (not host addresses), `wclap32::*` wraps every pointer in `Pointer<T>` and function pointer in `Function<Sig>` with identical little-endian layout so structs copy bitwise across memory. Each plugin instance reserves a dedicated guest `MemoryArena` (via `malloc`) up front so RT `process()` calls never allocate.
- **Bidirectional Function Pointers Across WASM Sandboxes:**
  - *Host -> Guest (`clap_entry.get_factory`, `clap_plugin.process`):* Host reads the `u32` table index from the guest struct in linear memory and calls `instance.exports.__indirect_function_table.get(fnIdx)(...)`.
  - *Guest -> Host (`clap_host.request_process`, `clap_input_events.get`):* Before `init32()`, the host calls `registerHost32()`, grows `__indirect_function_table` by 1, and inserts a lightweight WASM forwarding trampoline (`generate-forwarding-wasm.mjs` — needed until the `WebAssembly.Function` JS-types proposal ships everywhere) pointing back into the host. When Blood/C invokes a host callback via `@indirect` (`call_indirect`), it seamlessly crosses back into the host!
- **Dual Value Proposition (Why WCLAP Is Uniquely Strategic):**
  1. **Browser hosting:** Runs full-fidelity CLAP (multi-bus, sample-accurate events, polyphonic modulation, state streams) inside browser `AudioWorklet`s (`browser-test-host`, `openDAW`).
  2. **Cross-platform sandboxed native DAW hosting:** `WebCLAP/wclap-bridge` embeds Wasmtime inside a native `.clap`/`.vst3` bridge plugin so **one single `.wclap` binary** runs on macOS (arm64/x64), Windows, and Linux inside a strict memory sandbox — immune to ABI breaks, OS SDK churn, and DAW crashes!

#### WCLAP GUI Status & Gaps (Primary Source: `clap/ext/draft/webview.h`)

- Traditional CLAP GUI handles (`CLAP_WINDOW_API_COCOA`, `WIN32`, `X11`) are meaningless inside a WASM sandbox.
- CLAP v1.2.7+ introduced the **Draft Webview Extension (`CLAP_EXT_WEBVIEW = "clap.webview/3"`, `CLAP_WINDOW_API_WEBVIEW = "webview"`)**:
  - `clap_plugin_webview_t::get_uri(plugin, uri, cap)` returns the UI start page (e.g., `/index.html`).
  - `clap_plugin_webview_t::get_resource(plugin, path, mime, cap, data_stream)` streams HTML/JS/CSS/WASM UI assets directly out of the plugin (no external server needed!).
  - `clap_plugin_webview_t::receive(plugin, buf, size)` and `clap_host_webview_t::send(host, buf, size)` exchange binary `ArrayBuffer` messages between the plugin and the webview (`window.parent.postMessage` / `MessageEvent`).
- **Confirmed Gaps:**
  - `clap.webview/3` is still a **draft extension** — supported by `WebCLAP/browser-test-host`, `openDAW`, and Signalsmith examples, but **not yet natively supported by mainstream desktop DAWs** (Bitwig, REAPER, FL Studio) unless bridged via `wclap-bridge` (which itself is still maturing webview UI hosting on Windows/Linux).
  - For Blood DSP, this gap is cleanly bridged: our `<canvas>` + `blood_dsp_ui_cpu` `ui.wasm` (~60 KB) + minimal 50-LOC `index.html` can be bundled straight inside `Plugin.wclap/ui/` and served via `clap.webview/3` `get_resource()`!

---

### 1.4 Direct Web Audio `AudioWorklet` + WASM ESM & Industry Comparison

#### How Leading Audio Ecosystems Package WASM for the Web (Primary Sources)

| Framework / Ecosystem | Compilation Target & Toolchain | `AudioWorklet` & Memory Strategy | Inter-Thread & Packaging Architecture | Key Lessons for Blood DSP |
|---|---|---|---|---|
| **FAUST (`faustwasm`)** | Faust DSL -> direct LLVM/WASM backend (or `libfaust` compiled with Emscripten 6.0.3) | `faust2wasm.js` emits `dsp-module.wasm` + `dsp-meta.json` + `create-node.js` + `index.js`; supports mono + poly (`mixer-module.wasm` + `effect-module.wasm`), offline render, WAM2 & PWA export. | Pre-allocated linear-memory channel slices per block; JSON metadata drives auto-UI & MIDI polyphony. | Separating **`dsp-meta.json`** (reflection metadata from Blood's `blood_dsp_describe()`) from the raw `dsp.wasm` keeps `dsp.wasm` tiny and enables zero-boilerplate TS types, WAM2 `descriptor.json`, and auto-UI generation! |
| **Cmajor WASM** | Cmajor LLVM compiler -> bare zero-import WASM + JS wrapper (`cmaj generate --target=webaudio`) | Generates self-contained ES module (`cmaj-patch-connection.js`) encapsulating `AudioWorkletProcessor`, patch manifest (`.cmajorpatch`), and optional HTML/JS view (`gui/`). | Patch connection abstraction decouples UI from transport (same JS view talks to Web Audio Worklet OR native JUCE/CLAP host WebView!). | Decoupled **transport-agnostic JS controller** (`BloodPluginConnection`) lets the same browser UI drive Standalone `AudioWorklet`, WAM 2.0 `WamNode`, and WCLAP `clap.webview/3` without rewriting UI code. |
| **iPlug2 WAM2** (`IPlug/WEB/`) | C++17 -> Emscripten (`-sWASM=1`) splitting DSP (`IPlugWasmDSP.cpp` -> `AudioWorklet`) and IGraphics UI (`IPlugWasmUI.cpp` -> Canvas/WebGL2 main thread) | Runs full C++ DSP in `AudioWorklet` (`IPlugWAM`) and full C++ IGraphics UI in a **second WASM instance** on the main thread! | Emscripten `AudioWorklet` glue + WAM2 wrapper; suffers from large Emscripten JS/WASM bundle sizes (~1–4 MB) and Emscripten toolchain complexity. | Validates our **split 2-WASM architecture** (`dsp.wasm` in `AudioWorklet` + lazy-loaded `ui.wasm` on main thread) — while Blood `0.0.25` achieves **10×–30× smaller zero-import binaries** with zero Emscripten! |
| **Elementary Audio** | C++ core compiled to WASM (`@elemaudio/web-renderer`) driven by declarative JS functional graph | `WebRenderer` instantiates a single WASM audio graph engine inside `AudioWorkletProcessor`; main-thread JS diffs reactive audio trees and sends compact structural instructions over `MessagePort`. | Pure ESM/NPM distribution, zero COOP/COEP requirement (uses `MessagePort` for graph updates), tiny API surface for React/TS devs. | Proves that **defaulting to zero-config ESM with `MessagePort` fallback** (and upgrading transparently to `SharedArrayBuffer` when `crossOriginIsolated`) maximizes developer adoption! |
| **Rust `AudioWorklet` + `wasm-bindgen`** | `rustc --target wasm32-unknown-unknown` + `wasm-bindgen --target no-modules` (or custom patch) | Notorious friction: `AudioWorkletGlobalScope` lacks `TextDecoder`, `TextEncoder`, `fetch`, and ES `import` in older Safari -> Rust devs must polyfill `TextDecoder`, strip `wasm-bindgen` init glue, and pass compiled `WebAssembly.Module` + `ArrayBuffer` manually. | Often pairs `ringbuf`/custom JS `Atomics` SPSC ring over `SharedArrayBuffer` with manual `Float32Array` view caching. | Blood `0.0.25` **completely avoids `wasm-bindgen` friction**: `--target wasm32-unknown --emit cdylib` emits a clean, **zero-import** raw C-ABI `.wasm` directly usable with `WebAssembly.instantiate(module, {})` inside `AudioWorkletGlobalScope` with ZERO polyfills! |

#### Critical Web Audio & Browser Engineering Constraints (Primary-Source Verified)

1. **Render Quantum Size (`128` Frames Today, Variable via `renderSizeHint` Tomorrow):**
   - Web Audio 1.0 fixes the render quantum to **128 sample frames** (`2.67 ms` @ 48 kHz = 375 callbacks/sec).
   - Web Audio 1.1 adds `AudioContextOptions.renderSizeHint` (`"default"` | `"hardware"` | integer frames, e.g. `64`, `256`, `512`, `1024`). **2026 Browser Status:** Shipping in **Chromium / Chrome 153+**, **not yet supported in Firefox or Safari** (gracefully ignored as a hint).
   - **Blood DSP Rule:** Never hardcode `128` in `AudioWorkletProcessor` or WASM DSP! Read `const frames = outputs[0][0].length` dynamically on each `process()` call, lazily grow staging buffers only if `frames > stagingCap` (never during steady state), and slice through Blood's existing `EventSlice` (`BLOCK_SIZE = 32 | 64`) so both `128` and arbitrary `renderSizeHint` quanta work seamlessly.

2. **Zero-GC JavaScript Glue Inside `AudioWorkletProcessor.process()` + `memory.buffer` Detachment:**
   - Allocating *anything* inside `process()` (even `[a, b]`, `{ ... }`, `new Float32Array(...)`, or `Object.keys(...)`) triggers V8/JSC/SpiderMonkey minor GCs on the audio thread, causing audible clicks under load.
   - **Mandatory Pattern:**
     ```js
     // Pre-allocated once in init() — ZERO allocations in process():
     this._cachedBuffer = null;
     this._inViews = new Array(numInCh);
     this._outViews = new Array(numOutCh);

     _refreshViewsIfDetached() {
       const buf = this._wasm.memory.buffer;
       if (buf === this._cachedBuffer) return; // 1 pointer comparison on hot path!
       this._cachedBuffer = buf;
       for (let c = 0; c < this._numIn; c++) {
         this._inViews[c] = new Float32Array(buf, this._inPtrs[c], this._maxFrames);
       }
       for (let c = 0; c < this._numOut; c++) {
         this._outViews[c] = new Float32Array(buf, this._outPtrs[c], this._maxFrames);
       }
     }
     ```
     Whenever WASM executes `memory.grow` (e.g., during `setState` or preset load), the old `WebAssembly.Memory.buffer` `ArrayBuffer` is **detached** (`byteLength === 0`), silently turning cached `Float32Array` views into zero-length arrays! The single `buf === this._cachedBuffer` check catches detachment with ~1 ns overhead and zero hot-path allocation.

3. **Inter-Thread Communication: `SharedArrayBuffer` (`Atomics` SPSC) vs. `MessagePort` & `COOP`/`COEP`:**
   - `SharedArrayBuffer` (SAB) enables lock-free, zero-GC SPSC ring buffers (`Int32Array` read/write cursors with `Atomics.load`/`Atomics.store` + `Float32Array`/`Uint8Array` payload ring) for continuous parameter automation, MIDI, and 60 fps oscilloscope/160-band FFT telemetry (`Spectral Afterimage`).
   - **Security Prerequisite (`globalThis.crossOriginIsolated === true`):** Browsers gate `SharedArrayBuffer` behind Cross-Origin Isolation HTTP headers:
     - `Cross-Origin-Opener-Policy: same-origin`
     - `Cross-Origin-Embedder-Policy: require-corp` — **Supported across Chrome, Firefox, and Safari**, but requires all cross-origin subresources (CDN images/scripts) to send `CORP`/`CORS`.
     - `Cross-Origin-Embedder-Policy: credentialless` — **Supported in Chrome (full) and Firefox (HTTP header only; iframe attribute lagged), but NOT supported in Safari/WebKit!**
   - **Blood DSP Rule (Dual-Transport Bridge):** Auto-detect `const useSab = Boolean(globalThis.crossOriginIsolated && typeof SharedArrayBuffer === 'function')`. When `true`, route parameters, MIDI, commands, and `TelemetryBus` frames over lock-free `SharedArrayBuffer` rings (zero `postMessage` allocations); when `false` (static hosts, GitHub Pages, embedded iframes without COOP/COEP, or sites using `COEP: credentialless` on Safari), transparently fall back to **coalesced `MessagePort` batches** (pre-allocated transferable `ArrayBuffer` ping-pong pool for telemetry so even the fallback avoids continuous GC pressure!).

4. **No Hardware FTZ/DAZ Control Register in WebAssembly:**
   - Native desktop builds wrap `MXCSR` (`0x8040`) / `FPCR.FZ` (`1 << 24`) outside `process()` in the outer C shim ([02-blood-language-capabilities.md](./02-blood-language-capabilities.md) §5.4).
   - **WebAssembly has NO floating-point control register** — IEEE-754 subnormals are strictly preserved by spec, and on x86-64 browsers subnormal arithmetic in IIR filters or decaying reverb tails (`Reverberb`) causes **10×–100× CPU spikes**.
   - **Blood DSP Rule:** Algorithmic anti-denormal protection (`audio.DENORM_BIAS = 1.0e-18f32`, alternating-sign DC bias, or periodic `flush_denorm()` in every feedback loop — already standard in `pkg/audio` and verified in our `probe1.wasm` WAT loop!) is **mandatory in `blood_dsp_core`**, ensuring identical glitch-free performance on WASM and native CPUs alike.

5. **WASM SIMD128 Browser Support:**
   - **Universal baseline across all modern browsers:** Firefox 89+ (Jun 2021), Chrome/Edge 91+ (May 2021), Safari 16.4+ (Mar 2023) — >97% global browser coverage.
   - Blood `0.0.25` enables `+simd128,+bulk-memory,+mutable-globals,+sign-ext,+nontrapping-fptoint` by default on `wasm32-unknown` (and we empirically verified `BLOOD_CPU=-mno-simd128` emits a 0-`v128` scalar fallback if an app ever requires legacy pre-16.4 Safari support).

6. **WebMIDI & `AudioContext` Autoplay Constraints:**
   - **WebMIDI (`navigator.requestMIDIAccess`):** Supported natively in **Chrome, Edge, Opera, and Firefox 108+**. **Safari (macOS and iOS/iPadOS) has NO native Web MIDI API support** (WebKit declined it on fingerprinting/SysEx security grounds; macOS Safari 18.4+ requires a third-party CoreMIDI web extension). Blood DSP's standalone web playground must therefore always pair optional WebMIDI with a built-in clickable/QWERTY MIDI keyboard and WAM2 `wam-midi` event input.
   - **Autoplay Gesture Unlock:** All browsers create `AudioContext` in `'suspended'` state until a user gesture (`pointerdown`/`click`/`keydown`) invokes `await audioContext.resume()`. Standalone templates must surface an unobtrusive click-to-start overlay or auto-resume on first UI interaction.

7. **Streaming Compilation & Bundling `AudioWorklet` Modules (Vite / CORS / Blob URLs):**
   - **`fetch()` does NOT exist in `AudioWorkletGlobalScope`**, and `WebAssembly.compileStreaming()` rejects `blob:`/`data:` URLs or servers missing `Content-Type: application/wasm`.
   - **Bulletproof Cross-Browser Loading Sequence:**
     1. On the **main thread**, compile once via `WebAssembly.compileStreaming(fetch(wasmUrl))` with automatic fallback to `fetch(wasmUrl).then(r => r.arrayBuffer()).then(WebAssembly.compile)`.
     2. Register the worklet module via `await audioContext.audioWorklet.addModule(workletUrl)`:
        - **ESM / Vite / Bundlers:** Use `new URL('./worklet.js', import.meta.url)` (or Vite `?worker&url`), keeping the worklet file a **self-contained single-file ES module with zero external relative imports** (Safari throws opaque `AbortError: Unable to load a worklet's module` on unresolved imports or non-`application/javascript` MIME types!).
        - **Zero-Config / Single-File CDN / WAM2 Option:** Inline the minified worklet string into `URL.createObjectURL(new Blob([src], { type: 'application/javascript' }))` (the same pattern WAM2 SDK's `addFunctionModule` uses) so cross-origin CDN hosting never fails `addModule` CORS checks.
     3. Pass the pre-compiled `WebAssembly.Module` into `new AudioWorkletNode(ctx, name, { processorOptions: { dspModule, sabHandles, ... } })`, and call `WebAssembly.instantiate(dspModule, {})` inside the worklet (sub-millisecond cold start, shared compiled machine code across multiple plugin instances!).

---

## 2. Empirical Verification on Local Blood `0.0.25` (`wasm32-unknown` & `wasm32-wasip1`)

All five probes were isolated in the session scratch directory (`scratch/blood-wasm-probes/`) outside `/Users/helge/code/blood-dsp`, compiled with `/Users/helge/.blood/bin/blood` (`blood 0.0.25`, store vintage `#e480e909`), `BLOOD_CC=/opt/homebrew/opt/llvm/bin/clang` (LLVM 23), and `BLOOD_WASM_LD=/opt/homebrew/bin/wasm-ld`, disassembled with `wasm-tools`, and executed live on `node v22.22.3` (V8).

### 2.1 Master Empirical Probe Summary Table

| Probe | Blood Features Tested | Target & Flags | Raw Size | Gzip (`-9`) | WASM Imports | Runtime Verification (`node v22.22.3`) |
|---|---|---|---|---|---|---|
| **Probe 1 (`probe1.wasm`)** | `simd<f32, 4>` 4-lane biquad, `DENORM_BIAS`, `std.hot` (`try_box_new_shared_with_key`, `try_box_lease`, `box_restore`, `try_box_take`), `Box<DspState>`, `std.sync.Atomic<u32>`, `Ptr`/`MutPtr` | `--release --target wasm32-unknown --emit cdylib` | **15,098 B** (14.7 KiB) | **6,405 B** (6.25 KiB) | **0 (`[]`)** | **PASS:** Exact output `[0.25, 0.5, -0.25, 0.125, 0.1875, 0.375, -0.1875, 0.09375]`; disjoint & in-place (`in == out`) both pass; 0 pages grown during `process()`; **87 SIMD128 ops**; **`3.68 ns/sample`** (`0.018%` RT @ 48 kHz) |
| **Probe 1 Scalar (`probe1_nosimd.wasm`)** | Same code with `BLOOD_CPU=-mno-simd128` | `--release --target wasm32-unknown --emit cdylib` | **15,995 B** | — | **0 (`[]`)** | **PASS:** Confirmed **0 `v128`/`f32x4` ops** (clean scalar fallback) |
| **Probe 1 WASI (`probe1_wasip1.wasm`)** | Same code targeting WASI Preview 1 | `--release --target wasm32-wasip1 --emit cdylib` | **19,245 B** | — | **1** (`wasi_snapshot_preview1.proc_exit`) | **PASS (Build):** Emits `memory`, `__wasm_call_ctors`, and all `@export`s; omits `blood_alloc`/`blood_free`/`__blood_last_trap_ptr` |
| **Probe 1 Slice Trap (`probe1_slice.wasm`)** | `@export fn(in: [f32], mut out: [f32])` with `in == out` aliasing | `--release --target wasm32-unknown --emit cdylib` | — | — | **0 (`[]`)** | **Verified Gotcha:** Disjoint `[1,2,3,4] -> [2,4,6,8]` passes; aliased `in == out` throws **`RuntimeError: unreachable`**, writes `{ kind: 9, exprId: 0xFFFFFFFF }` to `__blood_last_trap_ptr()` (no `setjmp` firewall!) |
| **Probe 2 (`probe2_audio.wasm`)** | First-party **`pkg/audio`**: `audio.CytomicSvf`, 4-stage ZDF `audio.LadderFilter`, `audio.tanh7`, `audio.DENORM_BIAS` | `--release --target wasm32-unknown --emit cdylib` | **17,016 B** (16.6 KiB) | **7,297 B** (7.13 KiB) | **0 (`[]`)** | **PASS:** 128-frame 440 Hz sine -> smooth filtered ramp, peak `0.619605`, `pa_destroy: 1`, 18 pages (`1.125 MiB`) total |
| **Probe 3 (`probe3_wclap_full.wasm`)** | **Full WCLAP32 ABI:** C `clap_entry_shim.c` (`const clap_plugin_entry_t clap_entry`), Blood built-in `malloc`, growable `__indirect_function_table` | `wasm32-unknown --emit cdylib` + `BLOOD_WASM_LD` (`--export=clap_entry --export=malloc --export-table --growable-table`) | **2,652 B** (2.59 KiB) | **1,415 B** (1.38 KiB) | **0 (`[]`)** | **PASS:** `clap_entry @ 1048576` (`v1.2.11`); `table.get(initIdx)(0)` calls C -> Blood `wclap_ping(0) == 42` -> returns `1`; `malloc(256)` returns 16-byte aligned ptr `1048896`; `table.grow(1)` succeeds (`4 -> 5`) |
| **Probe 4 (`probe4_ui_web.wasm`)** | First-party **`pkg/ui` + `pkg/ui/web`**: `ui.web.Surface<Msg>` headless layout + button step | `--release --target wasm32-unknown --emit cdylib` | **752,575 B** (735 KiB) | **272,007 B** (265.6 KiB) | **0 (`[]`)** | **PASS:** `uiw_smoke()` returns `quads+runs = 2` cleanly on Node v22 (57 memory pages = `3.65 MiB`) |
| **Probe 5 (`probe5_indirect.wasm`)** | Blood `@indirect` in `extern service` invoking host callback injected into growable `__indirect_function_table` | `wasm32-unknown --emit cdylib` + `--export-table --growable-table` | — | — | **0 (`[]`)** | **PASS:** Emits `call_indirect`; `tbl.grow(1); tbl.set(1, e.ind_double); e.ind_invoke(1, 21.5)` returns **`43`** |

### 2.2 Exact Compiler Flags, Exports, Imports & SIMD128 Disassembly

1. **Exact `wasm-ld` Command Invoked by Blood `0.0.25` (`wasm32-unknown --emit cdylib`):**
   ```text
   wasm-ld ... --gc-sections --stack-first -z stack-size=1048576 --no-entry
     --export-if-defined=__wasm_call_ctors --export-memory --lto-O3 -O3 --strip-all
     --mllvm=-mattr=+simd128,+bulk-memory,+mutable-globals,+sign-ext,+nontrapping-fptoint
   ```
   *(Initial linear memory is `17` pages = `1,114,112` bytes: 1 MiB `--stack-first` stack guard + 64 KiB static/heap base at `1048576`.)*

2. **Exact Exports & Imports of `probe1.wasm` (Zero Imports!):**
   ```wat
   ;; Imports: NONE (no import section exists in binary!)
   (table (;0;) 1 1 funcref)
   (memory (;0;) 17)
   (global (;0;) (mut i32) i32.const 1048576)
   (export "memory" (memory 0))
   (export "__wasm_call_ctors" (func 0))
   (export "blood_alloc" (func 4))
   (export "blood_free" (func 5))
   (export "__blood_last_trap_ptr" (func 6))
   (export "dsp_create" (func 43))
   (export "dsp_destroy" (func 44))
   (export "dsp_process_simd4" (func 45))
   (export "dsp_root" (func 46))
   (export "dsp_set_gain" (func 47))
   ```

3. **Verified WASM SIMD128 Inner Loop (`wasm-tools print probe1.wasm`, `dsp_process_simd4`):**
   ```wat
   loop ;; label = @3
     ...
     v128.load32_zero
     v128.load32_lane 1
     v128.load32_lane 2
     v128.load32_lane 3
     v128.const i32x4 0x219392ef 0x219392ef 0x219392ef 0x219392ef  ;; DENORM_BIAS (1.0e-18f32)
     f32x4.add                  ;; xv = x + DENORM_BIAS
     local.tee 24
     f32x4.mul                  ;; b0 * xv
     f32x4.add                  ;; y = b0 * xv + z1
     local.tee 15
     f32x4.mul                  ;; y * gain
     v128.store align=4         ;; single 128-bit SIMD store
     local.get 18
     local.get 24
     f32x4.mul                  ;; b2 * xv
     local.get 16
     local.get 15
     f32x4.mul                  ;; a2 * y
     f32x4.sub                  ;; nz2 = b2*xv - a2*y
     local.set 14
     ...
     f32x4.mul / f32x4.sub / f32x4.add  ;; nz1 = b1*xv - a1*y + z2
   ```
   **Zero bounds checks inside the loop**, pure 128-bit `f32x4` ALU, and `v128.store align=4`. *(Optimization tip: loading via `std.simd.f32x4.load_slice` on aligned staging buffers fuses the 4 lane loads into a single `v128.load`.)*

4. **Verified `std.hot` Memory Footprint on `wasm32-unknown`:**
   - Unlike native macOS/Linux (where `std.hot` reserves a 4 MiB anonymous `mmap`), on `wasm32-unknown` calling `dsp_create()` grew linear memory by **only 1 page (64 KiB)** (`17 -> 18` pages = `1.125 MiB` total), and steady-state `dsp_process_simd4()` grew **0 pages** (`18 -> 18`)!

### 2.3 Confirmed Blood `0.0.25` WASM Gaps & Gotchas

| # | Gap / Gotcha | Empirical Evidence | Verified Workaround for Blood DSP |
|---|---|---|---|
| **G1** | **No `setjmp` trap firewall on `wasm32`** | `probe1_slice.wasm` aliased `in == out` threw `WebAssembly.RuntimeError: unreachable` and wrote `{ kind: 9, exprId: 0xFFFFFFFF }` to `__blood_last_trap_ptr()` (without unwinding stack or `std.hot` leases). | Always cross WASM FFI via `Ptr<f32>`/`MutPtr<f32>` (never aliased slices), wrap JS `process()` in `try/catch (WebAssembly.RuntimeError)`, decode `__blood_last_trap_ptr()` via `pkg/ui/web/js/trap.js` logic, mark instance poisoned, output silence, and optionally cold-reinstantiate from cached param state. |
| **G2** | **Single-threaded WASM only (`Tasks.width() == 1`)** | `docs/guide/ffi.md`: `PoolTasks` runs inline; no `wasm32-threads` shared linear memory. | Ideal for `AudioWorklet` (DSP runs on 1 RT thread). Run UI in a separate main-thread WASM instance and bridge Audio <-> Main via JS `SharedArrayBuffer` SPSC rings (or `MessagePort`). Background IR/wavetable builds run in a separate Web Worker WASM instance and stream completed bytes across! |
| **G3** | **Keep-alive anchor required for `--emit cdylib`** | Verified in `bench/wasm/blood/bench.blood` & Probes 1–5: `cdylib` rooted at `entry:` dead-strips `@export` functions not transitively referenced by `entry:`. | Include one tiny `@export("blood_dsp_wasm_root")` anchor referencing the 8–10 `blood_dsp_wasm_v1` exports (never invoked in production, costs <100 bytes). |
| **G4** | **`package.blood` `ld_flags` allowlist blocks WCLAP linker flags** | `docs/guide/ffi.md`: wasm `ld_flags` allows only `--allow-undefined`, `--export-memory`, `-L<dir>`. Blood also hides C `clap_entry` by default, and already defines `malloc` internally (defining `malloc` in C causes `duplicate symbol: malloc`). | `blood-dsp build --formats wclap` transparently invokes Blood with a 2-line `BLOOD_WASM_LD` wrapper appending `--export=clap_entry --export=malloc --export-table --growable-table --max-memory=<bytes>` (using Blood's built-in `malloc`!). |
| **G5** | **`--emit staticlib` refused on `wasm32-unknown-unknown`** | Exact error: `error: --staticlib is supported for arm64 Apple and Linux ELF targets only; 'wasm32-unknown-unknown' is not supported`. | Unnecessary on WASM: `--emit cdylib` directly compiles and links `Ffi.common.c_sources` (like `clap_entry_shim.c`) into the final `.wasm`! |
| **G6** | **`pkg/audio` manifest declared `caps: [.Fs]` in `0.0.25` *(RESOLVED in `0.0.26`!)*** | In `0.0.25`, `blood pkg lock` refused `caps: []` on `probe2_audio` (`cannot grant 'audio' capability '.Fs'`). **Resolved in Blood `0.0.26`:** upstream dropped `caps: [.Fs]` -> **`caps: []`** by removing the 4 file-writing WAV helpers (retaining all in-memory `encode_wav_*`/`decode_wav*`). Re-verified on `0.0.26`: `probe_audio_v26` (`caps: []` + `pkg/audio`) compiles to **`7,737 B`** with **`imports: []`**, and `probe_wclap_v26` (`caps: []` + `pkg/audio` + WCLAP32) compiles to **`3,401 B`** with **`imports: []`**. | **No workaround needed on Blood `0.0.26+`:** `blood_dsp_core` (`caps: []`) directly depends on `Dep { name: "audio", source: .Blood }` on both native and `wasm32-unknown`! |
| **G7** | **macOS requires Homebrew LLVM + `lld` for WASM (and avoid Clang `23.1.1`)** | Apple's `/usr/bin/clang` lacks the `wasm32` target; `docs/targets.md` requires `brew install llvm lld` + `BLOOD_CC` / `BLOOD_WASM_LD`. Blood `0.0.26` also warns against Clang `23.1.1` loop-vectorization miscompiles. | `blood-dsp build --formats wasm,wam2,wclap` auto-detects Homebrew **Clang 22 (`llvm@22`) or Clang 23.1.8+** + `/opt/homebrew/bin/wasm-ld` (Linux: `clang` + `wasm-ld`) and emits an actionable diagnostic if missing. |
| **G8** | **`wasm32-wasip1` omits freestanding exports & imports `proc_exit`** | `probe1_wasip1.wasm` imported `wasi_snapshot_preview1.proc_exit` and did not export `blood_alloc`/`blood_free`/`__blood_last_trap_ptr`. | Standardize all three Blood DSP web targets (`wasm`, `wam2`, `wclap`) on bare **`wasm32-unknown`** (`0` imports, built-in `blood_alloc`/`malloc`/`__blood_last_trap_ptr`). Only opt into `wasm32-wasip1` if a future plugin explicitly requires WASI virtual filesystem access. |

---

## 3. Browser GUI Architecture Analysis for Blood DSP

### 3.1 Direct Inspection of Blood `0.0.25`'s Built-In `pkg/ui/web` (`ui.web.Surface<Msg>`)

Inspected directly from `anomalyco/blood` (`v0.0.25`) `pkg/ui/web/{package.blood,surface.blood,js/window.js,js/render.js,js/host.js,js/trap.js}` and empirically compiled in **Probe 4 (`probe4_ui_web.wasm`)**:

- **Blood Side (`surface.blood`):** Wraps headless `ui.Scene<Msg>` + `ui.Window` with **zero host imports**. Exposes `Surface.step` / `step_with` writing a 128-byte (32-word) `FrameHeader` (`ABI_VERSION = 2`, plane counts, `ui.Wakeup` scheduling state `Idle | At | Now`, focus/selection/modal flags) and 12 growable zero-copy copy-out planes (`QuadInst`, `TriInst`, `IconRun`, `TextRun`, `GlyphInst`, `StrokeInst`, `ImageInst`, `ClipRect`, `text` UTF-8 bytes, `A11yNode` controls, control `names`, `SurfaceWire` portals).
- **JavaScript Runtime (`pkg/ui/web/js/`):**
  - **`render.js` (Dual Renderer):** Probes `navigator.gpu` and boots a **WebGPU primary renderer** (`ui.wgsl` instanced shape shader + sRGB multi-band compositing onto 2D label canvases), with an **automatic Canvas 2D fallback** (`drawQuads2d` rounded rects/gradients/clips/strokes + `labels` text drawing) when WebGPU is unavailable.
  - **`host.js` + `editor.js`:** Mounts an invisible semantic DOM accessibility mirror (`#access`, `#access-overlay`, polite/assertive ARIA live regions, native `<input>` overlays) synchronized with Blood's `A11yNode` plane — delivering full keyboard navigation, screen-reader support, and native browser IME/clipboard editing.
  - **`window.js` + `trap.js`:** Loads the zero-import `.wasm`, grows linear-memory plane scratch buffers lazily via `blood_alloc`/`blood_free`, and decodes `WebAssembly.RuntimeError` traps via `__blood_last_trap_ptr()`.
- **Empirical Footprint (`probe4_ui_web.wasm`):** **752,575 bytes raw / 272,007 bytes gzipped**, **0 imports**, runs cleanly in Node v22 (`57` memory pages = `3.65 MiB`). Note: requires `Dep { name: "ui", allow_ffi: true, allow_callbacks: ["blood_ui_live_relayout_cb"] }` at lock time (even though all native shell C sources are dead-stripped on `wasm32-unknown`!).

### 3.2 Three-Way Browser GUI Comparison for Blood DSP

| Criterion | **(A) `blood_dsp_ui_cpu` SIMD WASM Rasterizer -> `<canvas>`** *(Recommended Default)* | **(B) Blood `pkg/ui/web` (`ui.web.Surface` WebGPU/Canvas2D + DOM A11y)** *(Opt-In)* | **(C) Lightweight HTML / Web Component GUI (`<blood-dsp-controls>`)** *(Auto-GUI / Custom Opt-In)* |
|---|---|---|---|
| **Visual Parity with Desktop Tier-1 UI** | **100% pixel-identical** (same `blood_dsp_ui_cpu` SIMD rasterizer, same fonts/sprites/dirty tiles as macOS/Win/Linux!) | **~90% similar** (WebGPU `ui.wgsl` vs Canvas 2D fallback vs native browser system fonts subtly differ from desktop CPU rasterizer) | **Different** (browser-native HTML/CSS styling, separate UI code unless auto-generated from `ParamSpec`) |
| **Gzipped Main-Thread UI Bundle** | **~40–90 KB** (`ui.wasm` + ~4 KB JS canvas/input shim; **0 bytes added to `dsp.wasm`!**) | **~270–350 KB** (`ui.wasm` + ~35 KB `pkg/ui/web/js/*` + `ui.wgsl`) | **~5–15 KB** (pure JS/CSS Web Component; zero UI WASM) |
| **Browser Compatibility** | **100% universal** (Canvas 2D `putImageData` works everywhere since 2010 — zero WebGPU/WebGL driver bugs!) | **High** (WebGPU on Chrome/Edge/Safari 26+/Firefox; automatic Canvas 2D fallback on older browsers) | **100% universal** |
| **WAM 2.0 Shadow DOM (`createGui()`) Fit** | **Excellent:** `<canvas>` inside Shadow DOM; zero global `<style>` injection needed | **Moderate friction:** `host.js` uses document-level `#surface`/`#access`/`#overlay` IDs and `document.head` `<style>` — needs Shadow-DOM scoping patch for multi-instance WAM hosts! | **Excellent:** Native Web Component / Shadow DOM |
| **WCLAP `clap.webview/3` Fit** | **Excellent:** Bundle 50-LOC `index.html` + `ui.wasm` inside `.wclap/ui/` served by `get_resource()`; binary `TelemetryBus` packets flow cleanly over `webview.send`/`receive` | **Good** (larger bundle inside `.wclap.tar.gz`) | **Excellent** (smallest `.wclap.tar.gz` bundle) |
| **High-DPI & Dirty-Rect Performance** | **60–120 fps** easily for plugin editors (`720×420` @ 2× = 600K px; dirty-tile `putImageData(imgData, 0, 0, dx, dy, dw, dh)` updates only moving knobs/meters/waterfalls!) | **60–120 fps** hardware-accelerated on WebGPU; strong for text-heavy / resizable dashboards | **60–120 fps** for standard controls; canvas still needed for live 160-band waterfall (`Spectral Afterimage`) |
| **Accessibility & Text Input (IME)** | Basic canvas; pair with invisible `<input>` overlay for Blood DSP's inline numeric unit-entry popover + ARIA slider mirror for focused knob | **Best-in-class built-in** (`A11yNode` DOM mirror + `js/editor.js` IME/clipboard/screen-reader) | **Native DOM A11y** out of the box |

> **Important Browser `ImageData` + `SharedArrayBuffer` Gotcha:** `new ImageData(new Uint8ClampedArray(mem.buffer, ptr, len), w, h)` **throws a `TypeError`** if `mem.buffer` is a `SharedArrayBuffer`! Because Blood `0.0.25`'s main-thread `ui.wasm` uses a **non-shared** `WebAssembly.Memory` (completely separate from the `SharedArrayBuffer` used for AudioWorklet <-> Main parameter/telemetry rings), `new Uint8ClampedArray(uiExports.memory.buffer, fbPtr, w * h * 4)` wraps a standard `ArrayBuffer` and passes **zero-copy** directly into `new ImageData(...)` -> `ctx.putImageData(img, 0, 0, dirtyX, dirtyY, dirtyW, dirtyH)`!

---

## 4. Recommended Web / WASM Target Architecture for Blood DSP

### 4.1 Core Principle: One Pure Blood Plugin Codebase -> Three Web Packaging Targets

Just as desktop builds project one Blood plugin (`PluginShared`, `MainThread`, `AudioProcessor`, `Editor`) across CLAP, VST3, AUv2, AUv3, LV2, and Standalone via `blood_dsp_cabi`, **Web builds project the exact same plugin across Standalone `AudioWorklet` ESM, WAM 2.0, and WCLAP32** with zero plugin-code modifications:

```mermaid
flowchart TD
    subgraph Plugin["Single Pure Blood Plugin Codebase (Zero Web-Specific Plugin Code!)"]
        Core["MyPlugin: PluginShared + MainThread + AudioProcessor + Editor\n(blood_dsp_core + blood_dsp_params + blood_dsp_synth + blood_dsp_ui_cpu)"]
    end

    subgraph Build["blood-dsp build --target wasm32-unknown --release"]
        DspWasm["dsp.wasm (bare wasm32-unknown, 0 imports, SIMD128)\n~25-90 KB gzipped | blood_dsp_wasm_v1 exports\nPtr/MutPtr staging, Box Instance std.hot, DENORM_BIAS"]
        UiWasm["ui.wasm (lazy-loaded main thread, 0 imports, SIMD128)\n~40-90 KB gzipped | blood_dsp_ui_cpu dirty-rect RGBA\n(or optional pkg/ui/web Surface)"]
        WclapWasm["MyPlugin.wclap.wasm (0 imports, SIMD128)\nReuses shims/clap_entry + BLOOD_WASM_LD:\n--export=clap_entry --export=malloc --export-table --growable-table"]
        Meta["plugin-meta.json (emitted via blood_dsp_describe())\nBus layout, ParamSpecs, Units, Presets, Initial Size"]
    end

    Core --> DspWasm
    Core --> UiWasm
    Core --> WclapWasm
    Core --> Meta

    subgraph Targets["Three Shipping Web Targets (blood-dsp build --formats wasm,wam2,wclap)"]
        T1["1. Standalone ESM (--formats wasm)\nindex.js + worklet.js + dsp.wasm + ui.wasm + index.d.ts\nDual Transport: SAB SPSC Ring + MessagePort Fallback\nWebMIDI + QWERTY Fallback + Autoplay Resume Helper"]
        T2["2. WAM 2.0 Plugin (--formats wam2)\ndescriptor.json + index.js (WebAudioModule) + BloodWamProcessor\nZero-GC WamEvent -> WASM ring + WamGroup routing\nShadow DOM createGui() mounting canvas ui.wasm"]
        T3["3. WCLAP32 Bundle (--formats wclap)\nMyPlugin.wclap.wasm or MyPlugin.wclap/ (.tar.gz)\nOptional clap.webview/3 UI bundle (index.html + ui.wasm)\nRuns in browser-test-host / openDAW / native wclap-bridge!"]
    end

    DspWasm --> T1
    UiWasm --> T1
    Meta --> T1

    DspWasm --> T2
    UiWasm --> T2
    Meta --> T2

    WclapWasm --> T3
    UiWasm -. "clap.webview/3" .-> T3
    Meta --> T3
```

### 4.2 Exact `blood_dsp_wasm_v1` Export ABI (Zero-Import `wasm32-unknown`)

Every Blood DSP web build (`wasm` and `wam2`) exposes a minimal, 100% zero-GC, raw-pointer WASM ABI (matching `blood_dsp_v1` semantics while avoiding aliased slice traps):

| Export Symbol | Signature (WASM32) | Purpose & Memory Contract |
|---|---|---|
| `memory` | `WebAssembly.Memory` | Exported linear memory (initial 17 pages = 1.06 MiB; growable on init/state load, **0 growth during `process`**) |
| `__wasm_call_ctors` | `() -> ()` | Called once immediately after `WebAssembly.instantiate(mod, {})` |
| `blood_alloc` / `blood_free` | `(u32, u32) -> u32` / `(u32, u32) -> ()` | Pre-allocates channel staging, event, state, and telemetry buffers on init (never called in `process()`) |
| `__blood_last_trap_ptr` | `() -> u32` | Decodes 16-byte `{ kind, exprId, fnPtr, fnLen }` if `WebAssembly.RuntimeError` ever fires |
| `bdsp_wasm_describe` | `(out_ptr: u32, cap: u32) -> u32` | Writes JSON/binary `PluginMeta` + `ParamSpec[]` + `BusLayout` for build-time metadata & runtime introspection |
| `bdsp_wasm_create` | `(sample_rate: f32, max_block: u32) -> u64` | Allocates `Box<WasmPlugin>` in `std.hot`, runs `MainThread.activate()`, returns generation-tagged handle |
| `bdsp_wasm_destroy` | `(handle: u64) -> i32` | Runs `MainThread.deactivate(move proc)` (draining all `linear` assets) and frees handle |
| `bdsp_wasm_set_param` | `(handle: u64, param_id: u32, value: f64) -> i32` | Updates `ParamStore` atomic value (for non-event-queued updates) |
| `bdsp_wasm_process` | `(handle: u64, io_desc_ptr: u32, events_ptr: u32, event_count: u32, transport_ptr: u32, frames: u32) -> i32` | Runs `EventSlice` + `AudioProcessor.process()` over arbitrary `frames` (128 or `renderSizeHint`); writes outgoing MIDI/automation events & telemetry snapshot into pre-allocated linear buffers |
| `bdsp_wasm_save_state` / `load_state` | `(handle: u64, buf_ptr: u32, len: u32) -> i32` | Identical versioned `@derive(bind.Pack)` state codec as native CLAP/VST3/AU/LV2 — **presets are 100% binary-compatible between native desktop DAWs and the browser!** |
| `bdsp_wasm_latency` / `tail` | `(handle: u64) -> u32` | Reports latency in samples (`WamNode.getCompensationDelay`) and tail length (`u32::MAX` = infinite) |

### 4.3 Dual-Transport AudioWorklet <-> Main-Thread Bridge

To deliver zero-GC real-time performance where Cross-Origin Isolation is enabled **without** breaking zero-config embeds or Safari (`COEP: credentialless` unsupported), `packages/blood_dsp_web/` ships a unified dual-transport bridge:

```text
Transport Selection (automatic at AudioWorkletNode creation):
  if (globalThis.crossOriginIsolated && typeof SharedArrayBuffer === 'function')
      -> SabRingTransport
         • mainToAudioSab (64 KiB): Atomics SPSC ring carrying packed 24-byte events
           (param change, MIDI/MPE 3-byte msg, transport snapshot, UI command)
         • audioToMainSab (64 KiB): Atomics SPSC ring for outgoing MIDI/automation +
           TripleBuffer telemetry slot (peak meters, 160-band FFT waterfall, scope)
         • ZERO allocations in AudioWorkletProcessor.process()!
  else
      -> MessagePortTransport (Fallback — zero HTTP header requirements!)
         • Main -> Audio: coalesced batched Int32Array/Float32Array transfers at rAF / MIDI arrival
         • Audio -> Main: pre-allocated 2-buffer transferable ArrayBuffer ping-pong pool
           sent at UI frame cadence (30/60 Hz) — near-zero GC even without SAB!
```

### 4.4 Browser GUI Strategy (`ui.wasm` Split Architecture)

1. **Default (`--web-ui cpu-canvas`):** Compile `blood_dsp_ui_cpu` into a separate lazy-loaded `ui.wasm` loaded **only on the main thread** when the UI is opened (`createGui()` / `mountUi(container)`).
   - Receives `TelemetryBus` packets from `SabRingTransport` / `MessagePortTransport`, steps the Blood `UiModel` at `requestAnimationFrame`, rasterizes dirty 32×32 tiles via WASM SIMD128 into a non-shared linear-memory RGBA buffer, and blits only dirty bounding rects to `<canvas>` via `ctx.putImageData(imgData, 0, 0, x, y, w, h)`!
   - Handles `devicePixelRatio` via `ResizeObserver` (`devicePixelContentBoxSize` with `dpr` fallback), `PointerEvent` (`setPointerCapture` for smooth off-knob vertical drags!), wheel gestures (`ScrollAccumulator`), and a hidden `<input>` popover for Blood DSP's inline numeric unit-parsing editor.
   - Wrapped inside a **Shadow DOM** root so CSS/DOM isolation works cleanly in `sequencer.party`, `wam-studio`, Amped Studio, React/Next.js apps, and WCLAP `clap.webview/3` iframes.
2. **Opt-In (`--web-ui blood-web`):** Compiles `pkg/ui/web` (`ui.web.Surface`) with WebGPU + Canvas 2D + ARIA DOM mirror for plugins prioritizing native web typography, IME text fields, and screen-reader accessibility.
3. **Opt-In (`--web-ui dom`):** Emits a zero-WASM `<blood-dsp-controls>` Web Component auto-generated from `plugin-meta.json` (`ParamSpec[]`) for lightweight headless previews and rapid prototyping.

### 4.5 Proposed `blood-dsp` CLI Workflow & Workspace Additions

Extend the `blood-dsp` CLI (`tools/cli`) and workspace with a single quarantined web adapter package (`packages/blood_dsp_web/` + `shims/web/`):

```text
packages/
└── blood_dsp_web/             # Pure Blood wasm32-unknown export glue (blood_dsp_wasm_v1 + ui_wasm_v1)
shims/
└── web/
    ├── runtime/               # Shared zero-GC JS/TS runtime (<8 KB minified)
    │   ├── sab-ring.js        # Atomics SPSC ring + TripleBuffer telemetry
    │   ├── port-bridge.js     # Ping-pong MessagePort fallback
    │   ├── worklet-core.js    # Zero-GC AudioWorkletProcessor + memory.buffer detach & trap guard
    │   ├── canvas-ui.js       # Shadow DOM <canvas> dirty-rect blitter for ui.wasm
    │   └── midi-unlock.js     # WebMIDI + Safari QWERTY fallback + AudioContext gesture unlock
    ├── wam2/                  # Zero-GC BloodWamProcessor + WebAudioModule + descriptor.json template
    └── wclap/                 # WCLAP32 wasm-ld flag wrapper + optional clap.webview/3 index.html shell
```

**CLI Commands (Seamless Single-Codebase UX; `--format` accepted as an alias for `--formats`):**
```sh
# 1. Standalone AudioWorklet ESM package (+ optional local dev playground):
blood-dsp build examples/reverberb --formats wasm --release
blood-dsp preview examples/reverberb --web --port 8080   # local HTTP server w/ COOP/COEP headers + WebMIDI + QWERTY

# 2. WAM 2.0 plugin bundle (descriptor.json + index.js + worklet.js + dsp.wasm + ui.wasm):
blood-dsp build examples/reverberb --formats wam2 --release
# -> output/reverberb/wam2/{descriptor.json,index.js,worklet.js,dsp.wasm,ui.wasm,thumbnail.png}

# 3. WCLAP32 bundle (.wclap.wasm or .wclap/ + .wclap.tar.gz with optional clap.webview/3 UI):
blood-dsp build examples/reverberb --formats wclap --release
# -> output/reverberb/wclap/Reverberb.wclap/{module.wasm,ui/index.html,ui/ui.wasm} + Reverberb.wclap.tar.gz

# 4. Build ALL native + web formats in one command:
blood-dsp bundle examples/reverberb --formats clap,vst3,auv2,lv2,standalone,wasm,wam2,wclap --release

# 5. Automated Web/WASM Validation:
blood-dsp validate output/reverberb/ --web
# -> Node v22 headless WASM ABI/RT/0-growth/golden-WAV parity test vs native CLAP render
# -> WCLAP32 ABI validation (clap_entry, malloc, growable table, wclap-bridge/clap-validator!)
# -> Playwright Chromium/WebKit AudioWorklet + WAM2 descriptor schema check
```

### 4.6 Recommended Milestone Placement in the Blood DSP Master Plan (`M0` -> `M6`)

| Milestone | Web / WASM Deliverable | Rationale & Acceptance Gate |
|---|---|---|
| **M1** *(CI Guardrail — Low Cost)* | Add `blood check` / `blood build --target wasm32-unknown --emit cdylib` CI step on `blood_dsp_core`, `blood_dsp_params`, `blood_dsp_plugin`, and `examples/gain` + Node v22 headless golden audio parity check against native CLAP. | Costs <1 day in M1 and **guarantees** zero native-only assumptions leak into `blood_dsp_core` or `blood_dsp_params` during M2–M5; verifies bit-compatible state save/load and algorithmic denormal safety from Day 1. |
| **M3** *(Early Interactive Web Playgrounds)* | Ship **`--formats wasm`** (Standalone `AudioWorklet` ESM + dual SAB/`MessagePort` transport + `blood_dsp_ui_cpu` `<canvas>` `ui.wasm` + `blood-dsp preview --web`). | Unlocks instant zero-install browser demos for **`Reverberb`**, **`ThreeOhThree`**, **`PathogenFx`**, and **`PathogenArp`** right after M2/M3 — validating the 2-WASM split (`dsp.wasm` + `ui.wasm`), dirty-rect canvas blitting, Safari `MessagePort` fallback, and Safari QWERTY MIDI fallback early! |
| **M5 / M6** *(Full Web Plugin Standards)* | Ship **`--formats wam2`** (full WAM 2.0 `descriptor.json` + zero-GC `BloodWamProcessor` + `WamGroup` event routing + Shadow DOM `createGui()`) and **`--formats wclap`** (WCLAP32 `.wclap.wasm` / `.wclap.tar.gz` + `clap.webview/3` UI bundle + automated `wclap-bridge` validation). | Reuses the complete M5 CLAP/poly-mod/MPE/multi-bus architecture (`NineOhNine`, `Spectral Afterimage`, `Awakth`) so both WAM 2.0 (`wam-mpe`, `wam-midi`, `wam-transport`) and WCLAP32 ship with full-portfolio topology parity and pass real-host smoke tests (`sequencer.party`, `wam-studio`, `WebCLAP/browser-test-host`, `wclap-bridge`). |

---

## 5. Primary Sources Cited

- **Anomaly Blood `0.0.25` Toolchain & Repository (`github.com/anomalyco/blood`, tag `v0.0.25`):**
  - Local compiler binary `/Users/helge/.blood/bin/blood` (`blood 0.0.25`, store vintage `#e480e909`), `share/skill/std.sig`, `share/skill/pkg.sig`
  - `docs/targets.md` (`wasm32-unknown`, `wasm32-wasi`, `BLOOD_WASM_LD`), `docs/guide/ffi.md` (§WebAssembly)
  - `compiler/llvm/runtime/wasm.blood` (freestanding `wasm32-unknown-unknown` linear memory & weak `wasip1` runtime)
  - `bench/wasm/blood/{package.blood,bench.blood}` & `bench/wasm/run.mjs`
  - `pkg/audio/package.blood` & `pkg/ui/web/{README.md,package.blood,surface.blood,js/window.js,js/render.js,js/host.js,js/trap.js}`
- **WAM 2.0 (Web Audio Modules v2):**
  - `github.com/webaudiomodules/api` (branch `v2`): `src/types.d.ts`, `src/Abstract{WebAudioModule,WamNode,WamProcessor,WamGroup,WamParameterInfo}.d.ts`
  - `github.com/webaudiomodules/sdk`: `src/{WebAudioModule,WamNode,WamProcessor,WamEventRingBuffer}.js`
  - `github.com/webaudiomodules/sdk-parammgr`: `README.md`
- **WCLAP (WebAssembly CLAP):**
  - `github.com/WebCLAP/wclap-host-cpp` & `github.com/geraintluff/wclap-cpp`: `README.md` (`wclap32`/`wclap64` ABI specification)
  - `github.com/WebCLAP/wclap-host-js`: `README.md`, `es6/{wclap.mjs,wclap-plugin.mjs}`
  - `github.com/WebCLAP/wclap-bridge`: `README.md` (Wasmtime C-API native CLAP/VST3 bridge & WASI VFS paths)
  - `github.com/WebCLAP/browser-test-host`: `README.md`, `clap-audionode/{clap-audionode.mjs,clap-audioworkletprocessor.mjs}`
  - `github.com/free-audio/clap-wrapper`: `README.md`, `cmake/{wrap_wclap.cmake,make_clapfirst.cmake}`
  - `github.com/free-audio/clap`: `include/clap/ext/draft/webview.h` (`CLAP_EXT_WEBVIEW = "clap.webview/3"`)
- **Web Audio, WASM Frameworks & Browser Platform Compatibility:**
  - `github.com/grame-cncm/faustwasm`: `README.md`; `github.com/cmajor-lang/cmajor`: `README.md`; `github.com/iPlug2/iPlug2`: `IPlug/WEB/IPlugWAM.h`
  - W3C Web Audio API (`AudioWorklet`, `renderSizeHint`), MDN Web Docs & Can I Use (`Web MIDI API`, `Cross-Origin-Embedder-Policy: credentialless`, `WebAssembly SIMD128`).
