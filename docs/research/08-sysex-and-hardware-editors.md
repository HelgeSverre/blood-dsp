# SysEx & Hardware Synth Editor Plugin Architecture for Blood DSP

> **Scope & Evidence Standard:** This report investigates **MIDI System Exclusive (SysEx)** across MIDI 1.0, MIDI 2.0 UMP (`SysEx7`, `SysEx8`, Mixed Data Set), audio plugin formats (CLAP, VST3, AUv2/AUv3, LV2, WebMIDI), and OS direct-MIDI port stacks — grounded in **light, strictly read-only architectural static analysis** of hardware synth editor plugins installed locally on macOS (`AURA Plugins`, `Dexed`, `Osirus`, `OsTIrus`, `JE8086`, `ShowMIDI`), real-world hardware SysEx implementations in Helge's sibling repositories (`sysex-util`, `virooos` / `virus-c-web`, `virus-dump`, `access-virus-archive`), Apple's local macOS SDK headers (`CoreMIDI`, `AudioToolbox`), and official MIDI Association / plugin SDK specifications.
>
> **Strict Research Boundary:** All inspection of installed third-party binaries was strictly read-only and restricted exclusively to audio/MIDI/UI plugin architecture (`Info.plist`, `moduleinfo.json`, `otool -L`, `otool -l`, `nm -u`/`nm -gU`/`nm -m`, `auval -v`, LV2 `.ttl`, and public non-licensing preferences/database schemas). No DRM, licensing, or copy-protection routines or files were inspected or touched.
>
> **Blood `0.0.25` / `0.0.26` Verification:** All Blood APIs in §6 (`ChecksumKind`, `pack_7to8_block`/`unpack_7to8_block`, `@budget(max_heap_allocs: 0)` RT path, `service MidiHardware`, `layer MidiHardware.FakeVirus`, linear `defer` cleanup) were empirically compiled and executed (`3/3` passing tests) on local `blood` and re-verified against **Blood `0.0.26`** (`#26b18274`). **Blood `0.0.26` Delta:** `pkg/ui.inbox` / `ui.inbox.darwin` were removed upstream in `0.0.26` (replaced below with our pure lock-free `SpscU64Ring` + platform wake callback), and desktop SQLite/watcher storage (`pkg/bsqlite` `caps: [.Clock, .Fs, .Stdio]` + `pkg/watch` `caps: [.Clock, .Env, .Fs]`) is isolated into **`packages/blood_dsp_hw_librarian`** so `packages/blood_dsp_hw` remains strictly `caps: []` and WASM-clean! Companion reports: [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [04-plugin-formats-and-abi.md](./04-plugin-formats-and-abi.md), [06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md), and [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md).

---

## Executive Summary

Building a commercial-grade **hardware synthesizer editor / librarian plugin** (comparable to or surpassing **AURA Plugins** / Mystery Islands Music's *Access Virus Editor* and *Roland JP-80x0 Editor*, SoundTower, or Elektron Overbridge) is a fundamentally different engineering problem from building a software synthesizer. Our read-only static analysis of the AURA Plugins binaries installed on this Mac, combined with primary MIDI 1.0/2.0 and DAW SDK specifications, reveals **five decisive architectural truths** that Blood DSP must bake into `blood_dsp_midi.sysex` and `blood_dsp_hw` from day one:

1. **Host-Routed SysEx Alone Cannot Power a Hardware Editor — Direct OS MIDI Port Transport Is Mandatory:**
   Every major DAW has severe SysEx gaps: Ableton Live strips raw SysEx on native MIDI tracks, Logic Pro constrains MIDI output by AU FourCC (`aumu` vs. `aumi` vs. `aufx`), LV2 hosts cap `Atom_Sequence` ports unless `rsz:minimumSize` is huge (e.g., `ShowMIDI.lv2` sets `8192` bytes — too small for a single 33 KB Virus bank dump), and DAWs do not pace bulk dumps for 31.25 kbps DIN-MIDI UARTs. Static inspection of **both** AURA Plugins (*Access Virus Editor* and *Roland JP-80x0 Editor*) proves they solve this by **embedding `RtMidi` directly inside the VST3/AU plugin binary** to open native `CoreMIDI` ports (`MIDIClientCreate`, `MIDIInputPortCreate`, `MIDIOutputPortCreate`, `MIDISend`, plus virtual endpoints via `MIDISourceCreate`/`MIDIDestinationCreate`), while **disabling DAW SysEx by default** (`mididawse:false`, `midihwse:true`).
2. **Hardware Editors Are Registered as Instrument (`aumu`, `0→2`) — Not MIDI FX (`aumi`) — And Must Beware the Parameter-Count Startup Tax:**
   Both AURA editors register as Audio Unit **`aumu`** (`0` inputs, `1` stereo output) so they load on standard instrument tracks across Logic, Ableton, Cubase, and Bitwig. Critically, `auval -v` revealed a huge real-world scaling trap: *Access Virus Editor* publishes **11,606 Global Scope AU parameters** (16 multitimbral parts × hundreds of params), causing **1,399.8 ms cold / 595.8 ms warm** AU instantiation times, compared to **10.7 ms warm** for *Roland JP-80x0 Editor* (488 params) and **0.63 ms warm** for *Dexed*. Blood DSP should support **tiered/active-part + macro-slot parameter exposure** rather than blindly publishing 10,000+ host parameters.
3. **Blood's Typed Effects (`needs {}` vs. `needs { MidiHardware }`) + First-Party `pkg/bsqlite`/`pkg/fuzzy`/`pkg/watch` Are a Superpower for Hardware Editors:**
   In C++ (`iPlug2` + `RtMidi` + `@rpath/libsqlite.dylib`), nothing prevents a developer from accidentally calling OS MIDI I/O or SQLite on the real-time audio thread, and testing requires physical hardware attached over MIDI cables. In Blood DSP:
   - `AudioProcessor.process()` declares **`needs {}`** — statically forbidding `MidiHardware`, `std.sys.Fs`, `std.sys.Clock`, and OS I/O at compile time.
   - Off-thread hardware transport runs behind a typed **`service MidiHardware`** — enabling **100% deterministic, hardware-free CI testing** by providing a `layer MidiHardware.FakeSynth(...)` virtual synth in `blood test`!
   - Blood `0.0.26` already ships first-party **`pkg/bsqlite`** (SQLite), **`pkg/fuzzy`** (fuzzy patch search, `caps: []`), and **`pkg/watch`** (auto-reindexing `.syx`/`.mid` folders) — isolated into an optional off-RT desktop package **`blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`) paired with our pure lock-free **`SpscU64Ring` + platform wake callback** for background-to-UI delivery (replacing `0.0.25`'s `ui.inbox`, which was removed in `0.0.26`), replicating and improving on AURA Plugins' 2026 SQLite WAL librarian (`librarian_database.db`) with **zero external `@rpath/libsqlite.dylib` installer dependencies**!
4. **DIN-MIDI Physics, USB-MIDI 3-Byte Packet Alignment, Drag Coalescing, and Echo-Loop Suppression Separate Rock-Solid Editors from Bricked Dumps:**
   Vintage hardware UARTs run at **3,125 bytes/sec (0.32 ms/byte)** with tiny 32–256 byte receive FIFOs; unpaced USB-MIDI bursts silently drop bytes. Furthermore, chunking SysEx on non-multiples of 3 bytes (e.g., 256-byte buffers) triggers a notorious **USB-MIDI `CIN 0x4..0x7` / CoreMIDI UMP alignment bug** that drops bytes on real synths — chunks MUST be aligned to multiples of **6 bytes** (simultaneously a multiple of USB-MIDI's 3-byte packets and UMP SysEx7's 6-byte packets, e.g., **240 or 252 bytes**). On top of pacing, hardware editors require **30–60 Hz latest-value-wins drag coalescing** (guaranteed final value on release) and **per-parameter echo-loop suppression** so front-panel knob turns never loop back through DAW automation.
5. **MIDI 2.0 UMP (`SysEx7`, `SysEx8`, Mixed Data Set) Solves Legacy 7-Bit Bloat — And macOS 14.0+ / Windows MIDI Services / Linux 6.5+ Already Ship It:**
   UMP `MT=0x3` (**SysEx7**, 64-bit, up to 6 7-bit bytes/packet, `F0`/`F7` stripped) unifies legacy hardware, while `MT=0x5` (**SysEx8**, 128-bit, up to 13 full 8-bit binary bytes + 1-byte `Stream ID`) and **Mixed Data Set (`MDS`, Status `0x8`/`0x9`)** eliminate 7-bit bit-packing overhead and enable multiplexed concurrent transfers. Notably, Blood `0.0.25`'s macOS `14.4` floor guarantees availability of Apple's modern `MIDISendEventList`, `MIDISendUMPSysex`, and `MIDISendUMPSysex8` APIs (introduced macOS 14.0).

---

## 1. Read-Only Static Analysis of Installed Hardware Editor & SysEx Plugins (macOS)

### 1.1 Comparative Architectural Matrix of Locally Installed Plugins

Direct read-only inspection of `/Library/Audio/Plug-Ins/{VST3,CLAP,Components,LV2}` revealed six production plugins spanning dedicated commercial hardware editors (**AURA Plugins**), open-source synth + hardware DX7 librarian (**Dexed**), hardware-ROM DSP56300 emulators with full SysEx engines (**The Usual Suspects**), and a cross-format MIDI/SysEx inspector (**ShowMIDI**):

| Plugin & Version | Formats Installed | AU FourCC & Bus Layout (`auval -v`) | AU Open Time (Cold / Warm) & Params | Framework & Rendering Stack (`nm`/`otool -L`) | Direct OS MIDI Strategy (`nm -u` / `nm -gU`) | Patch DB / Storage & Shared Libs (`otool -l`) |
|---|---|---|---|---|---|---|
| **AURA Plugins: Access Virus Editor** `v26.09.23` | VST3, AU (`Components`) | `aumu 9C4e MiM1`<br>Bus: `0 in → 1 stereo out (2 ch)`<br>Layout: `0x650002` | Cold: **1399.8 ms**<br>Warm: **595.8 ms**<br>Params: **11,606** (`Not Real Time`) | **iPlug2** (`IGraphicsView_vVirusEditor_au`, `VirusEditor_View`) + **MetalNanoVG** (`MNVGcontext`, `CAMetalLayer`) + OpenGL/WebKit | **Embedded `RtMidi`** (`RtMidiIn`/`RtMidiOut` exported in `nm -gU`) → Direct **CoreMIDI 1.0** (`MIDIClientCreate`, `MIDISend`, `MIDIPacketListAdd`, virtual `MIDISourceCreate`/`MIDIDestinationCreate`) | `@rpath/libsqlite.dylib` + `@rpath/libcurl.dylib` in `/Library/Application Support/AURA Plugins/Shared`; **11.5 MB SQLite WAL** (`librarian_database.db`) |
| **AURA Plugins: Roland JP-80x0 Editor** `v25.01.24` | VST3, AU (`Components`) | `aumu BF1A AUR4`<br>Bus: `0 in → 1 stereo out (2 ch)`<br>Layout: `0x650002` | Cold: **744.7 ms**<br>Warm: **10.7 ms**<br>Params: **488** (`Not Real Time`) | **iPlug2** (`IGraphicsView_vJP80x0Editor_au`, `JP80x0Editor_View`) + **MetalNanoVG** (`MNVGcontext`, `CAMetalLayer`) + OpenGL/WebKit | **Embedded `RtMidi`** → Direct **CoreMIDI 1.0** (`MIDIClientCreate`, `MIDISend`, `MIDIPacketListAdd`, virtual endpoints) | `@rpath/libPocoFoundation.80.dylib` + `@rpath/libcurl.dylib` (pre-SQLite migration) |
| **Digital Suburban: Dexed** `v1.0.0` | VST3, CLAP, AU | `aumu Dexd DGSB`<br>Bus: `0 in → 1 stereo out` (`1/2 ch`) | Cold: **11.5 ms**<br>Warm: **0.63 ms**<br>Factory Presets: 32 | **JUCE** (`JUCE_AUCocoaViewClass_*`, `CVDisplayLink`, weak `Metal`/`MetalKit`) | Direct **CoreMIDI 1.0 + 2.0 UMP** (`MIDIClientCreate`, `MIDIInputPortCreateWithProtocol`, `MIDISendEventList`, `MIDISend`, `CABTLEMIDIWindowController`) | File-based `.syx` cartridge folders; AU `Info.plist` declares `resourceUsage` (`network.client`, `temporary-exception.files.all.read-write`) |
| **The Usual Suspects: Osirus** `v1.4.1` | VST3, CLAP | *(VST3/CLAP)*<br>VST3 `Instrument\|Synth` (`SDK 3.7.12`) | N/A | **JUCE** + `CVDisplayLink`, weak `Metal` | Direct **CoreMIDI 1.0 + 2.0 UMP** (`MIDIInputPortCreateWithProtocol`, `MIDISendEventList`) + Host VST3/CLAP SysEx | Embedded DSP56300 Virus B/C ROM emulator; loads `.syx`/`.mid` banks directly |
| **The Usual Suspects: OsTIrus** `v2.1.0` & **JE8086** `v2.1.0` | VST3 | *(VST3)*<br>VST3 `Instrument\|Synth` (`SDK 3.7.8`) | N/A | **JUCE** + `NSOpenGLView`/`NSOpenGLContext`, `CVDisplayLink`, JIT (`pthread_jit_write_protect_np`) | Direct **CoreMIDI 1.0 + 2.0 UMP** (`MIDISendEventList`, virtual `MIDISourceCreateWithProtocol` / `MIDIDestinationCreateWithProtocol`) | Full Virus TI (`OsTIrus`) & Roland JP-8080 (`JE8086`) hardware SysEx compatibility + patch manager DB |
| **Uwyn: ShowMIDI** `v1.0.1` | VST3, CLAP, AU, LV2 | `aumi shmi Uwyn`<br>(AU **MIDI Effect**, `sandboxSafe: true`) | N/A | **JUCE** + `CAMetalLayer`, `CVDisplayLink` | Direct **CoreMIDI 2.0 UMP only** (`MIDIInputPortCreateWithProtocol`, `MIDISendEventList`, no legacy `MIDISend`) + Host MIDI | `ShowMIDI.lv2/dsp.ttl` sets **`rsz:minimumSize 8192`** on `atom:AtomPort` (`midi:MidiEvent`) |

*All installed binaries above are Universal2 (`x86_64` + `arm64`) Mach-O bundles.*

### 1.2 Deep Architectural Takeaways from AURA Plugins (*Access Virus Editor* & *Roland JP-80x0 Editor*)

Inspecting the public architecture of AURA Plugins — arguably the gold standard of third-party hardware synth editor plugins — reveals **seven concrete engineering lessons** that directly inform Blood DSP:

#### 1. Direct OS MIDI Bypass via Embedded `RtMidi` (and Why `MIDISendSysex` Is Avoided)
- Both *Access Virus Editor* and *Roland JP-80x0 Editor* link `CoreMIDI.framework` and statically compile **RtMidi** (`RtMidiIn`, `RtMidiOut`, `MidiInApi`, `MidiOutApi`, visible in `nm -gU`).
- Imported CoreMIDI symbols (`nm -u`) confirm they call `MIDIClientCreate`, `MIDIInputPortCreate`, `MIDIOutputPortCreate`, `MIDIPortConnectSource`, `MIDIPacketListInit`, `MIDIPacketListAdd`, `MIDISend`, and **virtual port APIs** (`MIDISourceCreate`, `MIDIDestinationCreate`, `MIDIReceived`).
- **Crucial Observation:** Neither AURA editor imports `MIDISendSysex`. Instead, RtMidi's CoreMIDI backend sends SysEx through chunked `MIDIPacketListAdd` + `MIDISend` calls (with explicit user-paced timing), avoiding `MIDISendSysex`'s historical async-lifetime and virtual-endpoint bugs. Modern plugins (`JE8086`, `ShowMIDI`) have migrated to macOS 11+ `MIDISendEventList` (UMP).
- **Direct MIDI Routing Policy (`PREFS.txt`):** Both editors separate DAW-originated MIDI from Hardware-originated MIDI with per-message-type boolean gates:
  ```text
  mididawcc:true   mididawpc:true   mididawnc:true   mididawpb:true   mididawpa:true   mididawca:true   mididawse:false
  midihwcc:true    midihwpc:true    midihwnc:false   midihwpb:true    midihwpa:true    midihwca:true    midihwse:true
  ```
  Notice the asymmetry: **DAW SysEx is OFF (`mididawse:false`) while Hardware SysEx is ON (`midihwse:true`)**, and **Hardware Note-In is OFF (`midihwnc:false`) while DAW Note-In is ON (`mididawnc:true`)**. This prevents double-triggered notes and DAW↔Hardware SysEx feedback storms out of the box!

#### 2. AU Type `aumu` (`0→2`) vs. `aumi`
- Both AURA editors register as **`aumu` (Music Device / Instrument)** with `0` audio input buses and `1` stereo audio output bus (`AudioStreamBasicDescription: 2 ch, 48000 Hz, Float32, deinterleaved`), **not** `aumi` (AU MIDI Effect, like `ShowMIDI`).
- **Why:** `aumi` plugins can *only* load in Logic Pro's MIDI FX slot (before an instrument) and are unsupported or awkwardly hosted in Ableton Live, Cubase, Studio One, and Reaper. An `aumu` instrument loads onto a standard Instrument track in every DAW, receives DAW notes + parameter automation directly, and forwards notes/CCs/SysEx straight to the synth via its direct OS MIDI port while outputting silence (or optionally passing monitored external audio in hybrid mode — see §6.6).

#### 3. The 11,606-Parameter Startup & Usability Trap (`auval -v` Evidence)
- `auval -v aumu 9C4e MiM1` shows *Access Virus Editor* registers **11,606 Global Scope Parameters** (all flagged `High Resolution, Not Real Time, Readable, Writable`, many with blank names until dynamically bound), resulting in **1,399.8 ms cold / 595.8 ms warm** Audio Unit instantiation time — **55× slower** than *Roland JP-80x0 Editor* (`488` parameters, **10.7 ms warm**) and **950× slower** than *Dexed* (**0.63 ms warm**).
- Furthermore, Logic Pro, Ableton Live, and Cubase automation menus become difficult to navigate with >1,000 flat parameters, and Ableton's VST3 configure panel has practical limits.
- **Blood DSP Design Mandate (§6.7):** Do *not* force multitimbral editors to publish `16 parts × 700 params = 11,200` flat host parameters! Instead, provide a **Tiered Parameter Exposure Mode**: (a) Single-part/active-part parameters (~200–500) + Part-scoped macro/automation slots (e.g., 16×16 assignable automation slots), OR (b) explicit opt-in full multitimbral expansion when a user truly wants per-part automation lanes.

#### 4. Evolution from Poco (`2025`) to SQLite WAL Patch Librarian (`2026`)
- Comparing AURA's 2025 *JP-80x0 Editor* (`@rpath/libPocoFoundation.80.dylib`) against its 2026 *Access Virus Editor* (`@rpath/libsqlite.dylib`) reveals a clear industry convergence: **a local SQLite WAL database is essential once a librarian indexes thousands of `.syx`/`.mid` patches**.
- Read-only schema inspection (`.schema`) of `/Users/helge/Music/AURA Plugins/Access Virus Editor/Librarian Cache/librarian_database.db` (11.5 MB, WAL mode) reveals a clean 6-table architecture:
  1. `meta(key TEXT PRIMARY KEY, value INTEGER)` — schema migration version & indexing state.
  2. `banks(id, name, extension, full_path UNIQUE, folder, type, bank_model, last_modified, file_size, raw_content BLOB, version)` — stores raw `.syx`/`.mid` blobs alongside `(last_modified, file_size)` for fast incremental filesystem rescans without re-parsing unchanged banks.
  3. `patches(id, bank_id, program_index, name, category1, category2, model, favorite)` with `idx_patch_bank` and `idx_patch_category` — sub-millisecond indexed search across 10,000+ patches.
  4. `category_result_banks` + `category_result_meta` — pre-materialized virtual 128-patch banks built from category/search queries so users can step through search results with arrow keys (`libarrowkeydatasend:yes`) identically to hardware ROM/RAM banks!
  5. `patch_favorites(bank_path, program_index, favorite, patch_name)` — keyed by `bank_path` (not auto-increment `bank_id`) so user favorites survive full database rebuilds!
- **Shared-Library Fragility Note:** AURA ships `libsqlite.dylib`, `libcurl.dylib`, and `libPocoFoundation.80.dylib` externally via `LC_RPATH = /Library/Application Support/AURA Plugins/Shared`. Blood DSP avoids this installer hazard completely by compiling first-party **`pkg/bsqlite`** directly into the plugin binary!

#### 5. Modular Section Presets, Safe Randomization & Studio Safety Switches
Inspecting `UI Data/Section Presets/` and `PREFS.txt` across both AURA editors surfaces real studio ergonomics that generic plugin frameworks miss:
- **Section Presets (`29` folders on Virus, `13` on JP-80x0):** `Oscillator 1/2/3`, `Filter 1/2`, `Envelopes`, `LFO 1/2/3`, `Mod Matrix`, `Arpeggiator`, `Arp Pattern`, `FX Chorus/Delay/Reverb/Phaser/Distortion/EQ/Vocoder`, `Soft Knobs`, `Velocity Assign` — directly validating Blood DSP's `ParamScope` partial-preset architecture ([02-dsp-stdlib-and-rt-safety.md](../plans/02-dsp-stdlib-and-rt-safety.md)).
- **Safe Randomizer Guards:** Lock icons per section/control (`btn-lock-white.png`), plus explicit preference exclusions (`randompanningvolume:no`, `randomoscpitch`, `randomlfoassign`, `randommtxsrc`, `randommtxdst`, `randommodemenus`, `randomtabcontent:yes`).
- **Studio Safety & Hardware Lifecycle Flags:**
  - `disablemastervolume:yes` — masks out Master/Patch Volume when auditioning patches so a loud ROM patch never blasts studio monitors.
  - `disabletotalrecall:no` — global kill switch for DAW project-load hardware sync.
  - `enabledeviceprobing:yes` / `enabledeviceidprobing:no` — opt-in Universal Identity probing without disrupting MIDI chains that dislike broadcast inquiries.
  - `followhwedit:false` — optional UI page switching when turning knobs on the physical synth front panel.
  - `CC Maps/` — user-loadable external hardware-controller CC map files (e.g., controlling a Virus from a Waldorf Q front panel).

### 1.3 Concrete Hardware SysEx Realities from Helge's Local Sibling Repositories

Inspecting Helge's local SysEx repositories provides four real hardware dialects with concrete edge cases that Blood DSP's declarative codec MUST handle out of the box:

| Local Repo & File | Real Hardware Dialect | Key Architectural & Protocol Edge Cases Observed |
|---|---|---|
| `/Users/helge/code/sysex-util/src/devices/virus.js` & `/Users/helge/code/virus-dump/Access Virus TI MIDI SysEx Implementation.txt` | **Access Virus A/B/C/TI/TI2/Snow** (`00 20 33 01`) | **Dual-stage running checksum on Virus TI:** Virus A/B/C Single dump is **267 bytes** (`F0 00 20 33 01 <dev> 10 <bank> <prog> <256B> <cs1> F7`); Virus TI extends this to **524 bytes** (`... <256B> <cs1> <256B> <cs2> F7`) where `cs2` continues summing across `cs1` without resetting! Also non-monotonic page IDs: Bank A=`0x70` (0..127), Bank B=`0x71` (128..255), Bank C=`0x72` (Multi), **Bank D=`0x6E` (256..383)**, **Bank E=`0x6F` (384..511)**! Omni device ID is `>= 0x10` (typically `0x10` or `0x7F`); Edit Buffer Part is `0x00..0x0F` (Multi), `0x40` (Single), or `0x7F` (Panel). |
| `/Users/helge/code/virooos/src/engine/sysex.js` (`virus-c-web`) | **Access Virus OS `v1..v7` Migration & Round-Trip** | **1. Firmware-Version Migrations:** Byte `0` of a Virus Single is the OS format version (`1..7`). Unset bytes in older patches read `127` (e.g., Input Ring Modulator = `127` mutes the patch!) and OS 2.5 converted `chorusFeedback` from unipolar `0..127` to bipolar `64 + (old >> 1)`.<br>**2. Unknown-Byte Preservation:** `singleFromPatch(patch, name, base)` copies `base` (original raw dump) first, overlaying only edited params so undocumented/newer-OS bytes survive round-trips intact.<br>**3. Unified `.syx` & `.mid` (SMF) Scanner:** `scanSingles()` handles raw `.syx` (`F0 00 20 33...`) AND Standard MIDI File `F0 <VLQ length> 00 20 33...` events in one scanner. |
| `/Users/helge/code/sysex-util/src/devices/yamaha.js` | **Yamaha XG / VL70-m** (`0x43`) | **Multi-message burst presets:** A single VL70-m voice arrives as a burst of separate SysEx packets (one per 3-byte address area: System `0x00`, Effect `0x02`, Insertion `0x03`, Voice Common `0x10`, Voice Element `0x20`), each carrying a 14-bit byte count `(cH << 7) | cL` and 2's-complement checksum `(sum(count..cs) & 0x7F) == 0`. `app.js` groups arriving packets using an inter-message timeout (`sysexGroupGapMs = 1000`). |
| `/Users/helge/code/sysex-util/src/devices/jt4000.js` & `app.js` | **Behringer JT-4000 Micro** (`00 20 32 00 01 38`) | **No device ID byte**; single preset dump (`0x15`, 75 B) has no slot byte (overwrites currently selected slot); all-presets dump (`0x10`, 2,058 B) requires **`sendPauseMs: 500`** and silent receive mode (`SETTINGS > SYSEX RECEIVE`, no ACK); firmware update command (`0x02`) is flagged **`dangerous: true`** triggering a mandatory confirmation modal (`safeMode`). `app.js` also paces multi-message sends at **`bytes.length / 3.125 + sendPauseMs`** ms! |
| `/Users/helge/code/virus-dump/VTI_Backup_Format_Reference.md` & `USB_Dump_Format_Reference.md` | **Virus TI `.vtibackup` & USB Bulk** | Real hardware backup formats can reach **1.9+ MB** (29 banks × 128 patches × 512 bytes = 1,900,544 bytes), proving librarian/import pipelines must operate streaming/off-thread and never touch RT memory. |

---

## 2. Primary-Source SysEx Specifications & Wire Mechanics

### 2.1 MIDI 1.0 System Exclusive (`0xF0 ... 0xF7`) — MIDI 1.0 Detailed Specification v4.2.1

A MIDI 1.0 SysEx message is framed by Start of Exclusive (`0xF0`) and End of Exclusive (`0xF7`, EOX). Every byte strictly between `0xF0` and `0xF7` MUST have bit 7 clear (`0x00..0x7F`), **except** System Real-Time bytes (`0xF8..0xFF`), which are legal anywhere mid-stream!

```text
Standard 1-byte Mfr ID:  F0  <mfr1: 01..7D>             <payload: 00..7F...>  F7
Extended 3-byte Mfr ID:  F0  00  <mfr2: 00..7F> <mfr3>  <payload: 00..7F...>  F7
Universal Non-Real-Time: F0  7E  <dev_id>  <sub1> [sub2] <payload: 00..7F...> F7
Universal Real-Time:     F0  7F  <dev_id>  <sub1> [sub2] <payload: 00..7F...> F7
```

#### Manufacturer ID Allocation (MMA / AMEI Official Registry)
- **1-Byte IDs (`0x01..0x7D`):** Legacy allocations — e.g., `0x01` Sequential Circuits, `0x10` Oberheim, `0x24` Akai (`0x47`), `0x3E` Waldorf, `0x40` Kawai, `0x41` Roland, `0x42` Korg, `0x43` Yamaha, `0x44` Casio, `0x47` Akai, `0x52` Zoom.
- **3-Byte Extended IDs (`0x00 <b1> <b2>`):** Modern allocations — e.g., `0x00 0x20 0x33` Access Music, `0x00 0x20 0x3C` Elektron, `0x00 0x20 0x32` Behringer, `0x00 0x20 0x6B` Arturia, `0x00 0x20 0x29` Focusrite/Novation, `0x00 0x01 0x05` Moog, `0x00 0x21 0x09` Teenage Engineering, `0x00 0x21 0x1D` Expressive E.
- **Reserved Non-Commercial / Educational ID:** `0x7D` (must NEVER be used in commercial shipping products; useful for internal virtual-synth unit tests).

#### Universal Non-Real-Time (`0x7E`) & Real-Time (`0x7F`) Essential Sub-IDs

| Universal ID | Sub-ID #1 | Sub-ID #2 | Message Name & Exact Wire Format | Editor / Librarian Role |
|---|---|---|---|---|
| `0x7E` (Non-RT) | `0x06` | `0x01` | **Identity Request:** `F0 7E <dev: 7F=all> 06 01 F7` (6 bytes) | Auto-detect connected hardware synth, OS version, and MIDI port pair! |
| `0x7E` (Non-RT) | `0x06` | `0x02` | **Identity Reply (1-byte mfr, 15 B):** `F0 7E <dev> 06 02 <mfr1> <famL> <famH> <modL> <modH> <v1> <v2> <v3> <v4> F7`<br>**Identity Reply (3-byte mfr, 17 B):** `F0 7E <dev> 06 02 00 <m2> <m3> <famL> <famH> <modL> <modH> <v1..v4> F7` | Match Manufacturer + 14-bit Family/Model + 4-byte Version (note: some synths encode version as ASCII like `"1.24"`, others as 4 binary ints — seen in `sysex-util/src/devices/identity.js`). |
| `0x7E` (Non-RT) | `0x7F` | — | **Handshake ACK:** `F0 7E <dev> 7F <pp: 00..7F> F7` | Receiver confirms packet `pp` valid; sender advances to `(pp + 1) & 0x7F`. |
| `0x7E` (Non-RT) | `0x7E` | — | **Handshake NAK:** `F0 7E <dev> 7E <pp> F7` | Checksum/framing error on packet `pp`; sender retransmits `pp`. Mismatched `pp` → abort with `CANCEL`. |
| `0x7E` (Non-RT) | `0x7D` | — | **Handshake CANCEL:** `F0 7E <dev> 7D <pp> F7` | Immediately aborts multi-packet transfer (SDS / File Dump / Handshake Bulk). |
| `0x7E` (Non-RT) | `0x7C` | — | **Handshake WAIT:** `F0 7E <dev> 7C <pp> F7` | Receiver pauses sender (e.g., writing flash/EEPROM); sender waits for subsequent `ACK` or `CANCEL`. |
| `0x7E` (Non-RT) | `0x7B` | — | **Handshake EOF:** `F0 7E <dev> 7B <pp> F7` | End-of-file marker for MIDI File Dump (`0x07`) / closed-loop bulk transfers. |
| `0x7E` (Non-RT) | `0x01..0x03` | — | **Sample Dump Standard (SDS):** Header (`0x01`), Data Packet (`0x02`, 120 bytes + XOR checksum), Request (`0x03`) | Sampler editors (Akai, E-mu, Ensoniq, Elektron) transferring PCM waveforms. |
| `0x7E` (Non-RT) | `0x0D` | `0x00..0x7F` | **MIDI-CI (M2-101-UM):** Discovery (`0x70`/`0x71`), Profiles (`0x20..0x2F`), Property Exchange (`0x30..0x3F`) | MIDI 2.0 JSON Property Exchange (`PE`) — modern standardized successor to custom synth SysEx! |
| `0x7F` (RT) | `0x04` | `0x01`/`0x02` | **Device Control:** Master Volume (`0x01`, 14-bit LSB/MSB), Master Balance (`0x02`) | Studio master volume control / monitor protection. |
| `0x7F` (RT) | `0x06`/`0x07` | — | **MIDI Machine Control (MMC):** Command (`0x06`), Response (`0x07`) | Hardware sequencer/recorder transport control. |
| `0x7F` (RT) | `0x08` | `0x00..0x09` | **MIDI Tuning Standard (MTS):** Single Note Tuning, Bulk Tuning Dump, Scale/Octave Tuning | Microtonal hardware synth tuning tables. |

### 2.2 Hardware Framing, Checksums & Binary Packing Catalog

Real synthesizers use a remarkably small set of checksum and bit-packing algorithms across decades of hardware. Supporting these declaratively in `blood_dsp_midi.sysex` covers >95% of all hardware synths ever made:

#### Checksum Algorithms

| Checksum Family | Exact Formula (over covered slice `B`) | Verification Identity | Real-World Synthesizers |
|---|---|---|---|
| **Roland / Yamaha / Behringer 7-Bit Two's Complement** | `cs = (128 - (sum(B) & 0x7F)) & 0x7F` (equivalently `(-sum(B)) & 0x7F`) | `(sum(B) + cs) & 0x7F == 0` | **Roland** (JP-8000/8080, JV/XV/JD/Fantom/D-50/MKS: covers `addr + data`), **Yamaha** (DX7, TX81Z, SY, XG, VL70-m, Motif: covers `count + addr + data` or `data`), **Behringer** (JT-4000, DeepMind) |
| **Access Virus 7-Bit Running Sum** | `cs = sum(B) & 0x7F` (TI: `cs2 = (sum(B1) + cs1 + sum(B2)) & 0x7F`) | `sum(B) & 0x7F == cs` | **Access Virus** (A, B, C, TI, TI2, Snow: starts at `[DeviceId]`!), **Waldorf** (Pulse, MicroWave II/XT, Blofeld, Q: simple 7-bit sum over payload) |
| **7-Bit XOR** | `cs = xor(B) & 0x7F` | `(xor(B) & 0x7F) == cs` | **SDS** (Sample Dump Standard), **Korg** (select legacy models), **Casio**, **Kurzweil** |
| **14-Bit Big-Endian Sum** | `s = sum(B) & 0x3FFF; [ (s >> 7) & 0x7F, s & 0x7F ]` | `((hi << 7) \| lo) == (sum(B) & 0x3FFF)` | **Elektron** (Machinedrum, Monomachine, Analog Four/Rytm, Digitakt/Digitone: 14-bit checksum + 14-bit message length!) |
| **CRC-16 / CRC-32 (Packed)** | Standard CRC-16-CCITT or CRC-32 nibblized/7-bit packed | Recomputed CRC matches | Modern USB/SysEx firmware & high-integrity workstation dumps |
| **None** | No checksum byte (e.g., short live parameter edits) | Length + framing only | Virus single param edits (`$6E..$72`), Yamaha param changes (`0x1n`), Moog, Nord |

#### Roland DT1/RQ1 Reference Framing (Verified Against JP-8000 / JP-8080 Spec)
```text
DT1 (Write):   F0 41 <dev:10..1F> 00 06 12 <a1> <a2> <a3> <a4> <data...>       <cs> F7
RQ1 (Request): F0 41 <dev:10..1F> 00 06 11 <a1> <a2> <a3> <a4> <s1> <s2> <s3> <s4> <cs> F7
Checksum:      cs = (128 - (sum(a1..last_data_or_size) & 0x7F)) & 0x7F
Example RQ1:   F0 41 10 00 06 11 00 00 00 00 00 00 00 17 69 F7   (sum=0x17=23 -> (128-23)&7F = 105 = 0x69)
```

#### 7-Bit Binary Packing & Multi-Byte Field Encodings

Because MIDI 1.0 SysEx forbids bit 7 (`0x80..0xFF`) in payload bytes, synths with 8-bit/16-bit internal RAM must encode raw bytes into 7-bit-safe streams:

| Encoding Scheme | Wire Expansion Overhead | Exact Bit Layout | Real-World Synths |
|---|---|---|---|
| **Raw 7-Bit (`U7`)** | 0% (range `0..127`) | `[v & 0x7F]` | Access Virus, Yamaha DX7, Roland 1-byte params |
| **Signed Offset 7-Bit** | 0% (e.g., `-64..+63`) | `[(v + zero_offset) & 0x7F]` (typically `zero_offset = 64`) | Virus detune/pan/filter env, Roland bipolar params |
| **14-Bit Split (`U14`)** | 2 bytes for 14 bits (`0..16383`) | **MSB-first:** `[(v >> 7) & 0x7F, v & 0x7F]`<br>**LSB-first:** `[v & 0x7F, (v >> 7) & 0x7F]` | Yamaha XG, Novation, Waldorf, Elektron lengths/checksums |
| **4-Bit Nibblization** | **+100%** (2 MIDI bytes per 8-bit byte; 4 per 16-bit) | **MSB-first:** `[(b >> 4) & 0x0F, b & 0x0F]`<br>**LSB-first:** `[b & 0x0F, (b >> 4) & 0x0F]` | Roland JP-8000/JV/XV (e.g., 1-byte/2-byte parameters sent as 2 or 4 nibbles), Korg M1/01W, Ensoniq, Oberheim |
| **7-to-8-Bit MSB Bit-Packing (Bit-0-First)** | **+14.3%** (8 MIDI bytes per 7 raw 8-bit bytes) | `out[0] = Σ_{i=0..6} (((raw[i] >> 7) & 1) << i)`<br>`out[1 + i] = raw[i] & 0x7F` (trailing partial group of `k < 7` bytes sends `1 + k` bytes) | **Sequential / Dave Smith** (Prophet '08, Rev2, Prophet-6, OB-6), **Korg** (Triton, Kronos, Minilogue, Prologue — check MSB byte position: leading vs. trailing!) |
| **7-to-8-Bit MSB Bit-Packing (Bit-6-First)** | **+14.3%** (8 MIDI bytes per 7 raw 8-bit bytes) | `out[0] = Σ_{i=0..6} (((raw[i] >> 7) & 1) << (6 - i))`<br>`out[1 + i] = raw[i] & 0x7F` | **Elektron** (Machinedrum, Monomachine, Analog Four/Rytm, Digitakt, Digitone), **Yamaha** (select compressed dumps) |
| **Packed Bitfields** | 0% (multiple params share 1 byte) | `(byte >> shift) & mask` | Yamaha DX7 packed 128-byte VMEM voice bank (packs 155 VCED parameters into 128 bytes via bitfields!) |

### 2.3 Real-Time Byte Interleaving (`0xF8..0xFF`) & Aborted Stream Rules

Per the MIDI 1.0 Specification, a hardware sequencer or DAW may inject **single-byte System Real-Time messages** (`0xF8` Timing Clock, `0xFA` Start, `0xFB` Continue, `0xFC` Stop, `0xFE` Active Sensing, `0xFF` Reset) **at any byte boundary inside an active SysEx stream** without terminating the SysEx message!

```text
Wire stream:   F0 00 20 33 [F8] 01 00 70 40 [FE] 28 63 F7
Parser output:
  1. Real-Time event: 0xF8 (emitted IMMEDIATELY with zero SysEx delay!)
  2. Real-Time event: 0xFE (emitted IMMEDIATELY)
  3. Complete SysEx:  F0 00 20 33 01 00 70 40 28 63 F7
```

Conversely, if **any non-Real-Time status byte (`0x80..0xF6`)** arrives while inside a SysEx buffer (before `0xF7`), the specification dictates:
1. **Implicitly terminate / abort** the incomplete SysEx message (mark truncated/corrupt — never emit as valid unless the dialect explicitly tolerates implicit EOX, which some vintage pre-1985 gear did!).
2. Immediately process the new status byte as the start of a new MIDI message (e.g., a Note On `0x90` or a new `0xF0`).
3. Stray `0xF7` outside an active SysEx state MUST be silently discarded.

### 2.4 DIN-MIDI 31.25 kbps Pacing Physics & The USB-MIDI 3-Byte Alignment Bug

#### Why Unpaced Bulk Dumps Corrupt Real Hardware
Classic 5-pin DIN MIDI is an asynchronous serial UART running at **31,250 baud**, 8N1 (**10 wire bits per byte**: 1 start bit + 8 data bits + 1 stop bit):

$$\text{Wire Throughput} = \frac{31{,}250\text{ bits/s}}{10\text{ bits/byte}} = \mathbf{3{,}125\text{ bytes/sec}} = \mathbf{0.32\text{ ms/byte}}$$

- A single Access Virus C patch (`267` bytes) takes **85.4 ms** on DIN MIDI; a Virus TI patch (`524` bytes) takes **167.7 ms**; a full 128-patch Virus TI bank (`67,072` bytes) takes **21.46 seconds** of wire time *before* accounting for synth flash-write pauses!
- Modern USB-to-MIDI interfaces burst packets over USB Full-Speed (12 Mbps) into small internal UART FIFOs (often 64–512 bytes), and vintage synth microcontrollers (Motorola 68000, Hitachi H8, Motorola DSP56300) frequently disable interrupts while committing a received patch to battery-backed SRAM or Flash EEPROM (requiring **20–500 ms inter-message pauses** — e.g., Behringer JT-4000's `500 ms` pause in `sysex-util/src/devices/jt4000.js`, Access Virus's ~`20–40 ms` inter-patch pause in `Access Virus Editor PREFS.txt`).
- **Consequence:** Dumping a 67 KB bank with a single unpaced OS MIDI write overflows either the USB-MIDI interface buffer or the synth's UART RX ring, silently dropping bytes and failing checksums (or corrupting patch memory on synths without checksums).

#### The Infamous CoreMIDI / USB-MIDI 3-Byte Packet Alignment Bug
USB-MIDI 1.0 Class Specification (`USB Device Class Definition for MIDI Devices 1.0`) packs SysEx bytes into **4-byte USB-MIDI Event Packets** (`[Cable|CIN, b0, b1, b2]`):
- `CIN 0x4`: SysEx starts or continues (**3 bytes**: `b0, b1, b2`)
- `CIN 0x5`: Single-byte System Common or SysEx ends with **1 byte** (`b0, 0, 0`)
- `CIN 0x6`: SysEx ends with **2 bytes** (`b0, b1, 0`)
- `CIN 0x7`: SysEx ends with **3 bytes** (`b0, b1, b2`)

If a plugin splits a large SysEx message into arbitrary-sized chunks for paced transmission — **especially power-of-two chunks like `256` bytes (`256 % 3 == 1`)** — OS MIDI drivers (historically observed in macOS CoreMIDI's `MIDISend` / `MIDISendEventList` UMP translation and JUCE 8's CoreMIDI bridge) flush the leftover 1 or 2 trailing bytes as malformed single-byte `CIN 0xF` packets, causing hardware synths to drop every 256th byte or abort the SysEx stream!
- **Ironclad Blood DSP Rule:** Any mid-message SysEx chunk boundary MUST be a **multiple of 6 bytes** (simultaneously aligned to USB-MIDI 1.0's 3-byte packets AND MIDI 2.0 UMP SysEx7's 6-byte packets — e.g., **48, 120, 240, or 252 bytes**, NEVER 256 bytes!).

---

## 3. MIDI 2.0 UMP SysEx7, SysEx8 & Mixed Data Set (`M2-104-UM` v1.1.2)

Verified directly against MIDI Association **M2-104-UM** (*Universal MIDI Packet Format and MIDI 2.0 Protocol*) and Apple's macOS SDK header `CoreMIDI/MIDIMessages.h` (`MIDIMessageType`, `MIDISysExStatus`, `MIDI1UPSysEx`, `MIDIUniversalMessage.data128`).

### 3.1 UMP SysEx7 (`MT = 0x3`, 64-bit / Two 32-bit Words)

SysEx7 carries traditional 7-bit MIDI 1.0 SysEx payloads inside fixed 64-bit UMP packets. **Crucially, the framing bytes `0xF0` and `0xF7` are NEVER stored inside SysEx7 payload bytes** — packet framing is carried exclusively by the 4-bit `Status` nibble!

```text
Word 0: [31..28: MT=0x3] [27..24: Group 0..15] [23..20: Status] [19..16: NumBytes 0..6] [15..8: Byte 0] [7..0: Byte 1]
Word 1: [31..24: Byte 2] [23..16: Byte 3]      [15..8: Byte 4]  [7..0: Byte 5]
```

| Status Nibble | CoreMIDI Constant (`MIDIMessages.h`) | Meaning & Valid `NumBytes` |
|---|---|---|
| **`0x0`** | `kMIDISysExStatusComplete` | Complete SysEx7 message in 1 UMP (`NumBytes = 0..6`; `0` represents empty `F0 F7`). |
| **`0x1`** | `kMIDISysExStatusStart` | First packet of a multi-packet SysEx7 (`NumBytes = 0..6`, typically `6`). |
| **`0x2`** | `kMIDISysExStatusContinue` | Intermediate packet (`NumBytes = 0..6`, typically `6`). |
| **`0x3`** | `kMIDISysExStatusEnd` | Final packet terminating the SysEx7 message (`NumBytes = 0..6`). |

- Unused byte slots after `NumBytes` MUST be zero-padded (`0x00`).
- Every payload byte MUST have bit 7 clear (`0x00..0x7F`).
- **UMP ↔ MIDI 1.0 Translation Rules (`M2-104-UM` Appendix D):**
  - **MIDI 1.0 → SysEx7:** Strip `0xF0` and `0xF7`, slice payload into 6-byte packets (`Complete` if `len <= 6`, else `Start` → `Continue`* → `End`). Any interleaved Real-Time bytes (`0xF8..0xFF`) are emitted immediately as standalone 32-bit `MT=0x1` System Real-Time UMPs **between** SysEx7 packets (legal in UMP!).
  - **SysEx7 → MIDI 1.0:** On `Complete` (`0x0`), emit `0xF0`, `NumBytes` bytes, `0xF7`. On `Start` (`0x1`), emit `0xF0` + bytes; on `Continue` (`0x2`), emit bytes; on `End` (`0x3`), emit bytes + `0xF7`. Note: A receiver tracks one active SysEx7 reassembly buffer **per UMP Group (`0..15`)** — allowing 16 independent SysEx7 streams across 16 groups simultaneously!

### 3.2 UMP SysEx8 (`MT = 0x5`, 128-bit / Four 32-bit Words)

SysEx8 solves MIDI 1.0 SysEx's 40-year-old 7-bit restriction and single-stream blocking: it transmits **full 8-bit clean binary payloads (`0x00..0xFF`)** with **zero bit-packing overhead** and multiplexes up to **256 concurrent streams per UMP Group** via a mandatory 1-byte **`Stream ID`**.

Verified directly against Apple's `CoreMIDI/MIDIMessages.h:721-726` (`MIDIUniversalMessage.data128.sysex8`) and `M2-104-UM` §4.4.1:

```text
Word 0: [31..28: MT=0x5] [27..24: Group 0..15] [23..20: Status 0..3] [19..16: NumBytes 1..14] [15..8: Stream ID] [7..0: Data 0]
Word 1: [31..24: Data 1] [23..16: Data 2]      [15..8: Data 3]      [7..0: Data 4]
Word 2: [31..24: Data 5] [23..16: Data 6]      [15..8: Data 7]      [7..0: Data 8]
Word 3: [31..24: Data 9] [23..16: Data 10]     [15..8: Data 11]     [7..0: Data 12]
```

- **Status Nibbles (Identical to SysEx7!):** `0x0` = Complete, `0x1` = Start, `0x2` = Continue, `0x3` = End (verified in `MIDIMessages.h:98-102`).
- **`NumBytes` Trap to Never Get Wrong:** `NumBytes` ranges from **`1..14`** and **INCLUDES the 1-byte `Stream ID`**! Therefore:
  - `NumBytes == 0` is **invalid**.
  - Actual 8-bit payload bytes carried in the packet = **`NumBytes - 1`** (**`0..13` bytes** per 128-bit UMP!).
  - Unused trailing payload bytes MUST be `0x00`.
- **Stream ID Multiplexing:** An endpoint advertises its `maxSysEx8Streams` capability in UMP Function Block Discovery (`MIDIUMPFunctionBlock.maxSysEx8Streams`). A hardware editor can simultaneously stream a 1.9 MB bank backup on `Stream ID = 1` while sending real-time parameter edits or MIDI-CI Property Exchange JSON on `Stream ID = 2` with zero interleaving corruption!
- **SysEx8 → MIDI 1.0 Rule:** Because SysEx8 payloads contain arbitrary 8-bit bytes and have no MIDI 1.0 wire equivalent, **SysEx8 messages are NOT translated to MIDI 1.0** (they are dropped when bridging to a MIDI 1.0 DIN/USB-MIDI 1.0 port).

### 3.3 Mixed Data Set (`MDS`, `MT = 0x5`, Status `0x8` & `0x9`, 128-bit)

Defined in `M2-104-UM` §4.4.2 and `CoreMIDI/MIDIMessages.h:105-106,728-732`, **Mixed Data Set (MDS)** transfers massive structured non-MIDI payloads (firmware images, sample archives, XML/JSON patch bundles) in up to `65,535` chunks of up to `65,535` bytes each (~4 GB theoretical max), multiplexed across **16 concurrent `MDS ID`s (`0..15`)** per UMP Group:

```text
--- Status 0x8: Mixed Data Set Header (128-bit) ---
Word 0: [31..28: MT=0x5] [27..24: Group] [23..20: Status=0x8] [19..16: MDS ID 0..15] [15..0: Number of Valid Bytes in this chunk]
Word 1: [31..16: Number of Chunks in MDS (1..65535)]          [15..0: Number of This Chunk (1..65535)]
Word 2: [31..16: Manufacturer ID (16-bit)]                    [15..0: Device ID (0xFFFF = broadcast)]
Word 3: [31..16: Sub ID #1]                                   [15..0: Sub ID #2]

--- Status 0x9: Mixed Data Set Payload (128-bit, repeated until Number of Valid Bytes met) ---
Word 0: [31..28: MT=0x5] [27..24: Group] [23..20: Status=0x9] [19..16: MDS ID 0..15] [15..8: Data 0]  [7..0: Data 1]
Word 1: [31..24: Data 2] [23..16: Data 3] [15..8: Data 4]     [7..0: Data 5]
Word 2: [31..24: Data 6] [23..16: Data 7] [15..8: Data 8]     [7..0: Data 9]
Word 3: [31..24: Data 10][23..16: Data 11][15..8: Data 12]    [7..0: Data 13]        (14 binary bytes/packet!)
```

- **Efficiency Comparison (100 KB binary patch bank):**
  - MIDI 1.0 4-bit nibblized: **200 KB** wire bytes (`64.0 s` on DIN MIDI).
  - MIDI 1.0 7-to-8-bit MSB packed: **114.3 KB** wire bytes (`36.6 s` on DIN MIDI).
  - MIDI 2.0 UMP SysEx8: **100 KB** raw payload in `7,693` UMPs (`123 KB` total wire frames, `<15 ms` over USB-MIDI 2.0).
  - MIDI 2.0 UMP MDS: **100 KB** raw payload in `7,143` payload UMPs (`14` bytes/UMP = **87.5% framing efficiency**!).

---

## 4. Plugin Format SysEx Reality & DAW Bottlenecks

### 4.1 Exact SysEx APIs Across All Five Target Plugin / Web Formats

| Format | Host → Plugin SysEx API | Plugin → Host SysEx API | MIDI 2.0 UMP SysEx Support | Hard Buffer / Lifetime Traps |
|---|---|---|---|---|
| **CLAP `1.2.11`** (`include/clap/events.h`) | `CLAP_EVENT_MIDI_SYSEX` (`type = 11`): `clap_event_midi_sysex_t { header, uint16_t port_index, const uint8_t *buffer, uint32_t size }` | `out_events->try_push(out_events, &sysex_ev.header)` on audio `process()` | **`CLAP_EVENT_MIDI2`** (`clap_event_midi2_t { header, port_index, uint32_t data[4] }`). Note: CLAP spec explicitly recommends `CLAP_EVENT_MIDI_SYSEX` over multi-packet `MIDI2` for MIDI 1.0 SysEx efficiency! | **`buffer` pointer is ONLY valid during the current `process()` call (RX) or inside `try_push()` (TX)!** Plugin MUST copy bytes out to a ring buffer; never stash the pointer. |
| **VST3 `3.8.1`** (`ivstevents.h`) | `ProcessData::inputEvents` → `Event::kDataEvent` (`type = 2`) with `DataEvent { uint32 size, uint32 type = kMidiSysEx (0), const uint8* bytes }` | `ProcessData::outputEvents->addEvent(ev)` with `Event::kDataEvent` / `DataEvent::kMidiSysEx` | No native UMP SysEx8/MDS event in `IEventList` (VST3 3.8.0's `IMidiMapping2` maps MIDI 2.0 controllers, not raw SysEx8). | Many VST3 hosts allocate tiny fixed `outputEvents` SysEx pools or drop `kDataEvent` on output completely; `bytes` pointer must stay valid until `process()` returns. |
| **AUv2 (`macOS 26.2`)** (`MusicDevice.h`, `AudioUnitProperties.h`) | `kMusicDeviceSysExSelect` (`0x0102`) → `MusicDeviceSysExProc(self, const UInt8* inData, UInt32 inLength)` **OR** `kMusicDeviceMIDIEventListSelect` (`0x0107`) delivering UMP `MIDIEventList` | `kAudioUnitProperty_MIDIOutputCallbackInfo` (`47`, `CFArrayRef` of output names) + `kAudioUnitProperty_MIDIOutputCallback` (`AUMIDIOutputCallbackStruct`, `MIDIPacketList`) **OR** `kAudioUnitProperty_MIDIOutputEventListCallback` (UMP `MIDIEventList`) | **Full Native UMP!** `MusicDeviceMIDIEventList` + `kAudioUnitProperty_AudioUnitMIDIProtocol` (`kMIDIProtocol_2_0`) delivers SysEx7/SysEx8/MDS natively. | **Major AU Trap:** `MusicDeviceSysEx` has **NO `inOffsetSampleFrame` parameter** (unlike `MusicDeviceMIDIEvent`)! Furthermore, Logic Pro only honors `MIDIOutputCallback` reliably on **`aumi`** (MIDI FX) — **NOT** on `aumu` instruments or `aufx` effects! |
| **AUv3 (`macOS 26.2`)** (`AUAudioUnitImplementation.h`) | `AURenderEventMIDISysEx` (`type = 9`) via `AUMIDIEvent` (`length` bytes inline) **OR** `AURenderEventMIDIEventList` (`type = 10`) | `MIDIOutputEventBlock` (`AURenderEventMIDISysEx` bridged to v2 `MIDIOutputCallback`) **OR** `MIDIOutputEventListBlock` (UMP) | **Full Native UMP** via `AURenderEventMIDIEventList` + `MIDIOutputEventListBlock`. | Out-of-process AUv3 `.appex` sandboxing restricts direct USB/filesystem access unless properly entitled (CoreMIDI XPC client works when `com.apple.security.network.client` / CoreMIDI access is granted by host/OS). |
| **LV2 `1.18.10`** (`lv2/midi/midi.h`, `resize-port.h`) | `atom:AtomPort` (`atom:Sequence`) carrying `midi:MidiEvent` atoms (raw bytes incl. `F0..F7`) | Output `atom:AtomPort` (`atom:Sequence`) with `midi:MidiEvent` atoms | Legacy MIDI 1.0 bytes in `midi:MidiEvent` (UMP LV2 extension remains experimental / not widely adopted). | **The `rsz:minimumSize` Bulk-Dump Trap!** Hosts allocate a fixed-size `LV2_Atom_Sequence` buffer per cycle (e.g., `ShowMIDI.lv2/dsp.ttl` declares `rsz:minimumSize 8192`). A single 33 KB–67 KB bank dump **cannot fit** inside an 8 KB atom buffer and is silently dropped or truncated unless chunked across multiple audio cycles or routed out-of-band via Direct OS MIDI! |
| **WebMIDI / WAM 2.0** (W3C Web MIDI API) | `MIDIInput.onmidimessage` (`Uint8Array` with `F0..F7`) / WAM2 `WamEvent` type `'wam-sysex'` | `MIDIOutput.send(bytes, timestamp)` / WAM2 `'wam-sysex'` | **MIDI 1.0 SysEx only** (Web MIDI 2.0 / UMP is still in W3C Audio WG discussion; not shipped in browsers). | **Permission & Browser Reality:** Requires HTTPS/`localhost` + `navigator.requestMIDIAccess({ sysex: true })`. Chrome 124+ prompts for *all* WebMIDI and shows an elevated SysEx warning; Firefox (108+) enforces strict site permissions; **Safari (macOS & all iOS/iPadOS browsers) does NOT implement WebMIDI at all** (WebKit fingerprinting refusal). |

### 4.2 Real-World DAW SysEx Routing Matrix (Why Host-Routed SysEx Fails Hardware Editors)

Even when a plugin implements CLAP, VST3, AU, and LV2 SysEx APIs perfectly, **real DAWs break host-routed SysEx in incompatible ways**:

| DAW | Host Track SysEx Pass-Through (RX & TX) | VST3 `kDataEvent` / AU MIDI Out / CLAP SysEx Reality | Practical Verdict for Hardware Editors |
|---|---|---|---|
| **Ableton Live (11/12)** | **Stripped on native MIDI tracks!** | Native Live MIDI tracks **drop raw SysEx** both inbound and outbound; VST3/AU tracks cannot send bulk dumps to external hardware ports (only Max for Live `midiin`/`midiout` or direct OS MIDI works). | **Host SysEx unusable.** Direct OS MIDI port inside the plugin is **100% mandatory**! |
| **Logic Pro (10/11)** | AU-only (no VST3/CLAP) | AU `aumu` instruments receive `MusicDeviceSysEx` from Environment/External tracks, **but Logic ignores `MIDIOutputCallback` from `aumu` instruments** (only `aumi` MIDI FX outputs MIDI to the instrument downstream — and `aumi` cannot sit alone on a track without a dummy instrument!). | **Direct CoreMIDI inside `aumu`** (AURA Plugins' exact architecture!) is the only ergonomic single-track workflow in Logic Pro. |
| **Cubase / Nuendo (12–14)** | Supported (with MIDI Filter prefs!) | **Default Preferences trap:** Cubase ships with *"MIDI Filter → Record/Thru: SysEx"* **checked (filtered out!)** by default on many installs! VST3 `DataEvent::kMidiSysEx` works when enabled, but bulk pacing is host-unaware. | Direct OS MIDI bypasses Cubase's default SysEx filter and guarantees DIN pacing. |
| **FL Studio** | Partial / Limited | MIDI Out / VST3 SysEx output support is historically limited/inconsistent across wrappers; large bulk dumps stall or drop. | Direct OS MIDI is essential for reliable bidirectional patch sync. |
| **Bitwig Studio (5.x)** | Good (CLAP + VST3) | Strong CLAP `CLAP_EVENT_MIDI_SYSEX` support and Hardware Instrument device, though bulk dumps over audio-block event queues still lack hardware-specific DIN-MIDI pacing and dedicated librarian out-of-band ports. | Host CLAP SysEx works for live param edits; Direct OS MIDI still superior for bulk banks & standalone sync. |
| **REAPER (7.x)** | **Best-in-class** (CLAP, VST3, AU, LV2) | Transparently passes SysEx through CLAP, VST3, AU, and LV2 tracks and supports recording SysEx clips, but still has no hardware UART pacing awareness for vintage DIN interfaces. | Works with both Host-Routed and Direct OS MIDI (user-selectable!). |
| **Studio One / Pro Tools** | Mixed / Restricted | Studio One filters SysEx unless explicitly enabled per device; Pro Tools (AAX) routes SysEx primarily via dedicated MIDI tracks rather than arbitrary instrument plugin outputs. | Direct OS MIDI guarantees uniform behavior across all hosts. |

> **Decisive Architectural Conclusion:** Blood DSP MUST treat **both** transports as first-class citizens:
> 1. **Direct OS MIDI Port Transport** (`service MidiHardware`, off the RT audio thread) — the **primary** transport for Aura-class hardware editors, bulk librarians, device identity probing, and DIN-paced dumps (works identically in Ableton, Logic, Cubase, FL Studio, Reaper, Bitwig, and Standalone!).
> 2. **Host-Routed Plugin SysEx** (`CLAP_EVENT_MIDI_SYSEX` / VST3 `kMidiSysEx` / AU `MusicDeviceSysEx` / LV2 `midi:MidiEvent` / WAM2 `wam-sysex`) — opt-in secondary transport (disabled by default for hardware-editor mode just like AURA's `mididawse:false`, enabled by default for software synths like Dexed/Osirus/OsTIrus that *receive* `.syx` automation from DAW tracks!).

---

## 5. Cross-Platform OS Direct-MIDI Port Transport Stack

Because Blood DSP's `MidiHardware` transport runs **strictly off the real-time audio thread** (on a dedicated MIDI I/O worker thread / OS callback bridged via wait-free SPSC queues), it can call native OS MIDI APIs cleanly through a small quarantined C/Obj-C shim (`shims/midi_hw/`) — keeping the pure Blood logic (`blood_dsp_hw`) 100% OS-agnostic and statically mockable!

| Platform | Legacy MIDI 1.0 API (Fallback) | Modern MIDI 2.0 UMP API (Preferred) | Multi-Client Port Sharing (DAW + Editor Simultaneously!) | SysEx Chunking & Pacing Reality |
|---|---|---|---|---|
| **macOS (`>= 14.4`, Blood `0.0.25` floor)** | `CoreMIDI`: `MIDIClientCreate`, `MIDIInputPortCreate`, `MIDIOutputPortCreate`, `MIDISend` | **`CoreMIDI` UMP (macOS 11+ / 14+):** `MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)`, `MIDISendEventList`, **`MIDISendUMPSysex` & `MIDISendUMPSysex8` (macOS 14.0+!)**, virtual `MIDISourceCreateWithProtocol` / `MIDIDestinationCreateWithProtocol` | **Native multi-client since macOS 10.0!** DAW and plugin can open the same hardware MIDI port concurrently with zero conflicts. | **Critical:** Never chunk `MIDISend` / `MIDISendEventList` at 256 bytes! Align all SysEx7 chunks to **multiples of 6 bytes** (e.g., `240` or `252` B) so USB-MIDI 3-byte packets never misalign. Subscribe to `MIDINotifyBlock` (`kMIDIMsgObjectAdded`/`Removed`) for USB hot-plug! |
| **Windows (Win10 / Win11)** | **WinMM:** `midiInOpen` / `midiOutOpen`, `midiInAddBuffer` (ring of pre-prepared `MIDIHDR` buffers!), `midiOutPrepareHeader` + `midiOutLongMsg` | **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2` C++/WinRT SDK, Win11 24H2+):** Native UMP endpoints (`SysEx7`, `SysEx8`, `MDS`), MIDI-CI, auto-translation of legacy WinMM apps | **Historically single-client on WinMM!** (Opening a synth port in the DAW blocked the plugin!) **Solved by Windows MIDI Services** (multi-client by default, even for WinMM apps!). On older Win10 without Windows MIDI Services, document the single-client rule (disable port in DAW MIDI prefs so plugin owns it, or route DAW notes via plugin track). | WinMM requires maintaining a pool (e.g., 8–16) of pre-allocated `MIDIHDR` buffers on RX (`MIM_LONGDATA` callback — never call `midiInAddBuffer` directly inside `midiInProc` without queueing to a worker thread to avoid deadlocks!). |
| **Linux** | **ALSA Sequencer (`libasound`):** `snd_seq_open`, `snd_seq_ev_set_sysex` (`SND_SEQ_EVENT_SYSEX`), or RawMIDI `/dev/snd/midi*` | **ALSA UMP Sequencer (`snd_seq_ump_event_t`, kernel `>= 6.5` / `alsa-lib >= 1.2.10`) + PipeWire UMP (`pw-midi`):** Native UMP client ports & automatic MIDI 1.0 ↔ UMP bridging | **Native multi-client** via ALSA Sequencer and PipeWire MIDI graph! (RawMIDI is exclusive — always prefer ALSA Sequencer / PipeWire over RawMIDI!) | ALSA Seq splits SysEx larger than output pool size (default ~16 KB); set `snd_seq_set_output_buffer_size` and pace chunks on multiples of 6 bytes. |
| **Web (Browser / WASM)** | **W3C Web MIDI API:** `navigator.requestMIDIAccess({ sysex: true })`, `MIDIInput.onmidimessage`, `MIDIOutput.send(bytes, timestamp)` | Not yet standardized in browsers (MIDI 1.0 SysEx only; bridge via JS host glue documented in [06-web-audio-and-wasm.md](./06-web-audio-and-wasm.md)) | Multi-tab/multi-app depends on underlying OS stack (works on macOS/Linux/Win11 MIDI Services; single-client on legacy Win10). | Must handle `NotAllowedError` gracefully; Safari/iOS unsupported (show clear UI notice + offer `.syx`/`.mid` file import/export offline fallback!). `output.send(bytes, futureTimestamp)` enables clean pacing as verified in `sysex-util/src/app.js`. |

### Persistent Hardware Port Identity Across USB Re-Plugs
Never persist hardware MIDI port bindings by integer index (`port 0`, `port 1`) — indexes shift every time a USB hub enumerates! Persist a **3-tier port fingerprint** in DAW plugin state:
1. **OS Unique Endpoint ID** (`kMIDIPropertyUniqueID` on macOS, Windows MIDI Services Endpoint Device ID, ALSA client+port name).
2. **Normalized Endpoint Name + Manufacturer/Model** (fallback when the user moves the USB cable to a different port or opens the project on another machine, e.g., Mac ↔ Windows!).
3. **Optional Universal Identity Signature** (`Manufacturer + Family + Model + Device ID`) for automatic one-click re-binding if the user swaps their MIDI interface (e.g., iConnectivity → MOTU)!

---

## 6. Blood DSP Hardware-Editor & SysEx Architecture (`blood_dsp_midi.sysex` + `blood_dsp_hw`)

### 6.1 Package Placement & Threading Topology

Building directly on the workspace architecture in [00-blood-dsp-master-plan.md](../plans/00-blood-dsp-master-plan.md) and `blood_dsp_midi` in [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), SysEx and Hardware-Editor capabilities split cleanly along Blood's `caps: []` boundary:

- **`packages/blood_dsp_midi`** (`caps: []`, pure & RT-safe):
  - `blood_dsp_midi.sysex`: Zero-alloc MIDI 1.0 SysEx stream parser (with Real-Time `0xF8..0xFF` interleaving), UMP `SysEx7`/`SysEx8`/`MDS` packetizer & reassembler, checksums (`Sum7Bit`, `Roland7Bit`, `Xor7Bit`, `Sum14Be`), 4-bit nibblizer, 7-to-8-bit MSB bit-packer (both bit orders), Universal Identity & Handshake codecs, and `.syx`/`.mid` (SMF) SysEx parser/writer.
- **`packages/blood_dsp_hw`** (`caps: []`, pure WASM-clean logic parameterized over `service MidiHardware` + `pkg/fuzzy` `caps: []`):
  - Declarative `SysExParamBinding` / `DeviceProfile` engine (bidirectional `Param ↔ SysEx`, OS version migrations, unknown-byte base preservation, destructive-message `SafeMode` tags).
  - Smart TX Scheduler (DIN/USB token-bucket pacer, 6-byte chunk alignment, 30–60 Hz parameter-drag coalescer with guaranteed final flush).
  - Hardware-Feedback Echo Suppressor (source tagging + per-parameter TX shadow window).
  - Async Bulk Dump & Handshake State Machine (Request/Receive/Send/ACK-NAK-WAIT-CANCEL, timeouts, retries, progress events pushed over `SpscU64Ring` + platform wake callback).
  - In-Memory Librarian Core (`pkg/fuzzy` search + virtual category banks + Compare / Init / `ParamScope` Section Presets / Safe Randomizer / Patch Morph) and Total Recall Manager (DAW state serialization + safe opt-in hardware sync policy).
- **`packages/blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`, optional off-RT desktop storage package):
  - Persistent SQLite WAL cache (`pkg/bsqlite`) + live `.syx`/`.mid` folder auto-reindexer (`pkg/watch`), cleanly isolated from `blood_dsp_hw` so `blood_dsp_hw` stays strictly `caps: []` and compiles cleanly to `wasm32-unknown`.
- **`shims/midi_hw/`** + **`packages/blood_dsp_cabi`** (FFI quarantine):
  - Implements `layer MidiHardware.Live` over CoreMIDI (`mac_midi_hw.m`), WinMM / Windows MIDI Services (`win_midi_hw.cpp`), ALSA Seq/UMP (`linux_midi_hw.c`), and WebMIDI (`web_midi_hw.js`).

```mermaid
flowchart LR
    subgraph Audio["RT Audio Thread — needs {} (Zero MidiHardware/Fs) + @budget(0 alloc)"]
        HostIn["Host MIDI + Automation\n(CLAP/VST3/AU/LV2)"]
        Proc["AudioProcessor\n• Optional 2->2 HW Audio Bridge\n• Hardware MIDI Clock (0xF8) Gen\n• Optional Host SysEx Mirror\n• PDC Latency Reporting"]
        HostIn --> Proc
    end

    subgraph Shared["Lock-Free Shared Bridge (SpscU64Ring + Dirty-Bitmask ParamStore)"]
        ParamStore["ParamStore (Atomics)\nSource-Tagged Changes"]
        RtToHw["RT -> HW Ring\n(Notes, CCs, Automation, Clock)"]
        HwToRt["HW -> RT Ring\n(Opt-in HW Notes/CCs/Sync)"]
        UiQueue["SpscU64Ring + Platform Wake\n(Dump Progress, Identity, Activity LEDs)"]
    end

    subgraph HwWorker["Dedicated Hardware MIDI Worker Thread — needs { MidiHardware, Clock }"]
        Coalesce["Drag Coalescer (30–60 Hz)\nLatest-Value-Wins + Final Flush"]
        Echo["Echo-Loop Suppressor\nShadow Table + Window (ms)"]
        Pacer["DIN / USB TX Pacer\n3,125 B/s + Inter-Msg Delay\n+ 6-Byte Chunk Alignment"]
        BulkFSM["Async Bulk & Handshake FSM\nRQ1/DT1, ACK/NAK/WAIT/Timeout"]
        Codec["blood_dsp_midi.sysex\nCodec + Checksums + 7-to-8 Pack"]
        Svc["service MidiHardware\nLive (CoreMIDI/WinMIDI/ALSA/Web)\nor FakeSynth (Unit Tests!)"]

        Coalesce --> Codec
        BulkFSM --> Codec
        Codec --> Pacer --> Svc
        Svc --> Codec --> Echo
        Svc --> BulkFSM
    end

    subgraph UI["Main / UI Thread — Librarian & Editor"]
        Editor["blood_dsp_ui Editor\nKnobs, Patch Browser, Sync Bar"]
        Lib["blood_dsp_hw_librarian (Desktop Off-RT)\npkg/bsqlite (WAL) + pkg/watch (.syx/.mid)\n+ pkg/fuzzy (caps: [])"]
        Recall["Total Recall Controller\nSafe Opt-In Sync on Load"]
        Editor <--> Lib
        Editor <--> Recall
    end

    Proc <--> ParamStore
    Proc --> RtToHw --> Coalesce
    Echo --> ParamStore
    Echo --> HwToRt --> Proc
    BulkFSM --> UiQueue --> Editor
    Editor --> ParamStore
    Editor --> BulkFSM
```

### 6.2 Empirically Verified Blood `0.0.25` Core APIs (`blood_dsp_midi.sysex` & `blood_dsp_hw`)

All Blood `0.0.25` declarations below adhere strictly to verified `0.0.25` language rules (**no `dyn Trait`**, **no associated types**, **no `as` casts**, **`needs {}`** on RT code, **`needs { MidiHardware }`** on hardware I/O code, `defer` linear resource cleanup) and were **compile- and test-verified (`3/3` tests passing)** on local `/Users/helge/.blood/bin/blood` (`0.0.25`):

```blood
namespace blood_dsp_midi.sysex

@derive(Copy, Eq, Show)
pub enum ChecksumKind {
    None,
    Sum7Bit,       // Access Virus / Waldorf: sum(slice) & 0x7F
    Roland7Bit,    // Roland / Yamaha / Behringer: (128 - (sum & 0x7F)) & 0x7F
    Xor7Bit,       // SDS / Korg: xor(slice) & 0x7F
}

@derive(Copy, Eq, Show)
pub enum FieldEncoding {
    U7,
    SignedOffset7 { zero: u8 },           // e.g. zero = 64 -> -64..+63
    U14MsbFirst,                          // [msb7, lsb7]
    U14LsbFirst,                          // [lsb7, msb7]
    NibbleMsbFirst { count: u8 },         // Roland/Korg 4-bit nibbles (2 or 4 bytes)
    BitField7 { shift: u8, mask: u8 },    // Packed bitfield (e.g., DX7 VMEM)
}

@derive(Copy, Eq, Show)
pub struct SysExParamBinding {
    pub param_id: u32,       // Blood DSP ParamID (< 0x8000_0000)
    pub page: u8,            // e.g., Virus $70/$71/$6E/$6F or Roland area byte
    pub address: u32,        // 1-byte param index or packed 4-byte Roland DT1 address
    pub dump_offset: u16,    // Byte offset inside Single/Edit dump payload
    pub encoding: FieldEncoding,
    pub min_raw: i32,
    pub max_raw: i32,
    pub is_destructive: bool, // Triggers SafeMode confirmation (e.g., flash/firmware write)
}

/// Pure, zero-allocation (`needs {}`) checksum calculation.
pub fn compute_checksum(kind: ChecksumKind, data: [u8]) -> u8 {
    match kind {
        .None => 0u8,
        .Sum7Bit => {
            let sum: u32 = 0u32
            let i: u64 = 0u64
            while i < data.len { sum = sum + data[i].to_u32(); i = i + 1u64 }
            (sum & 0x7Fu32).to_u8()
        }
        .Roland7Bit => {
            let sum: u32 = 0u32
            let i: u64 = 0u64
            while i < data.len { sum = sum + data[i].to_u32(); i = i + 1u64 }
            ((128u32 - (sum & 0x7Fu32)) & 0x7Fu32).to_u8()
        }
        .Xor7Bit => {
            let acc: u8 = 0u8
            let i: u64 = 0u64
            while i < data.len { acc = acc ^ data[i]; i = i + 1u64 }
            acc & 0x7Fu8
        }
    }
}

/// Pure 7-to-8-bit MSB bit-packing (`msb_bit0_first`: true = Sequential/Korg, false = Elektron).
pub fn pack_7to8_block(raw: [u8], msb_bit0_first: bool, mut out: [u8]) -> u64 {
    let n = if raw.len < 7u64 { raw.len } else { 7u64 }
    if n == 0u64 || out.len < n + 1u64 { return 0u64 }
    let msb: u8 = 0u8
    let i: u64 = 0u64
    while i < n {
        let b = raw[i]
        if (b & 0x80u8) != 0u8 {
            let shift = if msb_bit0_first { i.to_u8() } else { (6u64 - i).to_u8() }
            msb = msb | (1u8 << shift)
        }
        out[i + 1u64] = b & 0x7Fu8
        i = i + 1u64
    }
    out[0u64] = msb
    n + 1u64
}
```

#### Statically Mockable `service MidiHardware` (Zero Physical Hardware Needed for CI!)

Because `MidiHardware` is a typed Blood `service` (NOT an uncontrolled global singleton like `RtMidi` in C++), **(a)** `AudioProcessor.process()` (`needs {}`) is **statically prevented by the compiler** from ever touching OS MIDI I/O, and **(b)** editor authors can write deterministic end-to-end tests against a virtual hardware synth `layer` in `blood test`:

```blood
namespace blood_dsp_hw

@derive(Copy, Eq, Show)
pub enum MidiHwError { PortDisconnected, Timeout, InvalidSysEx, ChecksumMismatch }

@derive(Copy, Eq, Show)
pub struct MidiPortId { pub id: u64 }

/// Typed capability service for Direct OS MIDI Port I/O (strictly off audio thread!).
pub service MidiHardware {
    fn send_sysex(port: MidiPortId, payload: [u8]) -> () fails { MidiHwError }
    fn poll_rx(port: MidiPortId) -> Option<Vec<u8>> fails { MidiHwError }
}

pub fn probe_device_identity(port: MidiPortId) -> Option<Vec<u8>>
    needs { MidiHardware }
    fails { MidiHwError }
{
    let req: [u8; 6] = [0xF0u8, 0x7Eu8, 0x7Fu8, 0x06u8, 0x01u8, 0xF7u8]
    MidiHardware.send_sysex(port, req)?
    MidiHardware.poll_rx(port)?
}

// Empirically verified on Blood 0.0.25 (`blood test` -> 3/3 passed):
// Provide an in-memory FakeVirus layer to test Identity Probing, Bulk Dumps,
// Coalescing, and Echo Suppression with zero hardware attached!
test "MidiHardware service mockable with virtual synth layer" {
    let synth = make_virtual_virus(0x00u8)
    defer std.sync.Shared.release_mutex(move synth)
    provide { MidiHardware.FakeVirus(synth) } {
        let port = MidiPortId { id: 1u64 }
        let reply = probe_device_identity(port)?
        assert reply.is_some()
        // Send Virus Filter 1 Cutoff (Page A $70, Param 40 = 0x28, Value 99)
        let msg: [u8; 11] = [0xF0u8, 0x00u8, 0x20u8, 0x33u8, 0x01u8, 0x00u8, 0x70u8, 0x40u8, 40u8, 99u8, 0xF7u8]
        MidiHardware.send_sysex(port, msg)?
    }
    let cutoff = std.sync.Shared.with_mutex(synth) { s => s.edit_buf[40u64] }
    assert cutoff == 99u8
}
```

### 6.3 Smart TX Pacing, Parameter-Drag Coalescing & Echo-Loop Suppression

Hardware editors fail in production when a user drags a Filter Cutoff knob at 120 Hz or automates 8 parameters simultaneously while the synth echoes MIDI back through a MIDI Thru box. `blood_dsp_hw` solves all three problems systematically:

#### 1. Configurable Token-Bucket TX Pacer + 6-Byte Chunk Alignment
```blood
@derive(Copy, Eq, Show)
pub struct TxPacingProfile {
    pub bytes_per_sec: u32,          // 3125 for classic DIN-MIDI; 0 = unthrottled USB-MIDI 2.0
    pub min_inter_msg_ms: u16,       // e.g., 20 ms (Virus), 40 ms (JP-8000), 500 ms (JT-4000 bank)
    pub max_chunk_bytes: u16,        // MUST be a multiple of 6 (e.g., 240 or 252; NEVER 256!)
    pub inter_chunk_ms: u16,         // Pacing between 240-byte slices of a single huge SysEx
}
```
- **Priority Queue Separation:** Live musical events (Notes, Pitch Bend, Clock `0xF8`) bypass bulk-dump pacing in a **High-Priority Lane**; live parameter edits sit in a **Coalesced Medium-Priority Lane**; multi-kilobyte bank dumps stream in a **Low-Priority Paced Lane** — so requesting a 128-patch bank never freezes keyboard playability!
- **6-Byte Alignment Enforcement:** A compile-time/constructor invariant rounds `max_chunk_bytes` down to `(n / 6) * 6` (minimum 6), completely immunizing Blood DSP against the CoreMIDI / USB-MIDI 3-byte packet misalignment bug (§2.4).

#### 2. Parameter-Drag Coalescing (Latest-Value-Wins + Guaranteed Final Flush)
When a user drags a knob at 120 Hz (or DAW automation sends 200 changes/sec):
1. Incoming parameter changes (`ParamSource.PluginUi` or `ParamSource.DawAutomation`) do **not** push directly to the TX wire queue. Instead, they overwrite a fixed-size per-parameter **`CoalescedTxSlot { param_id, raw_value, dirty: true }`** table (O(1), zero heap allocations).
2. A coalescer tick runs at a configurable **30–60 Hz** (e.g., every `16–33 ms` — configurable per `DeviceProfile`, defaulting to `25 ms` on DIN-MIDI) and drains dirty slots in round-robin order so one rapidly automated LFO never starves 7 other automated knobs!
3. **Guaranteed Final Value:** On mouse-up (`GestureEnd`) or when a parameter stops changing for one tick, the final exact value is guaranteed to flush even if an intermediate tick skipped it.
4. **Protocol Choice Optimization:** If a parameter supports *both* a 3-byte MIDI CC and an 11-byte SysEx message (like Access Virus Bank A params), the `DeviceProfile` can prefer the 3-byte CC for live knob drags (3.6× less DIN bandwidth!) while using SysEx for Bank B/D/E and full patch dumps!

#### 3. Hardware-Feedback Echo Suppression (Preventing Infinite MIDI Loops)
Infinite feedback loops happen whenever a synth has MIDI Thru / Soft-Thru enabled OR when a user turns a front-panel knob that sends SysEx to the plugin, which updates the DAW parameter, which calls back `set_param()`, which re-transmits the SysEx to the synth!
`blood_dsp_hw` eliminates echo loops with a **two-layer guard**:
1. **Explicit `ParamSource` Tagging:** Every parameter mutation carries an enum tag: `.PluginUi`, `.DawAutomation`, `.HardwarePanel`, `.BulkSync`, or `.StateRestore`. Mutations tagged `.HardwarePanel` update the UI and report to the DAW (`begin_edit`/`perform_edit`/`end_edit` so users can *record hardware knob turns as DAW automation!*), **but NEVER re-enqueue to the Hardware TX Coalescer**.
2. **Per-Parameter TX Shadow Window (`EchoGuardEntry`):** Whenever the plugin transmits `(param_id, raw_value)` at `tx_time_ms`, it records `EchoGuardEntry { param_id, last_tx_raw, tx_time_ms, active: true }`. If an inbound hardware SysEx arrives for the *same* `param_id` within a configurable round-trip suppression window (default **150 ms** for USB, **350 ms** for DIN-MIDI):
   - If `rx_raw == last_tx_raw` (an exact echo from Soft-Thru or DAW feedback), **suppress it completely**.
   - If `rx_raw != last_tx_raw` *while the user is NOT holding the plugin UI knob* (e.g., user grabbed the physical hardware knob!), accept it as `.HardwarePanel` and clear the shadow guard immediately so hardware feels instant and responsive!

### 6.4 Bulk Dump, Librarian & Total Recall Architecture

#### `.syx` & `.mid` (SMF) Unified Bank Parser & Writer
Hardware patch archives in the wild ship as both raw `.syx` files (concatenated `F0 ... F7` streams, occasionally with garbage padding bytes between messages) and **Standard MIDI Files (`.mid`)** where SysEx events are framed as `F0 <VLQ length> <bytes...> F7` (or multi-packet `F0 <len> ...` + `F7 <len> ...` continuation packets per SMF 1.0!).
- `blood_dsp_midi.sysex` provides a unified **zero-copy scanner** extracting all valid SysEx messages from either `.syx` or `.mid` (recombining SMF `F0`/`F7` continuation chunks automatically) and validating checksums + `DeviceProfile` signatures before import.
- Writing exports both `.syx` (with optional inter-message padding) and `.mid` (embedding proper delta-time ticks matching `TxPacingProfile` so users can drop an exported `.mid` bank directly onto any hardware sequencer or DAW track!).

#### Async Request / Send / Handshake State Machine
All bulk transfers run as an explicit pure state machine (`BulkTransferFsm`) driven by `MidiHardware` + `Clock`, emitting typed progress events over our lock-free `SpscU64Ring` + platform wake callback to the UI:
```text
Idle ──[Request/Send]──> ProbingIdentity (optional)
                              │
                              ▼
                     StreamingPackets ◄──[ACK(pp) / Pacer Tick]──┐
                        │    │    │                              │
         [WAIT]─────────┘    │    └────[NAK(pp) / Timeout]──> Retrying (max N)
         (pause until ACK)   │                                    │
                             ▼ (all packets / EOF)                ▼ (retries exhausted)
                         Completed                             Failed(Reason)
```
- Supports **open-loop timed dumps** (Virus, JP-8000, DX7, JT-4000 — using `TxPacingProfile` + inter-message silence detector `sysexGroupGapMs` to detect end-of-bank receive!) AND **closed-loop handshaked dumps** (Universal `0x7E` `ACK`/`NAK`/`WAIT`/`CANCEL`/`EOF` + vendor handshakes).
- **SafeMode Protection:** Any message marked `is_destructive: true` (e.g., JT-4000 firmware update `0x02`, full Flash bank overwrite, factory reset) requires explicit UI confirmation before entering `StreamingPackets`.

#### Patch Librarian Powered by `blood_dsp_hw_librarian` (`pkg/bsqlite` + `pkg/watch`) & `pkg/fuzzy`
Inspired directly by AURA Plugins' 2026 `librarian_database.db` schema (§1.2) — and eliminating its external `@rpath/libsqlite.dylib` dependency — desktop persistent library caching lives in **`packages/blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`, using Blood's first-party **`pkg/bsqlite`** WAL mode + **`pkg/watch`**), while pure fuzzy matching (`pkg/fuzzy`, `caps: []`), virtual banks, compare/morph, and randomization stay in `packages/blood_dsp_hw`:
- **Schema:** `banks` (path, `mtime`, `size`, `blake3` hash, raw blob, synth model), `patches` (bank_id, slot, name, category1/2, author, tags, os_version, `raw_patch_blob`), `favorites` (keyed by content hash + `(bank_path, slot)` so favorites survive file moves AND DB rebuilds!).
- **Virtual Search/Category Banks:** Search results (`pkg/fuzzy` fuzzy match + category/model/favorite filters) expose the exact same `PatchBankView` cursor as hardware RAM/ROM banks so arrow-key auditioning sends edits straight to the synth's Edit Buffer (never overwriting Flash!).
- **Built-in Sound Design Tools:**
  - **A/B Compare & Instant Revert** (original loaded buffer vs. live edit buffer).
  - **Init Patch & `ParamScope` Section Presets** (save/load just Oscillator, Filter, Envelope, LFO, FX, or Mod Matrix).
  - **Safe Smart Randomizer** (per-param/per-section Lock mask + automatic exclusion of Master Volume, Pan, MIDI Channel, and Output Routing + controllable randomization amount `0..100%` around current patch!).
  - **Patch Morph / Interpolator** (smoothly interpolate continuous parameters between Patch A and Patch B while coalescing TX updates at 30 Hz — producing live morphing on vintage hardware synths!).
- **Round-Trip Byte Fidelity (Learned from `virooos`):** Always store the original `base_raw_dump: Vec<u8>` alongside edited parameter values so undocumented/newer-OS firmware bytes are preserved verbatim when writing back to hardware or exporting `.syx`!

#### Total Recall & Safe Opt-In "Sync Hardware on Project Load" Policy
Storing DAW project state in a hardware editor is tricky: what if the user opens an old project during a live rehearsal, or opens two tracks pointing at the same mono-timbral synth?
Blood DSP's `TotalRecallChunk` (versioned `@derive(bind.Pack)` + CRC32, stored inside DAW plugin state) contains:
1. **Complete Raw Edit Buffer / Multi / Arrangement Dump** (all parts + undocumented base bytes, compressed with `std.compress` if >4 KB).
2. **Normalized DAW Parameter Snapshot** (for offline editing when hardware is disconnected!).
3. **3-Tier Hardware Port Fingerprint** (§5) + MIDI Channel / Device ID / Routing Matrix (`mididaw*` / `midihw*`).
4. **Explicit `ProjectLoadSyncPolicy`:**
   - `.AskUser` (recommended default for studio safety: shows a prominent non-modal banner *"Project state differs from hardware — [Send to Synth] [Pull from Synth] [Keep Offline]"*).
   - `.AutoSendToHardware` (classic AURA Total Recall: waits until port connects + optional Identity match, then paces edit buffer to hardware **without** touching Flash ROM/RAM, respecting `disable_master_volume`!).
   - `.AutoPullFromHardware` (hardware is master).
   - `.OfflineOnly` (global kill switch matching AURA's `disabletotalrecall`).

### 6.5 Hybrid Audio + MIDI Plugin Topologies

Hardware synths don't just consume MIDI — their audio returns into the DAW! Blood DSP supports **three first-class hardware editor topologies** from a single plugin definition (`HardwareTopology`):

| Topology | Bus Layout & AU Type | Use Case | Blood DSP Features Enabled |
|---|---|---|---|
| **1. MIDI-Only Controller (`0→0`)** | `0 in → 0 out` (CLAP/VST3/LV2) / `aumi` (optional AU MIDI FX) | Lightweight MIDI/SysEx editor placed in Logic's MIDI FX slot or Bitwig/Reaper MIDI chain | Direct OS MIDI + Host MIDI pass-through; zero audio buffer CPU overhead. |
| **2. Instrument-Track Controller (`0→2`, AURA Pattern)** | `0 in → 2 out` (CLAP/VST3/AU **`aumu`**) | **Universal default across Logic, Ableton, Cubase, FL Studio!** Loads on any Instrument track, outputs silence on audio bus while driving synth via Direct OS MIDI | Full DAW MIDI note/automation lane support + Direct OS MIDI + optional preview tone / audio-thread silent passthrough. |
| **3. External-Hardware Audio/MIDI Bridge (`2→2` or `N→N`)** | `2 in → 2 out` (or multi-in e.g., `6→6` for Virus TI 3× stereo outs; AU **`aumf`** / VST3 `Instrument\|Fx` / CLAP `instrument`+`audio-effect`) | **All-in-one External Instrument + Hardware Editor** (like Ableton's *External Instrument* + AURA Editor combined!) | **1. Hardware Audio Monitoring:** Streams hardware interface input channels directly through the plugin (with optional input gain, phase, stereo width, and dry/wet).<br>**2. Hardware Round-Trip Latency Measurement & PDC:** Sends a click/MIDI ping to measure total MIDI-out → synth-DAC → interface-ADC round-trip samples and reports exact Plugin Delay Compensation (`latency_samples()`) to the DAW!<br>**3. Sample-Accurate Hardware MIDI Clock Sync (`0xF8` / `0xFA` / `0xFC` / SPP `0xF2`):** Computes exact 24 PPQN clock edges from DAW `TransportTracker` (with configurable negative/positive millisecond **MIDI Clock Offset** to tighten hardware arpeggiators & synced LFOs!) and dispatches via the high-priority TX lane. |

### 6.6 Solving the Multitimbral Parameter Scalability Trap

Remember our `auval -v` finding in §1.2: exposing `11,606` flat host parameters inflated *Access Virus Editor*'s warm open time to **595.8 ms** (55× slower than *JP-80x0*'s 488 params). Blood DSP gives multitimbral editor authors a clean **3-mode parameter exposure strategy**:
1. **Active-Part Window + Global/Multi Params (Default for 16-Part Synths, ~250–500 host params):** Exposes the currently edited Part's parameters plus Global/Multi mixer params (Part 1–16 Volume, Pan, Mute, Solo, Bank/Program) and **32–64 Assignable Automation Macro Slots** (each bindable to `(part, param)`). Instant `<5 ms` AU/VST3 open time, clean DAW automation lists, full 16-part simultaneous automation!
2. **Multi-Instance Per-Part Binding (Multi-Track DAW Pattern):** Users place one lightweight editor instance per DAW track, all sharing **one process-local `MidiHardware` port multiplexer** (ref-counted per OS endpoint so Windows single-client WinMM never fails when 4 tracks edit Parts 1–4 of the same Virus!).
3. **Full Flat Multitimbral Exposure (Opt-In):** Available for 2-to-4-part synths (like JP-80x0's Upper/Lower = 488 params) where exposing every part directly stays well under 1,000 parameters.

---

## 7. Concrete Integration Deltas for `docs/plans/00`–`03` & Roadmap Placement

To make Blood DSP a first-class platform for hardware synth editors without bloating pure software DSP plugins:

1. **Workspace Package Additions (`docs/plans/00-blood-dsp-master-plan.md` §3):**
   - Extend `packages/blood_dsp_midi` (`caps: []`) with submodule **`blood_dsp_midi.sysex`** (MIDI 1.0 SysEx stream parser w/ RT interleaving, UMP SysEx7/SysEx8/MDS codecs, checksums, 4-bit nibbles, 7-to-8-bit MSB packing, Universal Identity/Handshakes, `.syx`/`.mid` bank I/O).
   - Add optional package **`packages/blood_dsp_hw`** (`caps: []`, WASM-clean, depends on `blood_dsp_midi`, `blood_dsp_params`, `blood_dsp_plugin`, and first-party `pkg/fuzzy` `caps: []`): `service MidiHardware`, declarative `SysExParamBinding` / `DeviceProfile`, `TxPacingProfile` + 6-byte chunk aligner, Drag Coalescer, Echo-Loop Suppressor, `BulkTransferFsm`, in-memory Librarian/Morph/Randomizer, and `TotalRecallChunk`.
   - Add optional desktop storage package **`packages/blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`, depends on `blood_dsp_hw` + first-party `pkg/bsqlite` & `pkg/watch`): persistent SQLite WAL patch index and live `.syx`/`.mid` folder watcher (keeping `blood_dsp_hw` strictly `caps: []`!).
   - Add **`shims/midi_hw/`** (`mac_midi_hw.m` CoreMIDI UMP + macOS 14+ `MIDISendUMPSysex`/`SysEx8`, `win_midi_hw.cpp` WinMM + Windows MIDI Services, `linux_midi_hw.c` ALSA Seq/UMP, `web_midi_hw.js` WebMIDI) bridged only inside `blood_dsp_cabi` / `shims/standalone`.
2. **Format Adapter Deltas (`docs/plans/01-abi-and-format-adapters.md`):**
   - Wire `CLAP_EVENT_MIDI_SYSEX` (respecting call-scoped buffer copy!) and `CLAP_EVENT_MIDI2` (SysEx7/SysEx8/MDS) in `blood_dsp_v1`.
   - Wire VST3 `Event::kDataEvent` / `DataEvent::kMidiSysEx` and AUv2 `kMusicDeviceSysExSelect` / `kMusicDeviceMIDIEventListSelect` + `kAudioUnitProperty_MIDIOutputEventListCallback` (via `clap-wrapper` + Phase 2 direct adapters).
   - Auto-emit configurable **`rsz:minimumSize`** in LV2 `.ttl` generation (default `8192` B for normal synths, configurable up to `65536` B for host-SysEx plugins, with clear doc warning that multi-bank dumps belong on `MidiHardware`).
   - Support **`HardwareTopology`** (`MidiOnly`, `InstrumentBridge0to2` [`aumu`], `HybridAudioMidi2to2` [`aumf`]) in `BusLayout` / bundle manifest generation.
3. **Suggested Milestone Placement & Reference Benchmark:**
   - **M3 (with `PathogenArp` & `blood_dsp_midi`):** Land `blood_dsp_midi.sysex` pure codecs, UMP SysEx7/SysEx8/MDS, checksums, 7↔8 packing, `.syx`/`.mid` scanner, and host SysEx plumbing (all `needs {}`, `@budget(max_heap_allocs: 0)` tested).
   - **M4/M5 (Hardware Editor Milestone):** Land `packages/blood_dsp_hw` + `shims/midi_hw/` (CoreMIDI UMP first, then Windows MIDI Services/WinMM, ALSA Seq/UMP, WebMIDI) + `pkg/bsqlite` Librarian + a real-world flagship example plugin **`examples/virus_editor/`** (an open-source Access Virus B/C/TI hardware editor & librarian tested end-to-end against `MidiHardware.FakeVirus` in CI AND validated against Helge's real Virus hardware / `Osirus` / `OsTIrus`!).

---

## Primary Sources & Local Evidence Cited

- **Installed macOS Plugins (Read-Only Architectural Inspection):**
  - `/Library/Audio/Plug-Ins/VST3/AURA Plugins/Access Virus Editor.vst3` & `/Library/Audio/Plug-Ins/Components/Access Virus Editor.component` (`v26.09.23`, `aumu 9C4e MiM1`)
  - `/Library/Audio/Plug-Ins/VST3/AURA Plugins/Roland JP-80x0 Editor.vst3` & `/Library/Audio/Plug-Ins/Components/Roland JP-80x0 Editor.component` (`v25.01.24`, `aumu BF1A AUR4`)
  - `/Library/Application Support/AURA Plugins/Shared` (public framework/library layout) & `/Users/helge/Music/AURA Plugins/{Access Virus Editor,Roland JP-80x0 Editor}/{*PREFS.txt,UI Data/Section Presets,Librarian Cache/librarian_database.db}` (public preferences & SQLite `.schema` only)
  - `/Library/Audio/Plug-Ins/CLAP/Dexed.clap`, `/Library/Audio/Plug-Ins/Components/Dexed.component` (`v1.0.0`, `aumu Dexd DGSB`)
  - `/Library/Audio/Plug-Ins/VST3/{Osirus,OsTIrus,JE8086}.vst3` (`The Usual Suspects`)
  - `/Library/Audio/Plug-Ins/{CLAP/ShowMIDI.clap,Components/ShowMIDI.component,LV2/ShowMIDI.lv2/dsp.ttl}` (`Uwyn`, `aumi shmi Uwyn`)
- **Local Sibling Repositories:**
  - `/Users/helge/code/sysex-util/src/{app.js,utils.js,devices/{virus,identity,yamaha,jt4000}.js}`
  - `/Users/helge/code/virooos/src/{engine/sysex.js,midi/smf.js}` (symlinked as `/Users/helge/code/virus-c-web`)
  - `/Users/helge/code/virus-dump/{Access Virus TI MIDI SysEx Implementation.txt,USB_Dump_Format_Reference.md,VTI_Backup_Format_Reference.md}`
- **Local Apple macOS SDK Headers & Tools:**
  - `CoreMIDI.framework/Headers/{MIDIMessages.h,MIDIServices.h,MIDIUMPFunctionBlock.h}`
  - `AudioToolbox.framework/Headers/{MusicDevice.h,AUAudioUnitImplementation.h,AUAudioUnit.h,AudioUnitProperties.h}`
  - Apple `auval` (`1.10.0`) & Blood `0.0.25` (`/Users/helge/.blood/bin/blood`)
- **Official Standards & Plugin SDKs:**
  - MIDI Association: *MIDI 1.0 Detailed Specification v4.2.1*; *M2-104-UM: Universal MIDI Packet (UMP) Format and MIDI 2.0 Protocol v1.1.2*; *M2-101-UM: MIDI-CI v1.2*
  - CLAP `1.2.11` (`free-audio/clap`, `include/clap/events.h`); VST3 `3.8.1` (`steinbergmedia/vst3_pluginterfaces`, `ivstevents.h`); LV2 `1.18.10` (`lv2plug.in/ns/ext/{midi,atom,resize-port}`)
  - Microsoft *Windows MIDI Services* (`Microsoft.Windows.Devices.Midi2` C++/WinRT SDK) & WinMM `midiOutLongMsg`; Linux ALSA `snd_seq_ump` / PipeWire; W3C *Web MIDI API*
