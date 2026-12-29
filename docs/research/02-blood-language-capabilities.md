# Anomaly Blood (`0.0.25` / `0.0.26`) Language & Toolchain Capabilities for Native Audio Plugins

> **Scope & Evidence Standard:** This report evaluates Anomaly's Blood programming language (`github.com/anomalyco/blood`) for building **Blood DSP** — a single-codebase native audio plugin framework targeting VST3, CLAP, AU (AUv2/AUv3), LV2, and Standalone. Sections 1–8 preserve the baseline empirical probe suite run on `/Users/helge/.blood/bin/blood` (`blood 0.0.25`, store vintage `#e480e909`, Apple Silicon macOS) and upstream tag `v0.0.25`. **See [§9 Blood `0.0.26` Verified Delta Addendum](#9-blood-0026-verified-delta-addendum)** for the re-verified `blood 0.0.26` (`#26b18274`, store vintage `#33f2e756`) toolchain deltas — most notably `pkg/audio` becoming strictly **`caps: []`** on native and `wasm32-unknown`, the removal of `ui.inbox`, improved SIMD codegen (`312.2 ns/iter`), and the Clang `23.1.1` vectorization workaround. Every capability claim is tagged as **Empirically Verified**, **Upstream / Primary Source**, or **Confirmed Gap / Blocker**.
>
> Scratch probes were isolated outside the repository in the session scratch directory and compiled with `/Users/helge/.blood/bin/blood` and Apple `clang`.

---

## Executive Summary

**Verdict: Blood `0.0.25` is genuinely viable for the DSP core, plugin state, parameter/modulation logic, and portable UI scene engine — paired with a thin C/ObjC format & windowing shim.** It is **not** viable as a 100% shim-free pure-Blood plugin binary for all formats/platforms today due to four hard, empirically confirmed constraints.

### At-a-Glance Capability Matrix

| Area | Status in Blood `0.0.25` | Audio Plugin Verdict |
|---|---|---|
| **Shared libraries (`cdylib`) & C header gen** | **Empirically Verified** (`--emit cdylib --emit-header --rt-prefix`) | **Excellent:** 122–132 KB Mach-O dylibs, links only `libSystem.B.dylib`, razor-clean `nm -gU`, auto-generated C11/C++11 header with `_Static_assert`s. |
| **Bidirectional C function pointers / vtables** | **Empirically Verified** (`@c_symbol` + `std.ffi.CFn<F>` and `@indirect` in `extern service`) | **Excellent:** Pure Blood can populate C vtables returned to C AND invoke C host callbacks (CLAP host/event vtables, VST3 COM vtables, LV2 features). |
| **Exported C global data symbols (`clap_entry`)** | **Confirmed Blocker** (`@export const` allows scalar literals only; `cdylib` hides C symbols from `Ffi.c_sources`) | **Needs thin C wrapper** linking a Blood `staticlib` (Apple arm64, Linux) or sibling `cdylib` (macOS x64, Windows x64). |
| **Static library (`staticlib`) targets** | **Confirmed Gap** (Apple arm64 + Linux ELF only; **refused** on `macos-x64` & `windows-x64`) | Forces sibling-`cdylib` architecture on macOS Intel and Windows x64 if shipping a C entry binary (`clap_entry`, `clap-wrapper`). |
| **Foreign OS `pthread`s, `dlopen`/`dlclose`, trap firewall** | **Empirically Verified** (4 concurrent foreign pthreads, `dlclose`+re-`dlopen`, `setjmp` trap catch) | **Strong:** Traps return `0` + `blood_last_trap_code()` instead of crashing the DAW; zero runtime init required before calling exports. |
| **In-place audio buffers (`in == out`)** | **Confirmed Gotcha** (`@export` slice pairs `(in: [f32], mut out: [f32])` trap on overlap!) | Must accept `Ptr<f32>`/`MutPtr<f32>` or branch `in == out` to single `mut [f32]` in C shim. |
| **Compile-time RT-safety via typed effects (`needs {}`)** | **Partially Verified / Confirmed Gap** | `needs {}` statically **forbids** `Fs`, `Clock`, `Tasks`, `Libc`, `Arena`, `Unsafe`, `extern service`, **but does NOT forbid heap allocation (`Vec`/`Box`) or `std.sync.Mutex`**. Pair with `@budget(max_heap_allocs: 0)` + `blood profile --alloc` in tests. |
| **SIMD, LLVM `-O3` codegen, math & DSP stdlib** | **Empirically Verified** (`simd<f32, 4>` -> unrolled NEON `fmla.4s`/`fmul.4s`/`fsub.4s`, **1.07 ns/sample**, 0 bounds checks) | **Outstanding:** Native LLVM backend, 514 `std.simd` intrinsics + direct `+ - * /` vector operators, full `f32`/`f64` math, plus first-party zero-alloc `pkg/audio`! |
| **CPU Denormals (FTZ/DAZ)** | **Confirmed Gotcha** (LLVM sinks pure `fmul` past inline C `fpcr`/`mxcsr` guards) | Wrap FTZ/DAZ **outside** the Blood `process()` call in the thin C shim, or use `pkg/audio`'s `DENORM_BIAS`. |
| **Built-in UI (`pkg/ui`) in DAW host windows** | **Confirmed Blocker (shell) / High-Value Reuse (scene)** | `pkg/ui`'s native `WindowHost` owns `NSApp`/top-level windows and **cannot** embed in DAW `NSView*`/`HWND`/`X11`. However, `ui.Scene` + `ui.engine.Backend` (`FrameBuffers`) is pure Blood and fully decoupled. |
| **macOS deployment floor & CPU targets** | **Confirmed Constraint** (`minos 15.0` default, **hard floor `14.4`**; x86-64 defaults to `x86-64-v3`/AVX2) | Universal2 (`arm64` + `x86_64`) works today via `lipo` (260 KB), but **macOS < 14.4 cannot be targeted** in 0.0.25. Pass `BLOOD_CPU=generic` for older x86-64 CPUs. |
| **Compiler maturity** | **Pre-Alpha** (`0.0.25`, no backward compatibility before 1.0, ownership checker has known gaps) | Pin `toolchain: "0.0.25"` in `workspace.blood`, keep DSP core pure & heavily tested with `--asan`/`--tsan`/golden audio tests. |

---

## 1. Shared Library & C-ABI Interop

### 1.1 `blood build` Output Modes & Flags (Empirically Verified)

From `/Users/helge/.blood/bin/blood build -h` and `/Users/helge/.blood/toolchains/v0.0.25/share/skill/` (`blood guide ffi`):

```text
blood build [ENTRY] [-o OUT] [--dev | --release]
  [--emit exe|dylib|cdylib|staticlib|ir]
  [--opt 0|1|2|3|s|z] [--lto off|thin|full]
  [--pgo off|generate[=DIR]|use=PATH]
  [--asan | --tsan | --ubsan] [--symbols]
  [--emit-header PATH] [--rt-prefix NAME]
  [--state-type TYPE] [--target TRIPLE]
```

* **`--emit cdylib`**: Produces a self-contained native shared library (`.dylib` / `.so` / `.dll` / `.wasm`) with hidden internal runtime symbols.
* **`--emit staticlib`**: Produces a static archive (`.a`) embedding Blood code and runtime. With a non-default `--rt-prefix <name>`, internal runtime symbols are hidden/prefixed so multiple Blood staticlibs can coexist in one binary without symbol collisions.
* **`--emit dylib`**: **Not** a general-purpose C shared library — it is a hot-reload image paired with a Blood `--export-rt` host (`--state-type TYPE`).
* **`--emit ir`**: Emits a directory of sharded LLVM IR `.ll` files (e.g., 31 shards for a small binary). Requires a parameterless entry point.
* **`--emit-header PATH`**: Auto-generates a C11/C++11 header containing `@export` constants (`#define`), `@repr(C)` structs/enums with compile-time `static_assert`/`_Static_assert` on `sizeof` and `alignof`, C function pointer `typedef`s for `std.ffi.CFn<F>`, all `@export` prototypes, and the 5 embedding runtime hooks (`<prefix>_thread_enter`, `<prefix>_thread_leave`, `<prefix>_last_trap_code`, `<prefix>_last_trap_msg`, `<prefix>_cdylib_last_trap`).
* **`--rt-prefix NAME`**: Works on **both** `staticlib` and `cdylib` (empirically verified!). Renames the 5 runtime hooks (e.g., `_mydsp_thread_enter`), eliminating symbol collision even if a host loads two Blood plugins with `RTLD_GLOBAL`.

### 1.2 Exported Symbols, Binary Size & Linking Footprint (Empirically Verified)

Compiling `probe_cabi` (8 exported C functions, 1 `@export const`, `@repr(C)` structs, `std.hot` instance management, `@indirect` callbacks) with `--release --emit cdylib`:

| Build Artifact | Architecture | File Size | Dynamic Dependencies (`otool -L`) |
|---|---|---|---|
| `libprobe_cabi.dylib` | `arm64` (Mach-O) | **132 KB** | `/usr/lib/libSystem.B.dylib` only |
| `libprobe_cabi_x64.dylib` | `x86_64` (cross-compiled on M-series Mac!) | **122 KB** | `/usr/lib/libSystem.B.dylib` only |
| `libprobe_cabi_universal.dylib` | Universal2 (`x86_64` + `arm64` via `lipo`) | **260 KB** | `/usr/lib/libSystem.B.dylib` only |
| `libprobe_cabi.a` | `arm64` static archive (`--rt-prefix mydsp`) | **396 KB** | N/A |

Exact `nm -gU libprobe_cabi_prefixed.dylib` output (complete exported symbol table — zero leaked runtime/stdlib symbols):

```text
0000000000000828 T _mydsp_cdylib_last_trap
00000000000007e4 T _mydsp_last_trap_code
0000000000000808 T _mydsp_last_trap_msg
00000000000007b8 T _mydsp_thread_enter
00000000000007d0 T _mydsp_thread_leave
00000000000011a8 T _probe_create
0000000000001670 T _probe_destroy
0000000000001aa8 T _probe_get_vtable
0000000000001db8 T _probe_invoke_host_cb
0000000000002150 T _probe_process_raw
000000000000257c T _probe_process_slice
0000000000002b10 T _probe_set_gain
0000000000002fbc T _probe_trigger_trap
```

### 1.3 Bidirectional Function Pointers & C Vtables (Empirically Verified)

Audio plugin ABIs (CLAP `clap_plugin_t` / `clap_host_t` / `clap_input_events_t`, VST3 COM vtables, LV2 `LV2_Descriptor` / `LV2_URID_Map`, AUv2 `AudioComponentPlugInInterface`) require **both** directions of C function pointers. Both work natively in pure Blood `0.0.25`:

1. **Blood -> C (returning a `@repr(C)` struct of Blood function pointers):**
   * Mark callback functions with `@c_fn("sym")` (or `@export("sym")`).
   * Obtain a typed C function pointer `std.ffi.CFn<fn(...) -> R>` via `@c_symbol("sym")` inside an `extern service` (the same mechanism `pkg/ui/host/abi.blood:443` uses for `blood_ui_live_relayout_cb`).
   * Store `std.ffi.CFn<...>` fields in a `@repr(C) @derive(Copy)` struct and return it to C.
   * **Verified:** `--emit-header` emitted proper C function-pointer typedefs (`typedef int32_t (*blood_cfn_u64_const_float_p_float_p_u32_to_i32)(uint64_t, const float *, float *, uint32_t);`) and our C host called `vt.process_fn(h0, in0, out0, 4)` and `vt.destroy_fn(h0)` directly with `trap=0`.
2. **C -> Blood (invoking C function pointers stored in host structs):**
   * Declare an `extern service` with `@indirect` operations taking the raw function address `fp: u64` as parameter 0 (the exact zero-C pattern used by first-party `pkg/jni/jni.blood:254-279` for JNI vtables; requires `"@indirect"` in `package.blood` `Ffi.symbols` and an enclosing `provide { std.Unsafe }`).
   * **Verified:** Passing a C `HostCallbacks` struct containing two C function pointers (`get_gain_fn`, `notify_fn`) into `probe_invoke_host_cb` cleanly invoked both C functions from Blood and returned `0.75f` with `trap=0`.

### 1.4 Confirmed C-ABI Gotchas & Blockers

#### Blocker A: No Exported C Global Data Symbols (`clap_entry`) in `--emit cdylib`
* **Empirical Error 1 (`@export const` on structs):**
  ```text
  [contract] rejected extern_signature: @export("neg_entry"): @export const must be declared bool
  or a fixed-width integer and initialized with one literal of that type
  ```
  Even scalar `@export const` emits only a C `#define` macro, never a linker data symbol.
* **Empirical Error 2 (bundled `Ffi.c_sources` hidden in `cdylib`):**
  Adding `CLAP_EXPORT const clap_plugin_entry_t clap_entry = { ... };` in `package.blood`'s `Ffi.common.c_sources` compiles and links, **but `blood build --emit cdylib` applies an explicit symbol export list containing only Blood's `@export` functions + 5 runtime hooks**, stripping `_clap_entry` (`dlsym(dl, "clap_entry") == NULL`). Furthermore, `Ffi.Link.ld_flags` strictly allowlists flags (`-pthread`, `-Wl,-rpath,<dir>`, `-L<dir>`, Windows `/SUBSYSTEM:WINDOWS`, `/DELAYLOAD:`), so `-Wl,-exported_symbol,_clap_entry` cannot be smuggled through `package.blood`.
* **Verified Workaround 1 (Single-file binary on Apple arm64 & Linux x64/arm64):**
  Compile Blood with `blood build --release --emit staticlib --rt-prefix <plugin> -o libdsp.a`, then link `clang -O2 -shared -fvisibility=hidden clap_shim.c libdsp.a -o MyPlugin.clap`. **Verified:** `nm -gU MySingleFile.clap` exports `S _clap_entry`, links only `libSystem.B.dylib`, and `dlsym(dl, "clap_entry")` resolves `version=1.2.2`, `init()=1`!
* **Confirmed Gap (`macos-x64` & `windows-x64`):**
  `--emit staticlib` is **refused** on both targets:
  ```text
  error: --staticlib supports Blood's arm64 Apple slices only (...); 'x86_64-apple-darwin' is not one of them
  error: --staticlib is supported for arm64 Apple and Linux ELF targets only; 'x86_64-pc-windows-msvc' is not supported
  ```
  **Workaround 2 (Cross-platform today):** For CLAP/VST3/AU on `macos-x64` and `windows-x64` (or uniformly across all platforms), link a tiny C/C++ entry shim (e.g., `clap_shim.c` or `clap-wrapper`) dynamically against a sibling Blood `cdylib` placed inside the bundle (`@loader_path/libmyplugin_dsp.dylib` in macOS `.clap`/`.vst3`/`.component/Contents/MacOS/`, or same-folder DLL on Windows — note VST3 is already a bundle directory on Windows, while Windows `.clap` can `LoadLibrary` or delay-load its sibling DLL, or wait for upstream `staticlib` support on `windows-x64`/`macos-x64`). Note that **function-entry formats** (VST3 `GetPluginFactory` / `bundleEntry`, LV2 `lv2_descriptor`, AUv2 `AudioComponentFactoryFunction`) CAN be exported directly by `--emit cdylib` with no C data symbol!

#### Gotcha B: In-Place Audio Buffer Aliasing Trap on Slice Parameters (Empirically Verified!)
The auto-generated header explicitly warns:
> *"Entry wrappers trap pairwise overlap when at least one passed argument is writable."*

DAWs routinely pass **in-place buffers** (`in_ptr == out_ptr`) to audio `process()` callbacks. We verified empirically:
* Calling `@export fn probe_process_slice(handle: u64, input: [f32], mut output: [f32]) -> i32` with `in == out` **trapped on entry** (`rc=0`, `blood_last_trap_code() == 9`, `msg='trap: assertion_failed in probe_cabi:probe_cabi.probe_process_slice (expr -1)'`).
* Calling `@c_fn fn probe_process_raw(handle: u64, in_ptr: std.ffi.Ptr<f32>, out_ptr: std.ffi.MutPtr<f32>, frames: u32) -> i32` with `in == out` **succeeded cleanly** (`rc=0`, `trap=0`, exact output).
* **Design Rule for Blood DSP:** Never expose `(input: [f32], mut output: [f32])` directly to a DAW if `input` and `output` may alias. Either (1) inspect `in_ptr == out_ptr` in the C shim and dispatch to `process_inplace(mut buf: [f32])` vs `process_outofplace(input: [f32], mut output: [f32])`, or (2) pass `Ptr<f32>`/`MutPtr<f32>` at the FFI boundary and convert cleanly inside Blood.

#### Gotcha C: Nullability and Slice Returns at `@export`
* Passing `NULL` for a `CStr`, `Ptr<T>`, `MutPtr<T>`, or struct parameter traps on entry; wrap nullable C pointers in `Option<std.ffi.Ptr<T>>` / `Option<std.ffi.MutPtr<T>>` / `Option<std.ffi.CStr>`.
* `@export` functions cannot declare `fails { ... }`, cannot be generic, cannot return slices `[T]`, and can list only non-`@indirect` `extern service`s in `needs` (needs-free local-FFI exports may internally wire `provide { ... }`, including `std.Unsafe`).
* `@c_fn` without `@export` is only retained in a `cdylib` if referenced (e.g., via `@c_symbol`).

---

## 2. Runtime, Multi-Instance Safety & Foreign OS Threads

### 2.1 Runtime Initialization & Foreign Thread Execution (Empirically Verified)

A DAW host process creates its own real-time audio threads (`CoreAudio` / `WASAPI` / `JACK` / `PipeWire`), UI main thread, and worker threads, and dynamically loads/unloads plugin binaries via `dlopen`/`dlclose` (`LoadLibrary`/`FreeLibrary`).

We tested `libprobe_cabi.dylib` from an external C host (`host_test.c`) across **4 concurrent foreign `pthread`s** (2 calling `blood_thread_enter()`/`blood_thread_leave()`, 2 calling neither), running 2,000 audio blocks each on 4 independent plugin instances:
* **No global runtime init call is required** before invoking `@export` functions from C.
* **Both registered and unregistered foreign `pthread`s succeeded (4/4 threads, exact DSP output, zero crashes).**
* **What `blood_thread_enter()` / `blood_thread_leave()` actually do** (verified from generated header & `otool -tv`):
  > *"a foreign thread registers its exit hook (its arena is adopted by its first allocation)"*
  Blood's allocator maintains per-thread slab caches (blocks up to 4 KiB on free lists up to ~202 KiB/thread; 32/64B slabs retaining 4–64 MiB after a burst; `docs/blood-defaults.md`). Calling `blood_thread_enter()` registers a thread-exit destructor so slabs allocated on that foreign thread are returned to the OS on thread exit; `blood_thread_leave()` flushes them immediately.
  * **Implication for DAW audio threads:** If `process()` performs **zero Blood heap allocations**, the audio thread never adopts a slab cache at all. For non-RT plugin threads (`activate`, `set_state`, GUI, background loader) that *do* allocate in Blood, call `<prefix>_thread_enter()` on entry (or pair `<prefix>_thread_leave()` on thread teardown/deinit) so thread-local slabs never leak on thread exit.

### 2.2 Trap / Panic Firewall Across FFI (Empirically Verified)

* **Normal `@export` / `@c_fn` entries:** Disassembly (`otool -tv _probe_process_raw`) confirms every normal entry sets up a TLS-tracked **`_setjmp` firewall frame** (`___blood_export_enter` + `__setjmp`) around the Blood body.
  * **Empirical verification:** Calling `probe_trigger_trap(99)` (out-of-bounds index on `[i32; 4]`) on foreign `pthread` #0 did **not** crash or abort the C host. It returned sentinel `0`, populated `blood_last_trap_code() == 4`, and `blood_last_trap_msg()` returned:
    `'trap: bounds_check in probe_cabi:probe_cabi.probe_trigger_trap at main.blood:158: index 99 out of bounds for len 4'`.
  * The immediately following valid `probe_process_slice()` call on the **same thread** succeeded (`rc=0`) and automatically reset `blood_last_trap_code()` to `0`.
  * **Audio-thread cost & trap-unwinding caveat (SUPERSEDED BY `0.0.26` RE-VERIFICATION):** One `setjmp` per audio block (~10–20 ns per 64–512 sample block — negligible overhead in exchange for guaranteed DAW crash immunity!). Note that traps **skip `defer` blocks**, and Blood's `@__blood_export_unwind` unwinds **ONLY scoped leases (`std.hot.try_with_box_mut`, transitioning `BUSY -> TAKEN` owned by `audio_tid`)** — **NOT** manual `try_box_lease` / `try_box_ticket` (which strand handles `BUSY` forever on a trap!). Furthermore, the subsequent `probe_process_slice()` test above did not hold a lease during the trap; recovering a trapped `try_with_box_mut` slot requires an explicit same-thread `blood_dsp_v1_unstrand_after_trap(handle)` call (`try_box_put` of a sentinel, moving `TAKEN -> IDLE`). See the authoritative contract in [`docs/plans/01-abi-and-format-adapters.md`](../plans/01-abi-and-format-adapters.md#L599-L612) and [`docs/research/README.md`](./README.md#L69-L80).
* **`@c_fn("sym", signal_safe: true)`:** Bypasses `__setjmp`, trap reporting, and firewall unwinding, lowering traps straight to `@llvm.trap()` (`SIGTRAP`/`SIGILL`). Rejects `provide` and `@budget`. Use only for async signal handlers — **not** recommended for DAW audio callbacks where surviving a bug without killing the user's unsaved DAW session is hugely valuable.

### 2.3 Dynamic Unload / Reload (`dlopen` -> `dlclose` -> `dlopen`) (Empirically Verified)

* **Verified in `host_test.c`:** `dlopen(RTLD_NOW | RTLD_LOCAL)` -> create/process/destroy -> `dlclose()` -> `dlopen()` -> create/process/destroy succeeded cleanly (`out=[6.00, 12.00]`).
* **Caveat:** Do **not** leave background `std.tasks.PoolTasks` worker threads alive across `dlclose()`, and destroy all `std.hot` instances and call `<prefix>_thread_leave()` on worker threads before unload. Note also that `std.hot` initializes a 4 MiB anonymous `mmap` slot table per image `RtRoot` (each `cdylib` gets a private `RtRoot` and disjoint 28-bit `image_tag`, so two loaded Blood plugins can never confuse each other's handles — `std/hot.blood:15-24`).

### 2.4 Multi-Instance State Management: `std.hot` vs Opaque C Pointer (Critical Performance Finding!)

Blood's first-party C-ABI packages (`pkg/watch/cabi/ffi.blood`, `pkg/bsqlite/cabi/abi.blood`) use `std.hot` (`u64` generation-tagged handles over a 65,536-slot `mmap` table with lock-free atomic `IDLE -> BUSY -> TAKEN` CAS transitions).

**SUPERSEDED — Later `Blood 0.0.26` Empirical Findings (Read Before Implementing!):**
> Follow-up probes on `Blood 0.0.25`/`0.0.26` overturned the earlier manual-lease recommendation below in three critical ways — use the revised contract in [`docs/plans/01-abi-and-format-adapters.md`](../plans/01-abi-and-format-adapters.md#L578-L612) and [`docs/research/README.md`](./README.md#L69-L80):
> 1. **`try_with_box_mut` DOES NOT hash BLAKE3 at runtime under `--release`** (LLVM constant-folds `hot_box_tag<T>()`; disassembly shows 0 `malloc`/`_free`/`blake3` calls, ~101.6 ns/call, 0 allocs across 20,000 calls) AND it is the **only** lease path that registers a stack `HotLeaseUnwindNode` so a caught `@export` trap transitions `BUSY -> TAKEN` (recoverable via same-thread `unstrand_after_trap`) rather than stranding `BUSY` forever!
> 2. **Manual `try_box_lease` strands `BUSY` on trap**, and nested `.Claimed((lease, boxed))` allocates **2×/call** (if manual `try_box_lease` is ever used off-RT, flatten `.Claimed(pair) => { let (lease, boxed) = move pair; ... }`; for `try_box_ticket`, use `.Claimed(ticket) => { let (lease, val) = std.hot.box_open(move ticket); ...; std.hot.box_restore(move lease, move val) }`).
> 3. **`Box.new` rejects `linear` types** (`Discard` required) — store compact `linear struct AudioState` (holding pre-allocated `Vec<f32>` headers) **directly in `std.hot`** without `Box.new`, and never call `std.hot.box_retire` on the audio thread (calls `_free`).

**Historical `0.0.25` Initial Inspection Notes (Retained for Provenance Only — Do NOT Follow for RT Callbacks):**
1. Earlier IR reading noted `hot_box_tag<T>()` inside `try_with_box_mut` (`std/hot.blood:557`); release `-O3` LLVM constant-folding later proved zero runtime hashing.
2. Both `try_with_box_mut` and `try_box_lease` move `T` BY VALUE out of the slot (`cell_load_at<T>`) and back (`cell_store_at<T>`) — this part **remains true**, which is why `AudioState` must stay a compact record of `Vec`/pointer headers (never huge inline `[f32; 65536]` arrays!).
3. Two-handle `SharedParams` + `AudioState` separation **remains true** so GUI reads never contend with audio-thread leases.

---

## 3. Memory Model, Ownership & Real-Time Safety

### 3.1 Lifetime-Free Single Ownership (Zero-GC, Zero-RC)

From `blood guide ownership` and `share/skill/references/language.md`:
* **Single ownership, lexical origin inference, zero lifetime parameters:** No `'a` annotations, no garbage collector, no hidden reference counting or copy-on-write.
* **Three ownership categories:**
  1. `@derive(Copy)`: Bitwise-copyable value types (scalars, `f32`/`f64`, `simd<T, N>`, fixed arrays `[f32; N]`, flat `@repr(C)` structs).
  2. **Affine (default):** Single heap owner; moves on last use or explicit `move`, duplicates only via explicit `.clone()`.
  3. **`linear struct` / `linear enum`:** Must be explicitly consumed once (`linear_not_consumed` compile error otherwise) — used for `std.os.Fd`, `std.sync.Mutex<T>`, `std.sync.Shared<T>`, `std.sync.Channel<T>`, `std.hot.BoxLease<T>`, `Task<T, E>`.
* **Exact value layouts (64-bit):**
  * `buf<T>` / `Vec<T>`: **24 bytes** `{ ptr, len, cap }`.
  * `Box<T>`: **8 bytes** (single-owner heap pointer).
  * `str`: **24 bytes** with **<= 23 bytes inline SSO** (zero heap allocation for short strings!).
  * Fixed arrays `[T; N]`: Inline stack/struct storage, zero heap allocation. Large read-only `const` arrays read directly from `.rodata` without stack copying (`references/traps.md:214`).
* **Call-site parameter modes:** Bare `x: T` is an immutable read borrow; `mut x: T` is an exclusive mutable borrow (must be written `mut x` at call site except dot-call receivers); `move x: T` transfers ownership. Returned borrows use `view T` or `[T]` with optional `from { a, b }` origin bounds.
* **Arenas (`provide { std.mem.Arena }`):** Lexically scoped bump-allocated slices (`std.slice.new`) that statically cannot escape their block (`region_escape_return`). Note: arena memory is uncounted by `@budget(max_heap_allocs: 0)` (`docs/blood-defaults.md:83`) and uses an internal scratch arena reset on export exit (`___blood_arena_scratch_reset`).

### 3.2 Silent-Clone Traps & Allocation Discipline

Blood `0.0.25` has documented **silent-clone methods** on standard collections (`references/traps.md:133-209`) that allocate if called carelessly:
* `Vec.get(i)` clones (`T: Clone`); use `v[i]` or `v.get_view(i)` (borrows).
* `Vec.slice(a, b)` allocates a new `Vec`; use `v.view_of()[a..b]` or `v.slice_mut(a, b)`.
* `let tail = s[a..b]` without `: view str` may heap-allocate for slices > 23 bytes; annotate `let tail: view str = s[a..b]`.
* `Map.get`/`keys`/`values`/`entries` clone; use `get_view`/`keys_view`/`values_view`/`for_each`.
* **Buffer reuse:** `v.clear()` / `v.truncate(0)` / `Bytes.clear()` retain capacity with zero allocation (note: `str.clear()` touches runtime cells that demote pure tests to `HostEffectful` — reuse `std.bytes.Bytes` instead).

### 3.3 Pre-Alpha Safety Caveat (Primary Source: `SECURITY.md`)

Blood's `README.md` and `.github/SECURITY.md` explicitly warn:
> *"Blood is early pre-alpha and will change a lot, with no backward compatibility before 1.0. The ownership checker has known gaps [and still accepts some unsafe programs]."*

**Mitigation for Blood DSP:** Run CI test suites under `blood test --asan` and `blood test --tsan` (both empirically verified passing in `0.0.25`) plus `BLOOD_RT_SCRUB=1` / `BLOOD_RT_GUARD=1` (`docs/blood-defaults.md:49-55`).

---

## 4. Typed Effects System & Compile-Time RT-Safety Analysis

### 4.1 How Typed Effects Work in Blood `0.0.25`

Every function explicitly declares:
* **`needs { S1, S2 }`**: Algebraic capabilities / host services required (e.g., `std.sys.Fs`, `std.sys.Net`, `std.sys.Clock`, `std.sys.Stdio`, `std.tasks.Tasks`, `std.os.Libc`, `std.mem.Arena`, `std.Unsafe`, or user-defined `service` / `extern service`). Resolved statically at compile time via `provide { Layer } { ... }` (zero dynamic dispatch overhead).
* **`fails { E1, E2 }`**: Checked typed errors propagated with `?` / defaulted with `??` / handled with `try { ... } catch { ... }`.

### 4.2 Empirical Audit: What Does `needs {}` Statically Prevent vs Allow?

We wrote `probe_negatives` and `probe_rt_effects` to test every real-time audio hazard under a pure DSP signature `fn process(...)` (empty `needs {}`, empty `fails {}`):

| RT Audio Hazard | Tested Call in Pure `fn` (`needs {}`) | Statically Rejected by Compiler? | Exact Compiler / Runtime Result |
|---|---|---|---|
| **Filesystem I/O** | `std.sys.Fs.exists("/tmp")` | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.sys.Fs` |
| **OS Clock / Sleep** | `std.sys.Clock.now()` | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.sys.Clock` |
| **Async Sleep / Thread Spawn** | `std.tasks.sleep(...)` | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.tasks.Tasks` |
| **Raw libc / OS syscalls** | `std.os.Libc.*` | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.os.Libc` |
| **Arena scratch allocation** | `std.slice.new(...)` | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.mem.Arena` |
| **Unsafe raw pointers** | `p.read()` (`std.ffi.Ptr`) | **YES (Compile-Time)** | `rejected service_wiring: this call needs std.Unsafe` |
| **Any C FFI call** | `extern service` op | **YES (Compile-Time)** | `rejected service_wiring` |
| **Heap allocation (`malloc`)** | `Vec.with_capacity(n); v.push(1.0); Box.new(42)` | **NO (Allowed!)** | **Compiled & passed** under empty `needs {}`! |
| **OS Blocking Lock (`Mutex`)** | `std.sync.Mutex.with(m) { ... }` | **NO (Allowed!)** | **Compiled & passed** under empty `needs {}`! |
| **Blocking Channel / Barrier** | `Channel.recv()`, `Barrier.wait()`, `Latch.wait()` | **NO (Allowed!)** | Signatures in `std.sig` declare **no `needs {}`**! |
| **Runtime Trap (`bounds_check`, overflow)** | `arr[idx]`, `a + b` | **NO** (checked at runtime; eliminated when proven by `requires`) | Caught by `cdylib` `setjmp` firewall or proven away |

### 4.3 Defense-in-Depth Real-Time Safety Strategy for Blood DSP

Because Blood `0.0.25` does **not** have an `Alloc` effect or a `Block`/`Lock` effect in `needs {}`, compile-time RT safety is **half-enforced by `needs {}` and half-enforced by Blood's built-in verification & profiling tools**:

1. **Layer 1 — Compile-Time Capability Exclusion (`needs {}`):** Every DSP `process()` trait method and kernel declares **no `needs`** and **no `fails`**. This statically eliminates all filesystem I/O, networking, logging (`std.Log`), clocks, `std.tasks` spawns/sleeps, `Libc`, `Unsafe`, `Arena`, and C FFI at compile time — something neither C++ nor Rust offers out of the box!
2. **Layer 2 — Deterministic Zero-Allocation Tests (`@budget(max_heap_allocs: 0, max_buffer_copies: 0)` + `std.perf.heap_allocs()`):**
   * Empirically verified: putting `@budget(max_heap_allocs: 0)` on a test wrapper calling `pure_alloc_check` **traps deterministically with an exact stack trace**:
     ```text
     blood trap: heap_budget_exceeded in probe_rt_effects:probe_rt_effects.pure_alloc_check at main.blood:63
       #1 std.rt.buf_resize_aligned
       #4 probe_rt_effects.pure_alloc_check
       #5 probe_rt_effects.rt_budget_dirty
     ```
   * **Important compiler rule (`references/traps.md:99-119`):** Put `@budget(max_heap_allocs: 0)` on a **private test wrapper**, *not* on hot cross-unit DSP leaves, because cross-unit `@budget` emits a TLS deadline save/restore frame and suppresses automatic inlining.
3. **Layer 3 — Static + Dynamic Allocation Audit (`blood profile --alloc`):**
   * Empirically verified on `probe_rt_effects.main`: reports `ALLOC: allocs 0  bytes 0B  buf-copies 0  runtime-sites=0` AND lists surviving loop traps (`LoopTrap`) and static allocation relocations across object files!
4. **Layer 4 — Lock Exclusion Convention + Lint/Review:** Because `std.sync.Mutex` / `Channel` / `Barrier` have no `needs {}`, keep `AudioProcessor` types free of `Mutex`/`Channel` fields (only `std.sync.Atomic<u32>`/`Atomic<u64>`, `CachePadded<T>`, and lock-free SPSC ring buffers) and enforce via `blood map --deps` / custom CI lint check scanning the call graph of `process()`.

---

## 5. Low-Level DSP Primitives & Performance

### 5.1 Numeric Types, Overflow & Bit Manipulation (Empirically Verified)

* **Floating-point:** `f16`, `f32`, `f64` with full IEEE-754 support, zero-cost `@intrinsic("bitcast")` (`to_bits()` / `from_bits()`), saturating non-trapping float-to-int conversions (`to_i32()`, `to_i32_sat()`, `to_u32_sat()` — NaN yields `0`, infinities clamp).
* **Integers & Checked Arithmetic:** `i8..i64`, `u8..u64` (no `usize`; lengths/indices are `u64`). Arithmetic `+`, `-`, `*`, unary `-`, shifts `>= width`, and `/` are **checked in both dev and release builds**. Annotate hot integer/phase-accumulator DSP functions with **`@overflow(wrap)`** to wrap `+ - * -x` and mask shift counts cleanly (div-by-zero and `MIN / -1` stay checked).
* **Bit intrinsics (`std/bits.blood`):** `leading_zeros`, `trailing_zeros`, `popcount`, `rotate_left`, `rotate_right`, `reverse_bits`, `swap_bytes`, `mul_hi`, `mul_wide`, `clmul`.
* **Complete Math Stdlib (`std.f32.*`, `std.f64.*` — verified in `std.sig`):**
  * Hardware intrinsics: `sqrt`, `abs`, `floor`, `ceil`, `trunc`, `fma`.
  * Full transcendentals: `sin`, `cos`, `sin_cos`, `tan`, `asin`, `acos`, `atan`, `atan2`, `hypot`, `exp`, `exp2`, `expm1`, `ln`, `log1p`, `log2`, `log10`, `pow`, `cbrt`, `sinh`, `cosh`, `tanh`, `erf`, `erfc`.
  * DSP utilities: `min`, `max`, `minimum`, `maximum`, `clamp`, `lerp`, `smoothstep`, `copysign`, `signum`, `rem_euclid`, `fract`, `round`, `round_ties_even`, `is_nan`, `is_infinite`, `is_finite`.

### 5.2 SIMD & LLVM Codegen (Empirically Verified Down to ARM64 NEON Assembly!)

* **514 SIMD functions in `std.simd`** (`std.sig`), covering `f32x2`, `f32x4`, `f32x8`, `f64x2`, `f64x4`, `i8x16/32/64`, `u8x16/32/64`, `i16x8/16`, `i32x4/8`, `u32x4/8`, `i64x2/4`, `u64x2/4`, `f16x4/8` with `splat`, `from_array`, `to_array`, `lane`, `load_slice`, `store_slice`, `select`, `fma`, `reduce_add`, `reduce_min`, `reduce_max`, `min`, `max`, `clamp`, `sqrt`, `abs`, `swizzle`, `compress`.
* **Direct arithmetic operators work natively on `simd<f32, N>`** (`z2 - a1 * y`, `b2 * x - a2 * y`, `y * g` — empirically verified!).
* **CRITICAL Codegen Finding:** Calling `std.simd.f32x4.mul(a, b)` in pre-LTO IR emits a cross-shard function call (still fast when inlined under `--release` or `--lto thin`), whereas direct operators `+ - * /` and `@intrinsic("simd_fma")` lower directly into LLVM vector ops.
* **Verified ARM64 NEON Assembly (`blood build --release --symbols` on `process_simd4_ops`, no LTO needed!):**
  ```asm
  ldp     q16, q17, [x1]           ; load 8 floats (2x 128-bit NEON regs)
  fmla.4s v6, v16, v3              ; y = fma(b0, x, z1)
  fmul.4s v18, v4, v16             ; b2 * x
  fmul.4s v19, v5, v6              ; a2 * y
  fsub.4s v18, v18, v19            ; nz2 = b2*x - a2*y
  fmul.4s v19, v6, v1[0]           ; y * gain
  fmul.4s v6, v2, v6               ; a1 * y
  fsub.4s v6, v7, v6               ; z2 - a1*y
  fmla.4s v6, v16, v0              ; nz1 = fma(b1, x, z2 - a1*y)
  stp     q19, q16, [x2]           ; store 8 floats
  ```
  * **Zero bounds checks inside the loop** (proven away by `requires input.len == output.len && (input.len & 3u64) == 0u64`!), **zero heap calls**, **loop unrolled 2x**!
* **Benchmark (`blood bench --samples 5`, `-O3`, Apple Silicon):**
  * `bench_simd4` (256-sample 4-lane biquad): **274.9 ns/iter** = **1.07 ns/sample** (`~0.005%` single-core load per 4-channel biquad at 48 kHz), 1.5 MiB peak RSS.

### 5.3 Generics, Traits, Layout & Atomics

* **Generics & Traits:** Monomorphized generics (`fn foo<T: Trait>(...)`), `@inline` / `@inline(always)` / `@inline(never)` / `@cold`, `--opt 0|1|2|3|s|z`, `--lto off|thin|full`, `--pgo`.
  * **Confirmed Language Limitations (`blood guide traps`):** **No `dyn Trait` (trait objects)**, **no associated types**, **no generic trait methods**, **no operator overloading for `+ - * /`** (only `Eq`/`Ord`), **no `as` casts**, **no imports** (qualified paths + `@prelude`). Use `enum` dispatch, monomorphized `<T: DspNode>`, or compile-time `service`/`layer` wiring.
* **Data Layout:** `@repr(C)`, `@repr(transparent)`, `@repr(C, u8|u32|...)`, `@align(N)`, `size_of<T>()`, `align_of<T>()`, `std.sync.CachePadded<T>` (128-byte aligned for Apple Silicon & x86-64 false-sharing avoidance), `@derive(abi.C)` (generates C11 declarations), `@derive(std.SoA)` (auto-generates Structure-of-Arrays columnar storage — fantastic for SIMD polyphonic voice banks!).
* **Atomics (`std.sync.Atomic<T>`):** Lock-free inline `load`, `store`, `swap`, `compare_exchange`, `fetch_add/sub/and/or`, `std.sync.fence` with `Relaxed`/`Acquire`/`Release`/`AcqRel`/`SeqCst`.
  * **Confirmed Gap:** `Atomic<f32>` / `Atomic<f64>` are **rejected at compile time** (`an atomic scalar (u8..u64, i8..i64, or bool) is required`). Workaround: store `f32`/`f64` bit patterns in `Atomic<u32>`/`Atomic<u64>` using `to_bits()`/`from_bits()` (verified to lower to `load atomic i32 monotonic` + `bitcast i32 to float` in LLVM IR!).

### 5.4 Denormals / FTZ / DAZ Gotcha (Empirically Verified!)

Blood has no inline assembly or intrinsic for `FPCR.FZ` (ARM64) or `MXCSR` FTZ/DAZ (x86-64). Calling a C `extern service` helper (`clap_shim_ftz_enter` / `clap_shim_ftz_leave`) from **inside** a Blood DSP function was empirically tested and **FAILED** at `-O3`:

```asm
000000000000187c  bl   _clap_shim_ftz_enter
0000000000001888  fmov s9, w8
000000000000188c  bl   _clap_shim_ftz_leave   ; restores FPCR BEFORE fmul!
...
00000000000018bc  fmul s0, s8, s9             ; LLVM sank pure fmul past leave()!
```

Because LLVM compiles without strict FP environment modeling (`FENV_ACCESS`), it treats scalar `fmul` as independent of `FPCR`/`MXCSR` and sinks it past `ftz_leave()`.
* **Verified Workaround:** Set and restore `FPCR.FZ` / `MXCSR` **in the C format shim immediately outside the opaque Blood `process()` call** (preventing cross-boundary floating-point hoisting), AND/OR add anti-denormal DC bias (`audio.DENORM_BIAS = 1.0e-18f32` / `audio.denorm_guard`) inside feedback loops as Blood's own `pkg/audio` does.

### 5.5 Existing First-Party `pkg/audio` Package (Major Discovery!)

Blood `0.0.25` already ships a substantial **pure-Blood, zero-allocation studio DSP package** (`pkg/audio`, verified in `pkg.sig` and `pkg/audio/README.md`)! Key modules already implemented and tested in Blood `0.0.25`:
* **Core:** `audio.DENORM_BIAS`, `audio.denorm_guard`, `audio.denorm_bias4() -> simd<f32, 4>`, `fast_sin01` / `fast_sin01_x4`, `tanh7` / `tanh7_x4`, `fast_exp` / `fast_exp2`, `hermite4`, `hermite_tap`, `fft_radix2_inplace` / `ifft_radix2_inplace`, `PolyphaseResampler` & streaming `MonoResampler`, WAV 8/16/24/32-bit PCM & f32 encode/decode, fixed-capacity power-of-two `Ring`.
* **DSP:** `CytomicSvf`, 4-stage nonlinear ZDF `LadderFilter` & `Ladder2x`, 2x/4x oversampled `TapeSaturator`, uniform partitioned-FFT true-stereo `StereoConvolver`, 16-voice `AnalogPolySynth`, 24-voice `FmVoice`, `EnsembleChorus`, `TapeDrift`, orthogonal FDN reverb, `SidechainDucker`, `TransientShaper`, `GlueCompressor`, `YinDetector`, `phase_vocoder_pitch_shift`.
* **Audio QA:** BS.1770-4 LUFS, true-peak, LRA, click/seam detector, and zero-allocation invariant tests.

Blood DSP can directly reuse or draw idioms from `pkg/audio` (while adding plugin-grade lock-free SPSC queues, sample-accurate automation splitting, multi-bus buffers, MPE/CLAP poly-mod voice management, and plugin format adapters). **Blood `0.0.26` upgrade (see §9):** upstream removed the 4 WAV file-writing helpers from `pkg/audio`, making the entire package strictly **`caps: []`** on both native and `wasm32-unknown` so `blood_dsp_core` can depend on `pkg/audio` directly!

---

## 6. Built-In UI & Rendering Capabilities

### 6.1 Why `pkg/ui`'s Native Desktop Shell Cannot Embed in DAWs (Confirmed Blocker)

Direct inspection of `pkg/ui` at tag `v0.0.25` (`pkg/ui/package.blood`, `pkg/ui/ui_host_abi.h`, `pkg/ui/mac/shell_mac.m`, `pkg/ui/win/shell_win.c`, `pkg/ui/linux/shell_linux.c`) confirms:

1. **Top-level window & app-lifecycle ownership only:**
   * **macOS (`shell_mac.m`):** `blood_ui_open` creates a top-level `NSWindow`, initializes `[NSApplication sharedApplication]`, sets `NSApplicationActivationPolicyRegular`, installs its own `g_app_delegate` (`[NSApp setDelegate:]`) and `mainMenu`, calls `[NSApp finishLaunching]`, and pumps `[NSApp nextEventMatchingMask:]` directly. Running this inside a DAW process would **hijack and corrupt the DAW's AppKit state and event loop**.
   * **Windows (`shell_win.c`):** Creates `WS_OVERLAPPEDWINDOW` (no `WS_CHILD` parenting) and pumps global `PeekMessageW(..., NULL, ...)` + `MsgWaitForMultipleObjectsEx`.
   * **Linux (`shell_linux.c`):** Creates top-level Wayland/XCB windows, requires `wgpu-native` v29 (which reserves 128 MiB device + 64 MiB host GPU memory per default build unless patched from source! — `pkg/ui/README.md:83-91`), and has no X11 child reparenting API.
2. **`blood_ui_adopt(host)` is NOT host-window embedding:** Verified in `shell_mac.m:5155` — it only resets/re-adopts an existing Blood `MacShell` handle (and returns `ENOSYS` in Linux headless stubs).
3. **Hard-coded process-wide window cap:** `UI_MAX_WINDOWS = 16` (`pkg/ui/ui_host_abi.h:27`), unsuitable for a DAW session opening 20+ plugin editors.

### 6.2 Reusable Pure-Blood UI Assets in `0.0.25` (Silver Lining!)

Crucially, `pkg/ui`'s **retained layout, styling, widget kit, spring animation, hit-testing, and draw-list compiler are 100% pure Blood and completely decoupled from `WindowHost`**:
* **`ui.Scene<Msg>` + `ui.View<Msg>` + `ui.kit.*` + `ui.engine.Backend`** (the exact pattern used by `ui.web.Surface` and `ui.FakeShell`) runs purely in memory with zero `NSApp`/Win32/X11 globals:
  * Host pushes `ui.engine.HostEvent` (`Down`, `Up`, `Move`, `Scroll`, `Key`, `Resize`, `Focus`, `Blur`).
  * Blood runs `draw` + `on` + spring animations + layout and emits flat, `@repr(C)` GPU/2D draw buffers (`ui.engine.FrameBuffers`: `QuadInst`, `TriInst`, `StrokeInst`, `TextRun`, `GlyphInst`, `IconRun`, `ImageInst`, `ClipRect` — all `@derive(abi.C)` / `@derive(abi.Metal)`!).
  * Note canvas limit: `v.canvas` caps at 256 strokes and 128 triangles per canvas node (`pkg/ui/README.md:260`); use `v.tris` for dense oscilloscopes/spectrum meshes or render custom pixel buffers (`ImageInst` / external texture slot).
* **Other built-in graphics/platform packages in `0.0.25`:**
  * `pkg/objc`: Full Objective-C runtime interop (`objc.allocate_class`, `add_method`, `ObjcBlock` via `@objc_block`, `dispatch_async_main_f`) — directly usable for macOS `NSView` subclassing and AUv2 `AUCocoaUIBase` if desired (with unique per-plugin class names to avoid Obj-C class collisions across loaded plugins!).
  * `pkg/svg` (CPU SVG rasterizer), `pkg/image` (PNG/image decode/resize), `pkg/color` (color spaces), `pkg/motion` (springs), `pkg/shader` (WGSL shaders runnable on CPU), `pkg/gpu` (GPU descriptor types), `pkg/abi` (`@derive(abi.Metal, abi.Wgsl, abi.Hlsl)`).
* **Recommended GUI Integration Paths for Blood DSP:**
  1. **Option A (Thin Native Child-View Renderer + Blood `ui.Scene` or custom Blood Canvas):** A tiny multi-instance-safe C/ObjC child-view shim (`NSView` + `CAMetalLayer` / `WS_CHILD` + D3D12 or software `BitBlt` / `X11` child window + `XPutImage` or GL/Vulkan) forwards mouse/key/resize/frame-tick events into Blood and renders either `ui.engine.FrameBuffers` (reusing Blood's own Metal/WGSL/HLSL shaders or a simple 2D rasterizer) or a pure-Blood SIMD software RGBA framebuffer!
  2. **Option B (Pluggable `Editor` Trait):** Keep DSP core 100% UI-agnostic so plugins can choose pure-Blood software/SIMD framebuffer blitting, `ui.Scene` GPU draw lists, or an embedded WebView shim cleanly.

---

## 7. Tooling, Packages, Cross-Compilation & Pre-Alpha Risks

### 7.1 Package & Workspace Model (Verified in `blood guide packages` & `/Users/helge/code/blood-fluid`)

* **Manifests:** `package.blood` per package, `workspace.blood` (`Workspace { members: ["crates/*"] }`) at repo root.
* **Capability-based supply chain security:**
  * Local packages declare `caps: [...]` (`[]` for pure DSP packages!), `ffi: Ffi { symbols: [...], common/macos/linux/windows: Link { c_sources, include_dirs, c_flags, libs, lib_dirs, frameworks, ld_flags } }`.
  * External deps (`.Blood` pinned to compiler tag `v0.0.25`, `.Path`, `.Git`) receive **zero** capabilities and **no FFI** unless explicitly granted via `Dep { caps, allow_ffi, allow_callbacks }` and root `Grant { via, ... }`. Third-party downloaded packages can **never** access `std.Unsafe` even with `allow_ffi: true`.
  * `blood-fluid` (real local Blood project inspected at `/Users/helge/code/blood-fluid/`) illustrates clean idioms: zero-alloc pre-allocated scratch buffers in `Renderer`/`World`, `package.blood` + `package.lock`, sibling `*_tests.blood` files, `@derive(Copy, std.Eq)` value structs, and `provide { ... }` at `main`.
* **Built-in Toolchain Verbs (`blood --help-all`):**
  * `blood check` (incremental content-addressed store, sub-second edits), `blood lint [--fix] [--dead]`, `blood map --sig/--deps/--hotspots`, `blood show --callers`, `blood lsp`, `blood rewrite` (automated syntax migrations between pre-alpha versions!).
  * **`blood test` (empirically verified):** Native + VM lanes, `--asan` (verified), `--tsan` (verified), `--ubsan` (checks C/ObjC shims!), `--guard` (guard pages), `--seed` / `--seeds` / `--fuzz 30s` / `--replay bt1_...` (built-in property testing + shrinking via `std.Tape`!), `--trace` (VM step trace), plus first-party **`pkg/verify`** (property tests, differential fuzzing, finite-state model checking, linearizability testing — ideal for verifying SPSC ring buffers and voice allocators!).
  * **`blood bench` (empirically verified):** Built-in `-O3` microbenchmarking with median/p95/RSS and `--save`/`--compare` statistical regression detection (95% bootstrap CI).
  * **`blood profile` (empirically verified):** `--alloc` (heap alloc + buffer copy + static alloc relocation audit), `--static` (surviving loop traps/bounds checks), `--asm` / `--mca`, `--sample` / `--samply`.

### 7.2 Cross-Compilation & Platform Support Matrix (`docs/targets.md` + Empirical Probes)

| Target (`--target`) | LLVM Triple | `--emit cdylib` | `--emit staticlib` | Status & Audio Plugin Caveats |
|---|---|---|---|---|
| `macos-arm64` | `aarch64-apple-darwin` | **Verified** | **Verified** | CI-tested. **Hard floor `14.4`** (`minos 15.0` default; `11.0` ignored!). |
| `macos-x64` | `x86_64-apple-darwin` | **Verified** (cross on ARM64!) | **Refused** | Cross-compile only, no CI, **hard floor `14.4`**, `lipo` Universal2 works for `cdylib`. |
| `linux-x64` | `x86_64-unknown-linux-gnu` | Supported (CI) | Supported (CI) | **Default CPU `x86-64-v3` (AVX2)!** Must set `BLOOD_CPU=generic` for wider user CPUs. |
| `linux-arm64` | `aarch64-unknown-linux-gnu` | Supported (CI) | Supported (CI) | Default `armv8.2-a` + dotprod + LSE; `BLOOD_CPU=generic` available. |
| `windows-x64` | `x86_64-pc-windows-msvc` | Experimental (CI) | **Refused** | Experimental MSVC target (`windows.yml`); `staticlib` unsupported. |
| `windows-arm64` | `aarch64-pc-windows-msvc` | Experimental | **Refused** | Cross-compile ABI checks only. |
| `ios-arm64` | `arm64-apple-ios17.4` | Not supported | Supported (Xcode SDK) | Ideal for **AUv3** iOS/iPadOS `.appex` static linking! |
| `wasm32-unknown` | `wasm32-unknown-unknown` | Supported (CI) | N/A | Single-threaded, SIMD128 on — **empirically verified** for **AudioWorklet / WAM 2.0 / WCLAP32** (`0` imports, `6.4 KB` gz SIMD128 DSP, `1.4 KB` gz WCLAP32; in `0.0.26`, `pkg/audio` builds to `7,737 B` / `3,401 B` WCLAP32 with `imports: []` — see [./06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md) & §9). |

### 7.3 Pre-Alpha Maturity & Risks to Manage

1. **No backward compatibility before 1.0:** Syntax and `std` APIs evolve rapidly (evidenced by `share/migrations/to-0.0.24.blood` and `blood rewrite`). *Mitigation:* Pin `toolchain: "0.0.25"` in `workspace.blood` and isolate `std` wrappers cleanly.
2. **macOS 14.4 deployment target floor:** Excludes musicians on macOS 11–13 (Big Sur, Monterey, Ventura) until upstream lowers `TARGET_PROFILES`'s macOS floor (`compiler/codegen/target_profile.blood`).
3. **Missing `staticlib` on `macos-x64` and `windows-x64`:** Complicates single-file `.clap` packaging on Intel Macs and Windows until upstream adds `x86_64-apple-darwin` and `x86_64-pc-windows-msvc` staticlib support.
4. **Windows is explicitly experimental:** CI-tested for `exe`/`cdylib`, not yet battle-tested across DAW plugin hosts (`pluginval`/`clap-validator` on Windows MSVC should be set up early in Blood DSP CI).
5. **Ownership checker pre-alpha soundness gaps:** Rely on `blood test --asan`/`--tsan` and `BLOOD_RT_GUARD=1` in CI.

---

## 8. Architectural Synthesis: Clean Split Between Pure Blood & Thin C/ObjC Shim

Based on every empirically verified boundary in Blood `0.0.25`, **Blood DSP** should enforce a crisp **2-layer architecture**:

### What Lives in 100% Pure, Safe Blood (`caps: []`, `needs {}` on DSP)
* All DSP algorithms, oscillators, ZDF filters, reverbs, delays, FFT/STFT, oversampling, voice management, modulation matrices, parameter descriptors, smoothing, and state serialization (`bind.Pack` / JSON).
* All unit tests, property/fuzz tests (`std.Tape`, `pkg/verify`), `@budget(max_heap_allocs: 0)` RT-safety tests, golden offline audio tests, and `-O3` microbenchmarks (`blood bench`).
* Portable UI layout/state/widgets (`ui.Scene` / `FrameBuffers` or pure-Blood SIMD 2D software canvas).
* Typed C-ABI bridge (`blood_dsp_cabi` package, separated like `pkg/bsqlite/cabi` so pure DSP packages need zero FFI authority!) using `Box<PluginState>` inside `std.hot` with `const BoxKey<T>` + `try_box_lease` and `@indirect` for host callbacks.

### What Must Live in the Thin C / C++ / ObjC Format & Platform Shim
1. **CLAP static data symbol (`const clap_plugin_entry_t clap_entry`)** — and optionally `free-audio/clap-wrapper` to project CLAP to VST3/AUv2/AUv3/Standalone (plus thin C entry for LV2 `lv2_descriptor` + auto-generated `.ttl`). Linked statically against `libdsp.a` (`--emit staticlib --rt-prefix <plugin>`) on Apple arm64 & Linux, or dynamically against sibling `cdylib` (`@loader_path/` / delay-load DLL) on `macos-x64` & `windows-x64`.
2. **Scoped CPU FTZ/DAZ guard (`FPCR.FZ` / `MXCSR`)** wrapping the **outside** of Blood's `process()` FFI call so LLVM cannot sink float ops past restore.
3. **In-place audio buffer aliasing dispatch** (`in == out` -> `process_inplace(mut [f32])` vs `in != out` -> `process_outofplace([f32], mut [f32])`, or flat `Ptr<f32>`/`MutPtr<f32>` entry) to avoid Blood's `@export` pairwise-overlap trap.
4. **Native child-window GUI hosting** (`NSView*` + `CAMetalLayer`/software blit, `WS_CHILD` `HWND`, `X11` child window) forwarding events & frame ticks into Blood without touching `pkg/ui`'s top-level `WindowHost`.

---

## 9. Blood `0.0.26` Verified Delta Addendum

Re-verified empirically on local `/Users/helge/.blood/bin/blood` **`0.0.26`** (`#26b18274`, store vintage `#33f2e756`, board `#37`). Blood DSP workspaces should pin **`toolchain: "0.0.26"`**.

### 9.1 Major Architecture Win: `pkg/audio` Is Now Strictly `caps: []` (Native + `wasm32-unknown`)
* Upstream `0.0.26` removed the 4 WAV file-writing helpers (`audio.write_wav`, `audio.write_wav_i16`, `Score.render_wav`, `Score.render_loop_wav`) from `pkg/audio` while keeping all in-memory `encode_wav_*` / `decode_wav*` codecs and every DSP kernel intact.
* **Empirically verified:**
  * `probe_audio_v26` (`caps: []` depending directly on `Dep { name: "audio", source: .Blood }`) passes `blood pkg lock`, `blood check`, and `blood test` natively and compiles on `wasm32-unknown --emit cdylib` to **`7,737 B`** with **`imports: []`**.
  * `probe_wclap_v26` (linking `pkg/audio` + `pkg/abi` + C `clap_entry` + `@indirect`) compiles on `wasm32-unknown --emit cdylib` to **`3,401 B`** with **`imports: []`**.
* **Architectural Impact:** `blood_dsp_core` (pure `caps: []`) can now **depend directly on first-party `pkg/audio`** across native desktop, iOS, and `wasm32-unknown` builds — no forking or copying `pkg/audio` sources to strip `Fs` capabilities!

### 9.2 Breaking Removal: `ui.inbox` & `ui.inbox.darwin` Removed
* Upstream removed `ui.inbox` and `ui.inbox.darwin` (64 symbols total).
* **Architectural Impact:** Audio↔UI wakeups and command queues must use Blood DSP's own pure lock-free `SpscU64Ring` + per-platform native wake callback (host timer / `CADisplayLink` / Win32 `PostMessageW` / X11 eventfd or wakeup pipe) rather than `ui.inbox`.

### 9.3 Codegen Performance, CLI Flags & Compiler Warning
* **SIMD Benchmark Improvement:** `bench_simd4` holds at **`275.2 ns/iter`** (`1.07 ns/sample`), while **`bench_simd4_ops`** improved from `418.4 ns/iter` (`0.0.25`) to **`312.2 ns/iter`** (`1.4 MiB` RSS) — a ~25% speedup on vector math ops.
* **New `blood build` Flags:** `--export-rt` (for hot-reload host executables; mutually exclusive with `--emit`) and `--offline` (airgapped / reproducible CI builds).
* **Clang `23.1.1` Miscompile Warning:** `0.0.26` explicitly warns against a loop-vectorization miscompile in Clang `23.1.1`; pin **`BLOOD_CC`** to **Clang 22** (e.g., `/opt/homebrew/opt/llvm@22/bin/clang` on macOS) or **Clang `23.1.8+`**.

### 9.4 Useful `0.0.26` `std` / `pkg` API Additions for Blood DSP
* **Containers & Packing:** `std.NonEmptyVec<T>` (`get_masked` / `set_masked` for bounds-safe power-of-two circular/table indexing), `std.BitSet.{words, from_words}` (dirty parameter bitmasks!), `std.bytes.Bytes.with_vec`, and `bind.unpack_u8_span` (zero-copy state/SysEx/MIDI parsing).
* **SIMD & Math:** `std.simd` gained **+84 integer intrinsics** (`u32x16`, `u64x2/4/8`; `f32x4/8` unchanged), `std.cpu.has_avx512_vbmi()`, and `f64` geometry types `math.DVec2..4` / `DMat3..4` / `DQuat`.
* **UI Engine:** `ui.View.on_right_click` (context menus on knobs/steps), `ui.View.describe_label` + `ui.engine.a11y_node_rect` (accessibility rects for screen readers), `ui.Scene.{display_hz, set_frame_rate}` (ProMotion / variable-refresh animation sync), and `ui.AndroidViewHost`.

### 9.5 Empirically Re-Verified Unchanged Constraints in `0.0.26`
All core C-ABI and RT-safety constraints documented in §§1–7 were re-checked on `0.0.26` and remain **unchanged**:
* `--emit staticlib` is still **Apple `arm64` + Linux ELF only** (still refused on `macos-x64` and `windows-x64`).
* macOS deployment floor is still **`14.4` hard minimum** (`15.0` default).
* `needs {}` still rejects `Fs`, `Clock`, `Tasks`, `Mem.Arena`, `Unsafe`, and `extern service`, and **still allows** heap allocations (`Vec`/`Box`) and `std.sync.Mutex` (retaining the 4-layer RT contract).
* `@export const` struct data symbols and `Atomic<f32>` are still refused; in-place `@export` slice aliasing still traps (`code=9`); `setjmp` trap firewall, `@indirect`, `CFn<F>`, foreign pthreads, and `dlopen`/`dlclose`/re-`dlopen` all pass.
* Package manifests unchanged: `pkg/ui` (`caps: []` + native `ffi` for `WindowHost`; still cannot embed directly in DAW child windows), `pkg/bsqlite` (`caps: [.Clock, .Fs, .Stdio]`), `pkg/watch` (`caps: [.Clock, .Env, .Fs]` + `ffi`).

---

## Primary Sources & Verification Artifacts

* **Local Toolchain:** `/Users/helge/.blood/bin/blood` (`blood 0.0.25`, store vintage `#e480e909`), `/Users/helge/.blood/toolchains/v0.0.25/README.md`, `share/skill/std.sig`, `share/skill/pkg.sig`, `share/skill/references/language.md`, `share/skill/references/traps.md`, and `blood guide {ffi,ownership,effects,concurrency,perf,ui,packages,testing,traps,std}`.
* **Local Real-World Blood Project:** `/Users/helge/code/blood-fluid/{package.blood,main.blood,sim.blood,render.blood,color.blood,sim_tests.blood}`.
* **Upstream `github.com/anomalyco/blood` (tag `v0.0.25`):** `docs/targets.md`, `docs/guide/ffi.md`, `docs/blood-defaults.md`, `.github/SECURITY.md`, `std/hot.blood`, `pkg/audio/README.md`, `pkg/ui/{README.md,package.blood,ui_host_abi.h,host/abi.blood,mac/shell_mac.m,win/shell_win.c,linux/shell_linux.c}`, `pkg/jni/jni.blood`, `pkg/bsqlite/cabi/{README.md,package.blood,abi.blood}`, `pkg/watch/cabi/{package.blood,ffi.blood}`.
* **Empirical Probes Executed:** `probe_cabi` (`cdylib`, `staticlib --rt-prefix`, `macos-x64` cross-compile + `lipo`, `host_test.c` with `dlopen`/`dlclose`/4 foreign `pthread`s/vtable/`@indirect`/in-place aliasing/trap firewall), `probe_clap_shim` (`staticlib` + `clap_shim.c` single-file `.clap` + `FPCR.FZ` assembly audit), `probe_rt_effects` (`simd<f32, 4>` LLVM IR + ARM64 NEON disassembly + `blood bench` + `blood test --asan/--tsan` + `@budget(max_heap_allocs: 0)` trap + `blood profile --alloc`), `probe_negatives` (compile-time verification of `needs {}`, `Atomic<f32>`, and `@export const`), and `0.0.26` delta probes `probe_audio_v26` / `probe_wclap_v26` (`#26b18274`, store vintage `#33f2e756`, board `#37`).
* **Sibling Research Cross-References:** [01-local-plugins-audit.md](./01-local-plugins-audit.md), [03-plugin-frameworks-and-dsp-libs.md](./03-plugin-frameworks-and-dsp-libs.md), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [05-gui-embedding-and-rt-dsp.md](./05-gui-embedding-and-rt-dsp.md), [06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md).
