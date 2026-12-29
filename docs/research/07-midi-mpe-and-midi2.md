# MIDI 1.0, MPE, and MIDI 2.0 (UMP / MIDI-CI) Specification & Plugin Integration Architecture for Blood DSP

> **Scope & Primary-Source Standard:** Authoritative protocol reference, cross-format plugin & OS-stack integration matrix, and real-time Blood `0.0.25` architecture (`blood_dsp_midi`, `caps: []`, `needs {}`, `@budget(max_heap_allocs: 0)`) making **full MIDI 1.0, MPE v1.0, and MIDI 2.0 UMP** a first-class, out-of-the-box capability across every **Blood DSP** plugin.
>
> **Primary Specifications & SDK Headers Verified:**
> - **MIDI 1.0:** MIDI Association *Complete MIDI 1.0 Detailed Specification v4.2.1* (`M1-100-UM`), *Standard MIDI Files 1.0* (`RP-001`), *Reset All Controllers* (`RP-015`), *Response to Reset All Controllers / Sound Controllers* (`RP-021`, `RP-023`)
> - **MPE:** MIDI Association / AMEI *MIDI Polyphonic Expression (MPE) Specification v1.0* (`M2-102-UM` / MMA `CA-034`)
> - **MIDI 2.0 Suite:** *Universal MIDI Packet (UMP) Format and MIDI 2.0 Protocol* (`M2-104-UM` v1.1.2, incl. Appendix A & Appendix D), *MIDI 2.0 Bit Scaling and Resolution* (`M2-115-U`), *MIDI Capability Inquiry (MIDI-CI) v1.2* (`M2-101-UM`), *Common Rules for Property Exchange v1.1* (`M2-103-UM`), *Default Control Change Mapping Profile* (`M2-113-UM`), *MPE Profile* (`M2-120-UM`), *Drawbar Organ Profile* (`M2-121-UM`)
> - **CLAP `1.2.11`:** `free-audio/clap` (`include/clap/events.h`, `include/clap/ext/note-ports.h`) & `free-audio/clap-wrapper` (`v0.14.0`)
> - **VST3 `3.8.0` / `3.8.1`:** `steinbergmedia/vst3_pluginterfaces` (`pluginterfaces/vst/{ivstevents,ivstnoteexpression,ivsteditcontroller,ivstmidimapping2,ivstmidilearn}.h`)
> - **Audio Unit & CoreMIDI (macOS `26.2` SDK, inspected locally):** `CoreMIDI.framework/Headers/{MIDIMessages,MIDIServices,MIDIUMPCI,MIDIUMPCIProfile,MIDIUMPEndpoint,MIDIUMPFunctionBlock}.h` and `AudioToolbox.framework/Headers/{MusicDevice,AudioUnitProperties,AUAudioUnit,AUAudioUnitImplementation}.h`
> - **LV2 `1.18.10` (inspected locally):** `/opt/homebrew/include/lv2/midi/midi.h` (`http://lv2plug.in/ns/ext/midi`)
> - **OS & Web Stacks:** Microsoft *Windows MIDI Services* (`Microsoft.Windows.Devices.Midi2`), Linux Kernel 6.5+ ALSA UMP (`CONFIG_SND_UMP`, `snd_seq_ump_event_t`), PipeWire SPA (`SPA_CONTROL_UMP`), W3C Web MIDI API & Web Audio Modules 2.0 (`WAM 2.0`)
> - **Blood `0.0.25` / `0.0.26` Verification:** All Blood code snippets in Section 5 were **empirically compiled and executed** under `blood test` with `caps: []`, `needs {}`, and `@budget(max_heap_allocs: 0, max_buffer_copies: 0)` (`passed=1, failed=0`), and verified 100% compatible with **Blood `0.0.26`** (`#26b18274`, zero breaking removals affecting `blood_dsp_midi`, plus new `0.0.26` helpers such as `std.NonEmptyVec.get_masked` and `bind.unpack_u8_span`).

---

## Executive Summary

Most audio plugin frameworks treat MIDI as an afterthought: they pass raw 3-byte MIDI 1.0 packets into the plugin and leave every author to re-implement RPN/NRPN state machines, 14-bit CC pairing, MPE zone splitting, note-off pitch latching, MIDI 2.0 bit-scaling, and Standard MIDI File export — or worse, break completely when hosted in a MIDI 2.0 DAW or on an MPE controller.

**Blood DSP takes the opposite stance:** MIDI 1.0, MPE v1.0, MIDI 2.0 UMP, and CLAP/VST3/AU native per-note expression are **not four separate plugin features** — they are four wire encodings of the **same expressive musical event model**. By introducing a dedicated, zero-allocation, `caps: []` crate **`blood_dsp_midi`** directly beneath `blood_dsp_synth` and `blood_dsp_cabi`, **every** Blood DSP instrument and MIDI processor gets:

1. **Complete MIDI 1.0 wire fidelity** (Running Status, real-time interleaving inside SysEx, velocity-0 Note Off, 14-bit CCs, RPN/NRPN + Null RPN, Channel Mode messages, 24 PPQN clock, and SMF `.mid` export for `NineOhNine` drag-out).
2. **Spec-exact MPE v1.0 out of the box** (Lower/Upper dual zones, RPN `00 06` MCM boundary collision arbitration, ±48 st member + ±2 st master additive pitch bend, CC 74 slide, Channel Pressure Z-axis, Master Sustain CC 64, Note-Off expression latching to prevent pitch jumps, simultaneous same-pitch notes on different member channels, and zero-config graceful fallback to plain MIDI 1.0).
3. **Full MIDI 2.0 UMP (`MT=0x0..0xF`) out of the box** (16 Groups / 256 channels, 16-bit Note On/Off velocity where `vel == 0` is a valid Note On, **Pitch 7.9** microtonal Note-On tuning, 32-bit CCs/Pressure/Pitch Bend, atomic Program Change + Bank Select, atomic RPN/NRPN + Relative RPN/NRPN, **Registered/Assignable Per-Note Controllers** incl. **Pitch 7.25**, **Per-Note Pitch Bend**, **Per-Note Management `Detach`/`Reset`**, and exact `M2-115-U` Min-Center-Max bit-scaling).
4. **Unified Downstream Consumption:** A single sample-accurate `NormalizedEvent` stream drives `VoiceManager` and `ModMatrix` identically whether events arrive from CLAP `CLAP_EVENT_MIDI2`/`NOTE_EXPRESSION`, VST3 3.8 `IEventList`/`INoteExpressionController`/`IMidiMapping2`, AUv2/AUv3 `MIDIEventList` (UMP), LV2 `midi:MidiEvent`, or Standalone CoreMIDI / Windows MIDI Services / ALSA UMP / PipeWire / WAM 2.0.

### At-a-Glance Protocol Comparison

| Capability | MIDI 1.0 (`M1-100-UM`) | MPE v1.0 (`M2-102-UM`) | MIDI 2.0 UMP (`M2-104-UM`) | CLAP Native (`1.2.11`) |
| :--- | :--- | :--- | :--- | :--- |
| **Framing & Transport** | Variable 1–3B byte stream + SysEx (`F0..F7`) | MIDI 1.0 Channel Voice split across 16 ch | 32/64/96/128-bit aligned `u32` words | Sample-stamped typed C structs (`clap_event_*`) |
| **Addressable Channels** | 16 (1 port) | 1–2 Zones (1–15 or 14 combined members) | **256** (16 Groups × 16 Channels) | `int16_t` ports × 16 ch × `int32_t note_id` |
| **Note-On / Off Velocity** | 7-bit (`vel == 0` = Note Off!) | 7-bit (per Member Channel) | **16-bit** (`vel == 0` is valid Note On!) | `double` `[0.0, 1.0]` |
| **Control / Pressure Res.** | 7-bit (or paired 14-bit CC 0..31/32..63) | 7-bit CC 74 & Ch Pressure; 14-bit PB | **32-bit** (`0x0000_0000 .. 0xFFFF_FFFF`) | `double` (`f64`) |
| **Per-Note Pitch Bend** | None (channel-wide 14-bit only) | Member Ch PB (**±48 st** default) + Master PB (±2 st) | **32-bit Per-Note PB (`0x6`)** on same channel (RC `00 07` range) | `CLAP_NOTE_EXPRESSION_TUNING` (`-120..+120 st`) |
| **Microtonal Note-On Pitch** | MTS SysEx (`0x7E`/`0x7F 0x08`) | Pre-note PB on Member Channel | **Pitch 7.9** (Note On Attr `0x03`, ~0.195¢) & **Pitch 7.25** (RPNC `#3`, ~3×10⁻⁶¢) | `CLAP_NOTE_EXPRESSION_TUNING` + `clap.tuning` |
| **Per-Note Controllers** | Poly Key Pressure (`0xAn`) only | 3 axes (PB, CC 74, Ch Pressure) via ch rotation | **128 Registered + 128 Assignable 32-bit PNCs** on same channel | 7 Note Expressions + **unlimited per-`note_id` `PARAM_MOD`** |
| **RPN / NRPN & Bank+PC** | Multi-message stateful (4 CCs / 3 msgs) | Same (RPN `00 06` MCM, RPN `00 00` PB range) | **Single atomic 64-bit packet** (+ Relative RPN/NRPN) | Direct `param_id` / `preset-load` |
| **Overlapping Same-Key Notes** | Ambiguous (same key on same channel) | Separate Member Channels | **Per-Note Management (`0xF`) `Detach`/`Reset`** | Unique `int32_t note_id` per voice |

---

## 1. MIDI 1.0 Complete Wire, Realtime & Standard MIDI File (SMF) Specification

All details verified against *The Complete MIDI 1.0 Detailed Specification v4.2.1* (`M1-100-UM`), `RP-001` (SMF 1.0), `RP-015` (Reset All Controllers), and `lv2/midi/midi.h`.

### 1.1 Wire Framing & Exact Running Status State Machine

MIDI 1.0 distinguishes **Status Bytes** (`bit 7 = 1`, `0x80..0xFF`) from **Data Bytes** (`bit 7 = 0`, `0x00..0x7F`). On raw serial/DIN/UART streams and inside Standard MIDI Files (SMF), **Running Status** allows omitting repeated Channel Voice status bytes.

| Byte Range | Category | Effect on `running_status` | Effect on In-Progress SysEx (`F0..F7`) |
| :--- | :--- | :--- | :--- |
| **`0x80..0xEF`** | Channel Voice Status | **Sets** `running_status = byte` | **Aborts** incomplete SysEx, starts Channel Voice message |
| **`0xF0..0xF7`** | System Common Status | **Clears** `running_status = 0` | `0xF0` starts SysEx; `0xF7` cleanly ends SysEx; `0xF1..0xF6` aborts SysEx |
| **`0xF8..0xFF`** | System Real-Time Status | **Unchanged (transparent!)** | **Transparent!** Dispatched immediately; SysEx resumes on next byte! |
| **`0x00..0x7F`** | Data Byte | Uses `running_status` if no active status (ignored if `running_status == 0`) | Appended to SysEx payload |

> **Plugin API vs. Wire Rule:** Running Status is **explicitly forbidden** inside plugin event APIs (CLAP `clap_event_midi_t`, AUv2 `MusicDeviceMIDIEventList`, AUv3 `AUMIDIEvent`, LV2 `midi:MidiEvent`) and UMP (`MT=0x2`). However, Blood DSP's `Midi1ByteParser` MUST fully implement Running Status and Real-Time interleaving for raw Standalone hardware ports, SysEx streams, and SMF `.mid` parsers.

### 1.2 Complete Channel Voice Messages (`0x8n .. 0xEn`, `n = channel 0..15`)

| Status | Message | Data Byte 1 (`0..127`) | Data Byte 2 (`0..127`) | Semantics & Mandatory Edge Cases |
| :--- | :--- | :--- | :--- | :--- |
| **`0x8n`** | **Note Off** | Key (`0..127`, `60` = C4) | Release Velocity (`0..127`, default `64`) | Releases sounding note `(ch, key)`. |
| **`0x9n`** | **Note On** | Key (`0..127`) | Velocity (`0..127`) | **`vel == 0` MUST be interpreted as Note Off (`rel_vel = 0`)!** Essential for Running Status chord streams. |
| **`0xAn`** | **Polyphonic Key Pressure** | Key (`0..127`) | Pressure (`0..127`) | Per-key aftertouch on channel `n`. |
| **`0xBn`** | **Control Change (CC)** | Controller # (`0..119`; `120..127` Mode) | Value (`0..127`) | Continuous/switch/mode controls; see §1.3 & §1.4. |
| **`0xCn`** | **Program Change** | Program (`0..127`) | *(none — 2-byte msg)* | Selects patch; latches pending **Bank Select MSB (CC 0) + LSB (CC 32)** *only when Program Change arrives* (never switch banks on CC 0/32 alone!). |
| **`0xDn`** | **Channel Pressure** | Pressure (`0..127`) | *(none — 2-byte msg)* | Monophonic channel aftertouch (repurposed as **per-note Z-axis** on MPE Member Channels!). |
| **`0xEn`** | **Pitch Bend Change** | **LSB** (bits `6..0`) | **MSB** (bits `13..7`) | 14-bit unsigned `val14 = lsb | (msb << 7)` (`0..16383`), exact center **`8192` (`0x2000`, bytes `0x00 0x40`)**. Note **little-endian byte order** (LSB first!). |

### 1.3 14-Bit Continuous Controllers, RPN, and NRPN State Machine

1. **14-Bit High-Resolution CCs (CC `0..31` MSB paired with CC `32..63` LSB):**
   - Controller `c` (`0..31`) carries the upper 7 bits (`bits 13..7`), and controller `c + 32` (`32..63`) carries the lower 7 bits (`bits 6..0`), forming `val14 = (msb << 7) | lsb` (`0..16383`).
   - **7-Bit vs. 14-Bit Sender Disambiguation (Critical):** Most legacy MIDI 1.0 gear only sends MSB (`CC 0..31`) without ever sending LSB (`CC 32..63`). Per MMA guidelines, receiving MSB updates `msb[c]` and clears `lsb[c] = 0` immediately (so 7-bit senders work with zero lag and exact `0x40 -> 0x2000` center!), while receiving LSB (`c + 32`) combines the cached `msb[c]` with `lsb` to refine the value to full 14-bit precision (excluding CC `0`/`32` Bank Select and CC `6`/`38` Data Entry, which have dedicated state machines).
2. **RPN (Registered Parameter Number) & NRPN (Non-Registered Parameter Number) 4-Message Sequences:**
   - **Select RPN:** `CC 101` (`0x65`, RPN MSB) + `CC 100` (`0x64`, RPN LSB).
   - **Select NRPN:** `CC 99` (`0x63`, NRPN MSB) + `CC 98` (`0x62`, NRPN LSB).
   - **Write Value:** `CC 6` (`0x06`, Data Entry MSB — **commits** immediately for 7-bit-only RPNs like MCM `00 06`!) + optional `CC 38` (`0x26`, Data Entry LSB — refines 14-bit value!).
   - **Relative Step:** `CC 96` (`0x60`, Data Increment, `+1`) and `CC 97` (`0x61`, Data Decrement, `-1`).
   - **Mandatory Termination (Null RPN):** Transmitters SHOULD always finish with **`CC 101 = 127 (0x7F), CC 100 = 127 (0x7F)`** (Null RPN) so any subsequent stray `CC 6/38/96/97` cannot accidentally corrupt Pitch Bend Sensitivity or MPE Zones! Receivers MUST treat `(0x7F, 0x7F)` as "no parameter selected" and ignore `CC 6/38/96/97` when null.

| RPN `(MSB, LSB)` | Name | Data Entry Format (`CC 6` MSB / `CC 38` LSB) | Default |
| :--- | :--- | :--- | :--- |
| **`00 00`** | **Pitch Bend Sensitivity** | MSB = semitones (`0..127`), LSB = cents (`0..127`, typically `0..99`) | **±2 semitones** (`02 00`; **±48 st** on MPE Member Ch) |
| **`00 01`** | **Channel Fine Tuning** | 14-bit centered at `0x2000` (`±100 cents`, `100/8192` cents/step) | `0x2000` (`0` cents) |
| **`00 02`** | **Channel Coarse Tuning** | MSB = semitones centered at `64` (`-64..+63 st`), LSB ignored | `64` (`0` semitones) |
| **`00 03`** | **Tuning Program Change** | MSB = Tuning Program # (`0..127`, MTS) | `0` |
| **`00 04`** | **Tuning Bank Select** | MSB = Tuning Bank # (`0..127`, MTS) | `0` |
| **`00 05`** | **Modulation Depth Range** | MSB = semitones, LSB = `100/128` cents (vibrato depth) | Manufacturer default |
| **`00 06`** | **MPE Configuration Message (MCM)** | MSB = Member channel count (`0` disable, `1..15` count); LSB ignored. **Master Ch 1 or 16 ONLY!** | `0` (disabled) |
| **`00 07`** | **Per-Note Pitch Bend Sensitivity** *(MIDI 2.0 `M2-104-UM`)* | In UMP `MT=0x4` Registered Controller `00 07`: Q7.25 semitones (or MSB st / LSB cents in MIDI 1.0 translation) | Profile/synth default (see §3.2) |
| **`7F 7F`** | **RPN Null** | Deselects active RPN/NRPN | Active on boot/reset |

### 1.4 Channel Mode Messages (`CC 120 .. 127`)

| CC # | Hex | Name | Data Byte | Exact Receiver Semantics (`M1-100-UM` & `RP-015`) |
| ---: | :---: | :--- | :--- | :--- |
| **120** | `0x78` | **All Sound Off** | `0` | Immediately mutes all voices on channel (fast 2–5 ms anti-click kill ramp), **ignoring Sustain/Sostenuto** and envelope release. |
| **121** | `0x79` | **Reset All Controllers** | `0` | **Per `RP-015`:** Resets Pitch Bend (`0x2000`), Poly/Ch Pressure (`0`), Mod Wheel (`0`), Expression (`127`), Pedals CC `64/66/67/68/69` (`0`), RPN/NRPN to **Null (`7F 7F`)**. **MUST NOT reset** Volume (CC 7), Pan (CC 10), Bank/Program, Sound Controllers (70–79), Effects Depth (91–95), or MPE Zones! |
| **122** | `0x7A` | **Local Control** | `0`=Off, `127`=On | Disconnects/connects internal keyboard from tone generator (relevant to Standalone hardware keyboards). |
| **123** | `0x7B` | **All Notes Off** | `0` | Releases all sounding notes on channel normally (**respects** active Sustain pedal CC 64 until pedal lifts). |
| **124** | `0x7C` | **Omni Mode Off** | `0` | Implies All Notes Off; respond only to assigned channel(s). |
| **125** | `0x7D` | **Omni Mode On** | `0` | Implies All Notes Off; respond to all channels. |
| **126** | `0x7E` | **Mono Mode On (Poly Off)** | `M` (`0..16`) | Implies All Notes Off; monophonic per channel (`M` channels, or `0` = all remaining channels up to 16). |
| **127** | `0x7F` | **Poly Mode On (Mono Off)** | `0` | Implies All Notes Off; polyphonic voice allocation. |

### 1.5 System Common (`0xF0..0xF7`), System Real-Time (`0xF8..0xFF`), and SysEx

| Status | Category | Data Bytes | Semantics & Timing |
| :---: | :--- | :--- | :--- |
| **`0xF0`** | SysEx Start | `<mfr-id> <7-bit payload...> 0xF7` | **1-byte Manufacturer ID** (`0x01..0x7D`, e.g., Sequential `0x01`, Roland `0x41`, Korg `0x42`, Yamaha `0x43`) OR **3-byte Extended ID** (`0x00 <b1> <b2>`, e.g., Access Music `0x00 0x20 0x33`). `0x7D` = Educational/Non-commercial. **`0x7E`** = Universal Non-Real-Time (Device Inquiry `06 01`, MIDI-CI `0D`, MTS Bulk Dump `08`). **`0x7F`** = Universal Real-Time (MMC `06`, Master Volume `04 01`, MTS Real-Time `08`). |
| **`0xF1`** | MTC Quarter Frame | 1 byte (`0nnn dddd`) | 8 messages = 2 SMPTE frames (24 / 25 / 29.97 drop / 30 fps). |
| **`0xF2`** | Song Position Pointer | 2 bytes (`LSB`, `MSB`) | 14-bit count of **MIDI Beats** (1 MIDI Beat = **1 sixteenth note** = **6 Timing Clocks**). |
| **`0xF3`** | Song Select | 1 byte (`0..127`) | Selects song/sequence index. |
| **`0xF6`** | Tune Request | 0 bytes | Triggers analog oscillator auto-tuning. |
| **`0xF7`** | End of Exclusive (EOX) | 0 bytes | Terminates SysEx payload cleanly. |
| **`0xF8`** | **Timing Clock** | 0 bytes | **24 PPQN** (pulses per quarter note). Real-time: may interrupt any multi-byte message or SysEx! |
| **`0xFA`** | **Start** | 0 bytes | Starts sequencer from beat 0 (first `0xF8` after `0xFA` is tick 0). |
| **`0xFB`** | **Continue** | 0 bytes | Resumes sequencer from current Song Position Pointer. |
| **`0xFC`** | **Stop** | 0 bytes | Halts sequencer clock playback. |
| **`0xFE`** | **Active Sensing** | 0 bytes | Keepalive heartbeat every ≤300 ms; if armed and absent >300 ms, execute All Sound Off. |
| **`0xFF`** | **System Reset** | 0 bytes | Resets receiver to power-on default state (do not confuse with SMF `0xFF` Meta-Event prefix!). |

*(Undefined bytes `0xF4`, `0xF5`, `0xF9`, `0xFD` MUST be silently ignored.)*

### 1.6 Standard MIDI File (`SMF 1.0`, MMA `RP-001`) Generation for `NineOhNine` Drag-Out

`NineOhNine` requires deterministic, zero-external-dependency `.mid` generation for pattern export and DAW drag-and-drop (`01-local-plugins-audit.md` §3.2). Every SMF consists of big-endian chunks:

1. **Header Chunk (`MThd`, always 14 bytes):**
   - Bytes `0..3`: ASCII `"MThd"` (`4D 54 68 64`)
   - Bytes `4..7`: Chunk length = `00 00 00 06` (`u32` big-endian)
   - Bytes `8..9`: Format = `0` (single track — ideal for `NineOhNine` single-pattern drag-out!) or `1` (multi-track synchronous)
   - Bytes `10..11`: `ntrks` = number of `MTrk` chunks (`1` for format `0`)
   - Bytes `12..13`: `division` (`bit 15 = 0` → ticks per quarter note, e.g., **`480`** or **`96`** / **`48`** — `480` divides evenly by 48 PPQN sequencer ticks [`×10`], triplets, 32nds, and shuffle offsets!)
2. **Track Chunk (`MTrk`):**
   - Bytes `0..3`: ASCII `"MTrk"` (`4D 54 72 6B`)
   - Bytes `4..7`: Track byte length (`u32` big-endian, patched after encoding events)
   - Sequence of `<delta-time VLQ> <event>`, ending with mandatory End-of-Track meta event.
3. **Variable-Length Quantity (`VLQ`, 1–4 bytes, max value `0x0FFFFFFF`):**
   - Split `value` into 7-bit groups (most significant first); set `bit 7 = 1` on every byte **except** the final byte (`bit 7 = 0`).
   - Verified `RP-001` test vectors: `0x00 -> [00]`, `0x7F -> [7F]`, `0x80 -> [81 00]`, `0x3FFF -> [FF 7F]`, `0x0FFFFFFF -> [FF FF FF 7F]`.
4. **Essential Meta Events (`0xFF <type> <len-VLQ> <data>`):**
   - **Track Name (`0x03`):** `FF 03 <len> <ASCII/UTF-8 name>` (e.g., `"NineOhNine Pattern A1"`)
   - **Set Tempo (`0x51`):** `FF 51 03 <t2> <t1> <t0>` where `us_per_qn = round(60_000_000.0 / bpm)` (e.g., 120 BPM = `500_000 = 0x07A120`)
   - **Time Signature (`0x58`):** `FF 58 04 <nn> <dd> <cc> <bb>` (e.g., 4/4 = `04 02 18 08`: num=4, denom=2²=4, 24 clocks/click, 8 thirty-second notes/quarter)
   - **End of Track (`0x2F`):** `FF 2F 00` (**mandatory** as final event of every `MTrk`!)

---

## 2. MPE — MIDI Polyphonic Expression v1.0 (`M2-102-UM` / MMA `CA-034`)

MPE unlocks 3D per-note expression over legacy 16-channel MIDI 1.0 streams by assigning each simultaneous finger/note its own **Member Channel** while reserving 1 or 2 **Master (Manager) Channels** for global performance controls.

### 2.1 Dual-Zone Architecture (Lower Zone & Upper Zone)

```text
MIDI Channels (1-indexed 1..16 | 0-indexed 0..15):

Single Lower Zone (MCM = 15 on Ch 1 -> Upper Zone disabled):
  [ Ch 1 (0) : LOWER MASTER ]  [ Ch 2..16 (1..15) : 15 LOWER MEMBERS ]

Dual Split Zone (e.g., Lower MCM = 6 on Ch 1, Upper MCM = 8 on Ch 16 -> sum = 14 max):
  [ Ch 1 (0) : L-MASTER ] [ Ch 2..7 (1..6) : L-MEMBERS (6) ] [ Ch 8..15 (7..14) : U-MEMBERS (8) ] [ Ch 16 (15) : U-MASTER ]

Dual Split w/ Unassigned Gap (e.g., Lower MCM = 4, Upper MCM = 4 -> Ch 6..11 unassigned):
  [ Ch 1: L-M ] [ Ch 2..5: L-Mem ] [ Ch 6..11: Non-MPE ] [ Ch 12..15: U-Mem ] [ Ch 16: U-M ]
```

- **Lower Zone:** Master Channel = **Ch 1** (0-indexed `0`); Member Channels ascend from **Ch 2** upward (`1 .. N`).
- **Upper Zone:** Master Channel = **Ch 16** (0-indexed `15`); Member Channels descend from **Ch 15** downward (`14 .. 15 - M`).
- **Channel Budget Invariants (`M2-102-UM` §2.1):**
  - If **only one** zone is active, it may claim up to **15 Member Channels** (e.g., Lower Zone claims Ch 2..16, leaving no Upper Master).
  - If **both** zones are active simultaneously, each requires its Master Channel (Ch 1 and Ch 16), so `lower_members + upper_members <= 14`.
  - Setting `member_count = 0` on a Master Channel disables that zone; when both zones are `0`, MPE is **completely disabled** and all 16 channels revert to plain MIDI 1.0!

### 2.2 Zone Configuration via RPN `00 06` (`MCM`) & Collision Arbitration

An **MPE Configuration Message (MCM)** is sent **exclusively on a Master Channel (`0xB0` for Lower Zone or `0xBF` for Upper Zone)** using RPN `00 06`:

```text
Lower Zone MCM (n = 0x0):  [B0 65 00]  [B0 64 06]  [B0 06 <mm>]   (optional: [B0 26 00], [B0 65 7F] [B0 64 7F])
Upper Zone MCM (n = 0xF):  [BF 65 00]  [BF 64 06]  [BF 06 <mm>]
  where <mm> in 0x00..0x0F (0 = disable zone, 1..15 = member channel count)
```

**Exact `M2-102-UM` §2.1.2 Arbitration Rules (Implemented Verbatim in `MpeZoneConfig.apply_mcm`):**
1. **Ignore non-master channels:** RPN `00 06` received on channels 2..15 (`1..14`) MUST be ignored.
2. **Valid range:** `mm in 0..15`; values `>= 16` (`0x10..0x7F`) are invalid/reserved and ignored.
3. **Most-Recent MCM Wins Boundary Collisions:**
   - If `mm == 15`: the newly configured zone claims all 15 remaining channels and **disables the opposing zone** (`other_members = 0`).
   - If `1 <= mm <= 14` and `lower_members + upper_members > 14`: **shrink the opposing zone** to `other_members = 14 - mm` (preserving the opposing zone's Master Channel; any active voices on reassigned channels receive a clean release/kill).
4. **Pitch Bend Sensitivity Reset:** Receiving an active MCM (`mm >= 1`) resets that zone's Pitch Bend Sensitivity to MPE defaults: **Member Channels = ±48 semitones**, **Master Channel = ±2 semitones**.

### 2.3 Per-Note (Member) vs. Global (Master) Expression Semantics

| Musical Axis / Message | Sent on **Member Channel** (`2..N+1` / `15..16-M`) | Sent on **Master Channel** (`1` or `16`) | Combined Voice Value |
| :--- | :--- | :--- | :--- |
| **X-Axis: Pitch Bend (`0xEn`)** | **Per-note Pitch Bend** (14-bit, default **±48 st**, configurable via RPN `00 00` on Member Ch) | **Global Zone Pitch Bend** (14-bit, default **±2 st**, configurable via RPN `00 00` on Master Ch) | **Additive:** `master_pb_st + member_pb_st`! |
| **Y-Axis: Slide / Timbre (`CC 74`)** | **Per-note Timbre / Brightness** (7-bit, or 14-bit if paired with CC 106? No — CC 74 is 7-bit only!) | **Global Zone Timbre** (applies to all notes in zone) | Additive/combined (Blood DSP exposes both raw `[0..1]` and bipolar `[-1..+1]` centered at `64`!) |
| **Z-Axis: Pressure (`0xDn`)** | **Per-note Pressure** via **Channel Pressure** (7-bit, NOT Poly AT `0xAn`!) | **Global Zone Pressure** (applies to all notes in zone) | `max` or additive (`clamp(master + member, 0, 1)`) |
| **Poly Key Pressure (`0xAn`)** | Not required by MPE v1.0, **accepted gracefully** for hybrid controllers | Ignored / fallback | Routes to `(ch, key)` pressure |
| **Strike / Release Vel (`0x9n`/`0x8n`)** | Per-note Note On & Note Off velocity (`0..127`) | Notes on Master Ch are **not MPE member notes** (only allowed if zone disabled; ignore or treat as global non-MPE mono fallback) | Voice `velocity` / `release_vel` |
| **Sustain (`CC 64`), Sostenuto (`CC 66`), Soft (`CC 67`)** | Spec says Master Ch only; Blood DSP also honors Member Ch `CC 64` as defensive fallback for non-compliant hosts! | **Applies to ALL Member Channels in Zone!** | Sustains all active member voices in zone |
| **Program Change (`0xCn`), Mod Wheel (`CC 1`), Volume (`CC 7`), Pan (`CC 10`), Reset (`CC 121`)** | Ignored for zone-wide globals (or per-member if synth explicitly maps it) | **Applies to entire Zone** | Zone-wide global state |

#### CRITICAL Anti-Pitch-Jump Rule: Note-Off Expression Latching (`M2-102-UM` §2.3)
Because an MPE controller immediately recycles Member Channel `c` (resetting Pitch Bend back to center `0x2000`, CC 74 to default, and Pressure to `0`, or sliding to a new note's pre-bend) **right after sending Note Off on channel `c`**, a naive synthesizer that keeps applying Member Channel `c`'s Pitch Bend to releasing/sustained voices produces **horrible audible pitch swoops when lifting fingers**!
- **Mandatory Blood DSP Rule:** On `Note Off` in MPE mode, **latch (freeze)** the releasing/sustained voice's `member_pb_st`, `member_cc74`, and `member_pressure` at their release-instant values (`latch_member_expr = true`). Subsequent Member Channel `c` messages affect ONLY the *next* Note On on channel `c`!
- **Master Channel Exception:** **Master Channel** Pitch Bend, Master CC 74, Master Channel Pressure, and Master Sustain (`CC 64`) **CONTINUE to modulate releasing and sustained voices** across the entire zone!

### 2.4 Voice Allocation, Pre-Note Expression & Non-MPE Graceful Fallback

1. **Keying Voices by `(group, channel, key)` — Simultaneous Same-Pitch Notes:**
   - MPE allows two fingers to play the exact same pitch (e.g., Middle C = `60`) simultaneously on Member Ch 2 and Member Ch 3 and bend them in opposite directions. `VoiceManager` MUST NEVER deduplicate active MPE voices solely by `key` — it MUST match by `(port/group, channel, key, note_id)`!
2. **Pre-Note Initial Expression Ordering:**
   - Per `M2-102-UM` §2.2, MPE controllers transmit initial `Pitch Bend`, `CC 74`, and `Channel Pressure` on Member Channel `c` **immediately before** `Note On` on `c`. Blood DSP caches each member channel's latest `(pb, cc74, pressure)` in `ChannelMidiState` and copies them into the new voice slot at `Note On` (instantaneous initial pitch/timbre with zero slew zip!), then switches to smoothed updates during sustain.
3. **Round-Robin Channel Allocation (for MPE Transmitters / Test Generators):**
   - Pick the first free Member Channel (least recently used, never the Master Channel) → if all busy, pick the Member Channel whose voice has been in Release longest → if still full, share the Member Channel with the lowest/highest sounding note (preferring a different pitch so Note Off stays unambiguous).
4. **Graceful Non-MPE Fallback & DAW Override Modes:**
   - On initialization, `MpeMode` defaults to **`Auto (MCM)`** with `lower_members = 0, upper_members = 0`: any host sending plain MIDI 1.0 works identically to a classic MIDI 1.0 synth (±2 st Pitch Bend, standard CC 74, standard Channel/Poly Aftertouch).
   - Because several DAWs (e.g., Logic Pro or Ableton tracks saved without re-sending MCM on load) can start streaming MPE without transmitting RPN `00 06`, Blood DSP also exposes a persisted plugin setting `MpeMode = AutoMcm | ForceLower15 | ForceSplit(L, U) | Off`.

---

## 3. MIDI 2.0 Specification Suite (`M2-104-UM`, `M2-115-U`, `M2-101-UM`, `M2-103-UM`)

Verified against MIDI Association `M2-104-UM` v1.1.2, `M2-115-U`, `M2-101-UM` v1.2, `M2-103-UM` v1.1, and Apple macOS `26.2` SDK `CoreMIDI/MIDIMessages.h`.

### 3.1 Universal MIDI Packet (UMP) Format (`M2-104-UM` v1.1.2)

Every UMP message consists of **1, 2, 3, or 4 unsigned 32-bit words** (`[u32; 4]` in host byte order in memory; network/big-endian on USB/Network MIDI 2.0 wires). The top 4 bits of `word0` (`MT = word0 >> 28`) **uniquely and permanently determine the packet's word length** across all future MIDI 2.0 revisions so parsers can always skip unknown MTs cleanly without losing framing:

| `MT` (Hex) | Words (Bits) | Group Field (`bits 27..24`) | Message Type Category (`M2-104-UM` & `CoreMIDI/MIDIMessages.h`) |
| :---: | :---: | :---: | :--- |
| **`0x0`** | **1** (32-bit) | None (group-less) | **Utility Messages:** `0x0` NOOP, `0x1` JR Clock (16-bit, 1/31250 s = 32 µs ticks), `0x2` JR Timestamp (16-bit), `0x3` Delta Clockstamp Ticks Per Quarter Note (`DCTPQ`, 16-bit), `0x4` Delta Clockstamp Ticks Since Last Event (`DC`, 20-bit). |
| **`0x1`** | **1** (32-bit) | `0..15` | **System Real Time & System Common:** `0xF1` MTC, `0xF2` SPP, `0xF3` Song Select, `0xF6` Tune Request, `0xF8` Clock, `0xFA` Start, `0xFB` Continue, `0xFC` Stop, `0xFE` Active Sensing, `0xFF` Reset. *(Excludes `0xF0`/`0xF7`!)* |
| **`0x2`** | **1** (32-bit) | `0..15` | **MIDI 1.0 Channel Voice ("MIDI-1UP"):** `[0x2][grp][stat][ch][0 d1][0 d2]`. Zero Running Status; 16 Groups = 256 MIDI 1.0 channels. |
| **`0x3`** | **2** (64-bit) | `0..15` | **Data 64-bit (SysEx7):** `status` nibble (`0`=Complete, `1`=Start, `2`=Continue, `3`=End), `num_bytes` (`0..6`), up to 6 7-bit payload bytes (`F0`/`F7` omitted!). |
| **`0x4`** | **2** (64-bit) | `0..15` | **MIDI 2.0 Channel Voice:** Full 16-bit velocity, 32-bit CCs/PB/Pressure, atomic RPN/NRPN/PC, and first-class Per-Note Controllers (§3.2). |
| **`0x5`** | **4** (128-bit) | `0..15` | **Data 128-bit:** **SysEx8** (`status 0..3`, `num_bytes 1..14` incl. `streamID`, full 8-bit binary payload up to 13 data bytes/packet!) and **Mixed Data Set (MDS)** (`status 0x8` Header, `0x9` Payload, up to 14 bytes/packet). |
| `0x6`, `0x7` | **1** (32-bit) | Reserved | Reserved for future 32-bit definitions. |
| `0x8`..`0xA` | **2** (64-bit) | Reserved | Reserved for future 64-bit definitions. |
| `0xB`, `0xC` | **3** (96-bit) | Reserved | Reserved for future 96-bit definitions. |
| **`0xD`** | **4** (128-bit) | `0..15` | **Flex Data (128-bit):** `format` (2b), `address` (2b: channel/group), `channel` (4b), `statusBank` (8b), `status` (8b), 3×32-bit data words — carries Set Tempo, Set Time Signature, Set Metronome, Set Key Signature, Set Chord Name, and UTF-8 Performance Text/Lyrics! |
| `0xE` | **4** (128-bit) | Reserved | Reserved for future 128-bit definitions. |
| **`0xF`** | **4** (128-bit) | None (group-less) | **UMP Stream Messages:** `format` (2b), 10-bit `status` (`0x00` Endpoint Discovery, `0x01` Endpoint Info, `0x02` Device Identity, `0x03` Endpoint Name, `0x04` Product Instance ID, `0x05/0x06` Stream Config Req/Notify [MIDI 1.0 vs 2.0 + JR Timestamps], `0x10..0x12` Function Block Discovery/Info/Name, `0x20/0x21` Start/End of Clip for `.midi2` files). |

### 3.2 MIDI 2.0 Channel Voice Messages (`MT = 0x4`, 64-bit) — Complete Bit-Level Reference

Every `MT = 0x4` packet has the uniform header:
`word0 = [0x4 : 4b][group : 4b][status : 4b][channel : 4b][index_hi (byte3) : 8b][index_lo (byte4) : 8b]`  
`word1 = [32-bit payload]`

| Status (`word0[23:20]`) | Message Name | `byte3` (`word0[15:8]`) | `byte4` (`word0[7:0]`) | `word1` (`[31:0]`) Payload Layout |
| :---: | :--- | :--- | :--- | :--- |
| **`0x0`** | **Registered Per-Note Controller (RPNC)** | Note # (`0..127`) | RPNC Index (`0..127`, Table 22) | **32-bit** value (unsigned or Q7.25 for `#3`) |
| **`0x1`** | **Assignable Per-Note Controller (APNC)** | Note # (`0..127`) | APNC Index (`0..127`) | **32-bit** unsigned value |
| **`0x2`** | **Registered Controller (RPN)** | Bank / MSB (`0..127`) | Index / LSB (`0..127`) | **32-bit** unsigned value *(single atomic packet!)* |
| **`0x3`** | **Assignable Controller (NRPN)** | Bank / MSB (`0..127`) | Index / LSB (`0..127`) | **32-bit** unsigned value *(single atomic packet!)* |
| **`0x4`** | **Relative Registered Controller** | Bank / MSB (`0..127`) | Index / LSB (`0..127`) | **32-bit two's-complement signed `i32`** delta |
| **`0x5`** | **Relative Assignable Controller** | Bank / MSB (`0..127`) | Index / LSB (`0..127`) | **32-bit two's-complement signed `i32`** delta |
| **`0x6`** | **Per-Note Pitch Bend** | Note # (`0..127`) | Reserved (`0x00`) | **32-bit** unsigned centered at **`0x8000_0000`** |
| **`0x8`** | **Note Off** | Note # (`0..127`) | Attribute Type (`0..3`) | `[31:16]` **16-bit Release Vel** \| `[15:0]` **16-bit Attr Data** |
| **`0x9`** | **Note On** | Note # (`0..127`) | Attribute Type (`0..3`) | `[31:16]` **16-bit Velocity** *(0 is valid!)* \| `[15:0]` **16-bit Attr Data** |
| **`0xA`** | **Poly Pressure** | Note # (`0..127`) | Reserved (`0x00`) | **32-bit** unsigned pressure |
| **`0xB`** | **Control Change** | CC Index (`0..127`) | Reserved (`0x00`) | **32-bit** unsigned value *(no 14-bit MSB/LSB pairing needed!)* |
| **`0xC`** | **Program Change** | Reserved (`0x00`) | Option Flags (`bit 0 = Bank Valid`) | `[31:24]` Program (`0..127`) \| `[23:16]` `0` \| `[15:8]` Bank MSB \| `[7:0]` Bank LSB |
| **`0xD`** | **Channel Pressure** | Reserved (`0x00`) | Reserved (`0x00`) | **32-bit** unsigned channel pressure |
| **`0xE`** | **Channel Pitch Bend** | Reserved (`0x00`) | Reserved (`0x00`) | **32-bit** unsigned centered at **`0x8000_0000`** |
| **`0xF`** | **Per-Note Management** | Note # (`0..127`) | Option Flags (`bit 1 = D`, `bit 0 = S`) | Reserved (`0x0000_0000`) |

#### Crucial MIDI 2.0 Channel Voice Semantics

1. **Note On Velocity `0` & Attribute Types (`0x00..0x03`, Pitch 7.9):**
   - **Note On with `velocity16 == 0x0000` is NEVER Note Off in MIDI 2.0!** It triggers a valid minimum-velocity Note On (e.g., silent key depression for sympathetic piano string resonance). Note Off is ALWAYS explicit status `0x8`.
   - **Attribute Types** (`CoreMIDI/MIDIMessages.h:122`): `0x00` None, `0x01` Manufacturer Specific, `0x02` Profile Specific, **`0x03` Pitch 7.9**.
   - **Pitch 7.9 (`0x03`):** Unsigned 16-bit fixed-point value where `bits 15..9` = integer semitone (`0..127` in equal temperament, `60` = Middle C) and `bits 8..0` = fractional semitone in `1/512` increments (`100 / 512 ≈ 0.1953125 cents` resolution!). Formula: `semitones = (raw_u16 as f64) / 512.0`. Pitch 7.9 sets the note's **absolute initial pitch** (overriding equal-temperament key number, MTS, and prior Pitch 7.25 for that note), while `byte3` (Note Number `0..127`) remains the voice's addressing key for Note Off and Per-Note Controllers!

2. **Registered Per-Note Controllers (`status = 0x0`, `M2-104-UM` Appendix A Table 22):**

| RPNC Index | Name | Data Encoding / Semantics | Blood DSP Mapping |
| :---: | :--- | :--- | :--- |
| **`1`** | **Modulation** | 32-bit unipolar (`0..1`) | Per-voice Vibrato / ModMatrix `PerNoteMod` |
| **`2`** | **Breath** | 32-bit unipolar (`0..1`) | ModMatrix `PerNoteBreath` |
| **`3`** | **Pitch 7.25** | **Fixed-point `Q7.25`** (`bits 31..25` = semitones `0..127`; `bits 24..0` = fraction `1/2²⁵` st ≈ `2.98×10⁻⁶` cents!). **Absolute pitch target** for the note! | `VoiceSlot.expr_abs_pitch_st` (overrides key + Pitch 7.9 live!) |
| **`7`** | **Volume** | 32-bit unipolar (`0..1`) | `VoiceSlot.expr_volume` (matches CLAP `VOLUME`) |
| **`8`** | **Balance** | 32-bit bipolar centered at `0x8000_0000` | Stereo voice balance |
| **`10`** | **Pan** | 32-bit bipolar centered at `0x8000_0000` (`-1..+1`) | `VoiceSlot.expr_pan` (matches CLAP `PAN`) |
| **`11`** | **Expression** | 32-bit unipolar (`0..1`) | `VoiceSlot.expr_expression` (matches CLAP `EXPRESSION`) |
| **`70`** | **Sound Controller 1** | Sound Variation (32-bit) | ModMatrix `PerNoteSc1` |
| **`71`** | **Sound Controller 2** | Timbre / Harmonic Intensity / Resonance (32-bit) | ModMatrix `PerNoteResonance` |
| **`72`** | **Sound Controller 3** | Release Time (32-bit) | ModMatrix `PerNoteRelease` |
| **`73`** | **Sound Controller 4** | Attack Time (32-bit) | ModMatrix `PerNoteAttack` |
| **`74`** | **Sound Controller 5** | **Brightness / Filter Cutoff** (32-bit) | `VoiceSlot.expr_brightness` (matches MPE CC 74 & CLAP `BRIGHTNESS`!) |
| **`75`** | **Sound Controller 6** | Decay Time (32-bit) | ModMatrix `PerNoteDecay` |
| **`76`** | **Sound Controller 7** | Vibrato Rate (32-bit) | ModMatrix `PerNoteVibRate` |
| **`77`** | **Sound Controller 8** | **Vibrato Depth** (32-bit) | `VoiceSlot.expr_vibrato` (matches CLAP `VIBRATO`!) |
| **`78`** | **Sound Controller 9** | Vibrato Delay (32-bit) | ModMatrix `PerNoteVibDelay` |
| **`79`** | **Sound Controller 10** | Undefined / User Sound Control (32-bit) | ModMatrix `PerNoteSc10` |
| **`91..95`** | **Effects 1–5 Depth** | `91` Reverb (`RP-023`), `92` Tremolo, `93` Chorus (`RP-023`), `94` Detune, `95` Phaser | Per-note FX send / ModMatrix slots |

3. **Per-Note Pitch Bend (`status = 0x6`) & Sensitivity (`Registered Controller 00 07`):**
   - Applies a **relative** pitch deviation to all active (non-detached) voice(s) on `(group, channel, note)` using a 32-bit unsigned value centered at `0x8000_0000` (`[-1.0, +1.0] * pn_pb_sensitivity_st`), **additive** with Channel Pitch Bend (`0xE`)!
   - **Sensitivity Range Semantics (`M2-104-UM` v1.1.2):** Configured channel-wide via **Registered Controller (`status = 0x2`) Bank `0x00`, Index `0x07`** (*Sensitivity of Per-Note Pitch Bend*, encoded in Q7.25 semitones, supporting up to ~±127.99 st). Because `M2-104-UM` leaves the power-on default to the active Profile or synth (e.g., `±48 st` for MPE-style expressive instruments vs. `±2 st` for traditional keyboard profiles), **Blood DSP defaults Per-Note Pitch Bend sensitivity to `±48.0 st`** (matching MPE hardware & Logic/Bitwig expressive surfaces) while immediately honoring any incoming Registered Controller `00 07` (and exposing a per-patch override).

4. **Per-Note Management (`status = 0xF`) — Solving Overlapping Same-Key Notes:**
   - Option Flags (`byte4`, verified in `CoreMIDI/MIDIMessages.h:134-137`):
     - **`D` (`bit 1 = 0x02`, Detach):** Detaches currently sounding/releasing voices on `(group, channel, note)` from all subsequent Per-Note Controllers (`0x0`, `0x1`), Poly Pressure (`0xA`), and Per-Note Pitch Bend (`0x6`). **Exact MIDI 2.0 equivalent of MPE Note-Off latching** — allows a newly struck note on the same `(channel, key)` to bend/slide freely without disturbing a sustained/releasing tail on that exact same key!
     - **`S` (`bit 0 = 0x01`, Reset):** Resets cached Per-Note Controller & Per-Note Pitch Bend states for `(group, channel, note)` back to their default values (`0` / `0x8000_0000`).
     - Both bits may be set simultaneously (`0x03`: Detach existing voices AND reset per-note state for the incoming note).

### 3.3 Exact MIDI 1.0 ↔ MIDI 2.0 Bit-Scaling & Translation Rules (`M2-104-UM` Appendix D & `M2-115-U`)

Simple left-shifting (`v7 << 25`) fails at the top end (`127 << 25 = 0xFE00_0000 != 0xFFFF_FFFF`), while naive linear floating-point scaling (`v7 * (2³²-1) / 127`) drifts the center value (`64 * 4294967295 / 127 = 0x8102_0408 != 0x8000_0000`, causing audible detuning on Pitch Bend and Pan!).

`M2-115-U` (*MIDI 2.0 Bit Scaling and Resolution*) and `M2-104-UM` Appendix D solve both problems via the **Min-Center-Max Bit-Repeat Upscaling Algorithm (`scaleUp`)**:
- **Lower half (`0 <= v <= center`, where `center = 1 << (srcBits - 1)`):** Pure left shift `v << (dstBits - srcBits)`. Guarantees `0 -> 0` and exact `center -> 1 << (dstBits - 1)`.
- **Upper half (`v > center`):** Shift `v` left by `scaleBits = dstBits - srcBits`, take `r = v & ((1 << (srcBits - 1)) - 1)` (the lower `repeatBits = srcBits - 1` bits), and tile `r` MSB-first across the remaining `scaleBits` low bits!

#### Exact Closed-Form Branchless-Friendly Formulas & Verified Test Vectors

| Conversion | Formula for `v <= center` | Formula for `v > center` (`r = v & repeat_mask`) | `min (0)` | `center` | `center + 1` | `max` |
| :--- | :--- | :--- | :---: | :---: | :---: | :---: |
| **7 → 16 bit** (Vel) | `v << 9` | `(v << 9) \| (r << 3) \| (r >> 3)` (`r = v & 0x3F`) | `0x0000` | `0x8000` | `0x8208` | `0xFFFF` |
| **7 → 32 bit** (CC/AT) | `v << 25` | `(v << 25) \| (r << 19) \| (r << 13) \| (r << 7) \| (r << 1) \| (r >> 5)` | `0x00000000` | `0x80000000` | `0x82082082` | `0xFFFFFFFF` |
| **14 → 32 bit** (PB/RPN) | `v << 18` | `(v << 18) \| (r << 5) \| (r >> 8)` (`r = v & 0x1FFF`) | `0x00000000` | `0x80000000` | `0x80040020` | `0xFFFFFFFF` |
| **16 → 32 bit** | `v << 16` | `(v << 16) \| (r << 1) \| (r >> 14)` (`r = v & 0x7FFF`) | `0x00000000` | `0x80000000` | `0x80010002` | `0xFFFFFFFF` |
| **Downscale (`src -> dst`)** | `val >> (srcBits - dstBits)` | Exact bit-for-bit inverse of `scaleUp` for every input! | `0` | Exact center | Exact `center+1` | Exact max |

> **CRITICAL Appendix D.2 / D.3 Velocity-0 Translation Rule:**
> 1. **MIDI 1.0 → MIDI 2.0:** `NoteOn(vel7 == 0)` MUST translate to MIDI 2.0 **`NoteOff(vel16 = 0x0000)`** (NOT Note On!). `NoteOn(vel7 == 1)` scales to `0x0200`.
> 2. **MIDI 2.0 → MIDI 1.0:** For `NoteOn(vel16)`, compute `v7 = vel16 >> 9`. **If `v7 == 0` (covering `vel16 in 0x0000..0x01FF`), clamp `v7 = 1`!** Never emit MIDI 1.0 `NoteOn(vel7 = 0)`, or downstream MIDI 1.0 gear will treat the quiet note as a Note Off!
> 3. **Program Change & RPN/NRPN Translation:** MIDI 1.0 `CC 0` (Bank MSB) + `CC 32` (Bank LSB) are cached silently and emitted atomically with `Bank Valid = 1` inside MIDI 2.0 `Program Change (0xC)`. MIDI 1.0 `CC 101/100` (or `99/98`) + `CC 6/38` translate into atomic MIDI 2.0 `Registered (0x2)` / `Assignable (0x3)` Controllers using `scale_14_to_32`!

### 3.4 MIDI-CI v1.2 (`M2-101-UM`), Profiles, & Property Exchange (`M2-103-UM`): Plugin vs. OS Boundaries

MIDI-CI runs over Universal Non-Real-Time SysEx (`7E <device_id> 0D <sub_id> ...`) identified by random 28-bit **MUIDs** and covers four domains: Discovery, Protocol Negotiation *(superseded for native UMP devices by Stream Configuration `MT=0xF`)*, **Profile Configuration**, **Property Exchange (JSON)**, and Process Inquiry.

#### Standard Adopted MIDI-CI Profiles (5-Byte IDs, Prefix `0x7E` = Standard Universal Profile)

| Profile | Spec ID | 5-Byte Profile ID (`CoreMIDI/MIDIUMPCIProfile.h`) | Relevance to Blood DSP Plugins |
| :--- | :---: | :--- | :--- |
| **Default Control Change Mapping** | `M2-113-UM` | `7E 21 00 00 00` | Locks standard CCs (7 Vol, 10 Pan, 64 Sustain, 74 Brightness) across synths & FX. |
| **MPE Profile** | `M2-120-UM` | `7E 31 00 <ver> <lvl>` | Standardized MPE zone auto-negotiation alongside legacy RPN `00 06` MCM. |
| **Drawbar Organ Profile** | `M2-121-UM` | `7E 20 01 00 00` | Auto-maps physical controller faders to drawbars/rotary controls. |
| **Piano / GM2 Profiles** | `M2-105-UM`+ | `0x7E`-prefixed standard IDs | Standardizes pedals, velocity curves, and piano registered controllers. |

#### Real-World 2025–2026 Architectural Boundary: What Belongs in Plugins vs. DAWs/OS Stacks

1. **OS MIDI Stacks own hardware discovery & MIDI-CI:** Apple CoreMIDI (`MIDIUMPEndpointManager`, `MIDICIDeviceManager`, `MIDIUMPCIProfile` in macOS 15/26 SDK — explicitly documented as *"not realtime-safe"*), Microsoft Windows MIDI Services (`midisrv.exe`, GA Feb 2026), and Linux ALSA UMP own USB MIDI 2.0 Function Blocks, Endpoint Discovery (`MT=0xF`), and hardware MIDI-CI sessions.
2. **DAWs mediate MIDI-CI & Property Exchange for plugins:** Mainstream DAWs (**Logic Pro**, **Cubase 14/15**, **Bitwig Studio**, **Ableton Live**, **REAPER**) handle hardware MIDI-CI/Property Exchange (e.g., NI Kontrol MK3 / Korg Keystage auto-mapping) at the host layer and project parameters/events to plugins through plugin-format APIs (`clap.params` + `CLAP_EVENT_MIDI2`, VST3 `IEditController` + `IMidiMapping2`, AU `AUParameterTree` + `AudioUnitMIDIProtocol`). Plugins MUST NEVER perform JSON Property Exchange parsing on the real-time audio thread!
3. **Blood DSP Future-Proofing Strategy:** Declare optional `supported_profiles: [MidiCiProfileId]` in `PluginMeta` (static metadata) and reuse `blood_dsp_params.ParamSpec` to generate MIDI-CI Property Exchange JSON (`ResourceList`, `ChCtrlList`, `ProgramList`) **only on the non-RT Main/Worker thread** for **Standalone** builds (CoreMIDI / Windows MIDI Services) and any future DAW MIDI-CI plugin extension!

---

## 4. Exact Cross-Format Plugin Hosting & OS/Web Stack Mapping

### 4.1 Complete Cross-Format MIDI 1.0 / MPE / MIDI 2.0 Capability Matrix

| Target Format / Stack | MIDI 1.0 Delivery | MPE v1.0 Delivery | Native MIDI 2.0 UMP | Per-Note Expression (Non-UMP) | MIDI Output API | Exact Primary SDK Entry / Caveat |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **CLAP `1.2.11`** | `CLAP_EVENT_MIDI` (3B) + `MIDI_SYSEX` | `CLAP_NOTE_DIALECT_MIDI_MPE` or translated to `NOTE_EXPR` | **YES (Full `[u32; 4]`!)** `CLAP_EVENT_MIDI2` + `CLAP_NOTE_DIALECT_MIDI2` | **First-class:** `CLAP_EVENT_NOTE_EXPRESSION` (7 axes) + `CLAP_EVENT_PARAM_MOD` + `NOTE_END` | `out_events->try_push()` (all dialects!) | Cleanest superset; Blood DSP advertises **all 4 dialects** simultaneously! |
| **VST3 `3.8.0` / `3.8.1`** | `IEventList` (Notes/PolyAT/SysEx) + **`IMidiMapping`** (CC/PB/ChAT via virtual params!) | `INoteExpressionController` (`kTuningTypeID`, `kBrightnessTypeID`, etc.) OR multi-ch `IMidiMapping` | **Partial (Mapped, NOT raw UMP!):** SDK 3.8 **`IMidiMapping2`** + **`IMidiLearn2`** (`Midi2Controller` RPN/NRPN) + `INoteExpression` | `kNoteExpressionValueEvent` (`kVolume..kBrightness` + `kCustomStart=100000`) + `NoteOnEvent.tuning` (cents) | `IEventList::addEvent()` (`kNoteOn/Off`, **`kLegacyMIDICCOutEvent`**) + `IMidiMapping2(kOutput)` | **No raw UMP event in `IEventList`!** SDK 3.8.1 changed `Midi2Controller` struct ABI; `IMidiMapping2` maps MIDI 2.0 RPN/NRPN to `IParameterChanges`. |
| **AUv2 (macOS `26.2` SDK)** | `kMusicDeviceMIDIEventSelect` (`0x0101`) + `SysEx` (`0x0102`) | Multi-ch via `MIDIEvent` / `MIDIEventList` (Logic Pro MIDI Mono Mode) | **YES (Native UMP!)** `kMusicDeviceMIDIEventListSelect` (`0x0107`) + `AudioUnitMIDIProtocol = 64` (`kMIDIProtocol_2_0`) | `MusicDeviceStartNote` (`0x0105`, fractional `Float32 mPitch`, `NoteInstanceID`) | `kAudioUnitProperty_MIDIOutputEventListCallback` (`63`) + legacy `48` | Host sets `HostMIDIProtocol` (`65`) → callback (`63`) → queries `AudioUnitMIDIProtocol` (`64`) → `Initialize`. OS auto-translates! |
| **AUv3 (macOS/iOS `26.2`)** | `AURenderEventMIDI` (`8`) + `MIDISysEx` (`9`) | Multi-ch via `AURenderEventMIDI` / `MIDIEventList` | **YES (Native UMP!)** `AURenderEventMIDIEventList` (`10`) + `AudioUnitMIDIProtocol` | Same UMP `MT=0x4` per-note controllers | `MIDIOutputEventListBlock` (preferred) + `MIDIOutputEventBlock` | Identical UMP pipeline on macOS & iOS; set `MIDIOutputBufferSizeHint` (`66`) for heavy arps (`PathogenArp`)! |
| **LV2 `1.18.10`** | `midi:MidiEvent` in `atom:Sequence` | **YES** (transparent 16-ch MPE over `midi:MidiEvent`) | **No official standard yet** (experimental `atsushieno/lv2-midi2` only) | Custom Atom/Patch only | `midi:MidiEvent` written to `atom:AtomPort` output | Blood DSP gets full MIDI 1.0 + 14-bit CC + RPN/NRPN + MPE in LV2 today; trivial hook for future LV2 UMP URID. |
| **macOS CoreMIDI (Standalone)** | Deprecated `MIDIPacketList` or UMP `kMIDIProtocol_1_0` | Full over UMP `MT=0x2` | **YES (Native UMP!)** `MIDIInputPortCreateWithProtocol(..., kMIDIProtocol_2_0)` | Full UMP `MT=0x4` + `MIDICIDeviceManager` / `MIDIUMPCIProfile` | `MIDISendEventList` + `MIDISourceCreateWithProtocol` | macOS 11+ / 14.4+ floor means native UMP is guaranteed on 100% of Blood DSP macOS targets! |
| **Windows MIDI Services (Win11)** | Legacy WinMM / WinRT (auto-translated by `midisrv.exe`) | Full over UMP `MT=0x2` | **YES (Native UMP! GA Feb 2026)** `Microsoft.Windows.Devices.Midi2` | Full UMP `MT=0x4` + multi-client ports + USB MIDI 2.0 class driver | `MidiEndpointConnection.SendMessageWords(...)` | Runtime-probe `Microsoft.Windows.Devices.Midi2`; graceful fallback to WinMM on Win10 / unpatched Win11. |
| **Linux ALSA UMP & PipeWire** | Legacy `snd_seq_event_t` / `SPA_CONTROL_Midi` | Full over UMP / legacy | **YES (Kernel 6.5+ / `alsa-lib` 1.2.10+)** `snd_seq_ump_event_t` (`ump[4]`) & PipeWire **`SPA_CONTROL_UMP`** | Full UMP `MT=0x4` + kernel auto-translation for legacy clients | `snd_seq_ump_event_output()` / `SPA_CONTROL_UMP` | Native sample-accurate UMP across PipeWire graphs & ALSA sequencer! |
| **WebMIDI & WAM 2.0 (`wasm32`)** | W3C `MIDIInput` / `wam-midi` (byte arrays) | `wam-mpe` / multi-ch `wam-midi` | **In Progress (W3C WebMIDI 2.0 proposal)** | `wam-mpe` / WAM 2.0 typed events | `MIDIOutput.send()` / `wam-midi` out | Same pure-Blood `blood_dsp_midi` normalizer compiles cleanly to `wasm32-unknown`! |

### 4.2 CLAP `1.2.11` Integration Details (`include/clap/{events,ext/note-ports}.h`)

CLAP provides the single cleanest multi-dialect contract (`include/clap/ext/note-ports.h`):
- **Advertise all 4 dialects:** `supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE | CLAP_NOTE_DIALECT_MIDI2`.
- **Smart `preferred_dialect` policy:**
  - **Instruments (`Awakth`, `ThreeOhThree`, `NineOhNine`):** Set `preferred_dialect = CLAP_NOTE_DIALECT_CLAP` so Bitwig/REAPER deliver native `CLAP_EVENT_NOTE_ON` + `CLAP_EVENT_NOTE_EXPRESSION` + per-`note_id` `CLAP_EVENT_PARAM_MOD`, while **simultaneously accepting** `CLAP_EVENT_MIDI` (plain + MPE) and `CLAP_EVENT_MIDI2` (`clap_event_midi2_t { clap_event_header_t header; uint16_t port_index; uint32_t data[4]; }`) on the exact same port!
  - **Pure MIDI Processors (`PathogenArp`):** Advertise `CLAP_NOTE_DIALECT_MIDI | MIDI_MPE | MIDI2 | CLAP` and pass/generate matching output events (preserving Pitch 7.9 / Per-Note Expression where applicable).
- **Exact CLAP Note Expression ↔ Blood DSP Normalization (`include/clap/events.h`):**
  - `CLAP_NOTE_EXPRESSION_VOLUME (0)`: `0 < x <= 4` (`20 * log10(x)` dB; `1.0` = unity) → `VoiceSlot.expr_volume`
  - `CLAP_NOTE_EXPRESSION_PAN (1)`: `[0.0 .. 1.0]` (`0.5` center) → `VoiceSlot.expr_pan = x * 2.0 - 1.0`
  - `CLAP_NOTE_EXPRESSION_TUNING (2)`: `[-120.0 .. +120.0]` semitones → `VoiceSlot.expr_tuning`
  - `CLAP_NOTE_EXPRESSION_VIBRATO (3)`, `EXPRESSION (4)`, `BRIGHTNESS (5)`, `PRESSURE (6)`: `[0.0 .. 1.0]` → direct 1:1 columns!
  - Emit `CLAP_EVENT_NOTE_END` whenever a voice transitions to `Free` so CLAP hosts reclaim polyphonic modulators cleanly.

### 4.3 VST3 `3.8.0` / `3.8.1` & `clap-wrapper` Integration Details

Steinberg's VST3 architecture deliberately **abstracts away raw MIDI** in favor of parameters and Note Expressions — even after SDK 3.8.0's MIDI 2.0 additions (`pluginterfaces/vst/ivstmidimapping2.h`, `ivstmidilearn.h`, `ivstnoteexpression.h`, `ivstevents.h`):

1. **Incoming Notes & Per-Note Expression (`IEventList` + `INoteExpressionController`):**
   - `kNoteOnEvent` carries `channel`, `pitch`, `tuning` (float cents!), `velocity` (float `0..1`), `length`, and `noteId`.
   - `kPolyPressureEvent` carries `channel`, `pitch`, `pressure` (float `0..1`), and `noteId`.
   - `kNoteExpressionValueEvent` carries `typeId` (`kVolumeTypeID=0`, `kPanTypeID=1`, `kTuningTypeID=2` [bipolar centered at `0.5`, range from `NoteExpressionTypeInfo` e.g. ±120 st], `kVibratoTypeID=3`, `kExpressionTypeID=4`, `kBrightnessTypeID=5`, `kCustomStart=100000+`), `noteId`, and normalized `double value` (`0..1`).
2. **Legacy `IMidiMapping` vs. VST3 SDK 3.8.0 / 3.8.1 `IMidiMapping2` & `IMidiLearn2`:**
   - **Legacy `IMidiMapping` (`ivsteditcontroller.h`):** Hosts do NOT put MIDI CC, Pitch Bend (`kPitchBend = 129`), or Channel Pressure (`kAfterTouch = 128`) into `IEventList`. Plugins expose virtual hidden `ParamID`s (`< 0x8000_0000` for FL Studio!) and map `(bus, ch, ctrl) -> ParamID` so hosts inject them as `IParameterChanges`.
   - **New VST3 3.8.0+ `IMidiMapping2` (`ivstmidimapping2.h`):** Supersedes `IMidiMapping` with bidirectional (`BusDirections`: `kInput` and `kOutput`!) list queries:
     - `getNumMidi2ControllerAssignments(BusDirections)` / `getMidi2ControllerAssignments(direction, const Midi2ControllerParamIDAssignmentList*)`
     - `getNumMidi1ControllerAssignments(BusDirections)` / `getMidi1ControllerAssignments(direction, const Midi1ControllerParamIDAssignmentList*)`
     - `Midi2Controller` identifies MIDI 2.0 **Registered** and **Assignable** Controllers via `isRegisteredController`, `bank` (`0..127`), and `index` (`0..127`) — mapping UMP `MT=0x4` Registered/Assignable Controllers directly to VST3 `ParamID`s! *(Important: pin **`vst3sdk v3.8.1_build_84+`** because 3.8.1 fixed a cross-compiler ABI layout bug in `Midi2Controller`!)*
   - **New `IMidiLearn2` (`ivstmidilearn.h`):** Adds `onLiveMidi2ControllerInput(...)` alongside `onLiveMidi1ControllerInput(...)`; dynamic remappings notify the host via `IComponentHandler::restartComponent(kMidiCCAssignmentChanged)`.
   - **MIDI Output (`ivstevents.h`):** Outgoing notes use `kNoteOnEvent`/`kNoteOffEvent`; outgoing MIDI 1.0 CCs/PB/AT/PC use `kLegacyMIDICCOutEvent` (`controlNumber 0..255`, `channel`, `value`, `value2`); outgoing MIDI 2.0 controllers can also be advertised via `IMidiMapping2(kOutput)`.
3. **Phase 1 (`clap-wrapper` v0.14.0) vs. Phase 2 Direct VST3 C99 Shim (`vst3_c_api.h`):**
   - In **Phase 1**, `clap-wrapper` maps `CLAP_NOTE_DIALECT_CLAP` + `clap.plugin-info-as-vst3/0` (`getNumMIDIChannels`, `supportedNoteExpressions`) to VST3 `IEventList`, `INoteExpressionController` (giving `Awakth` full Cubase/Studio One/Bitwig MPE & Note Expression!), and legacy `IMidiMapping`, while `CLAP_EVENT_MIDI` bridges legacy MIDI. Note that `clap-wrapper` v0.14.0 does **not** yet wire VST3 3.8 `IMidiMapping2` or AUv2 `kMusicDeviceMIDIEventListSelect` to `CLAP_EVENT_MIDI2`.
   - In **Phase 2**, Blood DSP's direct `shims/vst3` (`vst3_c_api.h`, BSD-3) and `shims/auv2` (`AudioComponentPlugInInterface`) wire **VST3 3.8.1 `IMidiMapping2`/`IMidiLearn2`** and **AUv2 `kMusicDeviceMIDIEventListSelect` (`kMIDIProtocol_2_0`)** directly into `BloodEventV1` (`BLOOD_EVT_MIDI2_UMP`) with zero user plugin changes!

### 4.4 Audio Unit (AUv2 & AUv3, Verified Against macOS `26.2` SDK Headers)

Apple's CoreAudio stack provides the **most complete native MIDI 2.0 UMP plugin ABI** among mainstream commercial formats:
- **AUv2 Entry & Properties (`MusicDevice.h:375`, `AudioUnitProperties.h:949-957`):**
  - Implement selector **`kMusicDeviceMIDIEventListSelect = 0x0107`** (macOS 12+, `CA_REALTIME_API`) alongside legacy `kMusicDeviceMIDIEventSelect` (`0x0101`) and `kMusicDeviceSysExSelect` (`0x0102`). Exact sample timing rule (`MusicDevice.h:269`): `sampleOffset = inOffsetSampleFrame + evtList->packet[i].timeStamp`.
  - Return `kMIDIProtocol_2_0` (`= 2`) for **`kAudioUnitProperty_AudioUnitMIDIProtocol` (`= 64`)**! CoreAudio's Audio Unit bridge automatically up-translates legacy MIDI 1.0 hosts to UMP `MT=0x4` and down-translates MIDI 2.0 output when a host sets `kAudioUnitProperty_HostMIDIProtocol` (`= 65`) to `kMIDIProtocol_1_0`!
  - Support outgoing UMP via **`kAudioUnitProperty_MIDIOutputEventListCallback` (`= 63`)** (and set **`kAudioUnitProperty_MIDIOutputBufferSizeHint` (`= 66`)** for high-density arpeggiators like `PathogenArp` to avoid `kAudioUnitErr_MIDIOutputBufferFull`).
  - Exact host setup order mandated in `AudioUnitProperties.h:818-828`: set `HostMIDIProtocol` (`65`) → set `MIDIOutputEventListCallback` (`63`) → query `AudioUnitMIDIProtocol` (`64`) → `AudioUnitInitialize()`.
- **AUv3 (`AUAudioUnit.h:694-756`, `AUAudioUnitImplementation.h:118-174`):**
  - Override `AudioUnitMIDIProtocol` to return `kMIDIProtocol_2_0`.
  - Inside `internalRenderBlock` (`CA_REALTIME_API` — **C/Obj-C/Blood only, never Swift!**), iterate `realtimeEventListHead` handling **`AURenderEventMIDIEventList` (`= 10`, `AUMIDIEventList`)** alongside `AURenderEventMIDI` (`8`) and `AURenderEventMIDISysEx` (`9`).
  - Emit outgoing MIDI via `MIDIOutputEventListBlock` (preferred over `MIDIOutputEventBlock`).
- **Logic Pro Real-World Quirks:**
  - When Logic Pro's *Settings → MIDI → General → MIDI 2.0* is enabled, Logic queries `AudioUnitMIDIProtocol == kMIDIProtocol_2_0` and delivers native 64-bit UMP `MT=0x4` messages (high-res 16-bit velocities, 32-bit CCs, per-note expression) straight to both AUv2 and AUv3!
  - For MPE controllers (e.g., ROLI Seaboard / LinnStrument), Logic uses *MIDI Mono Mode* (Common Base Channel 1 or 16 + configurable Pitch Bend Range) and transmits MPE zones over standard 16-channel events — handled identically by Blood DSP's `MidiNormalizer` whether delivered as `MT=0x2`, `MT=0x4`, or legacy `MusicDeviceMIDIEvent`!

### 4.5 LV2 `1.18.10` (`lv2/midi/midi.h`)

- **Current Standard:** Verified locally in `/opt/homebrew/include/lv2/midi/midi.h`: `LV2_MIDI__MidiEvent` carries raw MIDI 1.0 byte messages (Running Status forbidden) inside `atom:Sequence` ports (`events_in` / `events_out`). MPE works out of the box across all 16 channels inside `midi:MidiEvent`.
- **MIDI 2.0 / UMP Status (2026):** Confirmed from LV2 / Ardour primary sources: **no official `drobilla`-ratified LV2 UMP Atom extension exists yet** (only experimental community prototypes such as `atsushieno/lv2-midi2`). Ardour and standard LV2 hosts continue routing `midi:MidiEvent`.
- **Blood DSP Strategy:** `shims/lv2/lv2_adapter.c` feeds every `midi:MidiEvent` into `BLOOD_EVT_MIDI1` / `BLOOD_EVT_MIDI_SYSEX` (delivering full MIDI 1.0 + 14-bit CC + RPN/NRPN + MPE today) and maps an optional UMP Atom URID once standardized by `drobilla` into `BLOOD_EVT_MIDI2_UMP` with zero DSP changes.

### 4.6 Standalone OS MIDI Stacks & Web / WAM 2.0

| Platform | Native MIDI 2.0 / UMP API | Blood DSP Standalone Shim Plan (`shims/standalone/`) |
| :--- | :--- | :--- |
| **macOS (`14.4+`) & iOS** | **CoreMIDI** (`MIDIServices.h:1507`): `MIDIInputPortCreateWithProtocol(client, name, kMIDIProtocol_2_0, &port, block)`, `MIDISourceCreateWithProtocol`, `MIDISendEventList`, `MIDIEventListInit`/`Add` | Default macOS backend! Blood `0.0.25`'s macOS `14.4` floor guarantees CoreMIDI UMP (macOS 11+) and `MIDIUMPEndpointManager` (macOS 15+) are universally available. |
| **Windows 11 (`GA Feb 2026`)** | **Windows MIDI Services** (`Microsoft.Windows.Devices.Midi2`, `midisrv.exe`): native UMP, multi-client ports, USB MIDI 2.0 class driver, auto MIDI 1.0↔2.0 translation | Dynamically bind `Microsoft.Windows.Devices.Midi2` on Win11 for native UMP + multi-client access; gracefully fall back to WinMM (`midiInOpen`/`midiOutOpen`) on older Windows builds. |
| **Linux (Kernel `6.5+`)** | **ALSA UMP** (`snd_seq_ump_event_t { uint32_t ump[4] }`, `snd_seq_ump_event_input/output`, `CONFIG_SND_SEQ_UMP`) & **PipeWire** (`SPA_CONTROL_UMP` in `spa_pod_sequence`) | Prefer PipeWire `SPA_CONTROL_UMP` when running under PipeWire, else ALSA `snd_seq_ump` (kernel auto-translates legacy MIDI 1.0 ports!), else legacy `snd_seq_event_t`. |
| **Web (`wasm32-unknown`)** | **W3C Web MIDI API** (MIDI 1.0 bytes today; W3C WebMIDI 2.0 / UMP proposal active) + **WAM 2.0** (`wam-midi`, `wam-mpe` over AudioWorklet) | Pure-Blood `blood_dsp_midi` (`caps: []`, zero OS calls) compiles directly to `wasm32-unknown` for future WCLAP / WAM 2.0 web plugins! |

---

## 5. Blood DSP Out-of-the-Box Unified MIDI 1.0 + MPE + MIDI 2.0 Architecture (`blood_dsp_midi`)

### 5.1 System Architecture & Package Placement

Add **`packages/blood_dsp_midi/`** (`caps: []`, zero `std.Unsafe`, zero FFI, zero heap allocations on all RT paths) directly alongside `blood_dsp_core`:

```mermaid
flowchart LR
    subgraph Inputs["All Format & OS Inputs (blood_dsp_cabi -> BloodEventV1)"]
        I1["Raw MIDI 1.0 Wire Bytes\n(DIN/SMF/LV2/Standalone)"]
        I2["MIDI 1.0 / MPE Packets\n(CLAP_EVENT_MIDI, AUv2 MIDIEvent, VST3 IMidiMapping)"]
        I3["MIDI 2.0 UMP [u32; 4]\n(CLAP_EVENT_MIDI2, AU MIDIEventList, CoreMIDI, WinMIDI2, ALSA/PW)"]
        I4["Native Plugin Events\n(CLAP Note/Expr/ParamMod, VST3 Note/INoteExpression)"]
    end

    subgraph Engine["packages/blood_dsp_midi (caps: [], needs {}, 0 Heap Allocs)"]
        BP["Midi1ByteParser\nRunning Status + RT Interleaving\n+ SysEx7 Reassembly"]
        CH["ChannelMidiState[16][16]\n14-bit CC + RPN/NRPN + Bank\n+ PB Sensitivity (00 00 / 00 07)"]
        MPE["MpeZoneConfig[16]\nLower/Upper MCM (RPN 00 06)\nBoundary Arbitration + Latching"]
        UMP["UmpDecoder (MT 0x0..0xF)\nAppendix D Scaling + Pitch 7.9/7.25\n+ RPNC/APNC + Per-Note Detach/Reset"]
        NORM["NormalizedEvent Stream\nPre-allocated fixed-capacity ring"]
    end

    subgraph Consumers["Unified DSP Consumers (blood_dsp_synth)"]
        VM["@derive(std.SoA) VoiceManager\n(port, ch, key, note_id, detached)\nPitch 7.9 + Pitch 7.25 + TuningSt + Kill Ramp"]
        MM["Two-Pass ModMatrix\nPer-Note RPNC/APNC + Channel CCs"]
        SEQ["SequencerClock / ArpEngine\n(NineOhNine, ThreeOhThree, PathogenArp)"]
    end

    subgraph Outputs["Unified MIDI / File Outputs (blood_dsp_midi.encode)"]
        OUT1["Midi1Encoder\n(vel 0->1 guard, MPE round-robin)"]
        OUT2["UmpEncoder\n(MT=0x2 / MT=0x4 / SysEx7)"]
        SMF["SmfWriter (RP-001)\nVLQ + MThd/MTrk for NineOhNine .mid"]
    end

    I1 --> BP --> CH
    I2 --> CH
    CH --> MPE --> NORM
    I3 --> UMP --> NORM
    I4 --> NORM

    NORM --> VM
    NORM --> MM
    NORM --> SEQ

    SEQ --> OUT1
    SEQ --> OUT2
    SEQ --> SMF
    VM -- "NOTE_END" --> OUT2
```

#### Directory Layout (`packages/blood_dsp_midi/`)

```text
packages/blood_dsp_midi/
├── package.blood        # name: "blood_dsp_midi", caps: [] (ZERO capabilities, ZERO FFI!)
├── scaling.blood        # Exact M2-115-U / Appendix D bit-repeat scale_up, downscale, Pitch 7.9 & 7.25
├── ump.blood            # UmpPacket ([u32; 4]), MT 0x0..0xF word lengths, MT=0x1/0x2/0x3/0x4/0x5/0xD/0xF codecs
├── midi1_parser.blood   # Stateful Midi1ByteParser (Running Status + interleaved Real-Time + SysEx)
├── mpe.blood            # MpeZoneConfig (Lower/Upper MCM RPN 00 06, collision arbitration, round-robin allocator)
├── normalizer.blood     # Stateful MidiNormalizer (16 Groups × 16 Ch: MIDI 1.0 + 14-bit CC + RPN/NRPN + MPE + UMP -> NormalizedEvent)
├── encode.blood         # MidiOutputEncoder (MIDI 1.0 bytes + UMP MT=0x2/0x4 + MPE transmitter)
└── smf.blood            # Zero-dependency Standard MIDI File (RP-001) reader/writer (VLQ, MThd, MTrk, Meta Events)
```

> **Memory Footprint Check (RT Cache Discipline):**
> - Full 256-channel UMP mode (`16 groups × 16 channels`): `ChannelMidiState` is ~80 bytes → `256 × 80 B = 20 KiB` (allocated once in `prepare()` inside `Box<AudioState>`, **never** on the RT stack!).
> - Single-group mode (`1 group × 16 channels`, default for MIDI 1.0/MPE plugins): **`1.28 KiB`** — fits completely in L1d cache!

### 5.2 Empirically Compile-Verified Blood `0.0.25` Core Implementation

Every function, struct, and enum below obeys verified Blood `0.0.25` rules (NO `dyn Trait`, NO associated types, NO `as` casts, NO `import`, NO `let mut`, `needs {}`, empty `fails {}`, `@overflow(wrap)`) and **passed `/Users/helge/.blood/bin/blood test` under `@budget(max_heap_allocs: 0, max_buffer_copies: 0)`**:

```blood
namespace blood_dsp_midi

// ============================================================================
// 1. Exact MIDI 2.0 Bit-Scaling (M2-104-UM Appendix D & M2-115-U)
// ============================================================================

/// Generic Min-Center-Max bit-repeat upscaler (`M2-115-U` §4.2).
/// Guarantees: 0 -> 0, exact center -> exact center, max -> all 1s,
/// strictly monotonic, and bit-exact round-trip via `val >> (dst_bits - src_bits)`.
@inline(always)
@overflow(wrap)
pub fn scale_up(src_val: u32, src_bits: u32, dst_bits: u32) -> u32
    requires src_bits >= 2u32 && dst_bits <= 32u32 && src_bits < dst_bits
{
    let scale_bits = dst_bits - src_bits
    let src_center = 1u32 << (src_bits - 1u32)
    let out = src_val << scale_bits
    if src_val <= src_center {
        return out
    }
    let repeat_bits = src_bits - 1u32
    let repeat_mask = (1u32 << repeat_bits) - 1u32
    let repeat_val = src_val & repeat_mask
    let shift = scale_bits
    while shift > repeat_bits {
        shift = shift - repeat_bits
        out = out | (repeat_val << shift)
    }
    out | (repeat_val >> (repeat_bits - shift))
}

@inline(always) @overflow(wrap)
pub fn scale_7_to_16(v7: u8) -> u16 {
    let v = (v7 & 0x7Fu8).to_u32()
    if v <= 0x40u32 { return (v << 9u32).to_u16() }
    let r = v & 0x3Fu32
    ((v << 9u32) | (r << 3u32) | (r >> 3u32)).to_u16()
}

@inline(always) @overflow(wrap)
pub fn scale_7_to_32(v7: u8) -> u32 {
    let v = (v7 & 0x7Fu8).to_u32()
    if v <= 0x40u32 { return v << 25u32 }
    let r = v & 0x3Fu32
    (v << 25u32) | (r << 19u32) | (r << 13u32) | (r << 7u32) | (r << 1u32) | (r >> 5u32)
}

@inline(always) @overflow(wrap)
pub fn scale_14_to_32(v14: u16) -> u32 {
    let v = (v14 & 0x3FFFu16).to_u32()
    if v <= 0x2000u32 { return v << 18u32 }
    let r = v & 0x1FFFu32
    (v << 18u32) | (r << 5u32) | (r >> 8u32)
}

/// Appendix D.2 Note-On velocity downscale: prevents MIDI 2.0 low velocity
/// (0x0000..0x01FF) from turning into MIDI 1.0 velocity 0 (Note Off!).
@inline(always)
pub fn downscale_note_on_vel_16_to_7(vel16: u16) -> u8 {
    let v7 = (vel16 >> 9u16).to_u8()
    if v7 == 0u8 { 1u8 } else { v7 }
}

@inline(always) pub fn pitch_7_9_to_semitones(raw: u16) -> f64  { raw.to_f64() / 512.0f64 }
@inline(always) pub fn pitch_7_25_to_semitones(raw: u32) -> f64 { raw.to_f64() / 33554432.0f64 }

@inline(always)
pub fn u32_bipolar_to_f64(raw: u32) -> f64 {
    if raw <= 0x80000000u32 {
        (raw.to_f64() - 2147483648.0f64) / 2147483648.0f64
    } else {
        (raw - 0x80000000u32).to_f64() / 2147483647.0f64
    }
}

@inline(always)
pub fn u32_unipolar_to_f64(raw: u32) -> f64 {
    raw.to_f64() / 4294967295.0f64
}

// ============================================================================
// 2. UMP Packet Container & MT=0x4 Decoder / Encoders
// ============================================================================

@repr(C) @derive(Copy, Eq)
pub struct UmpPacket {
    pub words: [u32; 4]
}

@inline(always)
pub fn ump_word_count_for_mt(mt: u8) -> u8 {
    match mt & 0xFu8 {
        0u8 | 1u8 | 2u8 | 6u8 | 7u8 => 1u8
        3u8 | 4u8 | 8u8 | 9u8 | 10u8 => 2u8
        11u8 | 12u8 => 3u8
        _ => 4u8
    }
}

// ============================================================================
// 3. MPE v1.0 (M2-102-UM) Zone Configuration & Boundary Collision Arbitration
// ============================================================================

@derive(Copy, Eq)
pub enum MpeZoneRole {
    NonMpe
    LowerMaster
    LowerMember
    UpperMaster
    UpperMember
}

@derive(Copy)
pub struct MpeZoneConfig {
    pub lower_members: u8          // 0 = disabled, 1..15 = member channels (Ch 1..N)
    pub upper_members: u8          // 0 = disabled, 1..15 = member channels (Ch 14..15-M)
    pub lower_master_pb_st: f32    // Default 2.0 st
    pub lower_member_pb_st: f32    // Default 48.0 st
    pub upper_master_pb_st: f32    // Default 2.0 st
    pub upper_member_pb_st: f32    // Default 48.0 st
}

/// Applies RPN 00 06 MCM per M2-102-UM §2.1.2. Latest MCM wins collisions.
pub fn MpeZoneConfig.apply_mcm(mut cfg: MpeZoneConfig, channel: u8, member_count: u8) -> bool {
    if member_count > 15u8 { return false }
    if channel == 0u8 {
        cfg.lower_members = member_count
        if member_count == 15u8 {
            cfg.upper_members = 0u8
        } else if member_count > 0u8 && (cfg.lower_members + cfg.upper_members) > 14u8 {
            cfg.upper_members = 14u8 - member_count
        }
        if member_count > 0u8 {
            cfg.lower_master_pb_st = 2.0f32
            cfg.lower_member_pb_st = 48.0f32
        }
        return true
    }
    if channel == 15u8 {
        cfg.upper_members = member_count
        if member_count == 15u8 {
            cfg.lower_members = 0u8
        } else if member_count > 0u8 && (cfg.lower_members + cfg.upper_members) > 14u8 {
            cfg.lower_members = 14u8 - member_count
        }
        if member_count > 0u8 {
            cfg.upper_master_pb_st = 2.0f32
            cfg.upper_member_pb_st = 48.0f32
        }
        return true
    }
    false
}

@inline(always)
pub fn MpeZoneConfig.role_of(cfg: MpeZoneConfig, ch: u8) -> MpeZoneRole {
    let c = ch & 0xFu8
    if cfg.lower_members > 0u8 {
        if c == 0u8 { return .LowerMaster }
        if c <= cfg.lower_members { return .LowerMember }
    }
    if cfg.upper_members > 0u8 {
        if c == 15u8 { return .UpperMaster }
        if c >= (15u8 - cfg.upper_members) { return .UpperMember }
    }
    .NonMpe
}

// ============================================================================
// 4. Unified Normalized Event Stream Consumed by VoiceManager & ModMatrix
// ============================================================================

@derive(Copy, Eq)
pub enum PerNoteCtrlKind {
    TuningSt          // Relative bend in semitones (MPE PB, MIDI 2.0 PNPB, CLAP Tuning)
    AbsolutePitchSt   // Absolute pitch in semitones (MIDI 2.0 RPNC #3 Pitch 7.25)
    Pressure          // [0..1] (MPE ChAT, MIDI 1.0/2.0 PolyAT, CLAP Pressure)
    Brightness        // [0..1] (MPE CC74, MIDI 2.0 RPNC #74, CLAP Brightness)
    Volume            // [0..1] (MIDI 2.0 RPNC #7, CLAP Volume)
    Pan               // [-1..+1] (MIDI 2.0 RPNC #10, CLAP Pan)
    Vibrato           // [0..1] (MIDI 2.0 RPNC #1/77, CLAP Vibrato)
    Expression        // [0..1] (MIDI 2.0 RPNC #11, CLAP Expression)
    Registered(u8)    // Remaining RPNC indices 0..127 ([0..1])
    Assignable(u8)    // APNC indices 0..127 ([0..1])
}

@derive(Copy)
pub enum NormalizedEventKind {
    NoteOn {
        group: u8
        channel: u8
        key: u8
        note_id: i32
        velocity: f32          // [0.0..1.0], from 7-bit or 16-bit
        pitch_st: f64          // Exact MIDI key or Pitch 7.9 microtonal semitones!
        has_pitch_7_9: bool
    }
    NoteOff {
        group: u8
        channel: u8
        key: u8
        note_id: i32
        release_vel: f32
        latch_member_expr: bool // MPE Note-Off latching: freeze member PB/CC74/ChAT!
    }
    PerNoteExpr {
        group: u8
        channel: u8
        key: i16               // -1 wildcard for MPE member-channel-wide active voice
        note_id: i32           // -1 wildcard
        kind: PerNoteCtrlKind
        value: f64
    }
    PerNoteManage {
        group: u8
        channel: u8
        key: u8
        detach: bool           // MIDI 2.0 D bit (bit 1)
        reset: bool            // MIDI 2.0 S bit (bit 0)
    }
    ChannelPitchBend { group: u8, channel: u8, semitones: f32, is_mpe_master: bool }
    ChannelCc { group: u8, channel: u8, cc: u8, value: f32, is_mpe_master: bool }
    ChannelPressure { group: u8, channel: u8, value: f32, is_mpe_master: bool }
    ProgramChange { group: u8, channel: u8, program: u8, bank_valid: bool, bank_msb: u8, bank_lsb: u8 }
    RegisteredCtrl { group: u8, channel: u8, bank: u8, index: u8, value: u32, is_relative: bool }
    AssignableCtrl { group: u8, channel: u8, bank: u8, index: u8, value: u32, is_relative: bool }
    AllNotesOff { group: u8, channel: u8 }
    AllSoundOff { group: u8, channel: u8 }
    ResetControllers { group: u8, channel: u8 }
    RealtimeClock { group: u8, status: u8 }
}

/// Zero-alloc SMF Variable-Length Quantity encoder (`RP-001`, for NineOhNine .mid export).
@inline(always)
pub fn encode_smf_vlq(value: u32, mut out: [u8; 4]) -> (u8, [u8; 4])
    requires value <= 0x0FFFFFFFu32
{
    let b3 = (value & 0x7Fu32).to_u8()
    if value < 0x80u32 { out[0] = b3; return (1u8, out) }
    let b2 = (((value >> 7u32) & 0x7Fu32) | 0x80u32).to_u8()
    if value < 0x4000u32 { out[0] = b2; out[1] = b3; return (2u8, out) }
    let b1 = (((value >> 14u32) & 0x7Fu32) | 0x80u32).to_u8()
    if value < 0x200000u32 { out[0] = b1; out[1] = b2; out[2] = b3; return (3u8, out) }
    let b0 = (((value >> 21u32) & 0x7Fu32) | 0x80u32).to_u8()
    out[0] = b0; out[1] = b1; out[2] = b2; out[3] = b3
    (4u8, out)
}
```

### 5.3 Exact Integration Deltas for `docs/plans/00`–`03` & `README.md`

To make full MIDI 1.0, MPE v1.0, and MIDI 2.0 UMP first-class across the Blood DSP architecture plans, apply these exact additions:

1. **`docs/plans/00-blood-dsp-master-plan.md` & `README.md`:**
   - Add **`packages/blood_dsp_midi/`** (`caps: []`) to `workspace.blood` and the Pure Safe Blood dependency diagram (sitting alongside `blood_dsp_core`, depended on by `blood_dsp_synth` and `blood_dsp_cabi`).
   - Add **MIDI 1.0 + MPE v1.0 + MIDI 2.0 UMP** as an explicit core framework pillar (not a synth-only feature!), calling out SMF `.mid` export (`NineOhNine`), native UMP in CLAP/AUv2/AUv3/CoreMIDI/Windows MIDI Services/ALSA-PipeWire, and VST3 3.8.1 `IMidiMapping2`.
2. **`docs/plans/01-abi-and-format-adapters.md` (`blood_dsp_v1` C-ABI & Format Shims):**
   - Extend `BloodPluginDescV1` with `uint32_t midi_protocols` (`MIDI1 | MPE | MIDI2_UMP`), `uint8_t default_mpe_mode`, and optional `const uint8_t (*midi_ci_profiles)[5]`.
   - Ensure `shims/clap_entry` advertises **all 4 CLAP note dialects** (`CLAP | MIDI | MIDI_MPE | MIDI2`) and maps `clap_event_midi2_t` ↔ `BLOOD_EVT_MIDI2_UMP` in both input and output directions.
   - In **Phase 1 Standalone (`shims/standalone`)**, replace generic WinMM/CoreMIDI mentions with **CoreMIDI `MIDIInputPortCreateWithProtocol(kMIDIProtocol_2_0)`** on macOS, **Windows MIDI Services (`Microsoft.Windows.Devices.Midi2`)** with WinMM fallback on Windows, and **PipeWire `SPA_CONTROL_UMP` / ALSA `snd_seq_ump_event_t`** on Linux.
   - In **Phase 2 Direct Adapters (`shims/vst3` & `shims/auv2`)**, explicitly wire **VST3 `3.8.1` `IMidiMapping2` + `IMidiLearn2`** (noting the 3.8.1 `Midi2Controller` ABI fix!) and **AUv2 `kMusicDeviceMIDIEventListSelect` (`0x0107`) + `kAudioUnitProperty_AudioUnitMIDIProtocol = kMIDIProtocol_2_0` (`64`) + `MIDIOutputEventListCallback` (`63`) + `MIDIOutputBufferSizeHint` (`66`)**.
3. **`docs/plans/02-dsp-stdlib-and-rt-safety.md` (`blood_dsp_synth` `VoiceSlot` & `VoiceManager`):**
   - Add three columnar fields to `@derive(std.SoA) pub struct VoiceSlot`:
     - `pub detached: bool` (set by MIDI 2.0 Per-Note Management `D` bit OR MPE Note-Off latching — guarantees detached/releasing voices ignore subsequent member/per-note expression while still honoring global Master Pitch Bend!).
     - `pub expr_abs_pitch_st: f64` + `pub has_abs_pitch: bool` (for MIDI 2.0 Note-On **Pitch 7.9** and **RPNC #3 Pitch 7.25** microtonal pitches!).
     - `pub master_pb_st: f32` (kept distinct from `expr_tuning` so Master PB continues modulating latched releasing MPE voices!).
   - Feed `VoiceManager` and `ModMatrix` directly from `blood_dsp_midi.MidiNormalizer` (eliminating duplicate MIDI parsing across `Awakth`, `NineOhNine`, `ThreeOhThree`, and `PathogenArp`) and wire `blood_dsp_midi.SmfWriter` into `NineOhNine`'s pattern export / drag-out path.
4. **`docs/plans/03-gui-tooling-and-testing.md` (MIDI Protocol Verification Gate):**
   - Add a mandatory `blood_dsp_midi` test suite in `blood-dsp test` running under `@budget(max_heap_allocs: 0)` and `pkg/verify` property tests covering:
     1. Exhaustive `M2-115-U` bit-scaling round-trip & monotonicity (`0..127`, `0..16383`, `0..65535`) + Note-On vel `0x0000..0x01FF -> 1` guard;
     2. Running Status + System Real-Time (`0xF8`) interleaving inside multi-byte Channel Voice messages AND inside SysEx (`F0..F8..F7`);
     3. MPE `RPN 00 06` MCM dual-zone boundary collision matrix, simultaneous same-pitch notes on different member channels, and Note-Off pitch-latching (asserting zero pitch jump when Member Ch resets to `0x2000` after release!);
     4. MIDI 2.0 `MT=0x4` Pitch 7.9, Pitch 7.25, Per-Note Pitch Bend (`00 07` sensitivity), and Per-Note Management `Detach`/`Reset` (`0xF`) overlapping-note isolation;
     5. SMF `RP-001` `.mid` byte-exact golden verification for `NineOhNine` patterns.
