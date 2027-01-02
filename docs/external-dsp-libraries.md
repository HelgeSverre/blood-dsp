# Wrapping External Blood DSP Libraries

Blood DSP plugins do not have to be written exclusively with `blood_dsp_core` primitives. Any pure-Blood (`caps: []`) DSP crate — whether a community library (such as `blood-sound` or `bruit`) or an internal synth/FX engine with zero knowledge of Blood DSP — can be wrapped into a zero-FFI plugin and compiled to **CLAP, VST3, AUv2, AUv3, LV2, Standalone, Web AudioWorklet ESM, WAM 2.0, and WCLAP32**.

This guide covers dependency wiring, capability and real-time safety enforcement, adapting common DSP interfaces to Blood DSP's plugin lifecycle, and a complete, end-to-end verified example.

---

## 1. Architecture Pattern: Wrapping a `caps: []` External Crate

Keep the external DSP library completely decoupled from host formats, parameters, and UI. Your plugin crate acts as a thin, strictly pure (`caps: []`) adapter layer:

```mermaid
flowchart LR
    Ext["External Pure-Blood DSP Crate\n(e.g. acme_dsp, caps: [], deps: [])"]
    Plugin["Your Plugin Crate (caps: [])\nShared (ParamStore, RtStatus, latency, AssetPipeWorker)\nAudio (External DSP state, Smoothers, SoftBypass, scratch_l/r)"]
    Sdk["Blood DSP SDK (caps: [])\nblood_dsp_core · blood_dsp_params · blood_dsp_plugin"]
    Entry["Auto-generated <slug>_entry\n(blood-dsp bundle)"]

    Plugin --> Ext
    Plugin --> Sdk
    Entry --> Plugin
```

### Declaring Dependencies in `package.blood`

Blood `0.0.28` supports two dependency sources for external pure-Blood DSP crates alongside Blood DSP's `.Git` SDK packages:

#### Option A: Local or Vendored Crate via `.Path` (Recommended for `blood-dsp bundle`)

In Blood `0.0.28`, a `.Path` dependency requires a `workspace.blood` at the common ancestor declaring both packages:

```blood
// workspace.blood
Workspace {
    members: [
        "acme_dsp",
        "ext_demo",
    ]
    toolchain: "0.0.28"
}
```

Reference the external crate as a sibling directory in your plugin's `package.blood`:

```blood
// ext_demo/package.blood
Package {
    name: "ext_demo"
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
            name: "blood_dsp_plugin"
            source: .Git {
                url: "https://github.com/HelgeSverre/blood-dsp.git"
                tag: "v0.3.0"
                path: "packages/blood_dsp_plugin"
            }
        }
        Dep {
            name: "acme_dsp"
            source: .Path { path: "../acme_dsp" }
        }
    ]
}
```

> **Why a sibling directory matters for `blood-dsp bundle`:** When you run `blood-dsp bundle ./ext_demo`, the CLI stages an isolated temporary workspace from the SDK's packages and automatically discovers and copies any **sibling packages** next to your plugin directory (`../acme_dsp`). Placing a vendored crate or git submodule alongside your plugin lets `blood-dsp bundle` compile all native and WebAssembly formats with zero manual staging.

#### Option B: Remote Crate via `.Git`

A standalone plugin (no `workspace.blood` needed) can pull a third-party DSP crate directly from Git by tag and subdirectory:

```blood
        Dep {
            name: "acme_dsp"
            source: .Git {
                url: "https://github.com/example/acme-dsp.git"
                tag: "v0.1.0"
                path: "dsp"
            }
        }
```

Running `blood pkg lock` pins both the Git commit SHA and a content-addressed `blake3:` digest in `package.lock`:

```blood
    LockedDep {
      name: "acme_dsp"
      url: "https://github.com/example/acme-dsp.git"
      version: "0.1.0"
      ref: "refs/tags/v0.1.0"
      commit: "c0b830684271ad5bfa3d502663140f2920beac89"
      hash: "blake3:740e87f155a057e195c8b3661409774cf543f99a777f3cc9fca531a8fa9ef26f"
      path: "dsp"
    }
```

> **Current `blood-dsp bundle` note (`v0.3.0`):** `blood pkg lock`, `blood check`, `blood test --release`, and `blood-dsp lint-rt .` all work directly with third-party `.Git` dependencies. However, `blood-dsp bundle`'s isolated staging workspace currently copies the SDK's `package.lock` rather than merging a plugin's own `package.lock` (so an unstaged third-party `.Git` dependency fails during `blood-dsp bundle` with `the dep has no locked entry`). Until user lockfile merging lands in `blood-dsp bundle`, add any third-party crate you intend to bundle as a sibling git submodule / `.Path` directory (Option A).

### Enforcing Capability & Real-Time Safety Discipline

Wrapping third-party DSP code in Blood gives you two complementary safety layers:

1. **Compile-time capability isolation (`caps: []`):**
   - Blood `0.0.28` denies all capabilities (`.Fs`, `.Clock`, `.Net`, `.Process`, `.Env`, `.Stdio`, `.Random`) and FFI to every dependency unless you explicitly grant `caps: [...]` or `allow_ffi: true` on its `Dep { ... }` entry.
   - External dependencies can **never** hold `std.Unsafe` (raw pointer reads/writes or `CFn.from_raw`) — `blood check` statically rejects them even if `allow_ffi: true` is set.
   - Keeping `caps: []` with no `caps:`/`allow_ffi:` grants on your external DSP dependency guarantees transitively that third-party audio code cannot perform filesystem I/O, network calls, wall-clock reads, stdout logging, or C FFI.

2. **Allocation budgets (`@budget`) + Layer-4 static RT lint (`blood-dsp lint-rt`):**
   - `caps: []` prevents I/O and FFI, not heap allocations or blocking locks. Annotate your plugin's hot paths with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` and audit **both** your plugin and any local/vendored external DSP crate with `blood-dsp lint-rt`:

```sh
# 1. Pin transitive Git & Blood stdlib dependencies with BLAKE3 hashes
blood pkg lock

# 2. Run release unit tests & @budget(max_heap_allocs: 0) checks
blood test --release

# 3. Audit BOTH your plugin and local/vendored external DSP packages
blood-dsp lint-rt ./ext_demo ./acme_dsp
```

`blood-dsp lint-rt` verifies `caps: []` and zero `ffi:` in every audited `package.blood`, rejects qualified blocking sync primitives (`std.sync.Mutex`, `Channel`, `Barrier`, `Latch`, `WaitFlag`), `std.hot.box_retire`, and `@export` in pure packages, and flags heap allocations (`Vec.new`/`with_capacity`/`filled`/`.push(`, `Box.new`, `Map.new`, `Set.new`, `Bytes.new`, `.clone()`, string interpolation `${...}`) inside RT functions (`process`, `process_sample`, `process_block`, `process_stereo`, `process_stereo_sc`, `render_stereo`, `tick`, `step`, or any `@budget(max_heap_allocs: 0)` function).

---

## 2. Adapting Common DSP Interfaces to Blood DSP's Plugin Lifecycle

### 2.1 Sample-Rate, Activation & Reset Lifecycle

When a host activates your plugin, `blood-dsp gen-entry` generates `blood_dsp_v1_activate` with a deterministic off-RT sequence:

1. Resizes `a.scratch_l` and `a.scratch_r` (if present on `<Plugin>Audio`) to `max(4096, max_frames)`.
2. Calls `a.prepare(sample_rate, max_frames)` (or 1-argument `a.prepare(sample_rate)` if you omit `max_block`).
3. Syncs every parameter from `Shared<ParamStore>` into audio via `a.set_param(id, plain)`.
4. Calls `a.reset()`.

Map your external crate's lifecycle methods cleanly across these hooks:

| Host / `gen-entry` Hook | Runs On | What to Do With External DSP |
| :--- | :--- | :--- |
| `create_pair()` | Main (off-RT) | Construct initial external DSP state on `Audio`, pre-allocate fixed-size `scratch_l`/`scratch_r` and hop buffers, create `ParamStore`, `RtStatus` pair, `AssetPipe`, and `SoftBypass`. |
| `Audio.prepare(mut a, sr, max_block)` | Main (off-RT) | Forward `sr` (`set_sample_rate` / `prepare`), resize any block-dependent scratch buffers (`if buf.len() < cap`), prepare smoothers & `SoftBypass`, and publish external latency to `a.latency`. |
| `Audio.reset(mut a)` | Main / RT flush | Clear filter memory, delay lines, envelopes, and `SoftBypass` rings **without reallocating**. |
| `Audio.empty_sentinel()` | Trap recovery | Return a zero-alloc / zero-free placeholder (`store: .None`, empty `Vec.new<f32>()`, `RtStatusWriter.detached()`) for `blood_dsp_v1_unstrand_after_trap`. |
| `Shared.destroy(move s)` / `Audio.destroy(move a)` | Main (off-RT) | Release all `std.sync.Shared` handles (`store`, `status`, `latency`), close/destroy `AssetPipe` endpoints with `reaper_cap_non_rt()`, and drop owned `Vec`s. |

### 2.2 Buffer & Channel Conventions

`blood-dsp gen-entry` auto-detects `process_stereo`, `process_stereo_sc`, `render_stereo`, or `process_sample` on your `Audio` struct. Include `pub scratch_l: Vec<f32>` and `pub scratch_r: Vec<f32>` (pre-allocated in `prepare`) on stereo FX `Audio` structs so `gen-entry` automatically stages cross-aliased host buffers (such as LV2 `out[0] == in[1]`) without touching your DSP logic.

#### Stereo Per-Sample `(f32, f32)`

When the external crate already processes stereo samples (`StereoWarmth.process_stereo(in_l, in_r) -> (f32, f32)`), call it directly inside `Audio.process_stereo` (see [Section 3](#3-working-end-to-end-example-acme_dsp-and-ext_demo)).

#### Mono `tick(f64) -> f64` (Dual-Mono Stereo Bridge)

Wrap two mono instances (`left` and `right`) on your `Audio` struct, convert `f32 <-> f64` explicitly, and flush denormals for WebAssembly targets (which lack a hardware FTZ register):

```blood
pub struct DualMonoBridge {
    pub left: acme_dsp.kernels.MonoDcBlocker64
    pub right: acme_dsp.kernels.MonoDcBlocker64
}

pub fn DualMonoBridge.prepare(mut b: DualMonoBridge, sr: f64) {
    b.left.set_sample_rate(sr)
    b.right.set_sample_rate(sr)
}

pub fn DualMonoBridge.reset(mut b: DualMonoBridge) {
    b.left.reset()
    b.right.reset()
}

@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn DualMonoBridge.process_stereo(mut b: DualMonoBridge, in_l: f32, in_r: f32) -> (f32, f32) {
    let yl = b.left.tick(in_l.to_f64()).to_f32()
    let yr = b.right.tick(in_r.to_f64()).to_f32()
    (
        blood_dsp_core.math.flush_denormal_f32(yl),
        blood_dsp_core.math.flush_denormal_f32(yr),
    )
}
```

#### Slice-Based `process_block([f32], mut [f32])` (Zero-Alloc Fixed-Hop Bridge)

Because `gen-entry` drives `process_stereo` sample-by-sample (and uses `a.scratch_l`/`a.scratch_r` to stage aliased host inputs for the duration of the host block), **do not overwrite `a.scratch_l`/`a.scratch_r` mid-block**. Instead, pre-allocate dedicated fixed-hop staging vectors (`in_l`/`in_r`/`out_l`/`out_r`) in `prepare`, pass immutable and mutable slice views via `.view_of()` and `.view_of_mut()`, and report the fixed `HOP_SIZE` latency via `Shared.latency_samples` + `SoftBypass`:

```blood
pub const HOP_SIZE: u64 = 64u64

pub struct BlockAdapter {
    pub kernel: acme_dsp.kernels.BlockSaturator
    pub in_l: Vec<f32>
    pub in_r: Vec<f32>
    pub out_l: Vec<f32>
    pub out_r: Vec<f32>
    pub pos: u64
    pub soft_bypass: blood_dsp_plugin.bypass.SoftBypass
    pub latency: Option<std.sync.Shared<std.sync.Atomic<u32>>>
}

pub fn BlockAdapter.prepare(mut a: BlockAdapter, sample_rate: f64, _max_block: u32) {
    if a.in_l.len() != HOP_SIZE {
        a.in_l = Vec.filled<f32>(HOP_SIZE, 0.0f32)
        a.in_r = Vec.filled<f32>(HOP_SIZE, 0.0f32)
        a.out_l = Vec.filled<f32>(HOP_SIZE, 0.0f32)
        a.out_r = Vec.filled<f32>(HOP_SIZE, 0.0f32)
    }
    a.soft_bypass.prepare(sample_rate, HOP_SIZE)
    match a.latency {
        .Some(l) => std.sync.Shared.with(l, { x => x.store(HOP_SIZE.to_u32(), std.sync.Ordering.Relaxed) })
        .None => {}
    }
    a.reset()
}

@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn BlockAdapter.process_stereo(mut a: BlockAdapter, x_l: f32, x_r: f32) -> (f32, f32) {
    let wet_l = a.out_l[a.pos]
    let wet_r = a.out_r[a.pos]
    a.in_l[a.pos] = x_l
    a.in_r[a.pos] = x_r
    a.pos = a.pos + 1u64
    if a.pos >= HOP_SIZE {
        let out_l_mut = a.out_l.view_of_mut()
        let out_r_mut = a.out_r.view_of_mut()
        a.kernel.process_block(a.in_l.view_of(), mut out_l_mut)
        a.kernel.process_block(a.in_r.view_of(), mut out_r_mut)
        a.pos = 0u64
    }
    a.soft_bypass.process_stereo_sample(x_l, x_r, wet_l, wet_r)
}
```

> **Need zero added hop latency for a variable-size block kernel?** Emit a custom C-ABI entry (`blood-dsp new --emit-entry` or `blood-dsp gen-entry`), stage the host input block into `a.scratch_l` / `a.scratch_r` (pre-allocated to `max_block` in `prepare`), and invoke `a.kernel.process_block(...)` once per sub-block between parameter events directly inside `blood_dsp_v1_process`.

#### Sidechain Input (`process_stereo_sc`)

To feed a sidechain key signal into an external processor, declare a second input bus with `"is_sidechain": true` in `plugin.json` (see [Sidechain input](plugin-authoring-guide.md#sidechain-input)) and implement `process_stereo_sc`:

```blood
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn SidechainDuckBridge.process_stereo_sc(
    mut b: SidechainDuckBridge,
    in_l: f32,
    in_r: f32,
    sc_l: f32,
    sc_r: f32,
) -> (f32, f32) {
    let key = std.f32.max(std.f32.abs(sc_l), std.f32.abs(sc_r))
    let coeff = if key > b.env { 0.02f32 } else { 0.001f32 }
    b.env = blood_dsp_core.math.flush_denormal_f32(b.env + coeff * (key - b.env))
    b.core.set_drive(1.0f32 + b.env * 8.0f32)
    b.core.process_stereo(in_l, in_r)
}
```

### 2.3 Parameter Smoothing & UI Separation

Never put external DSP state on `<Plugin>Shared`. Keep strict thread separation:

- **Control / UI → Audio (`ParamStore` + `Smoother`):** Hosts and editors write normalized values into `Shared.store: std.sync.Shared<blood_dsp_params.store.ParamStore>`. At block boundaries and sample-accurate event offsets, `gen-entry` calls `Audio.set_param(id, plain)`. Store the target in a `blood_dsp_params.smoother.Smoother` (`Linear` for gains/mixes, `Exponential` for filter cutoffs), prepared in `Audio.prepare(sr, max_block)` and stepped via `.next()` inside `process_stereo`.
- **Audio → UI (`RtStatus` or `rt_blob`):**
  - For compact telemetry (meters, flags, active voice count, <= 58 bits total), hold `pub status: blood_dsp_core.rt_status.RtStatus` on `Shared` and `pub status: blood_dsp_core.rt_status.RtStatusWriter` on `Audio` via `blood_dsp_core.rt_status.rt_status_pair()`. `gen-entry` exports the status word automatically (including the 6-bit running heartbeat) across both native shared-memory hosts and split-memory WebAssembly `AudioWorklet` instances.
  - For spectra, waveforms, or multi-float arrays (> 58 bits, up to `BLOOD_RT_BLOB_MAX_BYTES = 8192`), define `pub const RT_BLOB_BYTES: u64`, `Shared.pack_rt_blob(mut s, mut out: Vec<u8>)`, and `Shared.apply_rt_blob(mut s, data: [u8]) -> bool` alongside a lock-free `blood_dsp_core.rt_sync.TripleBuffer` or `TraceRing` (see [Adding a Tier-2 Canvas2D GUI](plugin-authoring-guide.md#5-adding-a-tier-2-canvas2d-gui)).

### 2.4 Off-Thread Asset Handoff (`AssetPipe` + `ReaperCap`)

Many external DSP libraries own heap buffers (wavetables, impulse responses, transfer curves, sample banks). Swapping a plain `Vec<f32>` directly on the audio thread would invoke `_free` on the displaced buffer inside the RT callback — violating real-time safety.

Wrap the external heap-owning struct in a `pub linear struct` and pass it over `blood_dsp_core.rt_sync.AssetPipeWorker<T>` / `AssetPipeAudio<T>` with a `ReaperCap`-sealed destructor:

```blood
/// Linear wrapper preventing accidental drop/free of `acme_dsp.kernels.ShaperTable` on RT.
pub linear struct ShaperAsset {
    pub table: acme_dsp.kernels.ShaperTable
    pub version: u32
}

pub const SHAPER_ASSET_KEY: std.hot.BoxKey<ShaperAsset> = std.hot.box_key<ShaperAsset>()

pub fn ShaperAsset.empty() -> ShaperAsset {
    ShaperAsset { table: acme_dsp.kernels.ShaperTable.empty(), version: 0u32 }
}

/// Sealed off-RT destructor: audio callbacks never hold a `ReaperCap`.
pub fn reclaim_shaper_asset(_cap: blood_dsp_core.rt_sync.ReaperCap, move asset: ShaperAsset) {
    let ShaperAsset { table, version: _ } = move asset
    let _ = move table
}

pub linear struct ShaperShared {
    pub pipe_worker: blood_dsp_core.rt_sync.AssetPipeWorker<ShaperAsset>
}

pub linear struct ShaperAudio {
    pub active: ShaperAsset
    pub pipe_audio: Option<blood_dsp_core.rt_sync.AssetPipeAudio<ShaperAsset>>
}

pub fn shaper_pair() -> (ShaperShared, ShaperAudio) {
    let (worker, audio) = blood_dsp_core.rt_sync.asset_pipe_pair<ShaperAsset>(
        SHAPER_ASSET_KEY,
        { => ShaperAsset.empty() },
        { c, move x => reclaim_shaper_asset(c, move x) },
    )
    let sh = ShaperShared { pipe_worker: move worker }
    let au = ShaperAudio {
        active: ShaperAsset { table: acme_dsp.kernels.ShaperTable.from_gain(1.0f32, 256u64), version: 1u32 }
        pipe_audio: .Some(move audio)
    }
    (move sh, move au)
}

/// Called from UI / worker / `gui_file` thread (off-RT): reclaims prior displaced tables,
/// then publishes the new external table into a pre-allocated reusable `std.hot` slot.
pub fn ShaperShared.publish_curve_off_rt(mut s: ShaperShared, gain: f32, version: u32) -> bool {
    let cap = blood_dsp_core.rt_sync.reaper_cap_non_rt()
    let _ = s.pipe_worker.drain_reaper(
        SHAPER_ASSET_KEY,
        cap,
        { => ShaperAsset.empty() },
        { c, move x => reclaim_shaper_asset(c, move x) },
    )
    s.pipe_worker.publish(
        SHAPER_ASSET_KEY,
        cap,
        ShaperAsset { table: acme_dsp.kernels.ShaperTable.from_gain(gain, 256u64), version },
        { c, move x => reclaim_shaper_asset(c, move x) },
    )
}

/// Audio thread: zero allocations and zero `_free` calls!
/// `try_swap_rt` checks `reaper_tx.has_space()` first so a stalled reaper never strands memory.
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn ShaperAudio.process_stereo(mut a: ShaperAudio, in_l: f32, in_r: f32) -> (f32, f32) {
    match a.pipe_audio {
        .Some(pipe) => { let _ = pipe.try_swap_rt(SHAPER_ASSET_KEY, mut a.active) }
        .None => {}
    }
    (a.active.table.eval(in_l), a.active.table.eval(in_r))
}

pub fn ShaperShared.destroy(move s: ShaperShared) {
    let cap = blood_dsp_core.rt_sync.reaper_cap_non_rt()
    let ShaperShared { pipe_worker } = move s
    pipe_worker.destroy_off_rt(cap, { c, move x => reclaim_shaper_asset(c, move x) })
}

pub fn ShaperAudio.destroy(move a: ShaperAudio) {
    let cap = blood_dsp_core.rt_sync.reaper_cap_non_rt()
    let ShaperAudio { active, pipe_audio } = move a
    reclaim_shaper_asset(cap, move active)
    match move pipe_audio {
        .Some(p) => p.close_off_rt()
        .None => {}
    }
}
```

### 2.5 Latency, Tail & Click-Free Bypass Alignment

If the external DSP introduces algorithmic latency (look-ahead, oversampling, linear-phase FIR, STFT/hop framing) or a reverb/delay tail:

1. Add `pub latency_samples: std.sync.Shared<std.sync.Atomic<u32>>` (and optionally `pub tail_samples: std.sync.Shared<std.sync.Atomic<u32>>`) to `<Plugin>Shared`, and keep a shared handle (`Option<std.sync.Shared<std.sync.Atomic<u32>>>`) on `<Plugin>Audio`.
2. Write the external engine's reported sample count from the audio side in `prepare` (and whenever a latency-changing parameter updates in `set_param`). `blood-dsp gen-entry` exports `blood_dsp_v1_latency_samples` and `blood_dsp_v1_tail_samples` automatically from those fields, and every format adapter notifies the host (see [Latency and tail that change while running](plugin-authoring-guide.md#latency-and-tail-that-change-while-running)).
3. Add `"is_bypass": true` to your bypass parameter in `plugin.json` (with `ParamSpec.bypass(...)` in Blood) and wrap wet output in `blood_dsp_plugin.bypass.SoftBypass`:
   - `SoftBypass.new(max_latency_u64)` in `create_pair()`
   - `a.soft_bypass.prepare(sample_rate, lat.to_u64())` in `prepare()`
   - `a.soft_bypass.reset()` in `reset()`
   - `a.soft_bypass.set_bypassed(plain >= 0.5)` in `set_param()`
   - `a.soft_bypass.process_stereo_sample(in_l, in_r, wet_l, wet_r)` in `process_stereo()`

`SoftBypass` runs a 15 ms click-free crossfade against a pre-allocated dry delay ring matched to `latency_samples`, keeping DAW Plugin Delay Compensation (PDC) phase-locked across bypass toggles.

---

## 3. Working End-to-End Example: `acme_dsp` and `ext_demo`

The complete workspace below wraps a standalone, zero-dependency external Blood crate (`acme_dsp`) inside a zero-FFI stereo plugin (`ext_demo`) with parameter smoothing, `SoftBypass`, latency reporting, and `RtStatus` peak telemetry. Every file and command below has been compiled, tested, RT-linted, and bundled with Blood `0.0.28` and `blood-dsp`.

### Directory Layout

```text
ext_dsp_project/
├── workspace.blood
├── acme_dsp/
│   ├── package.blood
│   ├── acme_dsp.blood
│   └── acme_dsp_tests.blood
└── ext_demo/
    ├── package.blood
    ├── plugin.json
    ├── ext_demo.blood
    └── ext_demo_tests.blood
```

### 3.1 Standalone External Crate (`acme_dsp`)

```blood
// acme_dsp/package.blood
Package {
    name: "acme_dsp"
    version: "0.1.0"
    caps: []
    deps: []
}
```

```blood
// acme_dsp/acme_dsp.blood
namespace acme_dsp

/// Standalone third-party stereo saturator + one-pole tone filter.
/// Pure `caps: []` Blood with zero dependency on Blood DSP.
pub struct StereoWarmth {
    pub sample_rate: f64
    pub drive: f32
    pub tone_hz: f32
    pub lp_coeff: f32
    pub lp_l: f32
    pub lp_r: f32
}

priv fn compute_lp_coeff(sample_rate: f64, tone_hz: f32) -> f32 {
    let sr = if sample_rate > 1000.0 { sample_rate } else { 48000.0 }
    let hz = if tone_hz < 200.0f32 { 200.0f32 } else if tone_hz > 20000.0f32 { 20000.0f32 } else { tone_hz }
    let w = 6.283185307179586 * hz.to_f64()
    let c = w / (w + sr)
    if c < 0.001 { 0.001f32 } else if c > 0.99 { 0.99f32 } else { c.to_f32() }
}

priv fn flush_tiny(x: f32) -> f32 {
    if x > -1.0e-20f32 && x < 1.0e-20f32 { 0.0f32 } else { x }
}

priv fn soft_sat(x: f32) -> f32 {
    let ax = if x < 0.0f32 { -x } else { x }
    x / (1.0f32 + ax)
}

pub fn StereoWarmth.new(sample_rate: f64) -> StereoWarmth {
    let sr = if sample_rate > 1000.0 { sample_rate } else { 48000.0 }
    StereoWarmth {
        sample_rate: sr
        drive: 2.5f32
        tone_hz: 6000.0f32
        lp_coeff: compute_lp_coeff(sr, 6000.0f32)
        lp_l: 0.0f32
        lp_r: 0.0f32
    }
}

pub fn StereoWarmth.set_sample_rate(mut w: StereoWarmth, sample_rate: f64) {
    w.sample_rate = if sample_rate > 1000.0 { sample_rate } else { 48000.0 }
    w.lp_coeff = compute_lp_coeff(w.sample_rate, w.tone_hz)
}

pub fn StereoWarmth.reset(mut w: StereoWarmth) {
    w.lp_l = 0.0f32
    w.lp_r = 0.0f32
}

pub fn StereoWarmth.set_drive(mut w: StereoWarmth, drive: f32) {
    w.drive = if drive < 1.0f32 { 1.0f32 } else if drive > 10.0f32 { 10.0f32 } else { drive }
}

pub fn StereoWarmth.set_tone_hz(mut w: StereoWarmth, hz: f32) {
    w.tone_hz = hz
    w.lp_coeff = compute_lp_coeff(w.sample_rate, hz)
}

pub fn StereoWarmth.latency_samples(_w: StereoWarmth) -> u32 {
    0u32
}

@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn StereoWarmth.process_stereo(mut w: StereoWarmth, in_l: f32, in_r: f32) -> (f32, f32) {
    let sl = soft_sat(in_l * w.drive)
    let sr = soft_sat(in_r * w.drive)
    w.lp_l = flush_tiny(w.lp_l + w.lp_coeff * (sl - w.lp_l))
    w.lp_r = flush_tiny(w.lp_r + w.lp_coeff * (sr - w.lp_r))
    (w.lp_l, w.lp_r)
}
```

```blood
// acme_dsp/acme_dsp_tests.blood
namespace acme_dsp.tests

test "stereo_warmth_saturates_and_resets" {
    let fx = acme_dsp.StereoWarmth.new(48000.0)
    fx.set_drive(4.0f32)
    fx.set_tone_hz(4000.0f32)
    let (yl, yr) = fx.process_stereo(0.5f32, -0.5f32)
    assert(yl > 0.0f32 && yl < 1.0f32)
    assert(yr < 0.0f32 && yr > -1.0f32)
    fx.reset()
    assert(fx.lp_l == 0.0f32 && fx.lp_r == 0.0f32)
}
```

### 3.2 Consumer Blood DSP Plugin (`ext_demo`)

Scaffold the starter files with `blood-dsp new ext_demo --archetype fx --dir .`, then configure `workspace.blood` and `ext_demo/package.blood` as shown in [Section 1](#option-a-local-or-vendored-crate-via-path-recommended-for-blood-dsp-bundle), and define `plugin.json`, `ext_demo.blood`, and `ext_demo_tests.blood`:

```json
// ext_demo/plugin.json
{
  "vendor": "Example Audio",
  "url": "https://example.com/ext-demo",
  "email": "mailto:dev@example.com",
  "license": "https://spdx.org/licenses/MIT",
  "project_uri": "https://example.com/projects/ext_demo",
  "project_name": "ExtDemo",
  "version": "0.1.0",
  "auv2_manufacturer": "BlDs",
  "id": "com.example.ext_demo",
  "name": "ExtDemo",
  "desc": "Stereo saturator wrapping external acme_dsp crate",
  "vst3_features": "Fx|Distortion",
  "vst3_cid": [73, 82, 66, 254, 253, 24, 7, 234, 205, 246, 36, 10, 73, 3, 2, 224],
  "auv2_type": "aufx",
  "auv2_subt": "ExtD",
  "in_buses": [
    {"id": 0, "symbol": "in", "name": "Main Input", "channels": 2, "is_main": true}
  ],
  "out_buses": [
    {"id": 1, "symbol": "out", "name": "Main Output", "channels": 2, "is_main": true}
  ],
  "has_note_in": false,
  "has_note_out": false,
  "clap_features": ["audio-effect", "distortion", "stereo"],
  "lv2_uri": "https://example.com/plugins/ext_demo",
  "lv2_class": "lv2:DistortionPlugin",
  "params": [
    {"id": 0, "symbol": "drive",  "name": "Drive",  "module": "Tone",   "min": 1.0,   "max": 10.0,    "default": 2.5},
    {"id": 1, "symbol": "tone",   "name": "Tone",   "module": "Tone",   "min": 400.0, "max": 16000.0, "default": 6000.0, "scale": "log", "units": "Hz"},
    {"id": 2, "symbol": "mix",    "name": "Mix",    "module": "Output", "min": 0.0,   "max": 100.0,   "default": 100.0,  "units": "%"},
    {"id": 3, "symbol": "bypass", "name": "Bypass", "module": "Output", "min": 0.0,   "max": 1.0,     "default": 0.0,    "stepped": true, "is_bypass": true}
  ]
}
```

```blood
// ext_demo/ext_demo.blood
namespace ext_demo

pub const PARAM_DRIVE: u32  = 0u32
pub const PARAM_TONE: u32   = 1u32
pub const PARAM_MIX: u32    = 2u32
pub const PARAM_BYPASS: u32 = 3u32
pub const PARAM_COUNT: u32  = 4u32
pub const STATE_SCHEMA_VER: u32 = 1u32

pub struct StatusFields {
    pub out_peak: blood_dsp_core.rt_status.Field
    pub bypassed: blood_dsp_core.rt_status.Field
}

pub fn status_fields() -> StatusFields {
    let l = blood_dsp_core.rt_status.Layout.new()
    StatusFields {
        out_peak: l.bits(8u8)
        bypassed: l.flag()
    }
}

pub fn param_spec_of(id: u32) -> blood_dsp_params.spec.ParamSpec {
    if id == PARAM_DRIVE {
        return blood_dsp_params.spec.ParamSpec.linear(
            0u32, "drive", "Drive", "Tone", 1.0, 10.0, 2.5, blood_dsp_params.spec.UnitKind.None,
        )
    }
    if id == PARAM_TONE {
        let s = blood_dsp_params.spec.ParamSpec.linear(
            1u32, "tone", "Tone", "Tone", 400.0, 16000.0, 6000.0, blood_dsp_params.spec.UnitKind.Hertz,
        )
        s.scale = .Logarithmic
        return s
    }
    if id == PARAM_MIX {
        return blood_dsp_params.spec.ParamSpec.linear(
            2u32, "mix", "Mix", "Output", 0.0, 100.0, 100.0, blood_dsp_params.spec.UnitKind.Percent,
        )
    }
    blood_dsp_params.spec.ParamSpec.bypass(3u32, "bypass", "Bypass")
}

pub linear struct ExtDemoShared {
    pub store: std.sync.Shared<blood_dsp_params.store.ParamStore>
    pub status: blood_dsp_core.rt_status.RtStatus
    pub latency_samples: std.sync.Shared<std.sync.Atomic<u32>>
}

pub linear struct ExtDemoAudio {
    pub store: Option<std.sync.Shared<blood_dsp_params.store.ParamStore>>
    pub status: blood_dsp_core.rt_status.RtStatusWriter
    pub latency: Option<std.sync.Shared<std.sync.Atomic<u32>>>
    pub last_gen: u64
    pub sample_rate: f64
    pub scratch_l: Vec<f32>
    pub scratch_r: Vec<f32>
    pub core: acme_dsp.StereoWarmth
    pub drive_sm: blood_dsp_params.smoother.Smoother
    pub tone_sm: blood_dsp_params.smoother.Smoother
    pub mix_sm: blood_dsp_params.smoother.Smoother
    pub soft_bypass: blood_dsp_plugin.bypass.SoftBypass
    pub peak_hold: f32
}

pub fn create_pair() -> (ExtDemoShared, ExtDemoAudio) {
    let store = blood_dsp_params.store.ParamStore.new(PARAM_COUNT.to_u64())
    let i = 0u32
    while i < PARAM_COUNT {
        let spec = param_spec_of(i)
        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain).to_f32()
        store.set_normalized_from(i.to_u64(), norm, .StateRestore)
        i = i + 1u32
    }
    let st = std.sync.Shared.new(move store)
    let (status, status_tx) = blood_dsp_core.rt_status.rt_status_pair()
    let latency = std.sync.Shared.new(std.sync.Atomic.new(0u32))
    let sh = ExtDemoShared {
        store: std.sync.Shared.share(st)
        status: move status
        latency_samples: std.sync.Shared.share(latency)
    }
    let au = ExtDemoAudio {
        store: .Some(move st)
        status: move status_tx
        latency: .Some(move latency)
        last_gen: 0u64
        sample_rate: 48000.0
        scratch_l: Vec.filled<f32>(4096u64, 0.0f32)
        scratch_r: Vec.filled<f32>(4096u64, 0.0f32)
        core: acme_dsp.StereoWarmth.new(48000.0)
        drive_sm: blood_dsp_params.smoother.Smoother.new(2.5f32, .Linear)
        tone_sm: blood_dsp_params.smoother.Smoother.new(6000.0f32, .Exponential)
        mix_sm: blood_dsp_params.smoother.Smoother.new(1.0f32, .Linear)
        soft_bypass: blood_dsp_plugin.bypass.SoftBypass.new(256u64)
        peak_hold: 0.0f32
    }
    au.prepare(48000.0, 512u32)
    (move sh, move au)
}

pub fn ExtDemoAudio.empty_sentinel() -> ExtDemoAudio {
    ExtDemoAudio {
        store: .None
        status: blood_dsp_core.rt_status.RtStatusWriter.detached()
        latency: .None
        last_gen: 0u64
        sample_rate: 48000.0
        scratch_l: Vec.new<f32>()
        scratch_r: Vec.new<f32>()
        core: acme_dsp.StereoWarmth.new(48000.0)
        drive_sm: blood_dsp_params.smoother.Smoother.new(2.5f32, .None)
        tone_sm: blood_dsp_params.smoother.Smoother.new(6000.0f32, .None)
        mix_sm: blood_dsp_params.smoother.Smoother.new(1.0f32, .None)
        soft_bypass: blood_dsp_plugin.bypass.SoftBypass.new(0u64)
        peak_hold: 0.0f32
    }
}

pub fn ExtDemoShared.destroy(move s: ExtDemoShared) {
    let ExtDemoShared { store, status, latency_samples } = move s
    store.release()
    status.release()
    latency_samples.release()
}

pub fn ExtDemoAudio.destroy(move a: ExtDemoAudio) {
    let ExtDemoAudio {
        store, status, latency, last_gen: _, sample_rate: _,
        scratch_l, scratch_r, core: _, drive_sm: _, tone_sm: _, mix_sm: _,
        soft_bypass, peak_hold: _
    } = move a
    match move store { .Some(s) => s.release(), .None => {} }
    status.release()
    match move latency { .Some(l) => l.release(), .None => {} }
    let _ = move scratch_l
    let _ = move scratch_r
    let _ = move soft_bypass
}

pub fn ExtDemoAudio.prepare(mut a: ExtDemoAudio, sample_rate: f64, max_block: u32) {
    a.sample_rate = if sample_rate > 1000.0 { sample_rate } else { 48000.0 }
    let cap = if max_block > 4096u32 { max_block.to_u64() } else { 4096u64 }
    if a.scratch_l.len() < cap {
        a.scratch_l = Vec.filled<f32>(cap, 0.0f32)
        a.scratch_r = Vec.filled<f32>(cap, 0.0f32)
    }
    a.core.set_sample_rate(a.sample_rate)
    a.drive_sm.prepare(a.sample_rate, 10.0)
    a.tone_sm.prepare(a.sample_rate, 15.0)
    a.mix_sm.prepare(a.sample_rate, 10.0)
    let lat = a.core.latency_samples()
    a.soft_bypass.prepare(a.sample_rate, lat.to_u64())
    match a.latency {
        .Some(l) => std.sync.Shared.with(l, { x => x.store(lat, std.sync.Ordering.Relaxed) })
        .None => {}
    }
}

pub fn ExtDemoAudio.reset(mut a: ExtDemoAudio) {
    a.core.reset()
    a.soft_bypass.reset()
    a.peak_hold = 0.0f32
}

pub fn ExtDemoAudio.set_param(mut a: ExtDemoAudio, id: u32, plain: f64) {
    if id == PARAM_DRIVE {
        a.drive_sm.set_target(blood_dsp_core.math.clamp_f64(plain, 1.0, 10.0).to_f32())
    } else if id == PARAM_TONE {
        a.tone_sm.set_target(blood_dsp_core.math.clamp_f64(plain, 400.0, 16000.0).to_f32())
    } else if id == PARAM_MIX {
        a.mix_sm.set_target((blood_dsp_core.math.clamp_f64(plain, 0.0, 100.0) * 0.01).to_f32())
    } else if id == PARAM_BYPASS {
        a.soft_bypass.set_bypassed(plain >= 0.5)
    }
}

@budget(max_heap_allocs: 0, max_buffer_copies: 0)
pub fn ExtDemoAudio.process_stereo(mut a: ExtDemoAudio, in_l: f32, in_r: f32) -> (f32, f32) {
    a.core.set_drive(a.drive_sm.next())
    a.core.set_tone_hz(a.tone_sm.next())
    let mix = a.mix_sm.next()
    let (sat_l, sat_r) = a.core.process_stereo(in_l, in_r)
    let dry = 1.0f32 - mix
    let wet_l = in_l * dry + sat_l * mix
    let wet_r = in_r * dry + sat_r * mix
    let (bl, br) = a.soft_bypass.process_stereo_sample(in_l, in_r, wet_l, wet_r)
    let yl = blood_dsp_core.math.safe_output_f32(blood_dsp_core.math.flush_denormal_f32(bl), 2.0f32)
    let yr = blood_dsp_core.math.safe_output_f32(blood_dsp_core.math.flush_denormal_f32(br), 2.0f32)
    let pk = std.f32.max(std.f32.abs(yl), std.f32.abs(yr))
    if pk > a.peak_hold { a.peak_hold = pk }
    if a.status.due(1u32) {
        let f = status_fields()
        let word = blood_dsp_core.rt_status.put_flag(
            blood_dsp_core.rt_status.put_unit(0u64, f.out_peak, a.peak_hold),
            f.bypassed,
            a.soft_bypass.bypassed,
        )
        a.status.publish(word)
        a.peak_hold = 0.0f32
    }
    (yl, yr)
}
```

```blood
// ext_demo/ext_demo_tests.blood
namespace ext_demo.tests

test "default_params_round_trip" {
    let i = 0u32
    while i < ext_demo.PARAM_COUNT {
        let spec = ext_demo.param_spec_of(i)
        assert(spec.default_plain >= spec.min && spec.default_plain <= spec.max)
        let norm = blood_dsp_params.spec.normalize_plain(spec, spec.default_plain)
        let back = blood_dsp_params.spec.denormalize_norm(spec, norm)
        assert(std.f64.abs(back - spec.default_plain) < 1.0e-3)
        i = i + 1u32
    }
}

test "ext_demo_wraps_acme_dsp_and_publishes_status" {
    let (sh, au) = ext_demo.create_pair()
    au.prepare(48000.0, 256u32)
    au.set_param(ext_demo.PARAM_DRIVE, 6.0)
    au.set_param(ext_demo.PARAM_TONE, 8000.0)
    au.set_param(ext_demo.PARAM_MIX, 100.0)

    let peak = 0.0f32
    let i = 0u32
    while i < 512u32 {
        let (yl, yr) = au.process_stereo(0.5f32, -0.5f32)
        assert(yl == yl && yr == yr)
        let a = std.f32.abs(yl)
        if a > peak { peak = a }
        i = i + 1u32
    }
    assert(peak > 0.4f32 && peak < 1.0f32)

    let w = sh.status.poll(blood_dsp_core.rt_status.FRAME_SEC)
    let f = ext_demo.status_fields()
    assert(sh.status.seen())
    assert(blood_dsp_core.rt_status.get_unit(w, f.out_peak) > 0.3f32)
    assert(!blood_dsp_core.rt_status.get_flag(w, f.bypassed))

    // SoftBypass crossfades cleanly back to dry input
    au.set_param(ext_demo.PARAM_BYPASS, 1.0)
    let j = 0u32
    while j < 1024u32 {
        let _ = au.process_stereo(0.25f32, -0.25f32)
        j = j + 1u32
    }
    let (dl, dr) = au.process_stereo(0.25f32, -0.25f32)
    assert(std.f32.abs(dl - 0.25f32) < 1.0e-5f32)
    assert(std.f32.abs(dr + 0.25f32) < 1.0e-5f32)

    sh.destroy()
    au.destroy()
}
```

### 3.3 Lock, Test, Lint, Bundle & Validate

From `ext_dsp_project/`:

```sh
# 1. Pin SDK and transitive dependencies in package.lock (BLAKE3 verified)
blood pkg lock
# -> pkg: 5 verified dependencies

# 2. Run release unit tests + @budget(max_heap_allocs: 0) checks across both packages
blood test --release
# -> ok listed=0 picked=3 executed=3 passed=3 failed=0 skipped=0 refused=0

# 3. Audit both your plugin and the external DSP crate for RT safety
blood-dsp lint-rt ./ext_demo ./acme_dsp
# -> lint-rt OK: audited 2 package(s), 2 Blood source file(s) (0 violations)

# 4. Synthesize C-ABI entry and bundle native CLAP + zero-import WebAssembly
blood-dsp bundle ./ext_demo --formats clap,wasm --out-dir ./dist
# -> [AUTO-ENTRY] Synthesized ephemeral C-ABI entry 'ext_demo_entry' from .../ext_demo/plugin.json
# -> [OK] Bundled 'ExtDemo' -> .../dist
# ->   - .../dist/wasm/ext_demo_core.wasm  (0 WASM imports)
# ->   - .../dist/ExtDemo.clap

# 5. Optional: run CLAP conformance suite
clap-validator validate ./dist/ExtDemo.clap
# -> 44 tests run, 33 passed, 0 failed, 0 warnings, 11 skipped
```

From here, add a `Canvas2D` editor (`blood-dsp new --gui` / [Widget Library](widgets.md)) or bundle every desktop and Web target with `blood-dsp bundle ./ext_demo --out-dir ./dist`.
