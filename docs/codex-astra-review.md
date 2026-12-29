# Blood DSP architecture review

29 December 2026 · Plans 00–03 and the [research archive](research/README.md) (01–08)

**Proceed with the M0 gain experiment. Keep the v1 ABI provisional.** The first things to prove are that a real callback can borrow state without allocating, that the host can dispose of an instance after a trap, and that a wrapped VST3 preserves automation. A gain kernel called directly from Blood can pass while all three fail.

I checked the plans against each other, selected sibling sources, the pinned wrapper, and format specifications. I reproduced the key compiler and runtime findings on macOS arm64 with both Blood 0.0.25 (store `#e480e909`) and the newly selected 0.0.26 (`#26b18274`, store `#33f2e756`). The [repository is at the planning stage](../README.md#L30-L31). These are isolated probes. Complete DAW, hardware, and browser plugin validation remains pending implementation.

The reviewed Wave 5 revisions include direct `caps: []` reuse of `pkg/audio`, a UMP group in `VoiceSlot`, and the second-order ADAA denominator guard. The findings below account for those revisions.

## Blockers for M0 and the v1 ABI

### 1. The proposed audio callback allocates on every successful lease

[Adapter lines 479–513](plans/01-abi-and-format-adapters.md#L479-L513) · [Blood research lines 162–172](research/02-blood-language-capabilities.md#L162-L172) · [Budget test lines 620–649](plans/03-gui-tooling-and-testing.md#L620-L649)

I measured `std.perf.heap_allocs()` around the lease, a one-sample mutation, and restoration in a release `cdylib`. The state held a gain and a preallocated 16,384-element `Vec<f32>`. The nested pattern `.Claimed((lease, boxed))` allocated **twice on each of 1,000 calls**. Moving the pair explicitly yielded **zero on all 1,000 calls** with the same data and host. Moving the outer claim alone still allocated.

```blood
.Claimed(pair) => {
    let (lease, boxed) = move pair
    audio(mut boxed)
    std.hot.box_restore(move lease, move boxed)
    return 1
}
```

Adopt the explicit move and put the budget around the entire exported path, including event conversion and lease management. Keep a heap-backed state in the gain test. See the [reproduction](#native-lease-reproduction).

### 2. A caught trap can strand the audio handle and masquerade as success

[Adapter lines 383–400](plans/01-abi-and-format-adapters.md#L383-L400) · [Trap handling](plans/01-abi-and-format-adapters.md#L555-L558) · [Blood research lines 149–155](research/02-blood-language-capabilities.md#L149-L155)

I injected a bounds trap **after** `try_box_lease` and before `box_restore`. The export returned zero with trap code 4. The next two valid calls on that handle both returned `.Busy` with trap code 0. This happened with both patterns in finding 1. Blood has separate [manual and scoped lease paths](https://github.com/anomalyco/blood/blob/v0.0.25/std/hot.blood#L364-L427). The earlier research tested a subsequent call after a trap, which does not establish recovery of a lease held during the trap.

There is a second failure mode. `create` treats zero as success, and the [CLAP shim](plans/01-abi-and-format-adapters.md#L576-L588) compares the module initializer's result to zero. A trapped export also returns zero. The trap record is thread-local and the next call can clear it. The shim also increments the init count before success, although [CLAP forbids deinit after failure](https://github.com/free-audio/clap/blob/1.2.11/include/clap/entry.h#L83-L95).

The updated fault protocol correctly saves a diagnostic and latches silence. Its proposed `[Reset DSP]` action still needs a way to recover the busy audio handle before `reset()` can access that state. Check trap status immediately on the calling thread and publish handles or increment the init count only after success. Require a demonstrated teardown or recovery path for a stranded lease. Test failed init followed by retry, trapped creation, and repeated trap/destroy/recreate cycles with a second instance still rendering.

### 3. Linear ownership does not enforce off-thread reclamation

[Asset API](plans/02-dsp-stdlib-and-rt-safety.md#L126-L154) · [Asset pipe](plans/02-dsp-stdlib-and-rt-safety.md#L473-L486) · [Research summary](research/README.md#L73-L76)

Three checks change the proposed design.

- `Box.new` rejected a linear `AudioBox` because it requires `Discard`. This affects both `Box<linear asset>` and an audio state containing the [plate's linear tank](plans/00-blood-dsp-master-plan.md#L540-L549). A small linear record holding a vector worked directly in `std.hot` in my probe.
- The plan's public `reclaim_wavetable(move old)` compiled and passed `blood test --release` inside a `needs {}` function with zero allocation and buffer-copy budgets. It consumes the asset exactly once. The compiler has no evidence of the caller's thread.
- The pipe calls `box_retire` on the audio thread. Blood [frees the handle cell](https://github.com/anomalyco/blood/blob/v0.0.25/std/hot.blood#L564-L575) there. I also found a call to `_free` in the release disassembly of a minimal retire path with a scalar payload.

Keep large buffers behind compact movable records. Reserve return capacity, restore the displaced asset into a reusable slot, and send its handle to the worker. Restrict destruction to the worker API. Count **frees** as well as allocations while swapping, stalling the reaper, and shutting down with both queues full.

### 4. The production registration example cannot link as specified

[Manifests](plans/00-blood-dsp-master-plan.md#L360-L386) · [Plugin registration](plans/00-blood-dsp-master-plan.md#L775-L787) · [FFI boundary](plans/01-abi-and-format-adapters.md#L421-L446)

The author package must have no FFI authority, yet declares `@export("blood_dsp_register_plugin")`. A minimal version passed `blood check` and failed `blood build --emit cdylib` for missing FFI permission. The adapter's `blood_dsp_v1_*` pattern also excludes this symbol. The [example parameter literal](plans/00-blood-dsp-master-plan.md#L499-L523) uses `symbol`, `default_val` and `.Log` where the [declared type](plans/02-dsp-stdlib-and-rt-safety.md#L685-L729) expects `stable_key`, `default_plain` and `.Logarithmic`.

Generate a small FFI entry package that depends on the pure plugin and adapter, declares the actual symbols and dependencies, and instantiates the concrete types. Build the published example from a clean workspace, load it from C, and enumerate its descriptors before calling it compile-checked.

### 5. The C and Blood bus layouts diverge on wasm32

[C bus](plans/01-abi-and-format-adapters.md#L319-L352) · [Blood mirror](plans/01-abi-and-format-adapters.md#L463-L470) · [WCLAP reuse](plans/01-abi-and-format-adapters.md#L761-L764) · [Web probes](research/06-web-audio-and-wasm.md#L314-L320)

The C struct uses two pointers and the Blood mirror uses two `u64` fields. I compiled the C layout with Clang and the listed Blood fields with `--target wasm32-unknown --emit-header`.

| Target | C size | Blood size | C offset of `channel_count` | Blood offset |
| --- | ---: | ---: | ---: | ---: |
| arm64, 64-bit pointers | 32 | 32 | 16 | 16 |
| wasm32 | 24 | 32 | 8 | 16 |

In Node 22, a C-layout stereo bus with `constant_mask = 1` returned **one channel** through the Blood accessor. The entry symbol and growable-table probes never exercise this field. Use target-width fields or translate at the boundary. Compare size, alignment and offsets of each shared record against the generated header, then pass two adjacent buses and nonzero masks through an actual WCLAP process call.

### 6. Several promised events and sample formats have no representation

[Event and bus definitions](plans/01-abi-and-format-adapters.md#L265-L352) · [Core events](plans/02-dsp-stdlib-and-rt-safety.md#L299-L351) · [Format comparison](research/04-plugin-formats-and-abi.md#L481-L485)

| Promise | Where information is lost | Required test |
| --- | --- | --- |
| Mid-block tempo or loop change | `BLOOD_EVT_TRANSPORT` has no transport payload. The process struct has one initial pointer. `AudioEventKind` lacks transport entirely. | Change tempo at frame 37 and compare sequencer positions against two separate calls. |
| AU parameter ramps | The C event has endpoints and duration. The core enum drops the ramp. | Start a ramp midway through one block and finish it in the next, with an intervening override. |
| Host double precision | Only `in_f32` and `out_f32` exist. | Add explicit sample-format negotiation and typed buffers or advertise f32 only. Exercise a double-only input fixture before enabling f64. |
| Portable SysEx | [CLAP uses a 32-bit length](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h#L289-L310). `sysex_size` is 16-bit. The shim drains output after the Blood call, so a pointer into callback-local scratch can expire too soon. | Test 65,535 and 65,536 bytes, an explicit oversize result, and output bytes retained through host copy. |

Specify storage ownership and overflow handling along with the types. For LV2, [`rsz:minimumSize`](https://lv2plug.in/ns/ext/resize-port#minimumSize) is a lower bound for the entire port buffer. It is neither a maximum nor a payload allowance. Account for the sequence header, event headers, padding, and other events before writing.

## High priority before the M1 format gates

### 7. The pinned VST3 wrapper discards intermediate automation

[Portfolio requirement](research/01-local-plugins-audit.md#L171-L174) · [Claimed fix](plans/01-abi-and-format-adapters.md#L901-L906) · [M1 acceptance](plans/00-blood-dsp-master-plan.md#L932)

In [clap-wrapper v0.14.0](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/vst3/process.cpp#L275-L353), the ordinary parameter branch reads `getPoint(nums - 1, …)` once per queue. Blood receives only the last point. Sorting downstream cannot reconstruct a dip that returns to its initial value in one block.

Pin a revision or patch that preserves every point. Define interpolation against [Steinberg's queue contract](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/vst/ivstparameterchanges.h#L26-L74), including the previous block's final value. Port the existing `../awakth/tests/vst3_host.cpp` test (lines 34–47 and 219–236) into M1. Send one parameter at frames 0, 64 and 128 with the middle value zero. Assert the rendered dip, simultaneous note timing, and final value through the **packaged VST3**.

### 8. Wrapper MIDI coverage falls short of the routing matrix

[Framework survey](research/03-plugin-frameworks-and-dsp-libs.md#L157-L171) · [Routing matrix](plans/01-abi-and-format-adapters.md#L770-L780) · [MIDI research](research/07-midi-mpe-and-midi2.md#L399-L409)

| Path | Evidence | Consequence |
| --- | --- | --- |
| VST3 output | [v0.14.0 output handler](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/vst3/process.cpp#L756-L764) returns true for raw MIDI, SysEx, and MIDI2 without forwarding them. | `PathogenArp` can report success while the host receives nothing. Test native note events separately from raw packets. |
| AUv2 | [Incoming SysEx](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/auv2/auv2_base_classes.h#L290-L293) returns success without consuming data. [Outgoing notes and MIDI](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/auv2/auv2_base_classes.h#L167-L200) use timestamp zero. [Outgoing SysEx and MIDI2](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/auv2/process.cpp#L385-L388) are acknowledged without delivery. | Host support for a selector does not establish that the wrapper implements it. |
| Direct VST3 | [Research 07 correctly says “mapped”](research/07-midi-mpe-and-midi2.md#L368). [`IMidiMapping2`](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/vst/ivstmidimapping2.h#L74-L134) associates controllers with parameters. [VST3 events](https://github.com/steinbergmedia/vst3_pluginterfaces/blob/master/vst/ivstevents.h#L139-L194) have no general UMP carrier. | The [adapter's claim of native UMP end to end](plans/01-abi-and-format-adapters.md#L670) conflicts with its routing matrix. Adding the mapping interface cannot provide arbitrary UMP transport. |

Record support per direction, event type, and pinned revision. Test host-observed bytes and offsets with two different times in one block. Patch or replace unsupported paths before M3, and describe direct VST3 as mapped MIDI 2.0.

### 9. Event limits can drop note-offs, and the wrapper can allocate first

[Event buffer](plans/02-dsp-stdlib-and-rt-safety.md#L345-L362) · [Shim flattening](plans/01-abi-and-format-adapters.md#L608-L612) · [Binary RT gate](plans/03-gui-tooling-and-testing.md#L611)

The core caps a block at 2,048 events. No rule covers a note-off at 2,049, an exhausted SysEx arena, or [host refusal of `try_push`](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h#L320-L338). Earlier still, v0.14.0 [reserves 32 active notes](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/vst3/process.cpp#L101-L109) and [grows the vector](https://github.com/free-audio/clap-wrapper/blob/v0.14.0/src/detail/vst3/process.cpp#L766-L781) when no slot is free.

Bound the wrapper as well as the core. Consume ordered input in batches, preserve equal-time order, reserve space for termination events, and define recovery and diagnostics for refused output. Stress 33 simultaneous notes, 2,049 same-frame events, and a full host queue. Check for allocations, stuck notes, and unclosed parameter gestures.

### 10. Same-index alias checks miss legal LV2 connections

[Channel rule](plans/02-dsp-stdlib-and-rt-safety.md#L299-L303) · [LV2 research](research/04-plugin-formats-and-abi.md#L379-L388) · [Generated features](plans/01-abi-and-format-adapters.md#L696-L699)

With `out[0] == in[1]` and `out[1] == in[0]` both checks select `Disjoint`. Writing left can destroy unread right input. [LV2 covers any input/output pairing](https://lv2plug.in/ns/lv2core#inPlaceBroken), including a sidechain sharing an output. Check all live ranges before constructing mutable views. Stage endangered inputs in preallocated scratch or require `lv2:inPlaceBroken`. Compare swapped channels and aliased sidechains against a disjoint reference after reconnecting ports.

### 11. State snapshots and hardware echo suppression need coherent publication

[ParamStore](plans/02-dsp-stdlib-and-rt-safety.md#L781-L839) · [LV2 worker and state](plans/01-abi-and-format-adapters.md#L688-L691) · [Echo suppression](plans/02-dsp-stdlib-and-rt-safety.md#L1200-L1204)

Two writers can publish `hardware value → UI value → UI source → hardware source`. The UI value now looks like a hardware echo. Separate release stores and a later generation increment cannot bind the fields. The drain callback omits the source altogether. Similarly, a save overlapping individual preset writes can capture half of each preset and still produce a valid CRC.

Publish each value and source together, serialize conflicting writes, and stage a validated preset as one generation before switching at a block boundary. Save a coherent snapshot. Defer advertising [`state:threadSafeRestore`](https://lv2plug.in/ns/ext/state#threadSafeRestore) until the restore worker and audio response path support concurrent rendering. Race hardware edits with UI writes and alternate two disjoint presets during save. Every captured state must match a complete generation.

### 12. Existing projects need an explicit migration decision

[Portfolio state inventory](research/01-local-plugins-audit.md#L137-L148) · [Legacy identities](plans/01-abi-and-format-adapters.md#L631-L635) · [State codec](plans/02-dsp-stdlib-and-rt-safety.md#L865-L887)

Preserving an AU identity can cause a host to open the port in an old session. Its legacy DPF state predates `BDSP` framing, so a migration hook that runs after decoding the new format cannot recover it. A dense [parameter index](plans/02-dsp-stdlib-and-rt-safety.md#L711-L728) also needs a stable mapping if parameters are removed or reordered.

Choose side-by-side identities or compatible replacement per product. For replacements, freeze host IDs, normalized curves, port symbols and state fixtures from the original binaries. Reopen a NineOhNine project with nondefault patterns, mutes, and automation, then save and reopen again. Keep the original session intact if conversion fails.

## Risks to resolve before the portfolio ports

### 13. CLAP modulation and note lifetimes lose host intent

[Modulation storage](plans/02-dsp-stdlib-and-rt-safety.md#L783-L789) · [Voice rules](plans/02-dsp-stdlib-and-rt-safety.md#L971-L993) · [MIDI normalization](research/07-midi-mpe-and-midi2.md#L705-L747)

- **Modulation.** With a global offset of +2 and an explicit per-note offset of 0, the proposed nonzero check incorrectly selects +2. [CLAP gives the per-note value precedence](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h#L92-L101). Track presence independently. Add the offset in plain units before applying nonlinear normalization. Repeat the test on a log cutoff while the base value moves.
- **Note lifetime.** The plan emits `NOTE_END` for each freed slot, including unison subvoices, and synthesizes IDs for incoming `-1`. Preserve the original [host address and retrigger rules](https://github.com/free-audio/clap/blob/1.2.11/include/clap/events.h#L56-L84) separately from internal IDs. Verify one termination when the last subvoice finishes, none for a still-live replacement, and no fabricated ID on output.
- **Routing.** The updated voice slot preserves both port and UMP group. The normalized events in research 07 still carry a group without a port. Define a port field on their enclosing event or retain the source port through normalization. Bend and release the same key on two groups of one port and on a second port independently.

### 14. The MIDI-only web target needs an audio clock

[PathogenArp topology](research/01-local-plugins-audit.md#L37) · [Web research](research/06-web-audio-and-wasm.md#L248) · [Worklet loop](plans/01-abi-and-format-adapters.md#L745-L748)

[Web Audio rejects a node with zero inputs and zero outputs](https://www.w3.org/TR/webaudio-1.0/#dom-audioworkletnode-audioworkletnode). An outputless node also cannot read `outputs[0][0].length`. Give the browser adapter a connected silent output or an explicit preview path while retaining zero logical audio buses. Run the arp with preview disabled in both transport modes and assert regular, timestamped MIDI output and silent audio.

### 15. Priority scheduling can corrupt a SysEx dump

[Wire rules](research/07-midi-mpe-and-midi2.md#L51-L57) · [Proposed scheduler](research/08-sysex-and-hardware-editors.md#L543-L554) · [OS and browser shims](plans/01-abi-and-format-adapters.md#L796-L805)

On one MIDI 1.0 stream, a Note On or pitch bend between `F0` and `F7` aborts the dump. Clock `F8` can interleave. A shared high-priority lane for all three ignores that distinction. Six-byte alignment cannot solve it. [Web MIDI requires complete messages](https://www.w3.org/TR/webmidi/#dom-midioutput-send), and [UMP SysEx7 excludes the framing bytes](research/08-sysex-and-hardware-editors.md#L242).

Schedule complete messages per endpoint. Allow only System Real-Time bytes inside an open DIN message. Make fragmentation specific to the backend. Test a long dump interrupted by clock, note, and bend, verify byte-for-byte reception, and measure how long the note waited. The proposed `send_bytes` API also needs a deadline and timebase for the [hardware clock claim](plans/02-dsp-stdlib-and-rt-safety.md#L1242). Report measured jitter separately from the sample offset computed in DSP.

### 16. A saved project can request outgoing hardware writes

[Recall policy](research/08-sysex-and-hardware-editors.md#L607-L615) · [JT-4000 behavior](research/08-sysex-and-hardware-editors.md#L102) · [Safety guard](plans/02-dsp-stdlib-and-rt-safety.md#L1189-L1193)

The project stores both the raw dump and `AutoSendToHardware`, with optional device identity matching. A project opened on a different setup can select a similarly named device and replace an unsaved edit. Some devices even persist a single dump to the selected slot. A flag on a parameter binding cannot classify every imported raw command.

Keep write permission local to the installation and endpoint. Validate the target and command from the bytes before dispatch. Allow automatic recall only for explicitly authorized, verified volatile edits. Require confirmation for persistent writes. Test imported state, duplicate names, hot-plug, and headless restore with a fake device and assert zero unexpected transmissions.

## Focused corrections to the verification plan

| Priority | Finding | Acceptance check |
| --- | --- | --- |
| High · M0 | [Combined sanitizers](plans/00-blood-dsp-master-plan.md#L931) and [bare fuzz flag](plans/03-gui-tooling-and-testing.md#L608) both failed on the pinned CLI. | Run `blood test --asan`, `blood test --tsan` and `blood test --ubsan` separately. Supply a fuzz budget such as `blood test --fuzz 5s`. |
| Medium · M2 | The [peak meter](plans/03-gui-tooling-and-testing.md#L504-L523) discards a failed CAS. If audio reads 0.3, UI swaps in zero, and audio tries to publish 0.9, neither frame reports 0.9. [Research 05](research/05-gui-embedding-and-rt-dsp.md#L305) described a loop. | Force that interleaving. Use a bounded single-producer design that carries a failed maximum forward, or use a retry loop and qualify the wait-free claim. |
| Medium · M2 | The [tile hash](plans/03-gui-tooling-and-testing.md#L285-L296) only includes clip and primitive bytes. An image or glyph atlas can change under an unchanged resource ID. | Include resource generations or invalidate affected tiles. Replace pixel content at the same ID and compare against a full redraw, including resize and scale changes. |

Treat the [reported TSan and linearizability results](plans/02-dsp-stdlib-and-rt-safety.md#L480-L486) and the [15 resolved DPF issues](plans/01-abi-and-format-adapters.md#L897-L933) as acceptance criteria until the corresponding fixtures and results are available. Preserve the probe sources, compiler flags, SDK revisions, and expected outputs alongside the implementation so future upgrades can rerun the evidence.

## Native lease reproduction

Run in an empty temporary directory on macOS arm64 with Blood 0.0.26 and Clang. The deliberate final trap leaves the test handle busy. Run this in a disposable process. The same reproduction also passed on the retained 0.0.25 installation with the results below.

**`package.blood`**

```blood
Package { name: "probe", caps: [], ffi: Ffi { symbols: ["probe_*"] } }
```

**`part.blood`**

```blood
namespace probe

pub struct AudioBox { pub gain: f32, pub data: Vec<f32> }
priv const KEY: std.hot.BoxKey<Box<AudioBox>> = std.hot.box_key<Box<AudioBox>>()

@export("probe_new")
pub fn create() -> u64 {
    let state = AudioBox { gain: 0.25f32, data: Vec.filled<f32>(16384, 0.0f32) }
    match std.hot.try_box_new_shared_with_key(Box.new(move state), KEY) {
        .Ok(h) => h
        .Err(b) => { let _ = move b
            0u64 }
    }
}

@export("probe_lease")
pub fn process(handle: u64, idx: u64) -> i32 {
    let before = std.perf.heap_allocs()
    match std.hot.try_box_lease(handle, KEY) {
        .Claimed((lease, boxed)) => {
            audio(mut boxed, idx)
            std.hot.box_restore(move lease, move boxed)
            return (std.perf.heap_allocs() - before).to_i32() + 100
        }
        .Invalid => -1
        .Busy => -2
    }
}

priv fn audio(mut bx: Box<AudioBox>, idx: u64) {
    let s = bx.view_of_mut()
    s[0].data[idx] = s[0].data[0] + s[0].gain
}
```

**`host.c`**

```c
#include "probe.h"
#include <stdio.h>
int main(void) {
    uint64_t h = probe_new();
    if (!h || astra_last_trap_code()) return 1;
    int first = 0;
    for (int i = 0; i < 1000; ++i) {
        int rc = probe_lease(h, 0);
        if (astra_last_trap_code() || rc < 100) return 2;
        if (i == 0) first = rc;
        if (rc != first) return 3;
    }
    printf("allocations per call = %d\n", first - 100);
    for (int i = 0; i < 3; ++i) {
        int rc = probe_lease(h, i == 0 ? 16384 : 0);
        printf("rc = %d, trap = %d\n", rc, astra_last_trap_code());
    }
}
```

**Build and run**

```sh
blood_compiler="$HOME/.blood/toolchains/v0.0.26/blood"
"$blood_compiler" build probe --release --symbols --emit cdylib --rt-prefix astra --emit-header probe.h -o liblease.dylib
clang host.c -Wl,-rpath,@loader_path liblease.dylib -o host
./host
```

Repeat after replacing `.Claimed((lease, boxed)) => {` with `.Claimed(pair) => {` and inserting `let (lease, boxed) = move pair` before `audio`. I measured 2 allocations per call in the first run and 0 in the second. Both runs ended with `(rc, trap)` equal to `(0, 4)`, `(-2, 0)`, `(-2, 0)`.
