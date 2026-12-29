# Blood DSP Standard Library & Real-Time Safety Plan

**Document:** `docs/plans/02-dsp-stdlib-and-rt-safety.md`  
**Scope:** Complete engineering specification for Blood DSP's 4-layer real-time safety contract (including the `wasm32-unknown` RT-safety addendum), integration plan with Blood `0.0.25`'s first-party `pkg/audio`, and module-by-module design of **`blood_dsp_core`**, **`blood_dsp_params`**, **`blood_dsp_synth`**, **`blood_dsp_midi`** (incl. `blood_dsp_midi.sysex`), and **`blood_dsp_hw`** (`caps: []`).  
**Companion Plans:** [`00-blood-dsp-master-plan.md`](00-blood-dsp-master-plan.md), [`01-abi-and-format-adapters.md`](01-abi-and-format-adapters.md), [`03-gui-tooling-and-testing.md`](03-gui-tooling-and-testing.md).  
**Primary-Source Foundations:** [`01-local-plugins-audit.md`](../research/01-local-plugins-audit.md) (§3–5, §8–9), [`02-blood-language-capabilities.md`](../research/02-blood-language-capabilities.md) (§2–5, §7–8), [`03-plugin-frameworks-and-dsp-libs.md`](../research/03-plugin-frameworks-and-dsp-libs.md) (§3, §5), [`05-gui-embedding-and-rt-dsp.md`](../research/05-gui-embedding-and-rt-dsp.md) (Part 2), [`06-web-audio-and-wasm.md`](../research/06-web-audio-and-wasm.md) (§2, §4), [`07-midi-mpe-and-midi2.md`](../research/07-midi-mpe-and-midi2.md) (§5), [`08-sysex-and-hardware-editors.md`](../research/08-sysex-and-hardware-editors.md) (§5–7), and local Blood `0.0.25` toolchain (`std.sig`, `pkg.sig`, `references/language.md`, `references/traps.md`).

---

## Table of Contents

1. [Design Tenets & Blood `0.0.25` Language Contract](#1-design-tenets--blood-0025-language-contract)
2. [The 4-Layer Real-Time Safety Contract (& WebAssembly Addendum)](#2-the-4-layer-real-time-safety-contract--webassembly-addendum)
3. [Integration Strategy with First-Party `pkg/audio`](#3-integration-strategy-with-first-party-pkgaudio)
4. [Package 1: `blood_dsp_core` (`caps: []`)](#4-package-1-blood_dsp_core-caps-)
   - [4.1 Buffers, Multi-Bus Layouts & `ChannelPair`](#41-buffers-multi-bus-layouts--channelpair)
   - [4.2 Unified Event Stream, Block Slicing & `SoftBypass`](#42-unified-event-stream-block-slicing--softbypass)
   - [4.3 Wait-Free RT Concurrency (`SpscU64Ring`, `LinearAssetPipe`, `TripleBuffer`)](#43-wait-free-rt-concurrency-spscu64ring-linearassetpipe-triplebuffer)
   - [4.4 Math, `WrapIndex`, Denormals & 3-Axis SIMD](#44-math-wrapindex-denormals--3-axis-simd)
   - [4.5 Oscillators & Noise (`osc`)](#45-oscillators--noise-osc)
   - [4.6 Filters (`filters`)](#46-filters-filters)
   - [4.7 Envelopes & LFOs (`envelopes`)](#47-envelopes--lfos-envelopes)
   - [4.8 Delays & Reverbs (`delay`, `reverb`)](#48-delays--reverbs-delay-reverb)
   - [4.9 Waveshapers & ADAA (`nonlinear`)](#49-waveshapers--adaa-nonlinear)
   - [4.10 Oversampling & Arbitrary Rate Conversion (`rates`)](#410-oversampling--arbitrary-rate-conversion-rates)
   - [4.11 Dynamics & Sidechain (`dynamics`)](#411-dynamics--sidechain-dynamics)
   - [4.12 Spectral / FFT / STFT & Partitioned Convolution (`spectral`)](#412-spectral--fft--stft--partitioned-convolution-spectral)
5. [Package 2: `blood_dsp_params` (`caps: []`)](#5-package-2-blood_dsp_params-caps-)
   - [5.1 Declarative Parameter Schema & 9 Scaling Curves](#51-declarative-parameter-schema--9-scaling-curves)
   - [5.2 Bidirectional Unit Formatting & Locale-Independent Parsing](#52-bidirectional-unit-formatting--locale-independent-parsing)
   - [5.3 Dirty-Bitmask Lock-Free `ParamStore` (189+ Params & Source Tagging)](#53-dirty-bitmask-lock-free-paramstore-189-params--source-tagging)
   - [5.4 `Smoother` & `SmootherBank` (Audio-Thread Owned)](#54-smoother--smootherbank-audio-thread-owned)
   - [5.5 Versioned State Serialization, Migrations & Partial Presets](#55-versioned-state-serialization-migrations--partial-presets)
6. [Package 3: `blood_dsp_synth` (`caps: []`)](#6-package-3-blood_dsp_synth-caps-)
   - [6.1 `@derive(std.SoA)` 4-Lane Cross-Voice SIMD `VoiceManager` (MPE + MIDI 2.0 + CLAP Poly-Mod)](#61-derivestdsoa-4-lane-cross-voice-simd-voicemanager-mpe--midi-20--clap-poly-mod)
   - [6.2 Two-Pass Non-Recursive `ModMatrix`](#62-two-pass-non-recursive-modmatrix)
   - [6.3 BBT `TransportTracker` with Drift Hysteresis](#63-bbt-transporttracker-with-drift-hysteresis)
   - [6.4 `SequencerClock` & `ArpEngine`](#64-sequencerclock--arpengine)
7. [Package 4: `blood_dsp_midi` (`caps: []`, `needs {}`)](#7-package-4-blood_dsp_midi-caps--needs-)
   - [7.1 `M2-115-U` Appendix-D Bit-Scaling & UMP `MT=0x0..0xF`](#71-m2-115-u-appendix-d-bit-scaling--ump-mt0x00xf)
   - [7.2 Stateful `Midi1ByteParser`, `MpeZoneConfig` & Unified `MidiNormalizer`](#72-stateful-midi1byteparser-mpezoneconfig--unified-midinormalizer)
   - [7.3 `MidiOutputEncoder` & `SmfWriter` (`RP-001`)](#73-midioutputencoder--smfwriter-rp-001)
   - [7.4 `blood_dsp_midi.sysex`: MIDI 1.0 & UMP SysEx7/SysEx8/MDS Codecs](#74-blood_dsp_midisysex-midi-10--ump-sysex7sysex8mds-codecs)
8. [Package 5: `blood_dsp_hw` (`caps: []`, `service MidiHardware`)](#8-package-5-blood_dsp_hw-caps--service-midihardware)
   - [8.1 Effect-Isolated `service MidiHardware` & Deterministic Virtual-Synth Testing](#81-effect-isolated-service-midihardware--deterministic-virtual-synth-testing)
   - [8.2 Declarative `SysExParamBinding`, `DeviceProfile` & Base-Byte Preservation](#82-declarative-sysexparambinding-deviceprofile--base-byte-preservation)
   - [8.3 6-Byte-Aligned TX Pacer, 30–60 Hz Drag Coalescer & 2-Layer Echo Suppressor](#83-6-byte-aligned-tx-pacer-3060-hz-drag-coalescer--2-layer-echo-suppressor)
   - [8.4 `BulkTransferFsm`, `pkg/bsqlite` WAL Librarian & `TotalRecallChunk`](#84-bulktransferfsm-pkgbsqlite-wal-librarian--totalrecallchunk)
   - [8.5 Hybrid Audio/MIDI Topologies & Tiered Multitimbral Parameter Exposure](#85-hybrid-audiomidi-topologies--tiered-multitimbral-parameter-exposure)
9. [Milestone Delivery Plan (`M0`–`M6`) & Portfolio Mapping](#9-milestone-delivery-plan-m0m6--portfolio-mapping)

---

## 1. Design Tenets & Blood `0.0.25` Language Contract

All five pure-Blood DSP, MIDI, and hardware-editor packages — **`blood_dsp_core`**, **`blood_dsp_params`**, **`blood_dsp_synth`**, **`blood_dsp_midi`**, and **`blood_dsp_hw`** — are **100% pure Blood with `caps: []`** (zero OS capabilities, zero `std.Unsafe`, zero C FFI, zero GUI dependencies; `blood_dsp_hw` achieves direct OS MIDI I/O exclusively through the abstract typed `service MidiHardware` provided off the audio thread). They follow the exact architectural split proven across all 6 of Helge's existing plugin repos (`01-local-plugins-audit.md` §5.1) while eliminating the ~5× duplication of oscillators, filters, delays, smoothers, denormal guards, MIDI parsers, and sequencers — and compile cleanly to **both native CPUs (`arm64`/`x86_64`) and bare `wasm32-unknown` (SIMD128, 0 imports)**.

### Strict Blood `0.0.25` Language Constraints Honored Throughout This Spec

Every struct, trait, and code example in this specification obeys verified Blood `0.0.25` compiler rules (`02-blood-language-capabilities.md` §3–5, `references/language.md`):

| Constraint | Concrete Consequence for Blood DSP APIs |
|---|---|
| **No `dyn Trait`, no associated types, no generic trait methods** | Use **monomorphized generics** (`fn run<P: EffectProcessor>(...)`), **tagged `enum` dispatch** (e.g., `ScaleKind`, `SmoothStyle`, `FilterMode`, `WaveShape`), and **flat companion methods** (`Type.method(mut self, ...)`). |
| **No `+ - * /` operator overloading on user structs** | Expose explicit methods (`WrapIndex.advance()`, `Smoother.next()`); use direct `+ - * /` operators natively on `f32`, `f64`, and `simd<f32, N>` (proven to emit zero-overhead NEON/SSE vector ops in `02-blood-language-capabilities.md` §5.2). |
| **No `as` casts; no `usize`; no `import`** | Use explicit checked/intrinsic conversions (`.to_f32()`, `.to_f64()`, `.to_u32()`, `.to_u64()`, `.to_i32()`), `u64` for all lengths/indices, and qualified paths + `@prelude`. |
| **No `Atomic<f32>` / `Atomic<f64>`** | Store bit patterns in `Atomic<u32>` / `Atomic<u64>` via `.to_bits()` / `std.f32.from_bits(...)` and `std.sync.Ordering.{Relaxed, Acquire, Release, AcqRel}` (note: bare `Ordering` in `@prelude` is `std.Ordering` for comparisons!). |
| **`@interior_mut` is restricted to `std`/compiler** | Wait-free shared structures in `caps: []` use **`Shared<T>`** wrapping `std.sync.Atomic<u32|u64>` / `std.sync.CachePadded<Atomic<u64>>` (`std.Vec.zeroed_atomic_u32/u64`), plus **`std.hot`** lock-free `Box<T>` handle transfer with `const BoxKey<T>` for wait-free `linear` asset pipes and triple buffers (Section 4.3). |
| **Data headers (`struct`/`enum`) accept linear types by default** | Write `pub struct Slot<T>` (never `Slot<T: ?Discard>` on a struct header!), and put `<T: ?Discard>` on `fn`/`impl`/`trait` signatures handling `linear` types. |
| **No `let mut`; no bare `Some`/`None` expressions; no `/* */`** | `let x: T = ...` is mutable by default; `mut` appears only on function parameters and call sites; use `.Some(x)` / `.None`; use `//` and `///`. |
| **Explicit Clack-style 3-Domain Plugin State Split** | Separate `Shared` (read-only/atomic state via `Shared<ParamStore>` + wait-free rings), `MainThread` (non-RT setup, state I/O, asset allocation, GUI), and `AudioProcessor` (exclusive `mut` DSP state owned solely by the audio thread — zero mutexes!). |

### Uniform 3-Stage DSP Lifecycle

Every stateful DSP component in `blood_dsp_core` and `blood_dsp_synth` adheres to one lifecycle:

1. **`prepare(mut self, sample_rate: f64, max_block_size: u32)`** — Non-RT (`MainThread` / activation). Allocates and pre-faults buffers, computes sample-rate coefficients and FFT plans, updates `latency_samples()`.
2. **`reset(mut self)`** — RT-safe (`needs {}`, zero allocations). Zeros filter states, delay rings, STFT overlap buffers, and active voices without reallocating.
3. **`process(...)` / `tick(...)`** — RT-safe (`needs {}`, empty `fails {}`, zero allocations, zero locks). Supports both per-sample `tick()` (for tight feedback/FM loops) and block `process_block()` (for SIMD/FIR/FFT throughput).

---

## 2. The 4-Layer Real-Time Safety Contract (& WebAssembly Addendum)

Because Blood `0.0.25`'s `needs {}` statically rejects OS I/O, syscalls, tasks, arenas, and FFI **but does NOT statically forbid `Vec`/`Box`/`.clone()` heap allocations or `std.sync.Mutex`**, Blood DSP enforces hard real-time safety through a **4-layer defense-in-depth contract** (`02-blood-language-capabilities.md` §4.2–4.3, `05-gui-embedding-and-rt-dsp.md` §2.2):

```mermaid
flowchart LR
    subgraph L1["Layer 1: Compile-Time Effect Exclusion"]
        E1["needs {} + empty fails {}\nStat. rejects Fs, Net, Clock,\nTasks, Libc, Arena, Unsafe, FFI"]
    end
    subgraph L2["Layer 2: Compile-Time Linear Reclamation"]
        E2["linear struct Assets (?Discard)\nStat. forbids dropping Wavetable/IR/\nPreset on audio thread -> MUST move to reaper"]
    end
    subgraph L3["Layer 3: Automated Budget & Profile Gates"]
        E3["@budget(max_heap_allocs: 0, max_buffer_copies: 0)\non private test wrappers + blood profile --alloc\n+ blood test --asan / --tsan + @overflow(wrap)"]
    end
    subgraph L4["Layer 4: Static Lint + Binary RTSan + C-Shim"]
        E4["Lint bans Mutex/Channel/Barrier in dsp/\nLLVM RTSan / malloc interposition in CI\nExternal C-shim MXCSR 0x8040 / FPCR.FZ\nRaw Ptr -> ChannelPair + 8B Box std.hot lease"]
    end
    L1 --> L2 --> L3 --> L4
```

### Detailed Specification of Each Layer

#### Layer 1 — Compile-Time Capability & Error Exclusion (`needs {}`, empty `fails {}`)
- Every DSP kernel (`tick`, `process_block`, `reset`) and plugin `AudioProcessor.process` declares **empty `needs {}`** and **empty `fails {}`**.
- The Blood compiler rejects with `service_wiring` or `unhandled_failure` any transitive call to `std.sys.Fs`, `std.sys.Net`, `std.sys.Clock`, `std.sys.Stdio`, `std.Log`, `std.tasks.Tasks`, `std.os.Libc`, `std.mem.Arena`, `std.Unsafe`, or any `extern service`.
- Package manifests (`blood_dsp_core/package.blood`, `blood_dsp_params/package.blood`, `blood_dsp_synth/package.blood`) all declare `caps: []` — making it impossible for any dependency to smuggle OS or FFI privileges into DSP code.

#### Layer 2 — Compile-Time Linear Reclamation (`linear struct`, Blood's Unique Advantage)
- Neither C++ `std::shared_ptr` nor Rust `Arc` prevents accidentally freeing the last reference to a wavetable, convolution IR, or preset snapshot on the audio thread.
- In Blood `0.0.25`, hot-swappable heap-owned DSP assets (`WavetableAsset`, `IrAsset`, `PresetSnapshot`) are declared as **`linear struct`** (sealed to their declaring namespace so arbitrary code cannot destructure/drop them).
- Inside `process()`, replacing an active asset yields `old_asset: WavetableAsset`. Omitting the handoff to the lock-free reaper pipe fails compilation with **`linear_not_consumed`**! Only the non-RT `reclaim_*` function on the background/UI thread consumes and frees the inner `Vec`s.

```blood
namespace blood_dsp_core.assets

/// Heap-owned wavetable bank that CANNOT be implicitly dropped on the audio thread.
/// Construction and destructuring are sealed to `blood_dsp_core.assets`.
pub linear struct WavetableAsset {
    pub tables: Vec<f32>
    pub mip_offsets: [u32; 12]
    pub table_len: u32
}

/// Non-RT constructor (MainThread / BackgroundWorker).
pub fn WavetableAsset.new(
    move tables: Vec<f32>,
    mip_offsets: [u32; 12],
    table_len: u32,
) -> WavetableAsset {
    WavetableAsset { tables, mip_offsets, table_len }
}

/// Non-RT destructor — called ONLY from UI timer or BackgroundWorker reaper loop.
pub fn reclaim_wavetable(move asset: WavetableAsset) {
    let WavetableAsset { tables, mip_offsets: _, table_len: _ } = move asset
    let _ = move tables
}
```

#### Layer 3 — Automated Allocation Budgets, Profiling, Overflow Hygiene & Silent-Clone Audits
- **`@budget(max_heap_allocs: 0, max_buffer_copies: 0)` Test Wrappers:** Placed strictly as a **function attribute on `priv fn` test wrappers** (NEVER on hot production DSP leaves, because cross-unit `@budget` emits a TLS deadline save/restore frame and suppresses automatic inlining — `references/traps.md:99-119`). Verified in CI across 44.1/48/96/192 kHz, variable block sizes `{0, 1, 17, 53, 64, 127, 256, 1000, 4096}`, heavy automation, and queue churn.
- **Monotonic Counter & Profile Gates:** `std.perf.Span.begin()` -> `.end()` checks `delta.allocs == 0 && delta.buffer_copies == 0` in microbenchmarks; CI runs `blood profile <entry> --alloc --compare <baseline>` (exits 2 if allocations or buffer copies rise) plus `blood test --asan` and `blood test --tsan` (mitigating pre-alpha ownership-checker gaps).
- **`@overflow(wrap)` on Hot Integer Math:** Applied to phase accumulators, LFSR noise generators, and power-of-two ring indices so release builds emit zero overflow-check traps.
- **Silent-Clone Ban:** All DSP code forbids cloning collection defaults (`Vec.get`, `Vec.slice`, `Vec.filter`, `Map.get`, `str` slicing without `: view str`, `str.clear()`). Always use `v[i]`, `v.get_view(i)`, `v.view_of()[a..b]`, `v.slice_mut(a, b)`, `std.bytes.Bytes.clear()`, and `std.mem.replace`.

```blood
namespace blood_dsp_core.rt_check

/// Private test wrapper: enforces zero heap allocations and zero buffer copies
/// during steady-state DSP processing without inhibiting production inlining.
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
priv fn run_rt_block_checked<P: blood_dsp_core.process.AudioKernel>(
    mut kernel: P,
    mut io: blood_dsp_core.buffers.AudioIo,
    events: blood_dsp_core.events.EventSlice,
    transport: blood_dsp_core.events.TransportState,
) -> blood_dsp_core.process.ProcessStatus {
    kernel.process(mut io, events, transport)
}
```

#### Layer 4 — Static Lock Lint, Binary RTSan & External C-Shim Guards
- **Static Lock Lint (CI Gate):** `blood-dsp lint-rt` inspects `blood map --deps` and AST/source trees under `blood_dsp_{core,params,synth}/` and plugin `dsp/` directories, failing CI if any symbol in the call graph of `process()` references `std.sync.Mutex`, `std.sync.Channel`, `std.sync.Barrier`, `std.sync.WaitFlag`, or `std.sync.Semaphore`.
- **Binary-Level `RTSan` / `malloc` Interposition:** CI loads the compiled `.clap`/`.vst3` plugin in a C/Rust harness (`vst-host` / `clap-validator`) under LLVM `-fsanitize=realtime` (`RTSan`) and/or `DYLD_INSERT_LIBRARIES`/`LD_PRELOAD` `malloc`/`free`/`pthread_mutex_lock` interposition to catch any C-shim or third-party violation.
- **External C-Shim Hardware Denormal Guard (`MXCSR` `0x8040` / `FPCR.FZ` `1 << 24`):** Placed **outside** the Blood `process()` FFI boundary in `shims/` so LLVM cannot sink pure `fmul` ops past `ftz_leave()` (`02-blood-language-capabilities.md` §5.4). Saves and restores host `MXCSR` (setting BOTH FTZ bit 15 and DAZ bit 6) on x86-64 and `FPCR` (setting FZ bit 24) on ARM64 on every callback.
- **External C-Shim In-Place Buffer Dispatch & 8-Byte `std.hot` Handle Lease:**
  - C shim passes `Ptr<f32>` / `MutPtr<f32>` into `blood_dsp_cabi`, which inspects `in_ptr == out_ptr` once per channel and builds aliasing-safe `ChannelPair` (defeating Blood's `@export` overlapping-slice trap).
  - Plugin `AudioProcessor` lives inside an 8-byte `Box<AudioState>` stored in `std.hot` and accessed via `try_box_lease(handle, CONST_BOX_KEY)` + `box_restore` (or raw opaque `void*` in `plugin_data`), completely avoiding `try_with_box_mut`'s full-struct stack copy and per-call BLAKE3 hashing!
- **Deterministic FP Contraction Control:** Build profiles support `-ffp-contract=off` (equivalent LLVM target flag) for recursive feedback reverbs (`Reverberb`) and bit-exact golden WAV regression suites.
- **Upstream Blood Proposals (Post-`0.0.25`):** Track two small upstream capability requests — `std.mem.Alloc` and `std.sync.Block` — so future Blood versions can collapse Layers 3 & 4's allocation/lock checks directly into Layer 1's compile-time `needs {}` check.

### WebAssembly (`wasm32-unknown`) Real-Time Safety Addendum

Empirical probes on Blood `0.0.25` (`--target wasm32-unknown --emit cdylib`, `06-web-audio-and-wasm.md` §2) established four mandatory WebAssembly-specific RT constraints that every `blood_dsp_*` package MUST satisfy so native and web builds stay 100% identical:

1. **Mandatory Algorithmic Anti-Denormal Protection (No Hardware FTZ/DAZ in WASM):** WebAssembly has no `MXCSR` or `FPCR` control register; IEEE-754 subnormals are preserved by specification and cause 10×–100× CPU spikes on x86-64 browsers during decaying filter/reverb tails. Every recursive feedback junction in `blood_dsp_core` (SVF, ladder, biquad, delay/allpass, FDN/Dattorro plate, envelope followers) **MUST** apply algorithmic anti-denormal protection (`DENORM_BIAS = 1.0e-18f32` / alternating DC bias / `denorm_guard` / `denorm_bias4()`) — **never** relying solely on native C-shim `MXCSR`/`FPCR`!
2. **No `setjmp` Trap Firewall on `wasm32-unknown`:** Unlike native `cdylib`s, a Blood trap on `wasm32-unknown` (including bounds checks, integer overflow, or aliased `[f32]`/`mut [f32]` slices!) compiles straight to `unreachable`, throws `WebAssembly.RuntimeError`, writes `{ kind, exprId, fnPtr, fnLen }` to `__blood_last_trap_ptr()`, and **poisons the instance** without unwinding `std.hot` leases. Therefore:
   - Cross WASM boundaries strictly via `Ptr<f32>`/`MutPtr<f32>` -> `ChannelPair` (verified zero-trap for both disjoint and `in == out` buffers in `probe1.wasm`).
   - Prove bounds checks away in hot DSP loops using `requires`, `WrapIndex`, and `@overflow(wrap)` (verified 0 bounds checks and 87 SIMD128 `f32x4` ops at `3.68 ns/sample` in V8).
   - Wrap the `AudioWorkletProcessor.process()` call in JS `try/catch` to decode `__blood_last_trap_ptr()`, output silence, and optionally cold-reinstantiate from cached parameter state.
3. **Zero Linear-Memory Growth (`memory.grow`) Inside `process()`:** Any heap allocation in `process()` that triggers `memory.grow` **detaches** all cached JS `Float32Array` views of `WebAssembly.Memory.buffer` and stalls the `AudioWorklet` thread. Pre-allocate all DSP state in `prepare()`/`create()` (empirically verified: `std.hot` grows only 1 page = 64 KiB on `create()`, and **0 pages** during `process()`).
4. **Bare `wasm32-unknown` Standardization & Single-Threaded DSP:** Standardize all web builds (`--format wasm|wam2|wclap`) on bare **`wasm32-unknown`** (**0 WASM imports**, built-in `blood_alloc`/`malloc`/`__blood_last_trap_ptr`, SIMD128 enabled by default — NOT `wasm32-wasip1`, which imports `proc_exit` and drops freestanding exports). `Tasks.width() == 1` on WASM, so Audio↔Main communication runs over `SharedArrayBuffer` `Atomics` SPSC rings (with transparent ping-pong `MessagePort` fallback when `crossOriginIsolated == false`).

---

## 3. Integration Strategy with First-Party `pkg/audio`

Direct inspection of `/Users/helge/.blood/toolchains/v0.0.25/share/skill/pkg.sig` (lines 566–1370) shows that Blood `0.0.25` already ships a substantial **805-symbol pure-Blood, zero-alloc `pkg/audio` package** (`02-blood-language-capabilities.md` §5.5). Rather than blindly re-implementing everything or coupling plugin APIs to `pkg/audio`'s 48 kHz offline-score defaults, `blood_dsp_core` follows a strict **Reuse / Wrap / Build-New** triage:

| Tier | `pkg/audio` Symbols (Verified in `pkg.sig`) | Disposition in Blood DSP | Rationale & Exact Gaps Addressed |
|---|---|---|---|
| **1. Reuse Directly** | `audio.DENORM_BIAS`, `denorm_guard`, `denorm_bias4`, `wrap01`/`wrap01_x4`, `hermite4`, `hermite_tap`, `fast_sin01`/`fast_sin01_x4`, `tanh7`/`tanh7_x4`, `fast_exp`, `fast_exp2`, `db_to_lin`, `lin_to_db`, `equal_power_pan`, `tau_ms_coeff`, `rng_u01`, `rng_bipolar`, `HalfbandPoly`, `PolyBlepOsc`, `UnisonSupersaw`, `hann_window`, `decode_wav*`/`encode_wav*`, `KWeightHopMeter`, `LufsStats`, `QaReport` | Port pure math/SIMD primitives directly into `blood_dsp_core` (`caps: []`) and reuse `pkg/audio` directly inside `blood_dsp_test` (`caps: [.Fs]`) for WAV/LUFS/`QaReport` | Already pure, zero-alloc, SIMD-accelerated (`f32x4`), and empirically verified compiling to `wasm32-unknown` (17 KB raw / 7.3 KB gz, 0 imports). See **Manifest Capability Note** below! |
| **2. Wrap & Extend for Multi-SR & Deinterleaved Plugin I/O** | `audio.CytomicSvf` (`set_params_at_sr`), `audio.LadderFilter` (`set_params_smooth_at_sr`), `audio.Ladder2x`, `audio.TapeSaturator` / `TapeSaturator4x` (`set_sample_rate`), `audio.PolyphaseResampler` / `MonoResampler`, `audio.Convolver` / `StereoConvolver`, `audio.fft_radix2_inplace` / `ifft_radix2_inplace`, `audio.BeatGrid` / `Groove` | Wrap behind Blood DSP's unified `prepare(sr, max_block)` + `reset()` + `latency_samples()` + deinterleaved slice APIs; extend missing modes | `audio.SvfMode` only has 4 modes (missing `Peak`, `Allpass`, `Bell`, `LowShelf`, `HighShelf`, and 4-lane SIMD); `audio.Buffer` is interleaved `Vec<f32>`; `Convolver.process_block` takes `mut Vec<f32>` instead of `mut [f32]`; `fft_radix2_inplace` is `f32`-only (`Spectral Afterimage` needs both SIMD `f32` and `f64`). |
| **3. Build New in `blood_dsp_{core,params,synth,midi,hw}`** | *(Not present or fixed-48 kHz in `pkg/audio`)* | Implement natively in `blood_dsp_core`, `blood_dsp_params`, `blood_dsp_synth`, `blood_dsp_midi`, and `blood_dsp_hw` | **Fixed-48 kHz in `pkg/audio`:** `HouseholderFdnReverb`, `PingPongDelay`, `EnsembleChorus`, `GlueCompressor`, `SidechainDucker`, `Lr8Split` hardcode `audio.SR = 48000u32`. **Absent in `pkg/audio`:** `AudioIo`/`ChannelPair`, `EventSlice`, `SoftBypass`, lock-free `SpscU64Ring`/`TripleBuffer`/`LinearAssetPipe`, `WrapIndex`, `VicanekBiquad`, `DiodeLadder`, `MinBlepOsc`, `MipmappedWavetable`, `f64` `AdsrEnv`, `DattorroPlate` (w/ integer-snap freeze), `Adaa1`/`Adaa2` (current-`k` rule), linear-phase `FirOversampler`, `VariableOversampling`, 95-tap 64-phase `SincResampler`, `StftProcessor`, entire `blood_dsp_params`, `blood_dsp_synth`, `blood_dsp_midi` (incl. `sysex`), and `blood_dsp_hw`. |

> **Empirically Verified `pkg/audio` Manifest Capability Gotcha (`06-web-audio-and-wasm.md` §2.3 G6):** In Blood `0.0.25`, `pkg/audio/package.blood` declares `caps: [.Fs]` for its WAV file writers (`write_wav`/`write_wav_i16`), causing `blood pkg lock` to reject `caps: []` on any package that directly depends on `pkg/audio` — even though `Fs` is dead-stripped to 0 imports on `wasm32-unknown` and no DSP function declares `needs { std.sys.Fs }`. To preserve a **hard `caps: []` manifest guarantee** on `blood_dsp_core`, `blood_dsp_core` vendors/ports the ~300 LOC of pure math/SIMD/SVF/halfband routines directly in pure `caps: []` Blood (zero `Fs` ceiling!), while **`blood_dsp_test`** (`caps: [.Fs]`) depends directly on `pkg/audio` for WAV I/O, BS.1770-4 LUFS, and `QaReport` — until upstream splits `pkg/audio` into `audio_dsp` (`caps: []`) and `audio_io` (`caps: [.Fs]`).

---

## 4. Package 1: `blood_dsp_core` (`caps: []`)

```text
packages/blood_dsp_core/
├── package.blood            // name: "blood_dsp_core", caps: []
├── buffers.blood            // AudioIo, BusView, BusViewMut, ChannelPair, SubBlockSlice
├── events.blood             // AudioEvent, EventSlice, TransportState, event-sliced loop
├── process.blood            // AudioKernel, ProcessStatus, SoftBypass
├── rt_sync.blood            // SpscU64Ring, LinearAssetPipe, TripleBuffer (zero-Unsafe!)
├── math.blood               // WrapIndex, ClampIndex, safe_output_sample, SIMD fast math
├── osc.blood                // PolyBlepOsc, MinBlepOsc, UnisonSupersaw, MipmappedWavetable, NoiseGen
├── filters.blood            // CytomicSvf (9 modes + SIMD4), TptLadder, DiodeLadder, VicanekBiquad, DcBlocker, LinkwitzRiley
├── envelopes.blood          // AdsrEnv (f64), DecayAccentEnv, TempoLfo
├── delay.blood              // DelayLine (pow2 + arb + freeze snap), AllpassDiffuser
├── reverb.blood             // DattorroPlate, HouseholderFdnReverb (arbitrary SR)
├── nonlinear.blood          // Adaa1, Adaa2, SoftClipTanh, HardClip, Wavefolder, BitCrusher
├── rates.blood              // HiirOversampler, FirOversampler, VariableOversampling, SincResampler
├── dynamics.blood           // EnvelopeFollower (GMR), GainComputer, Compressor, SidechainDucker, LookaheadLimiter
└── spectral.blood           // RealFft (SIMD f32 + f64), StftProcessor (OLA/WOLA), PartitionedConvolver
```

---

### 4.1 Buffers, Multi-Bus Layouts & `ChannelPair`

Supports every bus topology in Helge's portfolio with **zero host-to-plugin buffer copies** and **zero aliasing traps**:
- `0→2` stereo synth (`Awakth`, `ThreeOhThree`),
- `0→12` multi-out drum machine (`NineOhNine`: 1 stereo mix + 10 mono voice buses across ALL 4 formats including AUv2!),
- `4→2` stereo effect + stereo sidechain (`PathogenFx`),
- `1→1` / `2→2` flexible mono/stereo effect (`Spectral Afterimage`, `Reverberb`),
- `0→0` MIDI-only effect (`PathogenArp`, with standalone preview optional audio bus).

```blood
namespace blood_dsp_core.buffers

pub const MAX_BUSES: u64 = 16
pub const MAX_CHANNELS_PER_BUS: u64 = 16
pub const DEFAULT_SUB_BLOCK: u64 = 32   // Power-of-2 control-rate slice (32 or 64)

@derive(Copy, Eq)
pub enum BusRole {
    Main
    Sidechain
    AuxOut
}

@derive(Copy, Eq)
pub struct BusSpec {
    pub role: BusRole
    pub channels: u32
    pub optional: bool
}

/// Aliasing-safe per-channel view constructed by `blood_dsp_cabi` after checking
/// `in_ptr == out_ptr` on raw host pointers (defeats Blood's overlapping-slice trap).
pub enum ChannelAccess {
    InPlace { ch_idx: u32 }
    Disjoint { in_idx: u32, out_idx: u32 }
    InputOnly { in_idx: u32 }
    OutputOnly { out_idx: u32 }
}

/// Host silence/constant flags mapped from CLAP_AUDIO_BUFFER_IS_CONSTANT,
/// VST3 kSilenceFlags, and AU kAudioUnitRenderAction_OutputIsSilence.
@derive(Copy, Eq)
pub struct BufferFlags {
    pub input_constant_mask: u64
    pub output_constant_mask: u64
    pub is_offline: bool
}

/// Deinterleaved block view sliced over `[offset .. offset + frames)`.
/// Backed by flat pre-allocated channel scratch/views owned by the C-ABI bridge.
pub struct StereoSlice {
    pub offset: u64
    pub frames: u64
    pub in_eq_out_l: bool
    pub in_eq_out_r: bool
}
```

> **In-Place Aliasing Rule (Zero Copies, Zero Traps):** At the FFI boundary (`blood_dsp_cabi`), for each channel `c`:
> - If `in_ptr[c] == out_ptr[c]`: bind **only** `mut out_ch: [f32]` (`ChannelAccess.InPlace`).
> - If `in_ptr[c] != out_ptr[c]`: bind disjoint `in_ch: [f32]` and `mut out_ch: [f32]` (`ChannelAccess.Disjoint`).
> - Effects that prefer simple in-place processing call `AudioIo.ensure_inplace_copy()` (a single memcpy only when `in_ptr != out_ptr`, matching `nih-plug` and `clack` ergonomics) and then process `mut out_bus` uniformly!
> - Both `f32` (default) and `f64` (`AudioIoF64`) deinterleaved paths are supported so `Spectral Afterimage` and double-precision VST3/CLAP hosts avoid unnecessary rounding.

---

### 4.2 Unified Event Stream, Block Slicing & `SoftBypass`

Combines **CPLUG's sample-accurate interleaved event loop** (`03-plugin-frameworks-and-dsp-libs.md` §1.4) with **`awakth`'s multi-lane VST3 automation splitter** (`01-local-plugins-audit.md` §4.2) and **CLAP's full event superset**:

```blood
namespace blood_dsp_core.events

@derive(Copy, Eq)
pub enum NoteExprKind {
    Volume
    Pan
    Tuning       // Semitones (CLAP & VST3 INoteExpressionController)
    Vibrato
    Expression
    Brightness   // MPE CC74 Slide
    Pressure     // Poly / Channel Aftertouch
}

@derive(Copy, Eq)
pub enum AudioEventKind {
    ParamValue { param_id: u32, plain_or_norm: f64 }
    ParamMod { param_id: u32, port: i16, channel: i16, key: i16, note_id: i32, amount: f64 }
    NoteOn { port: i16, channel: i16, key: i16, note_id: i32, velocity: f32 }
    NoteOff { port: i16, channel: i16, key: i16, note_id: i32, velocity: f32 }
    NoteChoke { port: i16, channel: i16, key: i16, note_id: i32 }
    NoteEnd { port: i16, channel: i16, key: i16, note_id: i32 }
    NoteExpr { kind: NoteExprKind, port: i16, channel: i16, key: i16, note_id: i32, value: f64 }
    Midi1 { port: u16, status: u8, data1: u8, data2: u8 }
    Midi2 { port: u16, words: [u32; 4], word_count: u8 }
    SysExRef { port: u16, offset: u32, len: u32 }
}

@derive(Copy, Eq)
pub struct AudioEvent {
    pub sample_offset: u32
    pub kind: AudioEventKind
}

/// Fixed-capacity pre-allocated event queue (sorted by `sample_offset`, zero heap alloc).
pub const MAX_EVENTS_PER_BLOCK: u64 = 2048

pub struct EventBuffer {
    pub items: Vec<AudioEvent>
    pub sysex_bytes: Vec<u8>
}
```

#### Event-Sliced `process()` Sub-Block Algorithm
1. **0-Frame Flush Handling:** When `num_frames == 0` (VST3 parameter flush / CLAP `params.flush`), drain all `AudioEvent`s (updating parameter targets and snapping/stepping smoothers) and return immediately without touching audio pointers!
2. **1-Frame & Prime-Frame Safety:** Zero minimum-block-size assertions (eliminating DPF's `bufferSize >= 2` bug from `Reverberb`).
3. **Sub-Block Splitting:** Advance `cursor` from `0` to `num_frames`. At each iteration:
   - Apply all events whose `sample_offset <= cursor`.
   - Find `next_event_frame` (or `num_frames` if none remain).
   - Compute `sub_end = min(next_event_frame, cursor + max_sub_block)` (where `max_sub_block` is typically `32` or `64`).
   - Invoke DSP sub-block over `[cursor .. sub_end)` with stack-allocated scratch `[f32; 64]`.
   - Set `cursor = sub_end`.
4. **`ProcessStatus` Return Values:**
   - `.Normal` (host may suspend on silence),
   - `.Tail(u32)` (dynamic finite tail samples, e.g., `Awakth` env + delay + reverb RT80),
   - `.KeepAlive` (infinite tail / `kInfiniteTail`, e.g., `Spectral Afterimage` Hold),
   - `.Sleep` (output is silence; maps directly to `CLAP_PROCESS_SLEEP`).

#### Latency-Compensated `SoftBypass`
- Wraps any effect with a pre-allocated per-channel dry delay ring sized to `max_latency_samples` (allocated in `prepare()`).
- Tracks host bypass (`ParamDesignation.Bypass`) via a 15 ms linear ramp (`wet_gain: 0.0 -> 1.0`, `dry_gain = 1.0 - wet_gain`).
- When bypassed on an STFT (`Spectral Afterimage`, 2048–8192 samples) or resampled (`PathogenFx`, 95–190 samples) effect, the dry signal exits delayed by exact `latency_samples()` so host PDC stays phase-locked with zero clicks or timing jumps!

---

### 4.3 Wait-Free RT Concurrency (`SpscU64Ring`, `LinearAssetPipe`, `TripleBuffer`)

Because Blood `0.0.25` reserves `@interior_mut` for `std` and restricts `std.sync.Atomic<T>` to integer/bool scalars (`u8..u64`, `i8..i64`, `bool`), **and** because `std.sync.Channel<T>` uses an internal lock (banned in `dsp/`), `blood_dsp_core.rt_sync` provides **three 100% wait-free, zero-mutex, zero-`Unsafe`, `caps: []` concurrency primitives** verified against `std.sig`:

#### 1. `SpscU64Ring` — Pure-Atomic Lock-Free SPSC Ring (UI↔Audio Commands & Telemetry Words)
- Uses `std.sync.CachePadded<Atomic<u64>>` (128-byte aligned for Apple Silicon & x86-64 false-sharing avoidance) for `head` and `tail`, plus `std.Vec.zeroed_atomic_u64(cap)` for slots (power-of-two `cap`, masked with `cap - 1`).
- Owned via `Shared<SpscU64State>` (`linear struct std.sync.Shared<T>`), split into single-owner `SpscU64Producer` and `SpscU64Consumer` handles.

```blood
namespace blood_dsp_core.rt_sync

pub struct SpscU64State {
    priv head: std.sync.CachePadded<Atomic<u64>>
    priv tail: std.sync.CachePadded<Atomic<u64>>
    priv slots: Vec<Atomic<u64>>
    priv mask: u64
    priv cap: u64
}

pub linear struct SpscU64Producer {
    priv state: Shared<SpscU64State>
}

pub linear struct SpscU64Consumer {
    priv state: Shared<SpscU64State>
}

pub fn spsc_u64_pair(cap_pow2: u64) -> (SpscU64Producer, SpscU64Consumer)
    requires cap_pow2 >= 2 && (cap_pow2 & (cap_pow2 - 1)) == 0
{
    let st = Shared.new(SpscU64State {
        head: std.sync.CachePadded.new(Atomic.new(0u64))
        tail: std.sync.CachePadded.new(Atomic.new(0u64))
        slots: std.Vec.zeroed_atomic_u64(cap_pow2)
        mask: cap_pow2 - 1
        cap: cap_pow2
    })
    let prod = SpscU64Producer { state: Shared.share(st) }
    let cons = SpscU64Consumer { state: move st }
    (move prod, move cons)
}

@overflow(wrap)
pub fn SpscU64Producer.try_push(p: SpscU64Producer, word: u64) -> bool {
    Shared.with(p.state) { s =>
        let t = s.tail.value.load(std.sync.Ordering.Relaxed)
        let h = s.head.value.load(std.sync.Ordering.Acquire)
        if t - h >= s.cap { return false }
        s.slots[t & s.mask].store(word, std.sync.Ordering.Relaxed)
        s.tail.value.store(t + 1, std.sync.Ordering.Release)
        true
    }
}

@overflow(wrap)
pub fn SpscU64Consumer.try_pop(c: SpscU64Consumer) -> Option<u64> {
    Shared.with(c.state) { s =>
        let h = s.head.value.load(std.sync.Ordering.Relaxed)
        let t = s.tail.value.load(std.sync.Ordering.Acquire)
        if h == t { return .None }
        let word = s.slots[h & s.mask].load(std.sync.Ordering.Relaxed)
        s.head.value.store(h + 1, std.sync.Ordering.Release)
        .Some(word)
    }
}
```

- Ideal for: `Spectral Afterimage` `Capture`/`Clear` commands, `Awakth` on-screen keyboard audition triggers, `NineOhNine` hit-lamp counters, and multi-word packed telemetry frames!

#### 2. `LinearAssetPipe<T>` — Zero-`Unsafe`, Compiler-Enforced Wait-Free Transfer of `linear` Heap Assets
- Solves hot-swapping `WavetableAsset`, `IrAsset`, and `PresetSnapshot` **with zero `std.Unsafe` and zero mutexes**:
  - Pairs an `incoming: SpscU64Ring` (non-RT → audio) with a `reaper: SpscU64Ring` (audio → non-RT), plus a `const key: std.hot.BoxKey<Box<T>>`.
  - **Non-RT producer:** Wraps the freshly allocated asset in `Box.new(move asset)` (8 bytes!), registers it in `std.hot.try_box_new_shared_with_key(move boxed, key)` to obtain a lock-free `u64` generation-tagged handle, and pushes `handle` onto `incoming`.
  - **Audio thread (`process()`):** Checks `reaper.has_space()` first; if `incoming.try_pop()` yields `next_h`, extracts the 8-byte `Box<T>` via `try_box_lease` + `box_retire` (zero BLAKE3 hashing, zero heap alloc, zero copy of `T`!), swaps it with the engine's active `Box<T>` via `std.mem.replace`, stashes the retired 8-byte `Box<T>` back in a pre-allocated reaper slot handle, and pushes it to `reaper` (required by Blood's `linear` type checker!).
  - **Non-RT reaper (UI timer / worker):** Drains `reaper` and calls `reclaim_asset(move old)` to free memory off the audio thread.

#### 3. `TripleBuffer<T>` — Zero-`Unsafe` Wait-Free Latest-Snapshot Swap
- Ideal for frequently mutated live structures (`NineOhNine`'s 48-pattern `PatternStore`, `Awakth`'s compiled 16-route `ModMatrix`, `Spectral Afterimage`'s 160-band `SpectrumMonitor`).
- **Implementation in Pure `caps: []` Blood `0.0.25`:**
  - At `prepare()`, allocates 3 `Box<T>` buffers (`slot_0`, `slot_1`, `slot_2`), stores `slot_0` in `TripleWriter`, `slot_1` in `TripleReader`, and parks `slot_2` in `std.hot` under a pre-allocated `u64` slot table (`[u64; 3]`, accessed with `const BoxKey<Box<T>>`), coordinated by one `Shared<CachePadded<Atomic<u64>>>` holding `(mid_slot_idx << 1) | dirty_bit`.
  - **Steady-state audio read (99% of blocks):** Checks `dirty_bit == 0` (1 `Relaxed` atomic load) and reads its locally owned `Box<T>` with **zero atomic CAS and zero copying**.
  - **On publish:** Writer updates its private `Box<T>`, restores it to its `std.hot` slot, atomically swaps `(writer_idx << 1) | 1` with `AcqRel`, and takes back the previous middle slot. Reader sees `dirty_bit == 1`, atomically swaps `(reader_idx << 1) | 0` with `AcqRel`, and swaps its 8-byte `Box<T>` pointer in O(1) wait-free time!
  - Verified under `blood test --tsan` and `pkg/verify` linearizability tests.

---

### 4.4 Math, `WrapIndex`, Denormals & 3-Axis SIMD

```blood
namespace blood_dsp_core.math

/// Cmajor-inspired bounded power-of-two circular index.
/// Masking with `mask = len - 1` guarantees `0 <= pos < len` with zero branches and zero panics.
@derive(Copy, Eq)
pub struct WrapIndex {
    pub pos: u64
    pub mask: u64
}

pub fn WrapIndex.new(len_pow2: u64) -> WrapIndex
    requires len_pow2 >= 2 && (len_pow2 & (len_pow2 - 1)) == 0
{
    WrapIndex { pos: 0, mask: len_pow2 - 1 }
}

@inline(always)
@overflow(wrap)
pub fn WrapIndex.advance(mut w: WrapIndex) -> u64 {
    let cur = w.pos
    w.pos = (cur + 1) & w.mask
    cur
}

@inline(always)
@overflow(wrap)
pub fn WrapIndex.offset_back(w: WrapIndex, delay_samples: u64) -> u64 {
    (w.pos - delay_samples) & w.mask
}

/// Branchless NaN / Inf / explosion guard for plugin output stages.
@inline(always)
pub fn safe_output_sample(x: f32, limit: f32) -> f32 {
    if x.is_finite() {
        std.f32.clamp(x, -limit, limit)
    } else {
        0.0
    }
}
```

- **`ClampIndex`:** Companion bounded index `[0 .. max_idx]` for lookup tables and wavetable mip selection.
- **Portable SIMD Fast Math (`simd<f32, 4>` & `simd<f32, 8>`):**
  - Re-exports `audio.fast_sin01_x4`, `audio.tanh7_x4`, `audio.wrap01_x4`, `audio.denorm_bias4()`.
  - Adds **`fast_tan_x4(x: simd<f32, 4>)`** (Padé rational approximation accurate to < 0.01% up to `0.49 * pi`, used by `CytomicSvf4` — matching `sst-basic-blocks/FastMath.h`), **`fast_exp2_x4`**, and **`fast_tanh_x4`** using direct `+ - * /` and `std.simd.f32x4.fma` (guaranteed to inline into pure NEON/SSE instructions without LTO!).
- **3-Axis SIMD Rules:**
  1. **Cross-Voice (`f32x4`):** 4 voices in parallel via `@derive(std.SoA)` (default for poly synths — matches 128-bit NEON and SSE with zero AVX2 frequency downclocking).
  2. **Cross-Channel (`f32x4`):** Stereo L/R or 4-line FDN delay banks simultaneously.
  3. **Within-Block (`f32x4`/`f32x8`):** FIR oversamplers, `SincResampler` 8-way unrolled dot product, memoryless ADAA waveshapers, FFT radix-4 butterflies, peak metering.
  - Release builds targeting wide x86-64 distribution set `BLOOD_CPU=generic` (SSE2 baseline); Apple Silicon builds target `apple-m1` (128-bit NEON).

---

### 4.5 Oscillators & Noise (`osc`)

Eliminates the 4× duplicated PolyBLEP implementations across `Awakth`, `ThreeOhThree`, `vst-host/test-plugin`, and `devrand-audio`:

| Primitive | Design & Algorithmic Details | Portfolio Consumer(s) |
|---|---|---|
| **`PolyBlepOsc`** | Wraps/extends `audio.PolyBlepOsc`: `Sine`, `Saw`, `Pulse` (variable PW `0.02..0.98`, pitch-dependent `tanh` 303 square shaper mode), `Triangle` (leaky-integrated BLEP square), plus Nyquist fadeout guard `clamp((0.49 - dt) * 16.0, 0.0, 1.0)` and `phase_add()` for linear TZFM/PM. | `Awakth`, `ThreeOhThree`, `devrand-audio` |
| **`MinBlepOsc` / `EllipticBlepOsc`** | Minimum-phase BLEP (Eli Brandt / Signalsmith elliptic-IIR BLEP) supporting glitch-free **hard sync**, oscillator reset, and arbitrary discontinuities without oversampling. | Future VA synths, `Awakth` sync extension |
| **`UnisonSupersaw`** | Extends `audio.UnisonSupersaw` to configurable **1..9 lanes** (`2× simd<f32, 4>` + center lane), Roland JP-8000 Szabo detune/mix polynomials, alternating L/R stereo pan spread, golden-ratio deterministic start phases vs. free-running drift (`Awakth`). | `Awakth` (4 oscs × 9 lanes = 36 oscs/voice!) |
| **`MipmappedWavetable`** | Octave-spaced FFT-bandlimited mip tables (`[u32; 12]` offsets) stored inside `linear struct WavetableAsset` (hot-swappable via `LinearAssetPipe`), 4-point cubic Hermite interpolation (`audio.hermite4`), cross-mip linear blend. | Future wavetable synths |
| **`NoiseGen`** | White (xoshiro/SplitMix64 `@overflow(wrap)`), Paul Kellet 7-pole Pink noise, and **31-bit LFSR clocked noise** (e.g., 320 kHz TR-909 snare/hat/clap noise source). | `NineOhNine`, `Awakth` |

---

### 4.6 Filters (`filters`)

Eliminates 5× duplicated filters across the portfolio:

1. **`CytomicSvf` & `CytomicSvf4` (Flagship ZDF/TPT SVF):**
   - Full 9-mode Andy Simper trapezoidal SVF: `LowPass`, `HighPass`, `BandPass`, `Notch`, `Peak`, `Allpass`, `Bell`, `LowShelf`, `HighShelf`, plus simultaneous multi-output `(lp, bp, hp)` tick and pre-filter saturation drive (`Awakth` 12/24 dB cascaded SVF).
   - **`CytomicSvf4`:** 4-lane `simd<f32, 4>` SVF supporting **distinct mode per lane** (like `sst-filters/CytomicSVF.h`) for parallel stereo L/R or 4-voice clusters.
   - **`CytomicSvfF64`:** Double-precision state variant for sub-40 Hz cutoffs at 96/192 kHz.
2. **`TptLadder4` & `DiodeLadder4` (Nonlinear Analog Ladders):**
   - `TptLadder4`: Wraps/extends `audio.LadderFilter` & `Ladder2x` (Huovilainen/Zavalishin 4-pole Moog ladder with passband gain compensation, self-oscillation, LP/BP/HP 12/24 dB tap mixing).
   - `DiodeLadder4`: Dedicated 4-pole TPT diode ladder with feedback high-pass filter and nonlinear `tanh` stages in `f64` precision — matching `ThreeOhThree`'s TB-303 filter directly!
3. **`VicanekBiquad` (EQ & Analog-Matched Second-Order):**
   - Supports `BiquadDesign.{Bilinear, Cookbook, OneSided, Vicanek}` (Martin Vicanek's impulse-invariant-pole / matched-zero fits from Signalsmith DSP & ChowDSP), eliminating bilinear Nyquist cramping without oversampling; `f64` Transposed Direct Form II coefficients and state, plus analytic `magnitude_response(freq_hz) -> f64` helper for **UI response plots** (preserving `Awakth`/`PathogenFx`'s shared DSP↔UI plot guarantee!).
4. **`DcBlocker`** (sample-rate-parameterized 5–10 Hz 1-pole HPF) and **`LinkwitzRileyCrossover`** (12/24/48 dB/oct phase-aligned band splitter parameterized on arbitrary `sample_rate`, generalizing `audio.Lr8Split`).

---

### 4.7 Envelopes & LFOs (`envelopes`)

- **`AdsrEnv` (`f64` State Precision):** Uses `f64` internal level and exponential target coefficients (`1 ms .. 16 s`) so long envelopes never stall due to `f32` ULP underflow at 192 kHz (`01-local-plugins-audit.md` §5.2, `awakth/dsp/Voice.hpp:47`). Supports Linear, Exponential, and RC-Analog curves, click-free retrigger from current level (never snaps to `0.0`), velocity scaling, and `is_idle()` voice-termination signaling.
- **`DecayAccentEnv`:** Single-stage exponential decay + TB-303 C13 accent capacitor sweep (`ThreeOhThree`).
- **`TempoLfo`:** Free-running (`Hz`) or host-PPQ-synced (straight, dotted, triplet divisions from `1/64` to `16 bars`), waveforms (`Sine`, `Tri`, `SawUp`, `SawDown`, `Square`, `SampleAndHold`, `SmoothRandom`), Free vs. Retrigger vs. Drift phase modes, and phase offset.

---

### 4.8 Delays & Reverbs (`delay`, `reverb`)

- **`DelayLine` (`delay.blood`):**
  - Pre-allocated in `prepare(sample_rate, max_delay_seconds)`; uses `WrapIndex` (power-of-two bitmask) for fastest reads, with `Interpolation.{NearestSnap, Linear, Hermite4, Lagrange3, ThiranAllpass}`.
  - Explicitly includes **`NearestSnap` (integer-sample freeze mode)** so frozen reverb tanks suffer zero fractional-interpolation energy decay (`Reverberb` `Plate.hpp:127`).
  - Supports audio-rate slewed delay-time modulation (`Awakth` `PatternEcho`, `NineOhNine` `PingPongDelay`, `PathogenFx` Chorus/Delay).
- **`AllpassDiffuser`:** Schroeder / Dattorro modulated allpass building block built over `DelayLine`.
- **`DattorroPlate` (`reverb.blood`):** Complete Jon Dattorro figure-8 modulated stereo plate reverb with `prepare(sr)`, `Size`, `Decay`, `Damping`, `Predelay`, `Bandwidth`, `ModDepth`, `Freeze` (with `NearestSnap`), and multi-snapshot morphing support (`Reverberb`). Documented compatible with `-ffp-contract=off` for cross-platform bit-exact recursion.
- **`HouseholderFdnReverb` (`reverb.blood`):** Arbitrary-sample-rate 8-line (dual `simd<f32, 4>`) and 16-line (`4× simd<f32, 4>`) unitary Householder & Hadamard Feedback Delay Network (extending `audio.HouseholderFdnReverb` to remove its 48 kHz hardcoding and add `prepare(sr)` + RT80 tail estimation for `Awakth`).

---

### 4.9 Waveshapers & ADAA (`nonlinear`)

Implements Parker/Zavalishin/Le Bivic (*DAFx 2016*) **1st- and 2nd-order Antiderivative Antialiasing (`Adaa1`, `Adaa2`)** with Chowdhury (*DAFx 2020*) numerical stability safeguards:
- Built-in analytical curves: `Tanh` ($F_1(x) = \ln(\cosh(x))$ with asymptotic $|x| - \ln 2$ overflow guard for $|x| > 10$), `HardClip`, `SoftClipCubic`, `FullWaveRectifier`, `Wavefolder`.
- **Ill-Conditioned Fallback:** When $|x_n - x_{n-1}| < 10^{-5}$, falls back seamlessly to midpoint evaluation $f(0.5 \cdot (x_n + x_{n-1}))$.
- **Modulated-Drive Correctness Rule (from `NineOhNine` `effects.h:236-240`):** Never cache $F_1(k_{n-1} \cdot x_{n-1})$ across blocks where drive $k$ changes! Store raw `x_prev` (and `x_prev2` for `Adaa2`) and evaluate **both** endpoints with current drive `k` (or rescale $x$ before the unity-drive antiderivative) to guarantee crackle-free drive automation!
- Also provides `BitCrusher` (bit-depth quantizer + zero-order-hold rate reducer for `PathogenFx`).

---

### 4.10 Oversampling & Arbitrary Rate Conversion (`rates`)

| Primitive | Topology | Latency | Ideal Use Cases |
|---|---|---|---|
| **`HiirOversampler`** (`2×`, `4×`, `8×`, `16×`) | Cascaded Laurent de Soras polyphase IIR allpass half-band stages (reusing/extending `audio.HalfbandPoly` with 8th/12th-order coefficient tables for ≥ 96 dB stopband) | Minimum-phase (~1–3 samples) | Nonlinear synth filters (`ThreeOhThree` 4× diode ladder), drum circuits (`NineOhNine` 2×/4×), tape saturation (`TapeSaturator`) |
| **`FirOversampler`** (`2×`, `4×`, `8×`) | Symmetric linear-phase Kaiser-windowed sinc / half-band FIR (modeled on Signalsmith `Oversampler2xFIR`) | Exact integer `latency_samples()` | Mastering limiters, parallel dry/wet saturation, phase-coherent EQs |
| **`VariableOversampling`** | Wraps `1×`/`2×`/`4×`/`8×` pre-allocated stages with **separate `rt_factor` and `offline_factor`** (automatically stepping up when `BufferFlags.is_offline == true`!) and exposes an `Atomic<u32>` factor for `OversamplingAware` smoothers | Updates `latency_samples()` on `prepare()` / mode switch | High-quality synths & saturators (`ChowDSP` pattern) |
| **`SincResampler`** | Arbitrary-ratio multi-phase Blackman-Harris windowed-sinc resampler (e.g., 95-tap × 64-phase, dual-buffered contiguous ring + SIMD `f32x4` 8-way unrolled dot product, exact `latency_frames_for(host_sr)` + identity bypass when `host_sr == core_sr`) | Exact `latency_samples()` (~95–190 samples) | Fixed-rate hardware models like **`PathogenFx` (46,875 Hz Access Virus C core)** |

---

### 4.11 Dynamics & Sidechain (`dynamics`)

- **`EnvelopeFollower`:** Implements Giannoulis, Massberg & Reiss (*JAES 2012*) **smooth decoupled** and **smooth branched** peak detectors + RMS detector in dB domain (`f32`/`f64`, zero-alloc, sample-rate exact).
- **`GainComputer`:** Configurable threshold, ratio (`1:1 .. ∞:1`), and smooth quadratic soft knee (`knee_db`).
- **`Compressor` & `SidechainDucker`:** Supports internal stereo-linked detection OR external **`BusRole.Sidechain`** bus input (with optional sidechain HPF via `CytomicSvf`), makeup gain, dry/wet mix, and gain-reduction metering output (mapping directly to CLAP `gain_adjustment_metering` & VST3 PreSonus extension).
- **`LookaheadLimiter`:** Zero-alloc monotone-deque / dual-MA gain smoother (building on `audio.LimiterSmooth` generalized to arbitrary `sample_rate`) with exact reported `latency_samples()`.

---

### 4.12 Spectral / FFT / STFT & Partitioned Convolution (`spectral`)

Directly engineered to power **`Spectral Afterimage`** (and fix its 64-sample M2 E-core deadline overrun from `01-local-plugins-audit.md` §5.3):

1. **`RealFftF32` (SIMD `f32x4` Fast Path) & `RealFftF64` (High-Precision Path):**
   - Pre-computes bit-reversal / Stockham radix-2/4 twiddle tables in `prepare(fft_size)` (supporting `N = 64 .. 16384`).
   - `RealFftF32` processes 4 butterflies in parallel with `simd<f32, 4>` + `fma`, delivering ~3–4× faster hops than scalar C++ `double` FFTs while keeping `RealFftF64` available when `-335 dB` analytical identity precision is required.
   - All scratch buffers are pre-allocated inside `RealFftPlan` — zero allocations in `forward()` / `inverse()`.
2. **`StftProcessor` (Centered OLA / WOLA):**
   - Pre-allocated analysis/synthesis overlap rings, periodic Hann / Blackman-Harris / Kaiser COLA-normalized windows (`audio.hann_window`), configurable hop `H = N / 4` (or `N / 2`, `N / 8`), exact reported latency `N` (or `N - H`).
   - Callback-free pull/push loop: caller feeds arbitrary host block sizes (`1 .. 4096`), loops `while stft.can_process_hop()`, processes the frequency-domain frame `re`/`im` in place, and commits the synthesis hop — **guaranteeing block-size invariance down to 1-sample blocks**.
   - Includes `spectral_flux()` onset detector helper, parabolic bin-peak estimator, and cepstral lifter utility.
3. **`PartitionedConvolver`:** Wraps `audio.StereoConvolver` with `prepare(sr, max_block)`, deinterleaved `[f32]` / `mut [f32]` slice I/O (zero `Vec` reallocation), and **`linear struct IrAsset`** hot-swapping over `LinearAssetPipe` so loading a new impulse response never blocks the audio thread!

---

## 5. Package 2: `blood_dsp_params` (`caps: []`)

```text
packages/blood_dsp_params/
├── package.blood            // name: "blood_dsp_params", caps: []
├── spec.blood               // ParamSpec, ParamFlags, ParamDesignation, ScaleKind, UnitKind
├── format.blood             // value_to_string / string_to_value (locale-independent, zero-alloc)
├── store.blood              // ParamStore (dirty-bitmask Atomic<u32>/<u64> for 189+ params)
├── smoother.blood           // SmoothStyle, Smoother, SmootherBank (audio-thread owned!)
└── state.blood              // StateCodec, StateMigration, ParamScope partial presets, AbCompare
```

### 5.1 Declarative Parameter Schema & 9 Scaling Curves

Designed to express all **373 parameters across Helge's 7 plugins** (`01-local-plugins-audit.md` §4.1) cleanly in one static/declarative table — zero raw `new[]`, zero duplicated `normalise`/`denormalise` helpers:

```blood
namespace blood_dsp_params.spec

@derive(Copy, Eq)
pub enum ParamDesignation {
    None
    Bypass          // Maps to VST3 kIsBypass, LV2 lv2:enabled (inverted!), AU/CLAP bypass
    ProgramChange   // Maps to VST3 kIsProgramChange
}

@derive(Copy, Eq)
pub enum UnitKind {
    None
    Percent
    Decibels
    Hertz           // Auto-formats Hz <-> kHz
    Seconds         // Auto-formats ms <-> s
    Milliseconds
    Cents
    Semitones
    Bpm
    Ratio           // e.g., "4.0:1" or "2.0x"
    Custom
}

@derive(Copy)
pub enum ScaleKind {
    /// 1. Linear float [min .. max]
    Linear { min: f64, max: f64 }
    /// 2. Logarithmic float [min .. max], min > 0 (e.g., 20..20000 Hz)
    Logarithmic { min: f64, max: f64 }
    /// 3. Power/skewed float: min + (max - min) * norm^exponent (e.g., Awakth 72 * x^2 cents)
    PowerSkew { min: f64, max: f64, exponent: f64 }
    /// 4. Exponential-octave float: base * 2^(octaves * norm) (e.g., 0.001 * 2^(13*x) s)
    ExpOctaves { base: f64, octaves: f64 }
    /// 5. Stepped integer [min .. max] (e.g., 0..127 Virus C, 1..9 unison, -36..+36 st)
    SteppedInt { min: i32, max: i32 }
    /// 6. Boolean toggle (custom off/on labels)
    Bool
    /// 7. Named enumeration (indexes into static label slice; supports 68-110+ items!)
    Enum { count: u32 }
}

/// Bitmask flags for host exposure, partial presets, and CLAP modulation.
pub const FLAG_AUTOMATABLE: u32      = 1u32 << 0
pub const FLAG_READ_ONLY: u32        = 1u32 << 1
pub const FLAG_HIDDEN: u32           = 1u32 << 2
pub const FLAG_MODULATABLE: u32      = 1u32 << 3  // CLAP monophonic modulation
pub const FLAG_POLY_MODULATABLE: u32 = 1u32 << 4  // CLAP per-voice modulation
pub const FLAG_STEPPED: u32          = 1u32 << 5

pub struct ParamSpec {
    pub id: u32                      // Dense index 0..N-1 (< 0x8000_0000 for FL Studio VST3!)
    pub stable_key: str              // Immutable string ID for state/CLAP/LV2 symbols (e.g. "flt_cut")
    pub name: str                    // Display name (<= 52 bytes recommended for AUv2)
    pub group: str                   // Slash-delimited hierarchy ("Osc 1/Detune")
    pub tooltip: str                 // Embedded UI tooltip (Spectral Afterimage pattern)
    pub scale: ScaleKind
    pub unit: UnitKind
    pub custom_unit: str = ""
    pub default_plain: f64
    pub display_scale: f64 = 1.0     // e.g., host 0..1, UI shows 0..100%
    pub decimals: u8 = 2u8
    pub flags: u32 = FLAG_AUTOMATABLE
    pub designation: ParamDesignation = .None
    pub scope_mask: u32 = 1u32       // Partial preset scope (Sound/Seq/Routing/Timbre/Capture)
    pub poly_mod_slot: i16 = -1      // Dense voice-mod slot index, or -1 if non-poly
    pub version_added: u16 = 1u16    // Drives Logic AUv2 param ordering extension!
    pub enum_labels: Vec<str> = []   // Non-empty for Enum/Bool (68-110+ items cleanly!)
}
```

> **Notice `version_added: u16`:** Directly powers `clapwrapper/auv2.h`'s `clap_plugin_auv2_param_ordering` extension so appending new parameters in v1.1/v2.0 **never breaks Logic Pro / GarageBand automation lanes**! And dense `id < 0x8000_0000` guarantees FL Studio VST3 compatibility!

---

### 5.2 Bidirectional Unit Formatting & Locale-Independent Parsing

Directly resolves DPF's lack of `valueToString`/`stringToValue` (which broke `Awakth` DAW readouts and caused `Spectral Afterimage`'s JUCE `pedalboard` coarse-snapping bug):
- **`format_plain(spec, plain, mut out: std.bytes.Bytes)`** — Writes human-readable physical values with zero heap churn (reusing caller `Bytes` buffer):
  - `UnitKind.Hertz`: `< 1000 Hz` -> `"440.0 Hz"`, `>= 1000 Hz` -> `"4.92 kHz"`.
  - `UnitKind.Seconds`: `< 1.0 s` -> `"250.0 ms"`, `>= 1.0 s` -> `"2.40 s"`.
  - `UnitKind.Decibels`: `<= -96 dB` -> `"-inf dB"`, else `"+3.0 dB"` / `"-12.5 dB"`.
  - `ScaleKind.Enum` / `Bool`: returns exact label string (`"Saw"`, `"LP 24 dB"`, `"On"`).
- **`parse_plain(spec, text: view str) -> Option<f64>`** — Locale-independent parser accepting **both `.` and `,` decimal separators**, optional suffix multipliers (`k`/`kHz` -> `×1000`, `ms` -> `×0.001`, `s` -> `×1`, `dB`, `%`, `ct`, `st`), case-insensitive enum label matching, and clamped range validation.
- **Built-In Round-Trip Verification:** `blood_dsp_test` automatically asserts `parse_plain(spec, format_plain(spec, v)) ≈ v` across `{min, 25%, default, 75%, max}` for **every parameter** in every plugin (generalizing `awakth/tests/vst3_host.cpp:126-175`!).

---

### 5.3 Dirty-Bitmask Lock-Free `ParamStore` (189+ Params & Source Tagging)

Eliminates `Awakth`'s O(189) per-block atomic snapshot copy (`01-local-plugins-audit.md` §4.2) and adds **explicit `ParamSource` tagging** (`08-sysex-and-hardware-editors.md` §6.3) so hardware editors never trigger MIDI echo loops when front-panel synth knobs update DAW parameters:

```blood
namespace blood_dsp_params.store

/// Identifies who initiated a parameter mutation (Layer 1 of hardware echo suppression!).
@derive(Copy, Eq)
pub enum ParamSource {
    PluginUi         // Local editor knob/slider drag -> mirror to DAW & HW TX Coalescer
    DawAutomation    // Host automation / preset recall -> mirror to DSP & HW TX Coalescer
    HardwarePanel    // Inbound synth front-panel SysEx/CC -> update UI & DAW, NEVER re-TX!
    BulkSync         // Inbound bulk bank/edit-buffer dump -> update UI/DSP, NEVER re-TX!
    StateRestore     // DAW project load -> obeys ProjectLoadSyncPolicy
}

/// Shared across MainThread, GUI, AudioThread, and HW Worker via `Shared<ParamStore>`.
/// Zero mutexes, zero allocations after construction, O(1) steady-state audio check.
pub struct ParamStore {
    pub count: u64
    priv norm_values: Vec<Atomic<u32>>    // Base normalized [0..1] f32 bits
    priv mono_mods: Vec<Atomic<u32>>      // CLAP monophonic normalized offset f32 bits
    priv last_sources: Vec<Atomic<u32>>   // Encoded ParamSource tag of latest write
    priv dirty_words: Vec<Atomic<u64>>    // 1 bit per param (ceil(N/64) words; 3 words for 189!)
    priv generation: std.sync.CachePadded<Atomic<u64>>
}

pub fn ParamStore.new(count: u64) -> ParamStore {
    let words = (count + 63) / 64
    ParamStore {
        count
        norm_values: std.Vec.zeroed_atomic_u32(count)
        mono_mods: std.Vec.zeroed_atomic_u32(count)
        last_sources: std.Vec.zeroed_atomic_u32(count)
        dirty_words: std.Vec.zeroed_atomic_u64(words)
        generation: std.sync.CachePadded.new(Atomic.new(0u64))
    }
}

/// Called from UI / host / hardware callback (non-RT or RT).
pub fn ParamStore.set_normalized_from(store: ParamStore, id: u64, norm: f32, source: ParamSource) {
    if id >= store.count { return }
    let clamped = std.f32.clamp(norm, 0.0, 1.0)
    store.norm_values[id].store(clamped.to_bits(), std.sync.Ordering.Release)
    store.last_sources[id].store(param_source_to_u32(source), std.sync.Ordering.Release)
    let word = id >> 6
    let bit = 1u64 << (id & 63)
    let _ = store.dirty_words[word].fetch_or(bit, std.sync.Ordering.Release)
    let _ = store.generation.value.fetch_add(1u64, std.sync.Ordering.Release)
}

/// Audio-thread O(1) check + O(dirty) drain: visits ONLY parameters modified since last block!
pub fn ParamStore.drain_dirty(
    store: ParamStore,
    mut last_gen: u64,
    on_changed: (u64, f32, f32) -> (),
) {
    let gen = store.generation.value.load(std.sync.Ordering.Acquire)
    if gen == last_gen { return }
    last_gen = gen
    for w in 0..store.dirty_words.len() {
        let bits = store.dirty_words[w].swap(0u64, std.sync.Ordering.AcqRel)
        let pending = bits
        while pending != 0 {
            let tz = pending.trailing_zeros()
            let id = (w << 6) + tz
            if id < store.count {
                let base = std.f32.from_bits(store.norm_values[id].load(std.sync.Ordering.Acquire))
                let mmod = std.f32.from_bits(store.mono_mods[id].load(std.sync.Ordering.Acquire))
                on_changed(id, base, mmod)
            }
            pending = pending & (pending - 1)
        }
    }
}
```

- **Steady-state cost for 189 parameters:** **1 atomic `u64` load (~1 ns)** when idle; bit-scan (`trailing_zeros` + `pending & (pending - 1)`) touches ONLY the 1–3 parameters actually moving during automation!
- **Modulation Separation:** `norm_values` (base) and `mono_mods` (CLAP monophonic offset) stay strictly separated so host modulation never overwrites user base parameters and GUIs can render modulated-value rings accurately!
- **Multitimbral Host Parameter Scaling Guardrail:** Empirical `auval -v` profiling (`08-sysex-and-hardware-editors.md` §1.2) showed exposing **11,606** flat AU parameters (*AURA Access Virus Editor*) inflated open time to **1,399.8 ms cold / 595.8 ms warm** vs. **10.7 ms warm** for 488 parameters (*JP-80x0*). `blood_dsp_params` keeps host-exposed parameter counts lean (`<= ~500` by default) via **Active-Part Window + Assignable Macro Slots** (Section 8.5), while storing full multitimbral patch state inside `StateCodec` / `TotalRecallChunk`.

---

### 5.4 `Smoother` & `SmootherBank` (Audio-Thread Owned)

Fixes NIH-plug's architectural compromise (`03-plugin-frameworks-and-dsp-libs.md` §2.1, where `Smoother` had to use `AtomicF32`/`AtomicI32` inside shared `Arc<Params>`). In Blood DSP, **`ParamStore` lives in `Shared`**, while **`SmootherBank` lives exclusively inside `AudioProcessor` as plain uncontended `f32`/`u32` fields**!

| `SmoothStyle` Variant | Update Equation | Exact Termination & Use Case |
|---|---|---|
| `.None` | `cur = target` | Stepped/mode params, `reset()` snap |
| `.Linear { ms }` | `cur += step`; snaps when `steps_left == 0` | Mix, pan, 8 ms routing crossfades (`Awakth`) |
| `.Logarithmic { ms }` | `cur *= mul_step` (`mul_step = (target/cur)^(1/N)`, strictly `> 0`) | Filter cutoff Hz, linear gain (`Reverberb` output gain) |
| `.Exponential { ms }` | `cur = cur * coeff + target * (1.0 - coeff)` (`coeff = 0.0001^(1/N)`) | Smooth knob tracking, hop-rate spectral controls (`Spectral Afterimage`), safe across `0.0` |
| `.BlockInterp { block_size }` | Linear slope across one control block (`sst` `lipol`) | Ultra-cheap per-block coefficient interpolation |
| `.OversamplingAware { os_factor_ref, inner }` | Multiplies `num_steps` by runtime oversampling factor (`1×`/`2×`/`4×`/`8×`) | Smoothers ticking inside oversampled ladder/shaper loops |

- **Dual API:** `Smoother.next(mut s) -> f32` (per-sample) AND `Smoother.fill_block(mut s, mut dst: [f32]) -> bool` (returns `false` + scalar constant when `steps_left == 0`, enabling branchless SIMD fast paths!) plus `Smoother.skip(mut s, n: u32)` for sub-block stepping.

---

### 5.5 Versioned State Serialization, Migrations & Partial Presets

Replaces DPF's fragile ad-hoc string keys (like `NineOhNine`'s 48 separate `pattern_00..47` keys) with a structured, deterministic binary/JSON codec (`state.blood`):
- **Wire Format:** Fixed magic header (`BDSP`), `schema_version: u32`, explicit payload length & CRC32/terminator checksum (explicitly defeating `clap-validator`'s `state-buffered-streams` and truncated/corrupt stream tests!), keyed parameter map `(stable_key -> f64)` + typed custom extension blobs (e.g., sequencer patterns, UI size).
- **Resilient Deserialization:** Unknown keys are skipped gracefully (forward compatibility); missing keys keep their `default_plain`; corrupt/truncated streams return `.Err(StateError.Corrupt)` instead of silently loading partial garbage!
- **Schema Migration Hook:** `Plugin.migrate_state(mut state: StateDoc, from_version: u32)` lets plugins rename keys, rescale curves, or upgrade legacy presets cleanly before applying them.
- **First-Class Partial Presets (`ParamScope`):** `StateDoc.apply_scoped(store, scope_mask)` overwrites ONLY parameters whose `spec.scope_mask & scope_mask != 0` — natively supporting **`NineOhNine` Kits** (Sound + FX without wiping Sequencer/Routing), **`Spectral Afterimage` Presets** (Timbre + Tail without wiping Capture/Output), and built-in **A/B Compare + Clipboard Copy/Paste** (`Awakth`)!

---

## 6. Package 3: `blood_dsp_synth` (`caps: []`)

```text
packages/blood_dsp_synth/
├── package.blood            // name: "blood_dsp_synth", caps: [] (depends on blood_dsp_core, blood_dsp_params, blood_dsp_midi)
├── voices.blood             // @derive(std.SoA) VoiceSlot, 4-lane SIMD VoiceManager, MPE, MIDI 2.0, CLAP poly-mod, retiring slots
├── mod_matrix.blood         // Compiled two-pass ModMatrix (route-depth-as-target Pass 1 -> Pass 2)
├── transport.blood          // BBT TransportTracker w/ 0.5-tick drift hysteresis + loop detection
└── sequencer.blood          // SequencerClock (48 PPQN, shuffle, flam, slide/accent) & ArpEngine
```

---

### 6.1 `@derive(std.SoA)` 4-Lane Cross-Voice SIMD `VoiceManager` (MPE + MIDI 2.0 + CLAP Poly-Mod)

Synthesizes **`sst-voicemanager` (MIT)**, **CLAP 1.2.11** (`events.h`), **MIDI MPE v1.0 (`M2-102-UM`)**, **MIDI 2.0 UMP (`M2-104-UM` `MT=0x4`)**, and all voice requirements from **`Awakth`**, **`NineOhNine`**, **`ThreeOhThree`**, **`Spectral Afterimage`**, and **`vst-host/test-plugin`**. Consumes **`blood_dsp_midi.MidiNormalizer`**'s unified `NormalizedEvent` stream directly so every synth gets full MIDI 1.0, MPE, MIDI 2.0 UMP, and CLAP/VST3 expression automatically!

#### SoA Memory Layout for 4-Lane Cross-Voice SIMD
Blood `0.0.25`'s `@derive(std.SoA)` automatically emits `VoiceSlot.SoA` with contiguous `priv Vec<F>` columns (sealed to `blood_dsp_synth.voices`) accessible via `bank.view_of_mut()` (`references/language.md:502`):

```blood
namespace blood_dsp_synth.voices

pub const MAX_ACTIVE_VOICES: u64 = 64
pub const RETIRING_VOICES: u64   = 8     // Dedicated 2-5 ms fade-out slots for stolen voices!
pub const TOTAL_VOICE_SLOTS: u64 = 72    // Multiple of 4 for clean simd<f32, 4> lanes!

@derive(Copy, Eq)
pub enum VoiceState {
    Free
    Active
    Releasing
    Retiring   // Click-free 2-5 ms linear kill ramp after steal or choke
}

/// Columnar voice metadata stored in `VoiceSlot.SoA` (pre-allocated to TOTAL_VOICE_SLOTS in prepare()).
/// DSP engines pair this with their own `@derive(std.SoA)` DSP columns (osc phases, filter states).
@derive(Copy, std.SoA)
pub struct VoiceSlot {
    pub state: VoiceState
    pub detached: bool        // Set by MIDI 2.0 Per-Note Mgmt `D` bit OR MPE Note-Off latching!
    pub port: i16
    pub channel: i16
    pub key: i16
    pub note_id: i32          // CLAP note_id (or synthesized monotonic ID when host sends -1)
    pub unison_group_id: u32  // Groups unison sub-voices so they steal atomically together!
    pub choke_group: u8       // 0 = none; e.g., closed hat chokes open hat (NineOhNine)
    pub age: u64              // Monotonic trigger sequence for oldest-voice stealing
    pub velocity: f32
    pub release_vel: f32
    pub base_pitch_st: f32    // MIDI key + unison detune
    pub cur_pitch_st: f32     // Gliding pitch in semitone (log-frequency) space
    pub target_pitch_st: f32
    pub expr_abs_pitch_st: f64 // MIDI 2.0 Note-On Pitch 7.9 & RPNC #3 Pitch 7.25 microtonal pitch!
    pub has_abs_pitch: bool    // True when `expr_abs_pitch_st` supersedes equal-temperament `cur_pitch_st`
    pub master_pb_st: f32      // Global MPE Master / non-MPE Channel Pitch Bend (still applies when detached!)
    pub expr_tuning: f32       // Per-note relative bend (MPE Member PB, MIDI 2.0 PNPB, CLAP/VST3 Tuning)
    pub expr_volume: f32       // Linear gain multiplier
    pub expr_pan: f32          // [-1..+1]
    pub expr_brightness: f32   // Unified MPE CC74 + MIDI 2.0 RPNC #74 + CLAP Brightness
    pub expr_pressure: f32     // Unified MPE Channel AT + PolyAT + CLAP Pressure
    pub expr_vibrato: f32      // Unified MIDI 2.0 RPNC #1/77 + CLAP Vibrato
    pub kill_gain: f32         // 1.0 -> 0.0 during Retiring state
    pub kill_step: f32         // 1.0 / (kill_ms * sr / 1000.0)
    pub env_level: f32         // Updated by synth DSP for quietest-voice stealing
}
```

#### Core Capabilities & Behavioral Contract
1. **CLAP 4-Tuple Voice Addressing & `NOTE_END` Emission:**
   - Every `NoteOff`, `NoteChoke`, `PerNoteExpr`, `PerNoteManage`, and `ParamMod` matches active voices by `(port, channel, key, note_id)` with `-1` wildcard semantics (`clap/events.h:126-169`).
   - Whenever a voice transitions from `Releasing` or `Retiring` to `Free`, `VoiceManager` enqueues an outgoing **`AudioEventKind.NoteEnd { port, channel, key, note_id }`** into the block's output `EventBuffer` — mandatory for CLAP polyphonic modulation resource reclamation!
2. **MPE v1.0 + MIDI 2.0 UMP + CLAP + VST3 Unified Expression Layer:**
   - **Effective Pitch Formula:** `(if has_abs_pitch { expr_abs_pitch_st } else { cur_pitch_st.to_f64() }) + expr_tuning.to_f64() + master_pb_st.to_f64()`.
   - **MPE Note-Off Latching & MIDI 2.0 Per-Note Management (`D`/`S`):** Setting `detached = true` (on MPE Note-Off or MIDI 2.0 `MT=0x4` status `0xF` Detach bit) freezes `expr_tuning`, `expr_brightness`, `expr_pressure`, and per-note RPNC/APNC values so releasing voices **never jump in pitch when a controller recycles the member channel**, while keeping `master_pb_st` live! Status `0xF` Reset bit (`S`) resets per-note controllers to defaults cleanly.
   - **Microtonal Pitches (`Pitch 7.9` & `Pitch 7.25`):** MIDI 2.0 Note-On attribute `0x03` (`Pitch 7.9`, `raw / 512.0` semitones) and Registered Per-Note Controller `#3` (`Pitch 7.25`, `raw / 33_554_432.0` semitones) populate `expr_abs_pitch_st` with `has_abs_pitch = true` directly — enabling microtonal/MPE-beyond-12TET performance out of the box!
3. **CLAP Per-Voice Polyphonic Parameter Modulation (`ParamMod`):**
   - Stores a flat pre-allocated matrix `poly_mod_offsets: Vec<f32>` sized `TOTAL_VOICE_SLOTS * max_poly_mod_params` (e.g., `72 × 16 = 4.6 KiB`, zero allocation during play!).
   - Helper `effective_param(voice_idx, param_id, base_norm, mono_mod) -> f32`: applies per-voice `poly_mod_offsets` when non-zero (superseding `mono_mod` per CLAP spec) without ever mutating `ParamStore`.
4. **Play Modes, Unison, Repeated-Key & Click-Free Stealing:**
   - **`PlayMode`:** `Poly { max_voices }` vs. `Mono { features: u32 }` (`MONO_RETRIGGER`, `MONO_LEGATO`, `MONO_AUTO_LEGATO`, `ON_RELEASE_TO_LATEST | HIGHEST | LOWEST`, fixed 32-entry held-note stack, constant-time or constant-rate semitone portamento glide).
   - **`RepeatedKeyMode`:** `MultiVoice`, `Piano` (retrigger releasing/sustained voice in place), `MonoPerKey`.
   - **Unison (`1..N` voices):** Allocates all unison sub-voices under one `unison_group_id` + shared `note_id`; stealing evicts the entire unison group atomically.
   - **Stealing Priority:** Configurable (`OldestReleasedThenQuietest`, `OldestReleasedThenOldest`, `Quietest`, `Oldest`). Stolen/choked voices are **moved into a free `Retiring` slot** (or crossfaded via `kill_gain -> 0.0` over 2–5 ms) so stealing never clicks!
5. **4-Lane SIMD Cluster Stepping:**
   - Because `TOTAL_VOICE_SLOTS` is a multiple of 4 (`72`), DSP loops iterate `i = 0, 4, 8, ...` with `requires count <= bank.len() && (count & 3) == 0`, skip completely inactive 4-voice clusters in O(1), and step active clusters with `std.simd.f32x4.load_slice` / `fma` / `select` / `store_slice` (empirically verified in `02-blood-language-capabilities.md` §5.2 to compile to zero-bounds-check NEON!).

---

### 6.2 Two-Pass Non-Recursive `ModMatrix`

Models `Awakth`'s 16-route matrix (`01-local-plugins-audit.md` §4.2) and `sst-basic-blocks/ModMatrix.h` (`03-plugin-frameworks-and-dsp-libs.md` §3.3):

```blood
namespace blood_dsp_synth.mod_matrix

pub const MAX_MOD_ROUTES: u64 = 32

@derive(Copy, Eq)
pub enum ModApplyMode {
    Additive
    Multiplicative
}

@derive(Copy, Eq)
pub enum ModCurve {
    Linear
    BipolarSquare    // x * |x|
    Convex           // sqrt-like
    Exponential
}

@derive(Copy, Eq)
pub enum ModTargetKind {
    ParamSlot(u16)       // Voice/layer/global modulation target slot
    RouteDepth(u16)      // Modulates another route's depth (evaluated in Pass 1!)
}

@derive(Copy)
pub struct CompiledRoute {
    pub active: bool
    pub source_id: u16
    pub via_source_id: i16   // -1 = no via multiplier (1.0)
    pub target: ModTargetKind
    pub apply_mode: ModApplyMode
    pub curve: ModCurve
    pub base_depth: f32
    pub lag_ms: u16
}

/// Hot-swappable via `TripleBuffer<CompiledModTable>` — zero RT allocation!
pub struct CompiledModTable {
    pub routes: [CompiledRoute; 32]
    pub active_count: u32
}
```

- **Two-Pass Evaluation (`O(active_count)`, strictly cycle-free, row-order independent):**
  - **Pass 1:** Initialize `eff_depth[r] = routes[r].base_depth`. For each active route targeting `ModTargetKind.RouteDepth(dst)` (where `dst != r`), accumulate `source_val * via_val * base_depth` into `eff_depth[dst]`.
  - **Pass 2:** Zero `target_add[..]` and set `target_mul[..] = 1.0`. For each active route targeting `ModTargetKind.ParamSlot(slot)`, evaluate `curved(source_val) * via_val * eff_depth[r]` (optionally smoothed via per-route 1-pole lag) and apply `Additive` or `Multiplicative` into `target_add[slot]` / `target_mul[slot]`.
- Never mutates `ParamStore` base values; supports both global (per-block) and per-voice evaluation!

---

### 6.3 BBT `TransportTracker` with Drift Hysteresis

Unifies the BBT-to-PPQ math duplicated across `NineOhNine`, `ThreeOhThree`, `PathogenFx`, `PathogenArp`, and `Awakth` (`01-local-plugins-audit.md` §3.2):
- Converts host `bar`, `beat`, `tick`, `ticks_per_beat`, `beats_per_bar`, `beat_type`, and `song_pos_beats` into continuous `f64` quarter notes (`ppq`).
- **Drift Hysteresis (`drift_threshold_ticks = 0.5`):** Tracks `expected_ppq` advancing at `bpm / (60.0 * sample_rate)` per sample. Only hard-resyncs sequencer phase when `|host_ppq - expected_ppq| > threshold` (or on transport start/stop/loop-jump), preventing double-triggers or skipped steps caused by floating-point DAW playhead jitter!
- **Free-Running Fallback:** When host transport is stopped or unavailable (Standalone / generic hosts), smoothly advances an internal clock using the plugin's fallback BPM parameter.

---

### 6.4 `SequencerClock` & `ArpEngine`

Unifies the 4 separate step-sequencer/arpeggiator engines across `NineOhNine`, `ThreeOhThree`, `PathogenArp`, and `Awakth`:
- **`SequencerClock`:**
  - **48 PPQN** internal resolution (exact integer subdivision for 16ths, 32nds, triplets, and **shuffle/swing** offsets from `50% .. 75%`).
  - Emits sample-accurate step events `(sample_offset, step_idx, is_flam, velocity, accent, slide, gate_samples)` within every audio sub-block!
  - Supports **pattern chaining & bank switching** (e.g., `NineOhNine` 48 patterns via MIDI Ch16 or UI, stored in `TripleBuffer<PatternBank>`), **step-tie / slide / accent latches** (`ThreeOhThree`), **trance gate** rhythmic amplitude patterns (`Awakth`), and one-call `.mid` export via **`blood_dsp_midi.SmfWriter`** (`NineOhNine` drag-out!).
- **`ArpEngine`:**
  - Fixed-capacity held-note buffer (`[ArpNote; 32]`), chord-hold / latch mode, octave range (`1..4`), play modes (`Up`, `Down`, `UpDown`, `AsPlayed`, `Random`, `Chord`, plus `Pattern(0..63)` for `PathogenArp`'s 64 factory patterns).
  - Emits sample-accurate `NormalizedEvent`s either directly to an internal synth `VoiceManager` (`Awakth`) or through **`blood_dsp_midi.MidiOutputEncoder`** to host MIDI 1.0 / UMP output (`PathogenArp`).

---

## 7. Package 4: `blood_dsp_midi` (`caps: []`, `needs {}`)

A 100% pure, allocation-free (`@budget(max_heap_allocs: 0, max_buffer_copies: 0)` verified in `07-midi-mpe-and-midi2.md` §5.2 & `08-sysex-and-hardware-editors.md` §6.2) protocol engine compiling identically to native CPUs and `wasm32-unknown`:

```text
packages/blood_dsp_midi/
├── package.blood        // name: "blood_dsp_midi", caps: [] (ZERO capabilities, ZERO FFI!)
├── scaling.blood        // Exact M2-115-U / Appendix D bit-repeat scale_up, downscale, Pitch 7.9 & 7.25
├── ump.blood            // UmpPacket ([u32; 4]), MT 0x0..0xF word counts & 32/64/128-bit codecs
├── midi1_parser.blood   // Stateful Midi1ByteParser (Running Status + RT 0xF8..0xFF interleaving + SysEx)
├── mpe.blood            // MpeZoneConfig (RPN 00 06 MCM collision arbitration + Note-Off latching)
├── normalizer.blood     // Stateful MidiNormalizer (16 Groups x 16 Ch -> unified NormalizedEvent stream)
├── encode.blood         // MidiOutputEncoder (MIDI 1.0 bytes w/ vel 0->1 guard + UMP MT=0x2/0x4)
├── smf.blood            // Zero-dependency Standard MIDI File (RP-001) reader/writer (VLQ, MThd, MTrk)
└── sysex.blood          // MIDI 1.0 SysEx & UMP SysEx7/SysEx8/MDS codecs, checksums, nibbles, 7<->8 pack, .syx/.mid
```

### 7.1 `M2-115-U` Appendix-D Bit-Scaling & UMP `MT=0x0..0xF`

- **Exact Min-Center-Max Bit-Repeat Upscaling (`scaling.blood`):** Implements `scale_up(src_val, src_bits, dst_bits)` plus specialized `@inline(always) @overflow(wrap)` fast paths `scale_7_to_16`, `scale_7_to_32`, and `scale_14_to_32`. Guarantees exact `0 -> 0`, exact center (`0x40 -> 0x8000 / 0x80000000`, `0x2000 -> 0x80000000`), exact max (`0x7F -> 0xFFFF / 0xFFFFFFFF`), strict monotonicity, and bit-exact downscale round-trip (`>> (dst_bits - src_bits)`).
- **Appendix D.2 Note-On Velocity Guard:** `downscale_note_on_vel_16_to_7(vel16)` maps `0x0000..0x01FF -> 1u8` so quiet MIDI 2.0 Note-On messages never accidentally turn into MIDI 1.0 velocity-0 Note-Offs!
- **Pitch Fixed-Point Helpers:** `pitch_7_9_to_semitones(raw: u16) -> f64` (`raw / 512.0`) and `pitch_7_25_to_semitones(raw: u32) -> f64` (`raw / 33_554_432.0`).
- **Complete UMP Decoder (`ump.blood`):** `@repr(C) @derive(Copy, Eq) pub struct UmpPacket { pub words: [u32; 4] }` supporting all 16 Groups (256 channels) and Message Types `MT=0x0` (Utility JR/Delta Clockstamps), `0x1` (System Common/RT), `0x2` (MIDI 1.0 Channel Voice), `0x3` (SysEx7 64-bit), **`0x4` (MIDI 2.0 Channel Voice 64-bit: 16-bit vel, Pitch 7.9, 32-bit CCs/PB/AT, atomic Program Change w/ Bank Valid, atomic RPN/NRPN & Relative RPN/NRPN, RPNC `0..127` incl. Pitch 7.25, APNC `0..127`, Per-Note Pitch Bend `0x6`, Per-Note Management `0xF` `D`/`S`)**, `0x5` (SysEx8 / MDS 128-bit), `0xD` (Flex Data), and `0xF` (UMP Stream).

### 7.2 Stateful `Midi1ByteParser`, `MpeZoneConfig` & Unified `MidiNormalizer`

- **`Midi1ByteParser` (`midi1_parser.blood`):** Full wire-accurate state machine handling **Running Status** (`0x80..0xEF` sets, `0xF0..0xF7` clears), **System Real-Time (`0xF8..0xFF`) interleaving** transparently even mid-message and mid-SysEx, velocity-0 Note-On → Note-Off normalization, and SysEx7 framing.
- **`MpeZoneConfig` (`mpe.blood`):** Exact `M2-102-UM` Lower (Master Ch 1, Members 2..N+1) & Upper (Master Ch 16, Members 15..16-M) zone arbitration on **RPN `00 06` MCM** (latest MCM wins; `mm = 15` disables opposing zone; `1..14` shrinks opposing zone to `14 - mm`), additive Master (±2 st) + Member (±48 st default, configurable via RPN `00 00`) pitch bend, CC 74 Y-axis, Channel Pressure Z-axis, Master Sustain CC 64, and Note-Off expression latching.
- **`MidiNormalizer` (`normalizer.blood`):** Stateful per-channel tracker (`1.28 KiB` single-group L1-resident default; `20 KiB` full 16-group UMP mode allocated once in `prepare()` inside `Box<AudioState>`) tracking 14-bit CC pairs (`0..31`/`32..63`), 4-message RPN/NRPN + Null RPN (`7F 7F`), Bank Select `0/32`, `RP-015` Channel Mode CC `120..127`, MPE zones, and UMP `MT=0x4` — emitting ONE unified `NormalizedEvent` stream consumed identically by `VoiceManager`, `ModMatrix`, and `ArpEngine`.

### 7.3 `MidiOutputEncoder` & `SmfWriter` (`RP-001`)

- **`MidiOutputEncoder` (`encode.blood`):** Encodes `NormalizedEvent` back to MIDI 1.0 wire bytes (with Appendix D.2 velocity guard and round-robin MPE channel allocation) OR UMP `MT=0x2`/`MT=0x4` words for `PathogenArp`, CLAP/AU MIDI 2.0 out, and `shims/midi_hw`.
- **`SmfWriter` (`smf.blood`):** Zero-dependency `RP-001` Standard MIDI File writer/reader (`encode_smf_vlq`, `MThd`, `MTrk`, Track Name `0x03`, Set Tempo `0x51`, Time Signature `0x58`, End of Track `0x2F`, SysEx `F0`/`F7` continuation chunks) powering **`NineOhNine` `.mid` drag-out** and hardware bank `.mid` export!

### 7.4 `blood_dsp_midi.sysex`: MIDI 1.0 & UMP SysEx7/SysEx8/MDS Codecs

Pure, zero-alloc (`needs {}`) SysEx framing and binary codecs (`08-sysex-and-hardware-editors.md` §6.2):
- **MIDI 1.0 & UMP Framing:** Streams `0xF0 ... 0xF7` with RT `0xF8..0xFF` interleaving (aborting cleanly on unexpected `0x80..0xF6`), plus UMP **`MT=0x3` SysEx7** (64-bit, `0..6` 7-bit bytes/packet, `F0`/`F7` stripped), **`MT=0x5` SysEx8** (128-bit, 1-byte `Stream ID` + `0..13` raw 8-bit binary bytes with zero 7-bit bloat!), and **Mixed Data Set (`MDS`, Status `0x8`/`0x9`, 14 binary bytes/UMP, 16 `MDS ID`s/group)**.
- **Hardware Checksums & Bit-Packing:**
  - `ChecksumKind`: `None`, `Sum7Bit` (Access Virus / Waldorf), `Roland7Bit` (`(128 - (sum & 0x7F)) & 0x7F`, Roland / Yamaha / Behringer), `Xor7Bit` (SDS / Korg), `Sum14Be` (Elektron).
  - `FieldEncoding`: `U7`, `SignedOffset7 { zero }`, `U14MsbFirst`, `U14LsbFirst`, `NibbleMsbFirst { count }`, `BitField7 { shift, mask }`.
  - `pack_7to8_block` / `unpack_7to8_block` supporting **both** Sequential/Korg (`msb_bit0_first: true`) and Elektron (`msb_bit0_first: false`) MSB bit orders!
- **Universal Messages & File Archives:** Universal Non-RT (`0x7E`: Identity Request/Reply `06 01/02`, Generic Handshakes `7F` ACK / `7E` NAK / `7D` CANCEL / `7C` WAIT / `7B` EOF), Universal RT (`0x7F`), and a unified **`.syx` / `.mid` bank scanner & writer** (recombining SMF `F0`/`F7` chunks and ignoring inter-message garbage bytes).

---

## 8. Package 5: `blood_dsp_hw` (`caps: []`, `service MidiHardware`)

A dedicated, opt-in package enabling **Aura-class hardware synthesizer editor & librarian plugins** (like `examples/virus_editor/`) with zero bloat to pure software synths/effects (`08-sysex-and-hardware-editors.md` §6):

```text
packages/blood_dsp_hw/
├── package.blood        // name: "blood_dsp_hw", caps: [] (depends on blood_dsp_midi, blood_dsp_params, blood_dsp_plugin, fuzzy [caps: []])
├── service.blood        // service MidiHardware (strictly off audio thread!) + Mock/FakeSynth test layer helpers
├── binding.blood        // Declarative SysExParamBinding, DeviceProfile, OS migrations, base-byte preservation
├── pacer.blood          // 6-byte-aligned Token-Bucket TX Pacer (3 priority lanes) + 30-60 Hz Drag Coalescer
├── echo.blood           // 2-layer Echo-Loop Suppressor (ParamSource + TX shadow window)
├── bulk_fsm.blood       // Async BulkTransferFsm (open-loop timed + closed-loop ACK/NAK/WAIT/Timeout)
└── recall.blood         // TotalRecallChunk (bind.Pack + CRC32 + 3-tier port fingerprint + ProjectLoadSyncPolicy)

packages/blood_dsp_hw_librarian/   // Optional off-RT desktop storage package: caps: [.Clock, .Env, .Fs, .Stdio]
├── package.blood        // Depends on blood_dsp_hw, bsqlite (caps: [.Clock, .Fs, .Stdio]), fuzzy (caps: []), watch (caps: [.Clock, .Env, .Fs], allow_ffi: true)
└── librarian.blood      // pkg/bsqlite (WAL) + pkg/fuzzy + pkg/watch Patch Librarian, Compare, Morph, Safe Randomizer
```

> **Verified Blood `0.0.25` Manifest Capability Split:** Inspecting `v0.0.25` upstream manifests confirms `pkg/fuzzy` is `caps: []`, whereas `pkg/bsqlite` declares `caps: [.Clock, .Fs, .Stdio]` and `pkg/watch` declares `caps: [.Clock, .Env, .Fs]` + `allow_ffi: true`. Splitting `blood_dsp_hw_librarian` keeps `blood_dsp_hw`'s protocol/pacer/echo/FSM/recall core strictly `caps: []` and WASM-clean!

### 8.1 Effect-Isolated `service MidiHardware` & Deterministic Virtual-Synth Testing

Direct OS MIDI port I/O (`CoreMIDI` incl. macOS 14+ `MIDISendUMPSysex`/`SysEx8`, `Windows MIDI Services` + `WinMM`, `ALSA Seq/UMP` + `PipeWire`, `WebMIDI` in `shims/midi_hw/`) is strictly abstracted behind Blood's typed capability service **`service MidiHardware`**:
- **Compile-Time RT Isolation:** Because `AudioProcessor.process()` declares `needs {}`, the compiler **statically rejects** any accidental attempt to call `MidiHardware` from the real-time audio thread! All hardware MIDI runs on a dedicated non-RT Hardware Worker thread (`needs { MidiHardware, std.sys.Clock }`) fed via lock-free `SpscU64Ring` and `ParamStore`.
- **100% Mockable in `blood test` (Empirically Verified 3/3 Passing on Blood `0.0.25`):** Provide `layer MidiHardware.FakeSynth(...)` (e.g., an in-memory Access Virus C edit-buffer simulator) in CI tests to deterministically verify Identity Probing, Bulk Dumps, TX Pacing, Drag Coalescing, and Echo-Loop Suppression without physical hardware attached!

### 8.2 Declarative `SysExParamBinding`, `DeviceProfile` & Base-Byte Preservation

- **`SysExParamBinding`:** Maps each `param_id: u32 (< 0x8000_0000)` bidirectionally to `{ page, address, dump_offset, encoding: FieldEncoding, min_raw, max_raw, preferred_cc: Option<u8>, is_destructive: bool }`.
- **OS Firmware Version Migrations & Round-Trip Fidelity:** Learned directly from real-world Virus TI/C SysEx archives (`08-sysex-and-hardware-editors.md` §1.3) — every loaded patch preserves its exact `base_raw_dump: Vec<u8>` alongside edited parameters so undocumented or newer-firmware bytes round-trip verbatim without corruption.
- **SafeMode Guard:** Messages marked `is_destructive: true` (flash/firmware writes, factory resets) require explicit UI confirmation before TX.

### 8.3 6-Byte-Aligned TX Pacer, 30–60 Hz Drag Coalescer & 2-Layer Echo Suppressor

1. **Token-Bucket TX Pacer (`TxPacingProfile`) with Mandatory 6-Byte Chunk Alignment:**
   - Enforces `bytes_per_sec` (`3125` B/s for classic 31.25 kbps DIN-MIDI; `0` = unthrottled USB-MIDI 2.0), `min_inter_msg_ms` (`20–500 ms`), and **`max_chunk_bytes` rounded down to a multiple of 6** (e.g., `240` or `252` B — **NEVER `256` B!** — completely defeating the CoreMIDI/USB-MIDI 3-byte packet trailing-byte drop bug!).
   - **3 Priority Lanes:** *High* (Notes, Pitch Bend, Clock `0xF8`) bypasses bulk dumps; *Medium* (Coalesced live parameter edits); *Low* (Paced multi-KB bank dumps).
2. **30–60 Hz Latest-Value-Wins Drag Coalescer:**
   - Overwrites an O(1) fixed-size `CoalescedTxSlot` table during rapid knob drags/automation, drains dirty slots round-robin at `16–33 ms` intervals (preventing one fast LFO from starving other automated knobs), guarantees final exact value flush on `GestureEnd`, and automatically prefers 3-byte CC over 11-byte SysEx for live drags when `preferred_cc` is available!
3. **2-Layer Echo-Loop Suppressor:**
   - *Layer 1:* `ParamStore` tags every change with `ParamSource` (§5.3) — `.HardwarePanel` and `.BulkSync` updates report to UI/DAW (enabling DAW automation recording from hardware knobs!) but **never** re-enqueue to TX.
   - *Layer 2:* Per-parameter `EchoGuardEntry { param_id, last_tx_raw, tx_time_ms }` suppresses exact Soft-Thru echoes within `150 ms` (USB) / `350 ms` (DIN), while immediately accepting differing `rx_raw` values if the user grabs the physical synth knob!

### 8.4 `BulkTransferFsm`, `pkg/bsqlite` WAL Librarian & `TotalRecallChunk`

- **`BulkTransferFsm`:** Pure state machine (`Idle -> ProbingIdentity -> StreamingPackets -> Retrying -> Completed | Failed`) supporting both open-loop timed dumps (using `sysexGroupGapMs` silence detection) and closed-loop `0x7E` `ACK`/`NAK`/`WAIT`/`CANCEL`/`EOF` handshakes, streaming typed progress events to `ui.inbox`.
- **Zero-External-SQLite Patch Librarian (`librarian.blood`):** Powered by Blood's first-party **`pkg/bsqlite`** (WAL mode, zero external `@rpath/libsqlite.dylib`!) + **`pkg/fuzzy`** + **`pkg/watch`**:
  - Tracks `banks` (`blake3` hash, `mtime`, synth model), `patches` (slot, name, category1/2, tags, os_version, `raw_patch_blob`), and content-hash + path-keyed `favorites`.
  - Virtual category/search banks behave identically to hardware RAM/ROM banks for arrow-key Edit Buffer auditioning.
  - Built-in **A/B Compare**, **Init & `ParamScope` Section Presets**, **Safe Smart Randomizer** (Lock mask + auto-excludes Master Vol/Pan/MIDI Ch/Routing), and **30 Hz Coalesced Patch Morph**.
- **`TotalRecallChunk` (`recall.blood`):** Versioned `@derive(bind.Pack)` + CRC32 state blob storing complete Edit/Multi dumps (preserving undocumented base bytes), normalized DAW params, 3-tier OS port fingerprint, and explicit **`ProjectLoadSyncPolicy`**: `.AskUser` (safe default non-modal banner), `.AutoSendToHardware` (edit buffer only, respects `disable_master_volume`), `.AutoPullFromHardware`, or `.OfflineOnly`.

### 8.5 Hybrid Audio/MIDI Topologies & Tiered Multitimbral Parameter Exposure

- **Three Hardware Editor Topologies (`HardwareTopology`):**
  1. **MIDI-Only (`0→0` / AU `aumi`):** Pure controller in Logic MIDI FX or DAW MIDI chains.
  2. **Instrument-Track Controller (`0→2` / AU `aumu`, AURA universal default):** Loads on Instrument tracks across Logic/Ableton/Cubase/FL Studio, driving hardware via `MidiHardware` while outputting silence (or optional preview tone).
  3. **External-Hardware Audio/MIDI Bridge (`2→2` or `6→6` / AU `aumf`):** Monitors hardware audio inputs directly through the plugin, measures hardware MIDI→DAC→ADC round-trip latency via ping to report exact DAW PDC (`latency_samples()`), and emits sample-accurate **24 PPQN Hardware MIDI Clock (`0xF8`/`0xFA`/`0xFC`/SPP)** with configurable millisecond offset!
- **3-Mode Multitimbral Parameter Exposure:** Defaults to **Active-Part Window + Global/Multi Mixer + 32–64 Assignable Macro Slots** (`~250–500` host params → `< 5 ms` open time instead of 1.4 s!), plus **Multi-Instance Per-Part Binding** backed by a process-local ref-counted `MidiHardware` port multiplexer (preventing Windows single-client WinMM lockouts), and opt-in **Flat Exposure** for compact 2–4 part synths (like JP-80x0).

---

## 9. Milestone Delivery Plan (`M0`–`M6`) & Portfolio Mapping

Aligned 100% with the Wave 3 canonical `M0`–`M6` roadmap (`docs/plans/00-blood-dsp-master-plan.md`):

| Milestone | `blood_dsp_{core,params,synth,midi,hw}` Deliverables | Real-World Plugin Proof Target(s) | Mandatory RT, MIDI, WASM & DSP Verification Gates |
|---|---|---|---|
| **M0 — Foundation Spike** | `buffers` (`AudioIo`, `ChannelPair`), `events` (`EventSlice`, 0/1-frame safe), `rt_sync` (`SpscU64Ring`), `ParamStore` (minimal), `Smoother` (`Linear`, `Log`, `Exp`), C-shim external `MXCSR`/`FPCR` guard | Minimal Stereo Gain CLAP plugin | `@budget(max_heap_allocs: 0)` test passes; `blood test --asan`/`--tsan`; `clap-validator` green; denormal `1e-40` injection test passes |
| **M1 — Core Model, MIDI Core & WASM Guardrail** | Full `blood_dsp_params` (all 9 `ScaleKind`s, unit format/parse, dirty-bitmask `ParamStore` w/ `ParamSource`, `StateCodec` w/ CRC + migrations + `ParamScope`, `SoftBypass`), `LinearAssetPipe`, `TripleBuffer`, **`blood_dsp_midi` core** (`scaling`, `ump`, `midi1_parser`, `mpe`, `normalizer`) | Multi-format Utility/Filter test plugin across CLAP, VST3, AUv2, LV2, Standalone + **`wasm32-unknown` CI guardrail** | 100% param round-trip; `M2-115-U` exhaustive bit-scaling & MPE MCM tests (`@budget(0)`); block-size invariance `{0,1,17,53,64,256,4096}` < -120 dBFS; Node v22 `wasm32-unknown` 0-import/0-growth golden parity vs native CLAP; all 4 desktop validators |
| **M2 — DSP Core & Analog Models** | `math` (`WrapIndex`, SIMD fast math, mandatory `DENORM_BIAS`), `osc` (`PolyBlepOsc`, `NoiseGen`), `filters` (`CytomicSvf` 9-mode + `CytomicSvf4`, `DiodeLadder4`, `TptLadder4`, `VicanekBiquad`, `DcBlocker`), `envelopes` (`AdsrEnv` `f64`, `DecayAccentEnv`), `delay` (`DelayLine` w/ `NearestSnap` freeze, `AllpassDiffuser`), `reverb` (`DattorroPlate`), `rates` (`HiirOversampler`, `FirOversampler`), `SequencerClock` (slide/accent) | **`Reverberb`** (Dattorro plate + freeze + `-ffp-contract=off` golden match) & **`ThreeOhThree`** (4× diode ladder + 16-step acid seq) | IR/FFT cutoff accuracy ±0.1 dB; 4× oversampler alias floor < -80 dBFS; golden WAV regression (native + `wasm32-unknown`); zero-alloc `blood profile --alloc --compare` gate |
| **M3 — Sidechain, SysEx Codecs, MIDI-Only & Web AudioWorklet** | `rates` (`SincResampler` 95-tap 64-phase 46,875 Hz + SIMD dot, `VariableOversampling`), `nonlinear` (`Adaa1`/`Adaa2` w/ current-`k` rule, `BitCrusher`), `dynamics` (GMR `EnvelopeFollower`, `Compressor`, `SidechainDucker`, `LookaheadLimiter`), `transport` (`TransportTracker` w/ 0.5-tick drift hysteresis), `sequencer` (`ArpEngine` 64 patterns), **`blood_dsp_midi.{encode,sysex}`** (MIDI 1.0 + UMP SysEx7/SysEx8/MDS, checksums, 7↔8 pack, `.syx`/`.mid` scanner) | **`PathogenFx`** (4→2 sidechain, 46,875 Hz latency), **`PathogenArp`** (0→0 MIDI/UMP out, 64 patterns), + **`--format wasm` (`AudioWorklet` ESM + `preview --web`)** | Sidechain 4→2 on CLAP/VST3/AUv2/LV2; ADAA drive-mod crackle test; latency-compensated `SoftBypass` null test < -120 dBFS; SysEx7/SysEx8/MDS + RT-interleaving `@budget(0)` tests; zero-GC `AudioWorklet` SAB & `MessagePort` fallback check |
| **M4 — Multi-Out, Spectral STFT, SMF & HW Editor Foundation** | `osc` (`NoiseGen` 31-bit LFSR), `spectral` (`RealFftF32` SIMD + `RealFftF64`, `StftProcessor` OLA/WOLA, `PartitionedConvolver` w/ `IrAsset`), `sequencer` (48-pattern bank + choke groups + shuffle/flam), **`blood_dsp_midi.smf`** (`SmfWriter` `RP-001`), full MPE/MIDI 2.0 `VoiceSlot` (`detached`, `expr_abs_pitch_st`, `has_abs_pitch`, `master_pb_st`), **`blood_dsp_hw` foundation** (`service MidiHardware`, `SysExParamBinding`, 6-byte TX Pacer, Drag Coalescer, 2-layer Echo Suppressor) | **`NineOhNine`** (0→12 multi-out incl. AUv2!, 48 patterns, `.mid` drag-out) & **`Spectral Afterimage`** (1→1/2→2, SIMD STFT fixing 64-sample M2 budget, `KeepAlive`, `SpscU64Ring`) | `Spectral Afterimage` 64-sample hop < 50% deadline on Apple Silicon; `RealFftF64` identity < -300 dB; multi-out `0→12` on AUv2/VST3/CLAP/LV2; SMF `.mid` byte-exact golden check; `MidiHardware.FakeSynth` pacing/coalescing/echo-loop CI tests |
| **M5 — Flagship Poly-Synth, Virus HW Editor, WAM 2.0 & WCLAP32** | `osc` (`UnisonSupersaw` 1–9 lanes, `MinBlepOsc`, `MipmappedWavetable` w/ `WavetableAsset`), `reverb` (`HouseholderFdnReverb` 8/16-line SIMD), `envelopes` (`TempoLfo`), full **`blood_dsp_synth`** (`@derive(std.SoA)` 4-lane SIMD `VoiceManager` + two-pass `ModMatrix`), full **`blood_dsp_hw`** (`BulkTransferFsm`, `pkg/bsqlite` WAL + `pkg/fuzzy` + `pkg/watch` Librarian, `TotalRecallChunk`, Hybrid `aumf` Bridge + `0xF8` clock, tiered Active-Part + Macro exposure) | **`Awakth`** (189 params, 16-voice 36-osc/voice, CLAP poly-mod + MPE + MIDI 2.0 UMP), **`examples/virus_editor/`** (Access Virus B/C/TI editor & librarian), + **`--format wam2` & `--format wclap`** | Scalar-vs-SIMD4 voice null test < -120 dBFS; CLAP poly-mod + MPE latching + MIDI 2.0 Pitch 7.9/7.25/Detach validated in `clap-validator` & `vst-host`; 189-param drain < 5 ns; `virus_editor` `< 15 ms` AU open time & full `FakeVirus` bulk/recall CI; WAM2 & WCLAP32 (`wclap-bridge`) pass |
| **M6 — Ecosystem Polish & Phase-2 Direct Adapters** | `VariableOversampling` offline-bounce presets, upstream Blood `std.mem.Alloc`/`std.sync.Block` adoption (when landed), expanded DSP cookbook (WDF circuit modeling, modal/physical modeling), MIDI-CI Profile / PE JSON metadata generator (non-RT) | Full 7-plugin catalog + `virus_editor` + macOS/iOS AUv3 + Tier-2 GPU + `clap.webview/3` + Phase-2 direct VST3 (`3.8.1+` `IMidiMapping2`) & AUv2 (`MIDIEventList` UMP) | Cross-platform CI matrix (macOS Universal2, Linux x64/arm64, Windows x64 `BLOOD_CPU=generic`, `wasm32-unknown`) green across all 6 verification tiers + RTSan zero violations |
