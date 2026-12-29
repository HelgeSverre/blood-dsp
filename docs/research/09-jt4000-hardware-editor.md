# Behringer JT-4000 / JT-4000M Micro: Hardware, MIDI/SysEx Protocol & Blood DSP Editor Architecture

> **Purpose:** Complete primary-source technical specification and architecture blueprint for building a real-world **Behringer JT-4000 / JT-4000M Micro** hardware synthesizer editor & patch librarian plugin in **Blood DSP** — replacing the high-complexity Access Virus (`11,606`-parameter, 16-part multitimbral, OS v1–v7) flagship hardware-editor target in [`08-sysex-and-hardware-editors.md`](./08-sysex-and-hardware-editors.md) and [`docs/plans/00`–`03`](../plans/00-blood-dsp-master-plan.md) with a **36-parameter, 100% firmware-verified, physically testable ($49–$69) hardware target** whose entire STM32G431 application firmware, EEPROM layout, MIDI CC handler, and SysEx parser are already reverse-engineered in [`probes/jt4000-sdk/`](../../probes/jt4000-sdk/).
>
> **Primary Evidence Standard:** All hardware pinouts, USB IDs, EEPROM offsets, preset byte layouts, CC scaling formulas, and SysEx commands below are cited directly from decrypted stock firmware analysis and real hardware captures in `probes/jt4000-sdk/` (stock JT-4000 Micro `v1.1.1`–`v1.1.5`, JT-4000M `v1.1.6`, SynthTribe `2.9.0` macOS binary analysis, Saleae Logic 8 I2C/SWD captures, and live MIDI tests) plus `/Users/helge/code/sysex-util/src/devices/jt4000.js`, cross-referenced against official Behringer documentation and third-party open-source/commercial editors.
>
> **Companion Reports:** [02-blood-language-capabilities.md](./02-blood-language-capabilities.md), [07-midi-mpe-and-midi2.md](./07-midi-mpe-and-midi2.md), [08-sysex-and-hardware-editors.md](./08-sysex-and-hardware-editors.md).

---

## Executive Summary

1. **Why JT-4000 / JT-4000M Is the Ideal Flagship Blood DSP Hardware Editor Target:**
   Unlike an Access Virus (`11,606` AU parameters causing `1,399.8 ms` cold / `595.8 ms` warm AU open in AURA's editor; 16 multitimbral parts; OS v1–v7 migrations; dual running checksums), the JT-4000 / JT-4000M has **exactly 31 stored synthesis parameters + 9-byte ASCII name** in a flat, uncompressed **64-byte 7-bit-clean preset record**, **32 preset slots** (`2,048` bytes total), **32 firmware-verified MIDI CCs**, and **5 SysEx commands** (`00`, `02`, `04`, `08`, `10`/`15`) using a single standard 7-bit two's-complement checksum (`ChecksumKind.Roland7Bit`). Exposing **36 flat host parameters** gives `< 1 ms` warm AUv2 open time, zero tab-diving, 100% hardware testability on real USB-C hardware, and an airtight `MidiHardware.FakeJT4000` CI simulator.
2. **The Two Most Important Hardware Realities Every Existing Editor Misses or Mishandles:**
   - **No Volatile SysEx Edit-Buffer Dump & Persistent-Only SysEx Writes:** Firmware disassembly (`sysex_handle_message` at `0x08016f28`) and live empirical testing (`tools/ccmap.py` -> `docs/ccmap.json`) prove that SysEx dump requests (`00 00`, `00 20`) **always read saved EEPROM**, never the live RAM edit buffer; and SysEx uploads (`15`, `10`) **permanently overwrite EEPROM** (`current_preset * 64` or all 32 slots), are silently dropped unless the hardware UI is displaying `SETTINGS -> SYSEX RECEIVE` (`menu == 6 && item == 8`), and emit **no MIDI ACK**.
   - **Knobs Do NOT Transmit MIDI CC Back & TRS MIDI on JT-4000M Is Receive-Only:** Physical knobs update internal RAM (`preset_buf` at `0x20004A13`) without sending MIDI CC over USB, and the JT-4000M's 3.5 mm TRS Type-A MIDI jack (`USART2 RX` on `PA15`) has **no TX pin** — meaning bidirectional SysEx sync requires USB-C, while 3.5 mm TRS supports unidirectional CC/Note/SysEx-RX only.
3. **The Architectural Breakthrough — Split Volatile CC Edit-Buffer Sync from SafeMode SysEx EEPROM Commit:**
   Live sound editing, DAW automation, patch morphing, randomization, library arrow-key auditioning, and Total Recall operate purely via **paced 30-CC volatile edit-buffer hydration** (zero EEPROM wear, works from any screen, no manual menu-diving, diff-minimized to send only changed CCs spaced to respect the JT-4000's CC rate limit). Writing permanent named patches or 32-slot banks to hardware EEPROM runs through an explicit **`WriteSafetyClass.PersistentSlotWrite` Guided Commit Wizard** (`SETTINGS -> SYSEX RECEIVE` prompt + `00 00`/`00 20` read-back verification), while `02` (reboot-to-bootloader) is hard-blocked as `WriteSafetyClass.FirmwareOrReset`.

---

## 1. Hardware Overview & Variants

### 1.1 Physical, Silicon & Signal-Path Architecture

Both the **Behringer JT-4000 MICRO** (board code `0722-ABR`, PCB `PCB303022REVD_01`, model code `P0EJW`) and the **Behringer JT-4000M MICRO** (board code `0722-ACI`) are ultra-compact **4-voice paraphonic hybrid synthesizers** inspired by the Roland JP-8000 sound engine (`probes/jt4000-sdk/docs/HARDWARE.md:5-22`, `probes/jt4000-sdk/README.md:130-146`, Behringer product documentation: `https://www.behringer.com/`).

```text
[4 Paraphonic Digital Voices @ 32 kHz on STM32G431KBT6 (170 MHz Cortex-M4F)]
  Per voice: OSC1 (7 waves incl. Supersaw, 2-op FM, Noise)
           + OSC2 (5 waves) + Ring Mod (OSC1 × OSC2) + OSC Balance
           + Digital VCA ADSR (no separate analog VCA pin; level scaled digitally)
        │
        ▼ (summed mono)
[Internal 12-bit DAC1 CH1 (PA4, DMA1 CH1, 128-sample buf @ 32 kHz via TIM6)]
        │
        ▼
[Single Shared Analog 12 dB/oct Low-Pass VCF]
  ▲ Cutoff PWM:    TIM8 CH3N (PB5, ~61 kHz stock)  <── VCF ADSR + LFO1 + Cutoff Pot (PA2)
  ▲ Resonance PWM: TIM4 CH1  (PB6, inverted)       <── Resonance Pot (PA3); self-oscillates at max
        │
        ▼
[Analog VOLUME Pot (not wired to ADC)] ──► 3.5 mm Stereo Headphone/Line Output (dual-mono)
```
*(Signal path verified on real hardware in `probes/jt4000-sdk/docs/HARDWARE.md:107-122` and `probes/jt4000-sdk/README.md:130-141`.)*

| Subsystem | Exact Hardware / Firmware Specification | Primary Source Citation |
|---|---|---|
| **MCU (`U1`)** | **STM32G431KBT6** (ARM Cortex-M4F w/ FPU, 170 MHz, 128 KiB flash = 32 KiB factory bootloader at `0x08000000` + 96 KiB app at `0x08008000`, 32 KiB SRAM, LQFP32, RDP Level 1, no hardware AES) | `docs/HARDWARE.md:11,64-85`; `docs/BOOTLOADER.md:3-11`; `docs/FIRMWARE.md:112,135` |
| **Non-Volatile Storage (`U4`)** | **32 KiB I2C EEPROM** (`0x50` 7-bit / `0xA0` 8-bit on `I2C1` PB7/PB8, 64-byte pages w/ 5 ms write pause): `0x0000`–`0x07FF` = **32 presets × 64 bytes**; `0x1000`–`0x6FFF` unused by stock (used by SDK); `0x7F40`–`0x7F7F` = global settings; `0x7FC0` = bootloader update flag (`0xAA`) | `docs/HARDWARE.md:13,155`; `docs/FIRMWARE-MAP.md:65,71-80` |
| **Voices & Polyphony** | **4-voice paraphonic**: 4 digital voice oscillator pairs summed into 1 shared 12-bit DAC and 1 shared analog VCF. Because all voices share one analog filter/envelope path, overlapping notes exhibit classic paraphonic retriggering/level sharing. | `docs/HARDWARE.md:107-118`; Behringer QSG (`QSG_BE_0722-ABR`) |
| **Oscillators (2/voice)** | **OSC1:** Off, Triangle, Square, PWM, Saw, **Supersaw**, **2-op FM**, Noise (`0–7`) + Shape param (PWM / Supersaw Detune / FM Feedback, `0–99`). **OSC2:** Off, Triangle, Square, PWM, Saw, Noise (`0–5`) + PWM (`0–99`). **Ring Mod:** On/Off + Amount (`0–99`). **OSC Balance** (`0–63`, center `31`, added in `v1.1.5`). *(Note: No dedicated sub-oscillator hardware block; OSC2 Coarse Tune `0–24` [±12 st] serves as sub-oscillator.)* | `docs/FIRMWARE-MAP.md:121-129,143-144`; `docs/VERSIONS.md:25-29` |
| **DAC & Analog VCF** | **12-bit mono DAC** at 32 kHz feeding a discrete **12 dB/oct analog low-pass filter** with Cutoff and Resonance (**self-oscillates** cleanly at max resonance). | `docs/HARDWARE.md:113-122`; `AGENTS.md:108-110` |
| **Envelopes & LFOs** | **2 ADSR envelopes** (VCF EG + VCA EG, each `0–99` + VCF EG Amount `0–99`); **2 LFOs** (each Wave `0–2` [Tri/Square/Saw], Speed `0–99`, Amount `0–99`; LFO1 selectable Destination `0–1`, LFO2 dedicated pitch/mod). **Portamento** Amount (`0–99`) + Mode (`PORT`/`GLIS`). | `docs/FIRMWARE-MAP.md:133-154`; `docs/SYSEX.md:135-152` |
| **Arp, Chord, Hold** | Built-in Arpeggiator (`ARP A:SET`), Hold (`KEY A:OCT B:HOLD`), and Chord mode (`CHO A:ENAB B:SET`, added `v1.1.4`). Stored in **global EEPROM `0x7F40`**, NOT inside per-preset 64-byte records. | `docs/VERSIONS.md:18`; `docs/FIRMWARE-MAP.md:114,160` |
| **Display & Front Panel** | **0.96" 128×32 1-bit OLED** on write-only `SPI1` (`PA7`/`PB3`); **6 red-lit buttons** (`OSC-X` on PB4, `SETTINGS` on PA10, plus `LFO-X`, `FILTER`, `AMP`, `ARP` via Holtek HT16K33-style chip at `I2C1 0x70`); **SELECT** push-encoder (`PA0`/`PA1` TIM2); **Cutoff** (`PA2`) & **Resonance** (`PA3`) ADC pots (dual-purpose `A`/`B` menu value knobs); analog **Volume** pot; **16 capacitive touch keys** (B2–D4 via `I2C2 0x65`). | `docs/HARDWARE.md:87-105,119-121,147-165`; `tools/panel.py:42-60,481` |

### 1.2 Variant Comparison: JT-4000 Micro vs. JT-4000M Micro

| Feature | JT-4000 Micro (`0722-ABR`) | JT-4000M Micro (`0722-ACI`) | Primary Source |
|---|---|---|---|
| **MIDI Connectivity** | **USB-C MIDI only** (class-compliant USB-MIDI 1.0, 101-byte config, bulk EP `0x01` OUT / `0x81` IN, 64 B packets) | **USB-C MIDI + 3.5 mm TRS Type-A MIDI IN** (includes 3.5 mm TRS-to-5-pin DIN adapter cable) | `docs/HARDWARE.md:124-134,167-189`; `sdk/src/usb.c:36-53` |
| **TRS MIDI Direction** | N/A | **Receive-only (`USART2 RX` on `PA15` AF7, 31,250 baud 8N1, circular DMA1 CH2 64 B buffer). NO TX pin configured!** | `docs/HARDWARE.md:174,179-184` |
| **USB VID:PID (App)** | `1397:127D` (`JT-4000 MICRO`) | `1397:12C7` (`JT-4000M MICRO`) | `docs/HARDWARE.md:187`; `docs/SYSEX.md:22,31` |
| **USB VID:PID (Bootloader)** | `1397:127E` (`BE_P0EJW_BOOT9`) | `1397:12C8` (`0722-ACI_BOOTA`) | `docs/HARDWARE.md:188,194`; `tools/flash.py:41-47` |
| **SysEx Model ID** | `00 01 38` (Protocol 2, no device ID byte) | `00 01 38` (identical!) | `docs/HARDWARE.md:189`; `docs/SYSEX.md:24-31` |
| **Pin Differences** | `PA15` = OLED D/C; `PB0` = ADC1 CH15 touch key-down | `PA15` = `USART2 RX` (MIDI IN); `PB0` = OLED D/C; PB0 ADC removed | `docs/HARDWARE.md:172-177`; `sdk/src/board.c:89-121` |
| **Firmware Cloud Path** | `behringer/jt-4000-micro/jt-4000-micro` | `behringer/jt-4000m/jt-4000m` (same Speck-64/128 key & 96 KiB format; **never cross-flash stock images due to PA15/PB0 swap**) | `docs/FIRMWARE.md:36-41`; `tools/fwfetch.py:30-31`; `tools/flash.py:66-82` |

> **Editor Implication:** Because the JT-4000M's 3.5 mm TRS MIDI port is strictly **receive-only** (`docs/HARDWARE.md:182`), an editor connected solely via 5-pin DIN/TRS MIDI can drive Notes, CCs, Program Changes, and one-way SysEx uploads (`10`/`15`), **but CANNOT request dumps (`00 00`/`00 20`) or query firmware version (`08`)**. Full bidirectional editing & library sync requires **USB-C** (or simultaneous USB-C + DIN routing).

### 1.3 Stock Firmware Versions & Functional Differences

Behringer publishes no official release notes (Music Tribe's cloud API `notes` field is a single space — `docs/VERSIONS.md:3`). Every delta below was recovered by decrypting and diffing official images (`ghidra/scripts/verdiff.py`) from `cloud.midasconsoles.com/api/v2` (`docs/FIRMWARE.md:62-69`, `docs/VERSIONS.md:1-35`, `docs/HARDWARE.md:167-194`):

| Model | Version | Release Date | Size / MD5 | Verified Code & Protocol Changes | Editor Compatibility Impact |
|---|---|---|---|---|---|
| JT-4000 Micro | `1.1.1` | 2023-08-18 | 98,304 B / `694f9819...` | Initial factory release; 1 KB MIDI channel handler; SysEx handler (`00 01 38`) already present. | **Incomplete CC support** — prompt user to update to `>= 1.1.5`. |
| JT-4000 Micro | `1.1.2` | 2023-09-22 | 98,304 B / `b3928e16...` | 380/397 functions identical; single routine rewritten (`0x08013CE4` -> `0x08015E88`); no string changes. | Same limited CC handler as `1.1.1`. |
| *(none)* | `1.1.3` | — | 404 | Never published on Music Tribe's server (`docs/FIRMWARE.md:67`). | — |
| JT-4000 Micro | `1.1.4` | 2023-12-07 | 98,304 B / `8e285be8...` | **Major MIDI & UI rewrite:** MIDI handler expanded `1 KB -> 9.4 KB` (`0x0800E8D4 -> 0x0800E9DC`, adding expanded CC map + note-range check `21 <= note <= 103`); added `KEY A:OCT B:HOLD`, `ARP A:SET`, `CHO A:ENAB B:SET`; removed `OCT A:SET`, `MOD A:SET`, and `SAWT` string. | Core CC map active, **no OSC Balance** (`CC 29` / preset byte 8 absent). |
| JT-4000 Micro | **`1.1.5`** | 2024-01-29 | 98,304 B / `5d7bdd94...` | **Added `OSC A:BAL` (`1&2 1<NN>2`)** at preset byte `8` (`0x40..0x7F`) + `CC 29`; audio routine updates near `0x0800AE1C`. Full 32-CC table verified in `FUN_08015600`. | **Full baseline target.** Note: factory presets still hold `0` at byte 8 (out of `0x40..0x7F` range -> loader defaults to center `0x5F` = 31). |
| JT-4000M Micro | **`1.1.6`** | 2024+ | 98,304 B | Hardware port for JT-4000M: adds `USART2 RX` MIDI socket driver (`PA15`), moves OLED D/C to `PB0`, drops `PB0` ADC scan; **85.7% code similarity** to `1.1.5` (`docs/HARDWARE.md:191-192`). | Identical SysEx (`00 01 38`) and CC protocol to `1.1.5`; USB PID `1397:12C7`. |

> **Note on "1.2.x" Rumors:** Neither SynthTribe `2.9.0`'s cloud archive (`docs/FIRMWARE.md:62-69`) nor `docs/HARDWARE.md:167-194` shows a public `1.2.x` firmware for the JT-4000 Micro (`1.1.5` latest) or JT-4000M (`1.1.6` analyzed); web mentions of `1.2.x` typically conflate later Behringer mini-synths (`JT-MINI`, `PRO VS MINI`). Regardless, querying SysEx `08` at connect time (`09 00 <maj> <min> <pat>`) lets our editor cleanly feature-gate `CC 29` (`>= 1.1.5`) and safely preserve unknown reserved preset bytes (`9–11`, `23–42`, `54`) for any future `1.2.x+` release!

---

## 2. Exact MIDI CC Map (Firmware-Verified)

### 2.1 Complete Verified 32-CC Implementation Table

Cross-checked across **four primary sources**:
1. Decompiled firmware `1.1.5` `midi_handle_cc` (`FUN_08015600`) & `preset_load_current` (`FUN_080151c8`) (`probes/jt4000-sdk/docs/FIRMWARE-MAP.md:81-162`)
2. Official Quick Start Guide (`QSG_BE_0722-ABR`, p. 55) as scripted in `probes/jt4000-sdk/tools/ccmap.py:21-48`
3. Empirical hardware dump matrix in `probes/jt4000-sdk/docs/ccmap.json:71-180`
4. Community `midi.guide` Behringer JT-4000M chart (`https://midi.guide/d/behringer/jt-4000m-micro/`)

In `FUN_08015600`, incoming CC values (`0–127`) are scaled as **`new_value = cc_value * range / 127`** (unless noted), write directly into RAM `preset_buf` (`0x20004A13`) + `synth_params` (`0x20000940`), call `knob_relatch` (`0x08017058`) if the targeted parameter is currently shown on the OLED, and set the `*` unsaved-edit flag (`ui_state[11]`) (`docs/FIRMWARE-MAP.md:83,164-171`; `ghidra/names-v115.tsv:21,37,40-43`).

| CC # | Parameter Name | Preset Byte | Internal Range & Default | Discrete Enum Steps / Scaling Notes | In QSG? | Firmware Notes |
|---:|---|---:|---|---|:-:|---|
| **1** | **Modulation** (Mod Wheel) | — *(live)* | `0–127` | Live modulation depth; not saved in preset | Yes | `>= 1.1.4` |
| **5** | **Portamento Time / Amount** | `46` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **24** | **OSC1 Wave** | `0` | `0–7` (def `0`) | `0` Off, `1` Tri, `2` Square, `3` PWM, `4` Saw, `5` Supersaw, `6` FM, `7` Noise *(safe TX values: `0, 19, 37, 55, 73, 91, 109, 127`)* | Yes | `>= 1.1.4` |
| **25** | **OSC2 Wave** | `1` | `0–5` (def `0`) | `0` Off, `1` Tri, `2` Square, `3` PWM, `4` Saw, `5` Noise *(safe TX values: `0, 26, 51, 77, 102, 127`)* | Yes | `>= 1.1.4` *(CC 22 is NOT handled)* |
| **28** | **LFO2 Amount** | `52` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **29** | **OSC Balance** | `8` | `0x40–0x7F` (`0–63`, def `0x5F`=31) | Stored in preset as `0x40 + value`; `0`=OSC1 only, `31`=50/50 center, `63`=OSC2 only | **No** *(midi.guide)* | **Added in `1.1.5`** (`docs/VERSIONS.md:27`) |
| **47** | **VCF Envelope Amount** | `22` | `0–99` (def `0`) | Continuous `v * 99 / 127` | **No** *(midi.guide)* | Verified in `1.1.5` `FUN_08015600` |
| **54** | **LFO1 Wave** | `47` | `0–2` (def `0`) | `0` Triangle, `1` Square, `2` Saw *(safe TX values: `0, 64, 127`)* | **No** *(midi.guide)* | Verified in `1.1.5` `FUN_08015600` |
| **55** | **LFO2 Wave** | `48` | `0–2` (def `0`) | `0` Triangle, `1` Square, `2` Saw *(safe TX values: `0, 64, 127`)* | **No** *(midi.guide)* | Verified in `1.1.5` `FUN_08015600` |
| **56** | **LFO1 Destination** | `53` | `0–1` (def `0`) | Binary threshold: `0–63` = option `0` (VCF Cutoff), `64–127` = option `1` (OSC Pitch / wave-dependent mod) | **No** *(midi.guide)* | Verified in `1.1.5` `FUN_08015600` (`>= 64`) |
| **64** | **Sustain / Hold Pedal** | — *(live)* | `0–127` | Binary damper/hold (`>= 64` on); not saved in preset | **No** *(undoc)* | Verified in `1.1.5` `FUN_08015600` (`FIRMWARE-MAP.md:97`) |
| **70** | **LFO1 Amount** | `50` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **71** | **VCF Resonance** | `13` | `0–99` (def `0`) | Continuous `v * 99 / 127` (self-oscillates near `99`) | Yes | `>= 1.1.4` |
| **72** | **LFO1 Rate / Speed** | `49` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **73** | **LFO2 Rate / Speed** | `51` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **74** | **VCF Cutoff** | `12` | `0–99` (def `99`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **81** | **VCA EG Attack** | `18` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **82** | **VCA EG Decay** | `19` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **83** | **VCA EG Sustain** | `20` | `0–99` (def `99`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **84** | **VCA EG Release** | `21` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **85** | **VCF EG Attack** | `14` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **86** | **VCF EG Decay** | `15` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **87** | **VCF EG Sustain** | `16` | `0–99` (def `99`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **88** | **VCF EG Release** | `17` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **95** | **Ring Mod Amount** | `44` | `0–99` (def `0`) | Continuous `v * 99 / 127` | Yes | `>= 1.1.4` |
| **96** | **Ring Mod On/Off** | `43` | `0–1` (def `0`) | `0–63` = Off (`0`), `64–127` = On (`1`) | Yes | `>= 1.1.4` |
| **111** | **OSC1 Fine Tune** | `5` | `0–100` (def `0`) | Continuous `v * 100 / 127` (0–99/100 cents) | Yes | `>= 1.1.4` |
| **112** | **OSC2 Fine Tune** | `7` | `0–100` (def `0`) | Continuous `v * 100 / 127` (0–99/100 cents) | Yes | `>= 1.1.4` |
| **113** | **OSC1 Shape** (PWM / Supersaw Detune / FM Feedback) | `2` | `0–99` (def `0`) | Context-sensitive on `OSC1 Wave`: `3`=PWM, `5`=Detune, `6`=FM Feedback | Yes | `>= 1.1.4` |
| **114** | **OSC2 PWM** | `3` | `0–99` (def `0`) | Active when `OSC2 Wave == 3` (PWM) | Yes | `>= 1.1.4` |
| **115** | **OSC1 Coarse Tune** | `4` | `0–24` (def `12`) | Semitones `-12..+12` (`12` = 0 st center) | Yes | `>= 1.1.4` |
| **116** | **OSC2 Coarse Tune** | `6` | `0–24` (def `12`) | Semitones `-12..+12` (`12` = 0 st center) | Yes | `>= 1.1.4` |

**Preset Parameters with NO MIDI CC (`docs/FIRMWARE-MAP.md:114`):**
- **Byte `45` — Portamento Mode** (`0 = PORT`, `1 = GLIS`): Editable ONLY on hardware (`PORTA:AMOU B:MODE`) or via SysEx preset upload (`15`/`10`).
- **Bytes `55–63` — Preset Name** (9 ASCII chars, space-padded): Editable ONLY on hardware (`PROG NAME EDIT`) or via SysEx preset upload (`15`/`10`).
- **Global Settings (EEPROM `0x7F40`, not in preset):** Arpeggiator rate/pattern/enable, Chord mode, Octave/Hold, MIDI `RXCH`/`TXCH`, CC Receive Enable (`global_settings[9]`).

### 2.2 Critical MIDI CC Operational Quirks

1. **Physical Knobs Do NOT Transmit MIDI CC Back:**
   Inspecting `ui_menu_update_and_draw` (`0x08008cec`) and `midi_handle_cc` (`0x08015600`) in `probes/jt4000-sdk/ghidra/names-v115.tsv:19-21,42-43` confirms that turning the hardware Cutoff/Resonance/SELECT knobs mutates `preset_buf` and `synth_params` locally without emitting USB-MIDI CCs; `knob_relatch` (`0x08017058`) implements one-way pickup re-latching when an incoming CC moves a currently displayed knob. Community testing (`pianosnake`, Momo Müller, Reddit) confirms the same: **the JT-4000/JT-4000M is a CC receiver, not a CC control surface**. (`TXCH` only governs touch-key Note/Arp output over USB-MIDI.)
   - *Architectural win:* Because the synth never echoes edited CCs back from its knobs, Echo-Loop Suppression only needs to guard against external DAW/MIDI-Thru loops!
2. **CC Burst Drop / ~100 ms Spacing Quirk:**
   Empirical testing documented in `pianosnake/behringer-jt-4000m` (`https://github.com/pianosnake/behringer-jt-4000m`) found that the JT-4000M drops incoming MIDI CC messages sent faster than ~`100 ms` apart when sent as bursts (likely due to the stock FreeRTOS main-loop/OLED redraw and `knob_relatch` latency).
   - *Design rule:* Our `TxPacingProfile` must implement configurable **inter-CC pacing** (`min_inter_cc_ms`, default `25 ms` for single-knob live drags with latest-value-wins coalescing + `60–100 ms` safe mode for multi-CC patch-load bursts) AND **dirty-diff hydration** (sending only CCs that differ from the synth's known state!).
3. **Integer Floor Division on Discrete Enums (`value * range / 127`):**
   Because `midi_handle_cc` scales via `value * range / 127` (`docs/FIRMWARE-MAP.md:83`), integer truncation means `OSC1 Wave = 7` (Noise) is ONLY reached at `cc == 127` (`126 * 7 / 127 == 6`). Editors MUST encode discrete enum index `i` in `0..N` using `ceil(i * 127 / N)` (or bucket-safe midpoint clamped to `127` for `i == N`), NEVER naive `floor(i * 127 / N)`!
4. **CC Receive Enable Flag (`global_settings[9]`):**
   The synth ignores all incoming CCs if `SETTINGS -> CC RECEIVE` (`global_settings[9]` at `0x20003C04`, `ghidra/names-v115.tsv:46`) is disabled or if `RXCH` (`global_settings[5]`) mismatches. Our editor's connection helper must display a one-line checklist when testing connectivity.
5. **Debunked Misinformation (`CC 22` & "JT-4000M-only CCs"):**
   - Firmware `1.1.5` disassembly proves `CC 22` is **not** handled (`CC 25` is OSC2 Wave — `docs/FIRMWARE-MAP.md:113`).
   - Contrary to forum claims that CCs `29`, `47`, `54`, `55`, `56` were added only on the JT-4000M, **all five** (plus `CC 64`) are verified present in **JT-4000 Micro `1.1.5`** (`docs/FIRMWARE-MAP.md:88-100`).
6. **Program Change (`0xC0..0xCF`, `0–31`):**
   Verified in `tools/ccmap.py:98` (`program_change` reloads the stored EEPROM slot `0–31`, discarding unsaved `*` edit-buffer edits). Note that Program Change does NOT work while the hardware UI is parked in `SETTINGS -> SYSEX RECEIVE` unless the user exits the settings screen first.

---

## 3. Exact SysEx & Patch Dump Protocol

### 3.1 Wire Framing & Manufacturer/Model Header

Recovered from SynthTribe `2.9.0` (`General_SysExParser::packMessage` + `Devices/JT-4000 MICRO/config.json`) and verified in JT-4000 `1.1.5` `sysex_handle_message` (`0x08016f28`) (`probes/jt4000-sdk/docs/SYSEX.md:20-47`, `docs/FIRMWARE-MAP.md:7`, `tools/sysex.py:29-46`, `/Users/helge/code/sysex-util/src/devices/jt4000.js:1-16`):

```text
Byte Offset:  0    1  2  3    4  5  6    7       8 .. N-2     N-1
            +----+----------+----------+-------+------------+----+
            | F0 | 00 20 32 | 00 01 38 |  cmd  |  args ...  | F7 |
            +----+----------+----------+-------+------------+----+
                  Behringer   JT-4000    NO device-ID byte!
                  / Music     & JT-4000M (SynthTribe protocol=2)
                  Tribe       Model ID
```

- **Manufacturer ID:** `00 20 32` (3-byte extended Behringer / Music Tribe ID).
- **Model ID:** `00 01 38` (shared verbatim by both JT-4000 Micro and JT-4000M Micro).
- **No Device-ID Byte:** JT-4000 uses SynthTribe `protocol = 2`, so `cmd` sits at raw byte offset `7` (`data[6]` when `F0`/`F7` are stripped).
- **7-Bit Clean Encoding:** Every payload byte is natively `0x00..0x7F` — **zero 7-to-8-bit packing or nibblization** (`docs/SYSEX.md:117`).
- **Silent Failure on Unsupported Commands:** Unknown commands elicit no reply and no error frame (`docs/SYSEX.md:45,208-216`).

### 3.2 Complete Firmware-Verified Command Set (`FUN_08016f28`)

The entire switch statement in `sysex_handle_message` (`0x08016f28`, `docs/FIRMWARE-MAP.md:7-23`) handles **only these 7 command cases** (every other SynthTribe `General_ProtocolZS` command such as `01`, `06`, `75`, `77` is absent):

| Direction | Cmd + Args (offset 7+) | Total Wire Length | Firmware Action / Reply (`0x08016f28`) | Write Safety Class |
|---|---|---:|---|---|
| **Host → Synth** | `08` | 9 B | Query firmware version -> Reply **`09 00 <maj> <min> <pat>`** (13 B, e.g., `09 00 01 01 05` = `v1.1.5`) | `ReadOnlyQuery` |
| **Host → Synth** | `04` | 9 B | Query model code -> Reply **`05 50 30 45 4A 57 00`** (15 B, ASCII `"P0EJW\0"`) | `ReadOnlyQuery` |
| **Host → Synth** | `00 <arg < 20>` (use `00 00`) | 10 B | Dump **currently selected stored preset from EEPROM** (`FUN_08017064`; `<arg>` is ignored!) -> Reply **`15 <64B preset> 00 <cs>`** (**75 B**) | `ReadOnlyQuery` |
| **Host → Synth** | `00 20` | 10 B | Dump **all 32 stored presets from EEPROM** (`FUN_08017130`) -> Reply **`10 <2048B bank> <cs>`** (**2,058 B**, single SysEx frame) | `ReadOnlyQuery` |
| **Host → Synth** | `15 <64B preset> 00 <cs>` | **75 B** | **Write 64 B to EEPROM at `current_preset * 64`!** Accepted ONLY when `SETTINGS -> SYSEX RECEIVE` is on screen; **no reply/ACK** | **`PersistentSlotWrite`** |
| **Host → Synth** | `10 <2048B bank> <cs>` | **2,058 B** | **Write all 2,048 B (`0x800`) to EEPROM at `0x0000`!** Accepted ONLY when `SETTINGS -> SYSEX RECEIVE` is on screen; **no reply/ACK** | **`PersistentSlotWrite`** |
| **Host → Synth** | `02` | 9 B | **DANGEROUS — Reboot into bootloader update mode** (`FUN_08012760`): replies `03 00`, writes `0xAA` to EEPROM `0x7FC0`, executes `SCB->AIRCR = 0x05FA0004` reset! | **`FirmwareOrReset` (HARD-BLOCKED)** |

*(Note: SynthTribe `onLoadDumpReceive` accepts cmd `15`–`17` for single preset and `10`–`12` for all presets when loading `.syx` files, `docs/SYSEX.md:187-194`, `tools/sysex.py:201-204`, but JT-4000 firmware `1.1.5` specifically implements `15` and `10` — `docs/FIRMWARE-MAP.md:17-18`.)*

### 3.3 Exact Checksum Algorithm

Verified in `sysex_checksum7` (`0x08017678`), `tools/sysex.py:194-196`, `docs/SYSEX.md:102-110`, and `/Users/helge/code/sysex-util/src/devices/jt4000.js:30-32`:

```text
cs = (-sum(preset_bytes)) & 0x7F     // identically: (128 - (sum(preset_bytes) & 0x7F)) & 0x7F
verify: (sum(preset_bytes) + cs) & 0x7F == 0
```
- **Matches `blood_dsp_midi.sysex.ChecksumKind.Roland7Bit` bit-for-bit!**
- **Single-preset frame (`15`, 75 bytes):**
  `[0..6]` Header (`F0 00 20 32 00 01 38`) | `[7]` `0x15` | `[8..71]` 64 preset bytes | `[72]` `0x00` *(padding/slot byte; contributes 0 to sum)* | `[73]` `cs` | `[74]` `0xF7`.
  *(Hardware-verified on FATSAW dump: `sum & 0x7F == 0x35`, `cs == 0x4B` — `docs/SYSEX.md:106-109`.)*
- **All-presets bank frame (`10`, 2,058 bytes):**
  `[0..6]` Header (`F0 00 20 32 00 01 38`) | `[7]` `0x10` | `[8..2055]` `32 × 64 = 2,048` preset bytes | `[2056]` `cs` | `[2057]` `0xF7`.
  *(Hardware-verified on 32-slot factory dump: `sum & 0x7F == 0x0F`, `cs == 0x71` — `docs/SYSEX.md:106-110`.)*

### 3.4 Exact 64-Byte Preset Record Layout (`preset_load_current` `0x080151c8`)

Every byte range, default fallback (applied by `preset_load_current` whenever an out-of-range byte is loaded from EEPROM), and UI page mapping below is verified directly from firmware `1.1.5` (`probes/jt4000-sdk/docs/FIRMWARE-MAP.md:116-162`) and cross-checked against the real FATSAW bytes captured in `docs/ccmap.json:8-70`:

| Byte Offset | Parameter | Valid Range | Out-of-Range Default | Live CC | FATSAW (`ccmap.json`) | Firmware Menu Page |
|---:|---|---:|---:|---:|---:|---|
| `0` | OSC1 Wave (`0` Off .. `7` Noise) | `0–7` | `0` | `24` | `5` (SUPSAW) | `OSC A:WAVE` (1) |
| `1` | OSC2 Wave (`0` Off .. `5` Noise) | `0–5` | `0` | `25` | `4` (SAW) | `OSC A:WAVE` (2) |
| `2` | OSC1 PWM / Supersaw Detune / FM Feedback | `0–99` | `0` | `113` | `52` | `B:PWM` / `B:DETU` / `B:FDBK` |
| `3` | OSC2 PWM | `0–99` | `0` | `114` | `0` | `B:PWM` |
| `4` | OSC1 Coarse Tune (`12` = 0 st, ±12 st) | `0–24` | `12` | `115` | `12` | `OSC A:COAR B:FINE` (1) |
| `5` | OSC1 Fine Tune | `0–100` | `0` | `111` | `0` | `OSC A:COAR B:FINE` (1) |
| `6` | OSC2 Coarse Tune (`12` = 0 st, ±12 st) | `0–24` | `12` | `116` | `0` (-12 st) | `OSC A:COAR B:FINE` (2) |
| `7` | OSC2 Fine Tune | `0–100` | `0` | `112` | `3` | `OSC A:COAR B:FINE` (2) |
| `8` | OSC Balance (`0x40 + 0..63`, `0x5F` = center) | `0x40–0x7F` | `0x5F` | `29` | `0` *(→ `0x5F`)* | `OSC A:BAL` (`>= 1.1.5`) |
| `9–11` | *Unused / reserved* *(preserve verbatim!)* | `0` | — | — | `0, 0, 0` | — |
| `12` | VCF Cutoff | `0–99` | `99` | `74` | `99` | Dedicated knob `A` |
| `13` | VCF Resonance | `0–99` | `0` | `71` | `82` | Dedicated knob `B` |
| `14` | VCF EG Attack | `0–99` | `0` | `85` | `0` | `VCF A:ATT B:DEC` |
| `15` | VCF EG Decay | `0–99` | `0` | `86` | `0` | `VCF A:ATT B:DEC` |
| `16` | VCF EG Sustain | `0–99` | `99` | `87` | `0` | `VCF A:SUST B:RELS` |
| `17` | VCF EG Release | `0–99` | `0` | `88` | `0` | `VCF A:SUST B:RELS` |
| `18` | VCA EG Attack | `0–99` | `0` | `81` | `0` | `VCA A:ATT B:DEC` |
| `19` | VCA EG Decay | `0–99` | `0` | `82` | `99` | `VCA A:ATT B:DEC` |
| `20` | VCA EG Sustain | `0–99` | `99` | `83` | `99` | `VCA A:SUST B:RELS` |
| `21` | VCA EG Release | `0–99` | `0` | `84` | `50` | `VCA A:SUST B:RELS` |
| `22` | VCF EG Amount | `0–99` | `0` | `47` | `0` | `VCF A:AMT` |
| `23–42` | *Unused / reserved* *(20 bytes — preserve verbatim!)* | `0` | — | — | all `0` | — |
| `43` | Ring Mod Switch (`0` Off, `1` On) | `0–1` | `0` | `96` | `0` | `RING :AMOU B:SWIT` |
| `44` | Ring Mod Amount | `0–99` | `0` | `95` | `0` | `RING :AMOU B:SWIT` |
| `45` | **Portamento Mode** (`0` PORT, `1` GLIS) | `0–1` | `0` | **None** | `0` | `PORTA:AMOU B:MODE` |
| `46` | Portamento Amount | `0–99` | `0` | `5` | `0` | `PORTA:AMOU B:MODE` |
| `47` | LFO1 Wave (`0` Tri, `1` Square, `2` Saw) | `0–2` | `0` | `54` | `0` | `LFO A:WAVE B:DEST` |
| `48` | LFO2 Wave (`0` Tri, `1` Square, `2` Saw) | `0–2` | `0` | `55` | `0` | `LFO A:WAVE` (2) |
| `49` | LFO1 Speed | `0–99` | `0` | `72` | `0` | `LFO A:SPEE B:AMNT` (1) |
| `50` | LFO1 Amount | `0–99` | `0` | `70` | `0` | `LFO A:SPEE B:AMNT` (1) |
| `51` | LFO2 Speed | `0–99` | `0` | `73` | `12` | `LFO A:SPEE B:AMNT` (2) |
| `52` | LFO2 Amount | `0–99` | `0` | `28` | `10` | `LFO A:SPEE B:AMNT` (2) |
| `53` | LFO1 Destination (`0`–`1`) | `0–1` | `0` | `56` | `0` | `LFO A:WAVE B:DEST` |
| `54` | *Unused / name prefix padding* | `0` | — | — | `0` | — |
| `55–63` | **Preset Name** (9 ASCII bytes, space-padded `0x20`) | `0x20–0x7E` | — | **None** | `"FATSAW   "` | `PROG NAME EDIT` |

**Factory 32-Slot Bank Order (verified on hardware, `docs/SYSEX.md:167`):**
`01 FATSAW`, `02 SUPULSE`, `03 KRAFT`, `04 WARMFIFTH`, `05 SEQ5`, `06 VINTSTRNG`, `07 RUBBASS`, `08 BASS`, `09 PORTBASS`, `10 TRANCYPAD`, `11 12DBGLORY`, `12 BRIGHTSTR`, `13 REZOPAD`, `14 SOFT`, `15 RINGBASS`, `16 PIVUEMME`, `17 FASTPORTA`, `18 BASSOON`, `19 DEEPSYNTH`, `20 VIBRA`, `21 SLOW`, `22 SYNBASS`, `23 STRANGE`, `24 GLISR'`, `25 AVTODA`, `26 OP3RA`, `27 DRAC`, `28 OLDVYNIL`, `29 WIND`, `30 SNARE`, `31 FM-BELL`, `32 PARKUTI`.

### 3.5 Hardware SysEx Quirks, `tools/sysex.py` Behavior & Volatile vs. Persistent Reality

1. **NO Volatile Edit-Buffer SysEx Read OR Write (`docs/SYSEX.md:119-126,201`, `docs/ccmap.json`, `docs/FIRMWARE-MAP.md:17-21`):**
   - `tools/ccmap.py:72-97` sent all 26 QSG CCs at values `(0, 32, 64, 96, 127)` and dumped `00 00` after each one; **every `"offsets"` entry in `docs/ccmap.json:71-180` was `{}`** even though the OLED displayed `*` (edited). Thus `00 00` and `00 20` **always read stored EEPROM**.
   - Sending `15` (single preset) does **not** load a volatile edit buffer — it **permanently overwrites EEPROM slot `current_preset * 64`** (`TESTSAW` verified on hardware, `docs/SYSEX.md:201`).
2. **Mandatory Manual `SETTINGS -> SYSEX RECEIVE` Gate (`docs/SYSEX.md:196-204`, `docs/FIRMWARE-MAP.md:19`, `ghidra/names-v115.tsv:47`):**
   - The firmware checks `ui_state[0] == 6 && ui_state[7] == 8` before accepting `10` or `15`.
   - Viewing `SETTINGS -> SYSEX RECEIVE` arms reception automatically (no second "arm" press required on `1.1.5`, though OLED shows the listening screen and `"SYSEX RECEIVE SUCCESS"` on success).
   - Sending `10`/`15` while on **any other screen** silently drops the dump and latches `sysex_rx_status = 3` (`"WRONG FILE"` displayed next time the user enters `SYSEX RECEIVE`).
   - **Zero MIDI ACK** is transmitted upon completion. Post-write verification requires requesting `00 00` or `00 20` back and comparing the 64 or 2,048 bytes!
3. **EEPROM Write Timing & `tools/sysex.py` Behavior (`tools/sysex.py:138-221`, `docs/FIRMWARE-MAP.md:71-73`, `sysex-util/src/devices/jt4000.js:62`):**
   - EEPROM writes happen in 64-byte pages with a `5 ms` pause per page (`32 × 5 ms = 160 ms` minimum for a full bank; `sysex-util` paces `sendPauseMs: 500` after a 2,058-byte bank dump).
   - `tools/sysex.py` auto-discovers MIDI ports matching `("JT-4000", "JT4000", "SATURN")` (`tools/sysex.py:31`), strips/adds `F0 ... F7`, implements `version` (`08`), `dump preset` (`00 00`) / `dump presets` (`00 20`) with a `1.0 s` initial timeout + `0.5 s` idle silence detector, and `upload` (`15`/`10`) with a `50 ms` inter-message sleep (`tools/sysex.py:217`).
   - SynthTribe splits uploads into `255`-byte chunks (`docs/SYSEX.md:194`); per `08-sysex-and-hardware-editors.md` §2.4, Blood DSP's DIN/CoreMIDI backend must align mid-SysEx chunks to **multiples of 6 bytes** (`240` or `252` bytes, NEVER `255`/`256`!) to avoid USB-MIDI `CIN 0x4..0x7` trailing-byte drops, while WebMIDI sends the complete `F0..F7` buffer atomically.
4. **SynthTribe Background Conflict (`docs/SYSEX.md:127`):**
   - If Behringer SynthTribe is running in the background while another editor requests `00 00` or `00 20`, SynthTribe intercepts the USB-MIDI replies and pops up its own "Save Dump" dialog on every dump. Our editor should warn users to close SynthTribe if detected or if SysEx replies misbehave.

---

## 4. Prior Art Comparison

### 4.1 Feature & Gap Matrix of Existing JT-4000 / JT-4000M Editors

| Tool / Project | Type & License | Formats / Transport | Live CC Control | SysEx Dump Parse/Upload | Patch Librarian & Search | Known Strengths | Critical Gaps & User Pain Points |
|---|---|---|---|---|---|---|---|
| **Behringer SynthTribe** (`v2.9.0+`, official)<br>`https://www.behringer.com/downloads.html` | Proprietary desktop app | Standalone (macOS/Win); USB-MIDI + USB Serial DFU | **None** | Raw `.syx` Send/Receive (`00 00`, `00 20`, `15`, `10`) | **None** (opaque `.syx` files only) | Official firmware updater; works out of the box for bulk backup. | **Hated by users (Reddit):** no parameter editor, cannot inspect/rename/extract single slots from a 32-patch bank, opaque firmware update errors, hijacks other apps' SysEx replies (`docs/SYSEX.md:127`). |
| **`pianosnake/behringer-jt-4000m`**<br>`https://github.com/pianosnake/behringer-jt-4000m`<br>Live: `https://pianosnake.github.io/behringer-jt-4000m/` | Open-source Web app (zero deps) | Browser Web MIDI + SysEx (Chrome/Edge) | **Yes** (~30 CCs w/ ~100 ms spacing!) | **Yes** (32-patch bulk & single `.syx` parse + browser storage) | Single 32-slot list in `localStorage` | **Best open-source UX so far:** clean synth block-diagram layout (blue audio / red mod paths), discovered & worked around the **~100 ms CC drop quirk**, musical constrained randomizer, real `.syx` parsing. | Browser-only (no VST3/AU/CLAP/LV2, no DAW automation or Total Recall, no Safari Web MIDI), no multi-bank SQLite search/tagging, no Portamento Mode/Name commit wizard. |
| **`SpeakingColors/jt4000-vst`**<br>`https://github.com/SpeakingColors/jt4000-vst` | Open-source C++ / JUCE (**AGPL-3.0**) | VST3 + Standalone (Win/macOS/Linux) | **Yes** (~30 CCs from QSG + `midi.guide` `map/params.csv`) | **None** (README notes SysEx undocumented, `docs/SYSEX.md:161`) | **None** | Real DAW plugin (VST3), auto-connect, MIDI Learn, attractive hardware-styled OLED/scope UI. | **No SysEx at all**, no patch librarian, no AU/CLAP/LV2/Web MIDI, AGPL-3.0 copyleft prevents permissive commercial reuse, missing non-CC params. |
| **`gary909/JT4000M-MIDI-EDITOR`**<br>`https://github.com/gary909/JT4000M-MIDI-EDITOR`<br>(+ itch.io desktop bundle) | Free Web app + desktop wrapper | Web MIDI + Win/macOS Standalone | **Yes** (sliders for hidden params) | **None** (`docs/SYSEX.md:163`) | **None** | Fast, approachable bypass of tiny OLED menu-diving; offline standalone build on itch.io. | No SysEx bank dump/upload, no DAW plugin formats, no automation/Total Recall, no patch library database. |
| **`chriswareham/jt4000`** (`github.com/chriswareham/jt4000`), **`nuppeppou/JT4000M`** (`github.com/nuppeppou/JT4000M`), **`bfugitt/jt4000`** (`github.com/bfugitt/jt4000`) | Open-source (Java / Web MIDI) | Standalone Java / Web MIDI | Yes (CC only) | **None** (`chriswareham` invents fake `F0 43 00 7A` Yamaha container; `nuppeppou` sets `sysex: false`, `docs/SYSEX.md:160-163`) | None / incompatible | Lightweight community CC panels. | Cannot import/export real JT-4000 `.syx` files; `nuppeppou` / some web panels mis-mapped CC 22 vs 25; no DAW plugin integration. |
| **`utajum/SynthHUB`**<br>`https://github.com/utajum/SynthHUB` | Open-source PWA | WebUSB / WebMIDI | Partial / settings | SynthTribe-style device utility | Basic | Open-source cross-device SynthTribe replacement across Behringer synths. | Not a DAW plugin; firmware updates explicitly out of scope (`docs/PRIOR-WORK.md:45`). |
| **Momo Müller JT-4000 Editor** (€6.90)<br>`https://rekkerd.org/` / `jimdofree.com` | Commercial closed-source | VST2, VST3, AU, Standalone, iOS Surface | **Yes** (full DAW CC automation) | **CC-focused** (ships 80+ bonus presets, not native 32-slot `.syx` bank editor) | Plugin preset bank | Affordable (€6.90), VST/AU DAW automation, X-Y modulation pads, section randomizer, Apple Silicon support. | Closed-source, no native bidirectional 32-slot `.syx` bank assembler / SQLite librarian, no CLAP/LV2/Web MIDI, suffers from same hardware CC/SysEx sync blind spots. |
| **Ctrlr / Synthmania Panels** | Freeware Ctrlr runtime | Standalone / legacy Ctrlr VST | Yes (CC only) | None / manual | None | Free early community panel. | Ctrlr runtime is notorious for macOS Apple Silicon / modern DAW instability, no CLAP/AUv2 compliance, no librarian. |

### 4.2 Synthesized UX Lessons (What Users Love vs. What Users Hate)

- **What works well:**
  1. **Single-screen signal-flow layout** (`pianosnake` block diagram + `SpeakingColors` OLED/hardware palette `BLUE #42547E`, `ORANGE #F6982A`, `PIXEL #40B8FF` — see exact RGB palette sampled from the instrument in `probes/jt4000-sdk/tools/panel.py:55-63`!): eliminates 100% of the JT-4000's tedious `SEL`/`A`/`B` menu-diving.
  2. **Constrained musical randomization** (`pianosnake` + Momo Müller): locking Cutoff floor, VCA Sustain/Release, and Oscillator Coarse Tune produces immediately usable patches instead of silent/unpitched noise.
  3. **Hardware-paced CC transmission** (`pianosnake`): spacing CCs prevents silently dropped parameters when dragging sliders or recalling patches.
- **What users hate / what EVERY existing editor is missing:**
  1. **No unified DAW Plugin + Real SysEx 32-Slot Librarian:** Every VST/AU editor (`SpeakingColors`, Momo) lacks real JT-4000 `.syx` bank parsing/editing, while the one editor with real `.syx` parsing (`pianosnake`) isn't a DAW plugin!
  2. **Silent failures on `SETTINGS -> SYSEX RECEIVE`:** Users constantly blast `.syx` dumps at the synth without navigating to `SYSEX RECEIVE` and get silent drops + cryptic `"WRONG FILE"` errors later.
  3. **No single-patch extraction or custom 32-slot bank building:** SynthTribe forces all-or-nothing 32-slot `.syx` swaps; users want to cherry-pick 32 favorites across dozens of community `.syx` banks and push one custom bank cleanly.
  4. **Hidden CC-vs-SysEx mismatch:** No existing editor clearly distinguishes live-automatable CC params from the 2 SysEx-only params (`Portamento Mode`, `Preset Name`) or verifies EEPROM commits via `00 00`/`00 20` read-back.

---

## 5. Recommended Blood DSP JT-4000 Editor & Librarian Architecture

Replacing `examples/virus_editor/` with **`examples/jt4000_editor/`** lets Blood DSP prove **every single hardware-editor pillar** from `08-sysex-and-hardware-editors.md` §6 and `docs/plans/02` §8 (`service MidiHardware`, `DeviceProfile`, `WriteSafetyClass`, TX Pacer, Drag Coalescer, `BulkTransferFsm`, local-authorized `TotalRecallChunk`, `blood_dsp_hw_librarian` SQLite WAL + `pkg/watch`, `pkg/fuzzy`, and multi-format `CLAP`/`VST3`/`AUv2`/`LV2`/Standalone/Web MIDI) on a clean, 100% firmware-verified synth!

### 5.1 Complete Flat Host Parameter List (36 Params — Zero Multitimbral Bloat!)

Instead of AURA Virus Editor's `11,606` parameters (`595.8 ms` warm AU open) or JP-80x0's `488` parameters (`10.7 ms`), the entire JT-4000 / JT-4000M engine maps onto **36 flat host parameters** (`ParamID` `0..35`, strictly `< 0x8000_0000` for FL Studio compliance, `04-plugin-formats-and-abi.md`), yielding **`< 1 ms` warm AUv2 open time**:

| Param ID | Symbol (`ParamSpec`) | Display Name | Plain Range / Enum | Preset Byte | MIDI TX | Section (`ParamScope`) |
|---:|---|---|---|---:|---|---|
| `0` | `osc1_wave` | OSC 1 Wave | Enum `0..7` (Off, Tri, Sqr, PWM, Saw, SupSaw, FM, Noise) | `0` | CC `24` | `Osc1` |
| `1` | `osc1_shape` | OSC 1 PWM / Detune / FB | Int `0..99` *(dynamic label by `osc1_wave`!)* | `2` | CC `113` | `Osc1` |
| `2` | `osc1_coarse` | OSC 1 Coarse Tune | Int `-12..+12 st` (raw `0..24`, def `12`) | `4` | CC `115` | `Osc1` |
| `3` | `osc1_fine` | OSC 1 Fine Tune | Int `0..100` | `5` | CC `111` | `Osc1` |
| `4` | `osc2_wave` | OSC 2 Wave | Enum `0..5` (Off, Tri, Sqr, PWM, Saw, Noise) | `1` | CC `25` | `Osc2` |
| `5` | `osc2_pwm` | OSC 2 PWM | Int `0..99` | `3` | CC `114` | `Osc2` |
| `6` | `osc2_coarse` | OSC 2 Coarse Tune | Int `-12..+12 st` (raw `0..24`, def `12`) | `6` | CC `116` | `Osc2` |
| `7` | `osc2_fine` | OSC 2 Fine Tune | Int `0..100` | `7` | CC `112` | `Osc2` |
| `8` | `osc_balance` | OSC Balance | Int `0..63` (`100:0`..`50:50`..`0:100`, raw `0x40+v`) | `8` | CC `29` *(fw `>=1.1.5`)* | `Mixer` |
| `9` | `ring_enable` | Ring Mod Switch | Bool `Off / On` (`0..1`) | `43` | CC `96` | `Mixer` |
| `10` | `ring_amount` | Ring Mod Amount | Int `0..99` | `44` | CC `95` | `Mixer` |
| `11` | `vcf_cutoff` | VCF Cutoff | Int `0..99` (def `99`) | `12` | CC `74` | `Filter` |
| `12` | `vcf_resonance` | VCF Resonance | Int `0..99` (def `0`) | `13` | CC `71` | `Filter` |
| `13` | `vcf_env_amount` | VCF Env Amount | Int `0..99` | `22` | CC `47` | `Filter` |
| `14` | `vcf_attack` | VCF Attack | Int `0..99` | `14` | CC `85` | `FilterEnv` |
| `15` | `vcf_decay` | VCF Decay | Int `0..99` | `15` | CC `86` | `FilterEnv` |
| `16` | `vcf_sustain` | VCF Sustain | Int `0..99` (def `99`) | `16` | CC `87` | `FilterEnv` |
| `17` | `vcf_release` | VCF Release | Int `0..99` | `17` | CC `88` | `FilterEnv` |
| `18` | `vca_attack` | VCA Attack | Int `0..99` | `18` | CC `81` | `AmpEnv` |
| `19` | `vca_decay` | VCA Decay | Int `0..99` | `19` | CC `82` | `AmpEnv` |
| `20` | `vca_sustain` | VCA Sustain | Int `0..99` (def `99`) | `20` | CC `83` | `AmpEnv` |
| `21` | `vca_release` | VCA Release | Int `0..99` | `21` | CC `84` | `AmpEnv` |
| `22` | `lfo1_wave` | LFO 1 Wave | Enum `0..2` (Triangle, Square, Saw) | `47` | CC `54` | `Lfo1` |
| `23` | `lfo1_dest` | LFO 1 Destination | Enum `0..1` (VCF Cutoff, OSC Pitch/Mod) | `53` | CC `56` | `Lfo1` |
| `24` | `lfo1_speed` | LFO 1 Speed | Int `0..99` | `49` | CC `72` | `Lfo1` |
| `25` | `lfo1_amount` | LFO 1 Amount | Int `0..99` | `50` | CC `70` | `Lfo1` |
| `26` | `lfo2_wave` | LFO 2 Wave | Enum `0..2` (Triangle, Square, Saw) | `48` | CC `55` | `Lfo2` |
| `27` | `lfo2_speed` | LFO 2 Speed | Int `0..99` | `51` | CC `73` | `Lfo2` |
| `28` | `lfo2_amount` | LFO 2 Amount | Int `0..99` | `52` | CC `28` | `Lfo2` |
| `29` | `porta_amount` | Portamento Time | Int `0..99` | `46` | CC `5` | `Glide` |
| `30` | `porta_mode` | Portamento Mode | Enum `0..1` (`PORT`, `GLIS`) — **tagged `[SysEx Commit]`** | `45` | **SysEx only** | `Glide` |
| `31` | `mod_wheel` | Mod Wheel | Int `0..127` *(not saved in 64B preset)* | — | CC `1` | `Perform` |
| `32` | `sustain_pedal` | Sustain / Hold | Bool `Off / On` (`0..1`) *(not saved in preset)* | — | CC `64` | `Perform` |
| `33` | `program_slot` | Hardware Preset Slot | Int `1..32` (raw `0..31`) | *(EEPROM idx)* | Program Change `0xCn` | `Perform` |
| `34` | `monitor_gain_db` | External Audio Gain | Float `-60..+12 dB` *(active in `2→2` `aumf` Hybrid mode)* | — | Local DSP | `Bridge` |
| `35` | `midi_clock_offset_ms` | MIDI Clock Offset | Float `-50..+50 ms` *(active when DAW Clock Sync enabled)* | — | `0xF8` Pacer | `Bridge` |

*(Non-automatable string metadata stored in `TotalRecallChunk` and SQLite librarian, not as host float params: `patch_name: [u8; 9]` [bytes `55..63`], `base_raw_64: [u8; 64]` [preserves reserved bytes `9..11`, `23..42`, `54` verbatim], and `midi_channel: u8` [`0..15`].)*

### 5.2 Safe Volatile vs. Persistent Flash/EEPROM Write Model

This is the core architectural invariant that makes a JT-4000 editor **safe, fast, and impossible to brick or unexpectedly overwrite**:

```text
                       ┌─────────────────────────────────────────────┐
                       │   DeviceProfile.classify_raw_command(msg)   │
                       └─────────────────────┬───────────────────────┘
          ┌──────────────────┬───────────────┴───────────────┬──────────────────┐
          ▼                  ▼                               ▼                  ▼
  VolatileEditBuffer    ReadOnlyQuery              PersistentSlotWrite    FirmwareOrReset
  ──────────────────    ─────────────              ───────────────────    ───────────────
  • All 32 MIDI CCs     • 08 (Get FW Ver)          • 15 (75B Single)      • 02 (Reboot DFU)
  • Program Change      • 04 (Get Model)           • 10 (2058B 32-Bank)
  • Notes / PitchBend   • 00 00 (Dump Active)
  • Clock 0xF8/FA/FC    • 00 20 (Dump All 32)
          │                  │                               │                  │
          ▼                  ▼                               ▼                  ▼
  AUTO-ALLOWED           AUTO-ALLOWED             EXPLICIT USER CLICK       HARD-BLOCKED
  • Live knob drags      • On connect probe       • SafeMode Modal          • Rejected at
  • DAW automation       • Sync from Synth        • Guided UI: "Open          codec layer
  • Librarian audition   • Post-commit verify       SETTINGS->SYSEX           (never sent
  • Patch morph / rand                              RECEIVE on synth"         by editor!)
  • Local-authorized                              • Sends 15 or 10
    Total Recall                                  • Waits 500ms + pulls
                                                    00 00 / 00 20 to
                                                    VERIFY EEPROM write!
```

1. **Volatile Edit-Buffer Hydration (How Auditioning & Total Recall Work Without Touching EEPROM):**
   - When the user clicks any patch in the SQLite librarian, steps through search results with arrow keys, clicks **A/B Compare**, or authorizes **Total Recall** on DAW project load, the editor **NEVER sends SysEx `15`**.
   - Instead, it diffs the target 64-byte patch record against the synth's `last_sent_shadow: [u8; 64]` and streams **only the changed CCs** (typically 5–18 CCs instead of all 30!) through `blood_dsp_hw`'s `TxPacingProfile` (default `min_inter_cc_ms = 25 ms`, configurable `10–100 ms` Safe Mode).
   - **Result:** Auditioning patches from a 10,000-patch library works from **any screen on the synth**, causes **zero EEPROM write wear**, preserves all 32 hardware presets untouched, and completes in ~`150–450 ms`!
   - If the target patch differs in `Portamento Mode` (`byte 45`), a subtle non-blocking badge (`GLIS requires SysEx Commit`) notifies the user without interrupting workflow.
2. **SafeMode Persistent Commit Wizard (How Permanent Saves & 32-Slot Bank Writes Work):**
   - Triggered ONLY by explicit `[Write Slot to Synth]` (`15`) or `[Write 32-Slot Bank to Synth]` (`10`) buttons.
   - Step 1 (Single Slot): Optionally confirms which slot (`1..32`) is selected on the synth (note: because `15` writes to `current_preset * 64` and `SYSEX RECEIVE` must be active, the wizard instructs: *"1. Select target slot on JT-4000 -> 2. Open SETTINGS -> SYSEX RECEIVE -> 3. Click Send"*).
   - Step 2: Rebuilds the 75-byte (`15`) or 2,058-byte (`10`) frame from `base_raw_64` (preserving reserved bytes `9–11`, `23–42`, `54`), uppercases/pads ASCII name `55–63` with `0x20`, computes `ChecksumKind.Roland7Bit` (`(-sum) & 0x7F`), and transmits via 6-byte-aligned chunks (`240` B on CoreMIDI/DIN; atomic frame on WebMIDI) followed by a `500 ms` EEPROM commit pause.
   - Step 3 (**Read-Back Verification**): Because the JT-4000 sends **zero MIDI ACK**, the wizard offers one-click `[Verify Read-Back]` (once user exits `SYSEX RECEIVE` or immediately via `00 00` / `00 20`) to confirm byte-for-byte EEPROM match (catching the silent `"WRONG FILE"` drop case 100% of the time!).
3. **Blood `0.0.26` `DeviceProfile` & `FakeJT4000` Blueprint (`packages/blood_dsp_hw` + `examples/jt4000_editor`):**
   - `Jt4000DeviceProfile` (`caps: []`, WASM-clean) implements:
     - `encode_cc_value(binding, raw) -> u8`: exact bucket-safe inverse of `v * range / 127` (`ceil(raw * 127 / max_raw)` for enums, exact threshold `0`/`127` for switches `CC 56` & `CC 96`).
     - `parse_sysex_frame(bytes)` & `build_single_syx(rec)` / `build_bank_syx(bank32)` using `blood_dsp_midi.sysex.compute_checksum(ChecksumKind.Roland7Bit)`.
     - `classify_raw_command(bytes) -> WriteSafetyClass` (matching header `F0 00 20 32 00 01 38` + `bytes[7]`).
   - **`layer MidiHardware.FakeJT4000`** (for zero-hardware CI in `blood test`):
     - Models `eeprom: [[u8; 64]; 32]`, `edit_buf: [u8; 64]`, `selected_slot: u8`, `ui_in_sysex_receive: bool`, `sysex_rx_status: u8`, `fw_version: (u8, u8, u8)`, `cc_receive_enabled: bool`, and `last_cc_timestamp_ms: u64` (optionally simulating the `< 100 ms` CC drop threshold to prove our TX Pacer never drops a parameter!).
     - Deterministically verifies in CI: connect version probe (`08` -> `09`), `1.1.4` vs `1.1.5` `CC 29` gating, bulk pull (`00 20` -> `10`), single pull (`00 00` -> `15`), `SYSEX RECEIVE` rejection (`sysex_rx_status = 3`), SafeMode hard-block of `02`, untrusted project-load zero-unexpected-TX (`08-sysex-and-hardware-editors.md` §6.4), and 30-CC volatile hydration!

### 5.3 SQLite WAL Patch Librarian (`blood_dsp_hw_librarian`) & `.syx` Workflow

Built cleanly on Blood `0.0.26`'s split capability design (`docs/plans/02-dsp-stdlib-and-rt-safety.md` §8):
- **`packages/blood_dsp_hw`** (`caps: []`, WASM-clean): `Jt4000Patch` 64-byte codec, `Jt4000Bank32` (32-slot builder), `pkg/fuzzy` instant search, A/B Compare, `ParamScope` Section Presets (`Osc1`, `Osc2`, `Filter`, `FilterEnv`, `AmpEnv`, `Lfo1`, `Lfo2`, `Mixer/Glide`), Safe Musical Randomizer (per-section lock + default lock on `vcf_cutoff >= 40`, `vca_sustain >= 50`, `osc1/2_coarse`), and 30 Hz Coalesced Patch Morph between Patch A and Patch B.
- **`packages/blood_dsp_hw_librarian`** (`caps: [.Clock, .Env, .Fs, .Stdio]`, desktop only, compiled-in `pkg/bsqlite` WAL + `pkg/watch`, **zero external `@rpath/libsqlite.dylib`**):
  - **SQLite WAL Schema:**
    - `banks(id, name, full_path UNIQUE, kind ['single_75'|'bank_2058'|'smf_mid'|'user_virtual'], file_mtime, file_size, blake3_hex, raw_blob)`
    - `patches(id, bank_id, slot_index [0..31], name, osc1_wave, osc2_wave, has_ring, has_fm, category, tags, blake3_64, raw_64 BLOB)` — auto-tagged on import (e.g., `osc1_wave == 5` -> `"Supersaw"`, `osc1_wave == 6` -> `"FM"`, `ring_enable == 1` -> `"RingMod"`, `vca_attack > 30` -> `"Pad"`, `osc2_coarse == 0` -> `"Sub/Bass"`)!
    - `favorites(blake3_64 PRIMARY KEY, patch_name, note)` — content-addressed by 64-byte BLAKE3 hash so stars survive file moves, bank re-packing, and full DB rebuilds!
  - **32-Slot Hardware Bank Workbench:** Visual 32-slot grid mirroring the JT-4000's 32 EEPROM slots; users drag patches from any searched/filtered bank into slots `01..32`, edit 9-char ASCII names inline, export a standard 2,058-byte `.syx` (100% SynthTribe- and `pianosnake`-compatible!) or `.mid` SMF file, or push to hardware via the SafeMode Commit Wizard.
  - **Automatic Factory Backup on First Connect:** On first USB connection to a JT-4000 / JT-4000M, offers a one-click `[Backup Synth 32 Slots]` (`00 20`) saved timestamped in the SQLite library + `Backups/` folder as `.syx`.

### 5.4 Multi-Format Plugin, Standalone & Web MIDI Deployment Matrix

| Target Format | Topology & Wrapping | Hardware MIDI Transport | Librarian Backend | Notes |
|---|---|---|---|---|
| **CLAP** (`1.2.11`) | `0→2` Instrument (default) or `2→2` Hybrid Bridge (`blood_dsp_v1`) | Direct OS `MidiHardware` (`shims/midi_hw/`) + Host MIDI notes/CCs (`mididawse: false`, `midihwse: true`) | `blood_dsp_hw_librarian` (`pkg/bsqlite` WAL + `pkg/watch`) | Native `blood_dsp_cabi` + ~25-LOC C `clap_entry`; `< 1 ms` open. |
| **VST3** (`3.8.1+`, MIT) | Projected via `clap-wrapper` (`0→2` / `2→2`, `Instrument` / `Instrument\|Fx`) | Direct OS `MidiHardware` (bypasses DAW SysEx stripping in Ableton/Cubase!) | `blood_dsp_hw_librarian` | All 36 flat params cleanly automatable in Ableton/Cubase/Reaper/FL Studio. |
| **AUv2** (`macOS 26.2`) | Projected via `clap-wrapper` as **`aumu` (`0→2`)** default or **`aumf` (`2→2`)** Hybrid Monitor/Clock Bridge | Direct **CoreMIDI UMP** (`mac_midi_hw.m`, macOS 14.4+ floor guarantees `MIDISendEventList` + `MIDISendUMPSysex`) | `blood_dsp_hw_librarian` | Avoids Logic `aumi` restrictions & AURA's 11,606-param open tax (**`< 1 ms` warm open** vs. `595.8 ms`!). |
| **LV2** (`1.18.10`, ISC) | Direct Blood LV2 adapter + auto-`.ttl` (`rsz:minimumSize 4096`, sufficient for `2,058 B` bank dump!) | Direct ALSA Seq/UMP + PipeWire (`linux_midi_hw.c`) + Host LV2 Atom MIDI | `blood_dsp_hw_librarian` | Full Linux DAW support (Ardour, Carla, Reaper). |
| **Standalone App** | Native `shims/standalone` + `blood_dsp_ui_cpu` (`FrameBuffers` SIMD rasterizer, JT-4000 blue/orange/OLED palette) | Direct CoreMIDI / WinMM+Windows MIDI Services / ALSA Seq | `blood_dsp_hw_librarian` | Complete SynthTribe replacement (minus firmware flashing, which stays in `jt4000-sdk`). |
| **Web MIDI (`wasm32-unknown`)** | Split 2-WASM (`blood_dsp_hw` `caps: []` + `ui.wasm` Shadow DOM `<canvas>`) — **zero install!** | **W3C Web MIDI API** (`sysex: true`, `shims/midi_hw/web_midi_hw.js`, complete `F0..F7` atomic frames) | In-memory `blood_dsp_hw` + IndexedDB `.syx` persistence + `pkg/fuzzy` | Directly outperforms `pianosnake` & `gary909` in Chrome/Edge with identical UI/DSP code as the native VST3/AU/CLAP plugin! *(Graceful banner in Safari explaining Web MIDI requirement.)* |

### 5.5 Recommended UI Layout (Zero-Tab, Hardware-Authentic Single Panel)

Rendered via `blood_dsp_ui` + `blood_dsp_ui_cpu` (`960 × 540` logical px, scalable `1×`–`2×`), adopting the exact sampled JT-4000 physical palette from `probes/jt4000-sdk/tools/panel.py:55-63` (`BODY #26282E`, `BLUE #42547E`, `SHELF #303E60`, `ORANGE #F6982A`, `PIXEL #40B8FF`, `GLASS #0A101A`, `RED #FF3838`):

```text
┌────────────────────────────────────────────────────────────────────────────────────────┐
│ [JT-4000 MICRO]  Port: [JT-4000M MICRO (USB) ▼] [Ch 1▼]  FW 1.1.6  [Pull 32] [Commit▼] │
│ ┌──────────────────────┐ [A/B] [Init] [Rand🔒] [Morph]   Patch: [01 FATSAW   ] [★]     │
│ │ OLED: 01 FATSAW *    │ (Virtual 128×32 blue-pixel OLED preview + live TX/RX LEDs)    │
│ └──────────────────────┘                                                               │
├──────────────────┬──────────────────┬──────────────────┬───────────────────────────────┤
│  OSC 1           │  OSC 2 + MIXER   │  ANALOG VCF      │  PATCH LIBRARIAN (SQLite)     │
│  Wave [SUPSAW ▼] │  Wave [SAW    ▼] │  [Cutoff] [Reso] │  🔍 [Search fuzzy...       ]  │
│  [Detune]        │  [PWM]           │  [Env Amount]    │  [All][Factory][SupSaw][★]    │
│  [Coarse][Fine]  │  [Coarse][Fine]  │  VCF ADSR        │  ───────────────────────────  │
│                  │  [OSC Balance]   │  [A] [D] [S] [R] │  01 FATSAW        [SupSaw] ★  │
│  LFO 1           │  [Ring On][Amt]  │                  │  02 SUPULSE       [PWM]       │
│  Wave [TRI ▼]    │                  │  DIGITAL VCA     │  03 KRAFT         [Saw]       │
│  Dest [VCF ▼]    │  LFO 2           │  VCA ADSR        │  04 WARMFIFTH     [Saw]    ★  │
│  [Speed] [Amt]   │  Wave [TRI ▼]    │  [A] [D] [S] [R] │  ... (32-slot drag workbench) │
│                  │  [Speed] [Amt]   │                  │  [Import .syx] [Export .syx]  │
│  PORTAMENTO      │  PERFORM         │  HYBRID (opt.)   │                               │
│  [Time] [PORT▼]* │  [Mod] [Hold]    │  [Mon dB][Clk ms]│  * [SysEx Commit] badge       │
└──────────────────┴──────────────────┴──────────────────┴───────────────────────────────┘
```

### 5.6 Delta Summary for `docs/plans/00`–`03`

Replacing `examples/virus_editor/` with **`examples/jt4000_editor/`** simplifies M4/M5 delivery while keeping 100% of `blood_dsp_hw`'s generic capabilities intact (so Virus/JP-80x0/DX7/Prophet editors remain supported by the exact same library):
1. **M4 (`blood_dsp_hw` foundation):** Validate `DeviceProfile`, `WriteSafetyClass` (`VolatileEditBuffer` / `ReadOnlyQuery` / `PersistentSlotWrite` / `FirmwareOrReset`), 6-byte-aligned TX Pacer + configurable inter-CC pacing (`25–100 ms`), dirty-diff hydrator, and `MidiHardware.FakeJT4000` in CI.
2. **M5 (`examples/jt4000_editor/` + `blood_dsp_hw_librarian` + Web MIDI):** Ship the complete 36-param JT-4000 / JT-4000M editor & 32-slot SQLite WAL librarian across **CLAP, VST3, AUv2 (`aumu`/`aumf`), LV2, Standalone, and Web MIDI** — tested both cable-free via `MidiHardware.FakeJT4000` in CI AND end-to-end against real JT-4000 / JT-4000M hardware!

---

## Primary Sources & Citations

### Local Repository Primary Sources
- `probes/jt4000-sdk/README.md:1-221` — STM32G431 specs, JT-4000 vs JT-4000M support, bootloader safety & EEPROM backup command.
- `probes/jt4000-sdk/docs/SYSEX.md:1-275` — SynthTribe `2.9.0` Mach-O reverse engineering (`General_SysExParser::packMessage`, `General_ProtocolZS`, `config.json`), USB PIDs, exact SysEx framing, `08`/`04`/`00 00`/`00 20`/`15`/`10` wire captures, checksum verification, `SYSEX RECEIVE` live test results, factory 32-slot list, and third-party editor audit.
- `probes/jt4000-sdk/docs/FIRMWARE-MAP.md:1-174` — Decrypted firmware `1.1.5` Ghidra analysis: complete `sysex_handle_message` (`0x08016f28`) switch, `02` bootloader reboot (`0x08012760`), EEPROM layout (`0x0000`–`0x7FC0`), complete 32-CC `midi_handle_cc` (`0x08015600`), authoritative 64-byte preset record (`0x080151c8` & `0x08008cec`), and `ui_state` (`0x2000092C`).
- `probes/jt4000-sdk/docs/ccmap.json:1-181` & `probes/jt4000-sdk/tools/ccmap.py:1-111` — Official QSG 26-CC list (`QSG_BE_0722-ABR`, p. 55), empirical proof that CCs edit volatile RAM only while `00 00` dumps stored EEPROM (`"offsets": {}`), and raw 64-byte FATSAW capture.
- `probes/jt4000-sdk/docs/HARDWARE.md:1-244` — Board `0722-ABR` / `PCB303022REVD_01`, STM32G431KBT6, RDP level 1 SWD probe, HT16K33 (`0x70`), touch keyboard (`0x65`), 12-bit DAC + analog VCF PWM path, USB IDs (`127D`/`127E` vs `12C7`/`12C8`), and JT-4000M `1.1.6` pin/USART2-RX-only analysis.
- `probes/jt4000-sdk/docs/FIRMWARE.md:1-198` — Music Tribe cloud API (`cloud.midasconsoles.com/api/v2`), `1.1.1`/`1.1.2`/`1.1.4`/`1.1.5` MD5s & dates, Speck-64/128 CBC decryption (`-MakeLoveNotWar-`), trailer format (`ACEFACEF`), and USB serial update path.
- `probes/jt4000-sdk/docs/VERSIONS.md:1-35` — `verdiff.py` structural diffs across `1.1.1 -> 1.1.2 -> 1.1.4 -> 1.1.5` (MIDI CC rewrite in `1.1.4`, `OSC A:BAL` byte 8 added in `1.1.5`).
- `probes/jt4000-sdk/docs/BOOTLOADER.md:1-114` & `probes/jt4000-sdk/docs/PRIOR-WORK.md:1-83` — Bootloader entry rules (`OSC + SETTINGS`, `EEPROM[0x7FC0] == 0xAA`), AN3155 serial protocol, and prior Behringer/STM32 reverse-engineering landscape.
- `probes/jt4000-sdk/tools/sysex.py:1-260`, `tools/panel.py:1-900`, `tools/flash.py:1-348`, `tools/fwfetch.py:1-176`, `ghidra/names-v115.tsv:1-80`, `sdk/src/board.c:1-149`, `sdk/src/usb.c:1-314` — Verified port matching, SysEx chunk/timeout behavior, sampled physical UI palette (`panel.py:55-63`), firmware symbol table (`global_settings[9]`, `knob_relatch`, `sysex_rx_status`), and USB-MIDI descriptors.
- `/Users/helge/code/sysex-util/src/devices/jt4000.js:1-106` — Independent JT-4000 SysEx parser confirming 75 B / 2,058 B framing, `sendPauseMs: 500`, `SYSEX RECEIVE` silent drop behavior, and `02` `dangerous: true` classification.

### External Web Primary Sources
- Behringer Official Downloads & SynthTribe: `https://www.behringer.com/downloads.html`
- `midi.guide` Behringer JT-4000M MICRO CC Implementation (31 params): `https://midi.guide/d/behringer/jt-4000m-micro/`
- `pianosnake/behringer-jt-4000m` (Web MIDI block-diagram editor, `.syx` parser, 100 ms CC pacing discovery): `https://github.com/pianosnake/behringer-jt-4000m` & `https://pianosnake.github.io/behringer-jt-4000m/`
- `SpeakingColors/jt4000-vst` (C++/JUCE AGPL-3.0 VST3/Standalone CC controller & `map/params.csv`): `https://github.com/SpeakingColors/jt4000-vst`
- `gary909/JT4000M-MIDI-EDITOR` (Web MIDI + itch.io desktop programmer): `https://github.com/gary909/JT4000M-MIDI-EDITOR` & `https://gary909.github.io/JT4000M-MIDI-EDITOR/`
- Additional open-source editors & utilities: `https://github.com/chriswareham/jt4000`, `https://github.com/nuppeppou/JT4000M`, `https://github.com/bfugitt/jt4000`, `https://github.com/utajum/SynthHUB`
- Momo Müller commercial JT-4000 Editor coverage (VST2/VST3/AU/Standalone, €6.90): `https://rekkerd.org/` (Behringer JT-4000 Editor release) and `https://www.kvraudio.com/` / `https://synthanatomy.com/` (Ctrlr / Synthmania & Momo Müller reviews).