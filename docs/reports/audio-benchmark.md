# Blood DSP Portfolio Audio Quality, Loudness & CPU Benchmark Report

- **Generated:** `2026-12-30T11:42:18Z`  
- **Engine Config:** `48000 Hz` · `128-sample blocks` · Hardware FTZ/DAZ guard (`blood_rt_guard.h`) · Compiler: `Homebrew clang version 22.1.8`  
- **Standards:** ITU-R BS.1770-4 K-Weighted Integrated Loudness (LUFS) & 4x Oversampled Kaiser-Sinc True Peak (dBTP)  
- **Reproduce:** `python3 tools/audio_bench.py --markdown docs/reports/audio-benchmark.md`

## Executive Verdict: PASS (All Safety & Headroom Gates Green)

## Portfolio Summary

| Plugin | Type | Loudness (LUFS) | True Peak (dBTP) | RMS (dBFS) | Max DC | Real-Time CPU % | Safety (NaN/Inf/Sub/Trap) | Gate |
|---|---|---:|---:|---:|---:|---:|---:|:---:|
| **Awakth** | Synth (16-voice Dual-Layer Supersaw) | -22.7 (range -40.0..-14.3) | -6.24 (16v: -1.51) | min -42.5 | 0.00297 | 4.89% (16v stress: 39.46%) | `0/0/0/0` | **PASS** |
| **Bloody** | Synth (8-voice Circulation Wavetable) | -24.1 (range -41.4..-15.5) | -5.32 (8v: -0.74) | min -45.4 | 0.00217 | 3.94% (8v stress: 19.03%) | `0/0/0/0` | **PASS** |
| **NineOhNine** | Drum Machine (0->12 Multi-Out TR-909) | -18.6 | -7.19 | -18.9 | 0.00024 | 0.78% (12ch: 1.08%) | `0/0/0/0` | **PASS** |
| **Reverberb** | FX (3-Bank Morphing Dattorro Plate) | -16.9 | -5.29 | -22.9 | 0.00002 | 0.67% (hot: 0.66%) | `0/0/0/0` | **PASS** |
| **SpectralAfterimage** | FX (STFT Freeze / Warp / Formant) | -17.3 | -7.93 | -19.3 (tail: -19.5) | 0.00011 | 1.20% (hot: 2.09%) | `0/0/0/0` | **PASS** |
| **PathogenFx** | FX (4->2 46.875 kHz 7-Unit Multi-FX + Sidechain) | -18.7..-6.5 | -2.75 | min -20.7 | 0.00337 | 1.32% (max: 1.66%) | `0/0/0/0` | **PASS** |
| **PathogenArp** | MIDI Note FX (0->0 64-Pattern Arpeggiator) | N/A (MIDI) | N/A | 8 notes / ±0 smp | N/A | 0.018% | `0/0/0/0` | **PASS** |
| **Gain** | Utility (2->2 Stereo Gain + Soft Bypass) | -12.6 | -12.00 | null -144.0 dB | 0.000141 | 0.043% | `0/0/0/0` | **PASS** |
| **Rack** | Modular Sandbox (38-Module Default Patch, Read-Only) | -15.3 | -9.60 | -17.4 | 0.00403 | 5.88% | `0/0/0/0` | **PASS** |
| **JT4000Editor** | Synth Editor + 4-Voice Preview (Read-Only) | -17.7 | -7.07 | -20.3 | 0.00013 | 0.91% | `0/0/0/0` | **PASS** |

## Awakth — All 47 Factory Presets Audit

- **Nominal Stimulus:** C3+E3+G3 triad, velocity 100 (2.5 s hold + 0.5 s tail)  
- **16-Voice Chord Stimulus:** 16-note sustained voicing, velocity 100  
- **Loudness Distribution:** Min `-40.03` · Median `-22.67` · Max `-14.26` LUFS  
- **Headroom:** Max nominal Sample Peak `-6.24 dBFS`, Max nominal True Peak `-6.24 dBTP`, Max 16v True Peak `-1.51 dBTP`  
- **CPU:** Nominal median `4.89%` · 16v median `13.12%` · 16v heavy stress (Breakdown Supersaw, vel 127) `39.46%`

| # | Preset | Kind | LUFS (Nom) | True Peak (dBTP) | RMS (dBFS) | DC Offset | Onset/Rel Δ | 16v TP (dBTP) | 16v CPU % | Status |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|:---:|
| 00 | First Light | Lead | -23.02 | -12.88 | -26.03 | 0.00009 | 0.005/0.009 | -6.53 | 27.15% | OK |
| 01 | Northern Line | Lead | -20.45 | -10.45 | -23.26 | 0.00009 | 0.006/0.014 | -4.05 | 43.53% | OK |
| 02 | Overcurrent | Hard lead | -23.29 | -14.48 | -26.95 | 0.00014 | 0.011/0.011 | -13.17 | 4.45% | OK |
| 03 | Afterimage | Pluck | -37.72 | -11.18 | -36.80 | 0.00004 | 0.003/0.000 | -3.07 | 22.72% | OK |
| 04 | Ice Bell | Pluck | -36.77 | -10.76 | -35.79 | 0.00006 | 0.004/0.001 | -3.31 | 41.34% | OK |
| 05 | Slipstream | Arp | -26.18 | -15.26 | -28.93 | 0.00010 | 0.002/0.004 | -17.06 | 6.28% | OK |
| 06 | Polar Drift | Pad | -21.06 | -10.30 | -23.65 | 0.00012 | 0.000/0.007 | -4.68 | 54.01% | OK |
| 07 | Night Ferry | Gate | -26.78 | -12.70 | -29.13 | 0.00002 | 0.000/0.003 | -6.86 | 50.57% | OK |
| 08 | Breakdown Supersaw | Pad | -22.29 | -10.22 | -24.98 | 0.00014 | 0.000/0.008 | -5.13 | 43.28% | OK |
| 09 | Glass Shimmer | Pad | -22.47 | -11.85 | -25.53 | 0.00000 | 0.000/0.034 | -4.86 | 35.28% | OK |
| 10 | Filter Sweep | Pad | -22.52 | -10.52 | -25.59 | 0.00002 | 0.000/0.023 | -6.14 | 27.11% | OK |
| 11 | Dark Saws | Pad | -20.73 | -10.47 | -22.76 | 0.00003 | 0.000/0.007 | -6.35 | 41.12% | OK |
| 12 | Vowel Choir | Pad | -22.01 | -10.45 | -25.50 | 0.00002 | 0.000/0.022 | -5.37 | 25.72% | OK |
| 13 | Sidechain Pump | Pad | -22.97 | -10.08 | -25.61 | 0.00018 | 0.000/0.020 | -5.54 | 31.39% | OK |
| 14 | Vesper | Keys | -23.17 | -13.44 | -25.22 | 0.00001 | 0.000/0.003 | -4.73 | 18.58% | OK |
| 15 | Wide Awake | Dry stack | -21.80 | -12.04 | -24.88 | 0.00023 | 0.007/0.036 | -4.19 | 32.55% | OK |
| 16 | Init Saw | Utility | -21.66 | -14.43 | -24.60 | 0.00001 | 0.001/0.093 | -3.41 | 13.12% | OK |
| 17 | Square Pluck | Bass | -19.11 | -9.59 | -20.96 | 0.00006 | 0.003/0.045 | -9.74 | 2.87% | OK |
| 18 | Rolling 16ths | Bass | -35.13 | -9.42 | -35.56 | 0.00002 | 0.013/0.007 | -9.39 | 2.84% | OK |
| 19 | Resonant 16ths | Bass | -31.98 | -9.08 | -32.98 | 0.00004 | 0.018/0.012 | -8.40 | 2.85% | OK |
| 20 | Pitch Drop Pluck | Bass | -28.41 | -9.74 | -30.25 | 0.00001 | 0.012/0.007 | -8.81 | 2.76% | OK |
| 21 | Offbeat 8ths | Bass | -24.10 | -8.47 | -25.58 | 0.00009 | 0.009/0.039 | -9.45 | 4.32% | OK |
| 22 | Resonant Offbeat | Bass | -23.98 | -9.79 | -25.89 | 0.00005 | 0.012/0.061 | -9.75 | 2.94% | OK |
| 23 | Mid Layer | Bass | -14.26 | -8.24 | -17.17 | 0.00297 | 0.003/0.045 | -5.46 | 3.03% | OK |
| 24 | Resonant Mid | Bass | -21.47 | -13.53 | -23.43 | 0.00024 | 0.005/0.004 | -13.41 | 2.82% | OK |
| 25 | Supersaw Bass | Bass | -22.47 | -15.11 | -24.89 | 0.00005 | 0.003/0.012 | -12.69 | 3.48% | OK |
| 26 | Detuned Reese | Bass | -16.89 | -12.86 | -18.83 | 0.00219 | 0.002/0.000 | -13.46 | 3.09% | OK |
| 27 | Clean Sub | Bass | -16.60 | -14.44 | -18.27 | 0.00006 | 0.002/0.015 | -14.65 | 2.85% | OK |
| 28 | Acid Slide | Bass | -15.48 | -8.90 | -18.09 | 0.00135 | 0.015/0.002 | -9.03 | 2.65% | OK |
| 29 | Arp Roller | Arp bass | -23.77 | -9.49 | -26.22 | 0.00099 | 0.000/0.000 | -8.06 | 2.37% | OK |
| 30 | Octave Roller | Arp bass | -23.52 | -8.56 | -26.28 | 0.00053 | 0.000/0.000 | -8.36 | 2.41% | OK |
| 31 | Triplet Roller | Arp bass | -22.67 | -9.03 | -25.30 | 0.00008 | 0.000/0.002 | -8.22 | 2.28% | OK |
| 32 | Arp Offbeat | Arp bass | -22.60 | -9.86 | -25.15 | 0.00035 | 0.000/0.003 | -10.25 | 2.27% | OK |
| 33 | Acid Sequence | Arp bass | -20.83 | -8.51 | -23.80 | 0.00189 | 0.015/0.004 | -8.80 | 2.35% | OK |
| 34 | Gated Reese | Gate bass | -18.97 | -10.70 | -20.92 | 0.00136 | 0.001/0.002 | -12.31 | 3.01% | OK |
| 35 | Pumping Supersaw | Gate bass | -23.89 | -13.88 | -26.45 | 0.00003 | 0.002/0.013 | -10.70 | 3.54% | OK |
| 36 | First Light Tight | Lead | -23.04 | -12.88 | -26.05 | 0.00009 | 0.005/0.009 | -6.53 | 19.91% | OK |
| 37 | Afterimage Short | Pluck | -40.03 | -11.18 | -38.41 | 0.00004 | 0.003/0.000 | -3.22 | 19.18% | OK |
| 38 | Polar Drift Fast | Pad | -20.85 | -10.29 | -23.31 | 0.00013 | 0.000/0.007 | -4.40 | 40.38% | OK |
| 39 | Glide Square | Lead | -18.32 | -11.15 | -20.70 | 0.00001 | 0.004/0.036 | -11.22 | 3.04% | OK |
| 40 | Chord Stab | Stab | -36.75 | -15.44 | -41.95 | 0.00002 | 0.015/0.000 | -7.43 | 30.64% | OK |
| 41 | Climbing Arp | Arp | -32.35 | -17.66 | -35.58 | 0.00005 | 0.002/0.002 | -20.75 | 3.52% | OK |
| 42 | Gated Supersaw | Gate | -27.71 | -13.77 | -31.11 | 0.00003 | 0.018/0.023 | -6.66 | 27.90% | OK |
| 43 | Noise Riser | FX | -38.02 | -23.09 | -42.49 | 0.00004 | 0.000/0.014 | -20.21 | 24.51% | OK |
| 44 | Hyperion Uplifter | FX | -29.50 | -18.54 | -33.48 | 0.00000 | 0.000/0.049 | -14.61 | 33.82% | OK |
| 45 | Gravity Downlifter | FX | -22.49 | -7.16 | -22.74 | 0.00105 | 0.077/0.003 | -1.51 | 36.71% | OK |
| 46 | Psychedelic Morph | FX | -16.07 | -6.24 | -19.74 | 0.00107 | 0.045/0.090 | -2.09 | 32.17% | OK |

## Bloody — All 24 Factory Presets Audit

- **Nominal Stimulus:** C3+E3+G3 triad, velocity 100 (2.5 s hold + 0.5 s tail)  
- **8-Voice Chord Stimulus:** 8-note sustained voicing, velocity 100  
- **Loudness Distribution:** Min `-41.44` · Median `-24.12` · Max `-15.47` LUFS  
- **Headroom:** Max nominal Sample Peak `-5.32 dBFS`, Max nominal True Peak `-5.32 dBTP`, Max 8v True Peak `-0.74 dBTP`  
- **CPU:** Nominal median `3.94%` · 8v median `6.46%` · 8v heavy stress (7-unison, vel 127) `19.03%`

| # | Preset | Tag | LUFS (Nom) | True Peak (dBTP) | RMS (dBFS) | DC Offset | Onset/Rel Δ | 8v TP (dBTP) | 8v CPU % | Status |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|:---:|
| 01 | ARTERIAL | LEAD | -18.30 | -7.21 | -20.46 | 0.00003 | 0.014/0.017 | -2.34 | 11.65% | OK |
| 02 | CLOT BASS | BASS | -29.57 | -16.84 | -27.69 | 0.00001 | 0.000/0.005 | -15.96 | 2.87% | OK |
| 03 | PLASMA PAD | PAD | -21.74 | -10.83 | -23.89 | 0.00080 | 0.000/0.008 | -7.67 | 11.95% | OK |
| 04 | TOURNIQUET | BASS | -37.50 | -22.03 | -37.90 | 0.00002 | 0.002/0.000 | -21.87 | 3.03% | OK |
| 05 | FLATLINE | FX | -19.38 | -8.22 | -25.32 | 0.00002 | 0.001/0.101 | -3.81 | 5.29% | OK |
| 06 | IRON KEYS | KEYS | -40.70 | -15.43 | -45.40 | 0.00000 | 0.015/0.000 | -10.28 | 6.06% | OK |
| 07 | CRIMSON SAW | LEAD | -17.09 | -7.17 | -19.81 | 0.00005 | 0.006/0.014 | -10.62 | 3.47% | OK |
| 08 | TACHYCARDIA | FX | -19.24 | -11.41 | -26.45 | 0.00015 | 0.000/0.119 | -7.57 | 6.89% | OK |
| 09 | VENOUS | PAD | -17.25 | -6.20 | -19.69 | 0.00217 | 0.000/0.015 | -1.85 | 15.30% | OK |
| 10 | RED CELL | KEYS | -32.59 | -13.77 | -35.09 | 0.00000 | 0.041/0.007 | -8.41 | 8.94% | OK |
| 11 | HEMATOMA | BASS | -28.43 | -22.43 | -30.01 | 0.00002 | 0.003/0.012 | -21.83 | 2.93% | OK |
| 12 | PULSE OX | LEAD | -25.05 | -14.37 | -28.42 | 0.00002 | 0.008/0.011 | -13.41 | 3.49% | OK |
| 13 | MARROW | PAD | -15.59 | -5.32 | -17.56 | 0.00030 | 0.000/0.004 | -0.74 | 16.00% | OK |
| 14 | SCAB | FX | -38.10 | -26.62 | -41.06 | 0.00012 | 0.000/0.010 | -19.97 | 10.78% | OK |
| 15 | TRANSFUSION | PAD | -16.48 | -7.58 | -19.09 | 0.00060 | 0.000/0.011 | -1.82 | 14.72% | OK |
| 16 | BLOODLINE | LEAD | -36.29 | -23.66 | -35.09 | 0.00049 | 0.000/0.000 | -23.26 | 3.56% | OK |
| 17 | CAPILLARY | KEYS | -36.01 | -15.81 | -36.63 | 0.00000 | 0.003/0.001 | -11.85 | 6.86% | OK |
| 18 | BRUISE | BASS | -41.44 | -28.56 | -42.64 | 0.00000 | 0.003/0.000 | -29.75 | 3.12% | OK |
| 19 | TYPE O NEG | LEAD | -20.69 | -12.39 | -24.18 | 0.00001 | 0.021/0.035 | -12.63 | 3.22% | OK |
| 20 | COAGULATE | PAD | -15.47 | -6.90 | -17.54 | 0.00024 | 0.000/0.004 | -2.27 | 11.79% | OK |
| 21 | AORTA SUB | BASS | -27.79 | -20.93 | -29.68 | 0.00006 | 0.002/0.001 | -20.50 | 2.92% | OK |
| 22 | FIRST BLOOD | LEAD | -23.24 | -14.74 | -25.24 | 0.00003 | 0.008/0.009 | -12.96 | 3.40% | OK |
| 23 | LEECH | FX | -25.01 | -13.68 | -27.68 | 0.00012 | 0.001/0.008 | -10.64 | 11.76% | OK |
| 24 | WARM BATH | PAD | -21.36 | -7.73 | -24.43 | 0.00000 | 0.000/0.089 | -5.77 | 12.40% | OK |

## NineOhNine — 16-Step Pattern & 12-Channel Multi-Out Audit

- **Mix Mode (Pattern 0, 120 BPM, 4 s):** `-18.58 LUFS`, True Peak `-7.19 dBTP`, RMS `-18.95 dBFS`, CPU `0.78%`  
- **Multi-Out Mode (12 channels active):** `12/12` channels active, CPU `1.08%`  
- **All-Voices Drive Stress:** True Peak `-1.16 dBTP`, NaN/Inf/Sub `0/0/0`

| Bus Channel | Sample Peak (dBFS) | True Peak (dBTP) | RMS (dBFS) | DC Offset |
|---|---:|---:|---:|---:|
| Main L | -19.98 | -19.86 | -40.51 | 0.00000 |
| Main R | -21.28 | -21.24 | -41.58 | 0.00000 |
| BD | -7.03 | -7.02 | -13.12 | 0.00024 |
| SD | -3.29 | -3.03 | -29.47 | 0.00007 |
| LT | -6.06 | -5.91 | -25.25 | 0.00014 |
| MT | -5.94 | -5.71 | -25.26 | 0.00009 |
| HT | -6.04 | -5.70 | -25.25 | 0.00006 |
| RS | -6.72 | -6.69 | -39.77 | 0.00003 |
| CP | -6.74 | -6.74 | -29.82 | 0.00001 |
| HH | -9.23 | -9.23 | -28.90 | 0.00000 |
| CR | -9.75 | -9.52 | -30.31 | 0.00000 |
| RD | -8.00 | -8.00 | -28.38 | 0.00000 |

## Reverberb — Morphing Plate, Freeze & T60 Audit

| Scenario | LUFS | True Peak (dBTP) | RMS (dBFS) | Tail RMS (dBFS) | T60 (s) | DC Offset | CPU % | Safety |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `default_bank_a` | -16.90 | -8.36 | -22.85 | -51.61 | — | 0.00002 | 0.67% | `0/0/0/0` |
| `morph_large_hall` | -19.23 | -8.23 | -22.36 | -30.01 | — | 0.00002 | 0.67% | `0/0/0/0` |
| `freeze_sustain` | -14.67 | -5.29 | -16.72 | -15.96 | — | 0.00002 | 0.66% | `0/0/0/0` |
| `ir_t60_decay050` | -51.75 | -29.87 | -66.45 | — | 1.81 | 0.00000 | 0.80% | `0/0/0/0` |
| `ir_t60_decay085` | -53.25 | -29.75 | -62.66 | — | 10.34 | 0.00000 | 0.66% | `0/0/0/0` |
| `mix_click_check` | -14.69 | -6.47 | -16.29 | — | — | 0.00027 | 0.67% | `0/0/0/0` |
| `stress_plus12db` | 1.67 | 10.83 | -0.32 | — | — | 0.00058 | 0.66% | `0/0/0/0` |

## SpectralAfterimage — STFT Capture, Freeze & Warp Audit

- **Reported Latency:** `2048` samples (`42.67 ms` @ 48 kHz)  
- **Bypass Click Max Δ:** `0.0053`

| Scenario | LUFS | True Peak (dBTP) | RMS (dBFS) | Wet Tail RMS (dBFS) | DC Offset | CPU % | Safety |
|---|---:|---:|---:|---:|---:|---:|---:|
| `capture_freeze_warp` | -17.31 | -7.93 | -19.31 | -19.55 | 0.00003 | 1.20% | `0/0/0/0` |
| `default_onset_auto` | -20.23 | -10.12 | -25.83 | -39.99 | 0.00011 | 1.91% | `0/0/0/0` |
| `bypass_click_check` | -14.44 | -6.47 | -16.77 | — | 0.00032 | 2.06% | `0/0/0/0` |
| `stress_plus12db` | 1.40 | 8.66 | -0.66 | — | 0.00222 | 2.09% | `0/0/0/0` |

## PathogenFx — All 7 FX Units (46.875 kHz Core + Stereo Sidechain)

- **Resampler Latency:** `96` samples · **Mix Transition Max Δ:** `0.0072`

| Unit | Name | LUFS (Nom) | True Peak (dBTP) | RMS (dBFS) | DC Offset | CPU % | +12 dBFS Stress TP | Safety (Nom+Hot) |
|---:|---|---:|---:|---:|---:|---:|---:|---:|
| 0 | Chorus | -16.32 | -8.44 | -18.22 | 0.00005 | 1.11% | 9.56 | `0/0/0/0` |
| 1 | Reverb | -18.75 | -11.08 | -20.72 | 0.00002 | 1.66% | 6.92 | `0/0/0/0` |
| 2 | Delay | -16.53 | -11.17 | -18.68 | 0.00010 | 1.07% | 6.83 | `0/0/0/0` |
| 3 | Phaser | -14.53 | -6.27 | -16.40 | 0.00009 | 1.40% | 11.73 | `0/0/0/0` |
| 4 | Distortion | -6.46 | -2.75 | -8.34 | 0.00337 | 1.41% | 7.55 | `0/0/0/0` |
| 5 | RingMod | -17.42 | -8.63 | -19.32 | 0.00003 | 1.32% | 12.08 | `0/0/0/0` |
| 6 | 3-Band EQ | -12.87 | -6.17 | -14.75 | 0.00003 | 1.07% | 11.67 | `0/0/0/0` |

## PathogenArp — Sample-Accurate MIDI Note Timing Audit

- **Pattern 0 (Up, 1/8th @ 120 BPM, 2.0 s chord):** `8` Note-On / `8` Note-Off (0 stuck notes), Max Inter-Onset Timing Error: `±0` samples (`±0.0000 ms`), CPU `0.018%`  
- **Pattern 24 (Up & Down, +2 Oct, Swing, 1/16th):** `16` Note-On / `16` Note-Off (0 stuck notes), CPU `0.017%`

## Gain — Unity Null, Accuracy & Soft-Bypass Audit

- **Unity 0 dB Null Test:** Max residual error `-144.00 dBFS` (exact bit-transparent null)  
- **+6.00 dB Accuracy:** Measured `+6.0000 dB` (error `+0.0000 dB`)  
- **-12.00 dB Accuracy:** Measured `-12.0000 dB` (error `+0.0000 dB`)  
- **Bypass Transition Max Δ:** `0.0432` · **CPU:** `0.043%`

## Rack — Read-Only Default Patch Verification

- **Loudness:** `-15.26 LUFS` · **True Peak:** `-9.60 dBTP` · **RMS:** `-17.37 dBFS` · **DC Offset:** `0.00403` · **CPU:** `5.88%` · **Safety (NaN/Inf/Sub/Trap):** `0/0/0/0`

## JT4000Editor — Read-Only Default Patch Verification

- **Loudness:** `-17.75 LUFS` · **True Peak:** `-7.07 dBTP` · **RMS:** `-20.30 dBFS` · **DC Offset:** `0.00013` · **CPU:** `0.91%` · **Safety (NaN/Inf/Sub/Trap):** `0/0/0/0`

## Preset Loudness Distribution (LUFS Percentiles)

| Synth | Presets | Min | P10 | P25 | Median | P75 | P90 | Max | Spread (P90-P10) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **Awakth** | 47 | -40.03 | -35.78 | -26.48 | -22.67 | -20.95 | -17.75 | -14.26 | 18.03 LU |
| **Bloody** | 24 | -41.44 | -37.92 | -33.44 | -24.12 | -19.01 | -16.66 | -15.47 | 21.25 LU |

## Safety & Stress Audit (Nominal + Hot `+12 dBFS` / `vel 127` Stress)

All offline renders execute under the hardware FTZ/DAZ guard (`shims/include/blood_rt_guard.h`) with IEEE-754 bit-level NaN, Inf, and subnormal inspection on every output sample across every channel.

| Plugin | NaN | Inf | Subnormal | Traps | Stress Profile | Stress CPU % | Verdict |
|---|---:|---:|---:|---:|---|---:|:---:|
| **Awakth** | 0 | 0 | 0 | 0 | 16-voice dual-layer 9-unison chord @ vel 127 | 39.46% | **PASS** |
| **Bloody** | 0 | 0 | 0 | 0 | 8-voice 7-unison chord + CLOT/VEIN/BLEED @ vel 127 | 19.03% | **PASS** |
| **NineOhNine** | 0 | 0 | 0 | 0 | All 11 drum voices simultaneous @ vel 127 + Drive/Comp | 1.59% | **PASS** |
| **Reverberb** | 0 | 0 | 0 | 0 | +12 dBFS stereo chord @ decay=0.90 | 0.66% | **PASS** |
| **SpectralAfterimage** | 0 | 0 | 0 | 0 | +12 dBFS stereo chord + CAPTURE/HOLD + bend=0.85 | 2.09% | **PASS** |
| **PathogenFx** | 0 | 0 | 0 | 0 | +12 dBFS stereo main + sidechain across all 7 FX units | 1.66% | **PASS** |
| **PathogenArp** | 0 | 0 | 0 | 0 | 2-octave syncopated 1/16th swing chord stream | 0.02% | **PASS** |
| **Gain** | 0 | 0 | 0 | 0 | +12 dBFS stereo sine | 0.04% | **PASS** |
| **Rack** | 0 | 0 | 0 | 0 | Default 38-module patch running + MIDI C3 (read-only) | 5.88% | **PASS** |
| **JT4000Editor** | 0 | 0 | 0 | 0 | 4-voice paraphonic preview triad (read-only) | 0.91% | **PASS** |

## DSP Fixes Applied During Audit & Observations

1. **`examples/awakth/awakth.blood` (`step_svf_12`) — Exact ZDF/TPT SVF Solver Fix:**  
   - **Defect Found:** Three factory presets (`28 Acid Slide` `+2.35 dBTP`, `33 Acid Sequence` `+2.54 dBTP`, `45 Gravity Downlifter` `+4.20 dBTP` / `+6.34 LUFS` / `0.00 dBFS` Nyquist square wave) and 16-voice chords on `19 Resonant 16ths`, `22 Resonant Offbeat`, and `46 Psychedelic Morph` exploded into Nyquist self-oscillation.  
   - **Root Cause:** `step_svf_12` solved `hp = (x - k * in_s1 - in_s2) / (1 + g * (g + k))` instead of the exact Cytomic/TPT ZDF identity `hp = (x - (k + g) * in_s1 - in_s2) / (1 + g * (g + k))`, pushing poles outside the unit circle when high resonance met high cutoff envelopes.  
   - **Result:** 1-line mathematical fix eliminated all Nyquist blow-ups across all 47 presets (max nominal True Peak dropped from `+4.20 dBTP` to `-6.24 dBTP`; max 16-voice chord True Peak dropped from `+4.16 dBTP` to `-1.51 dBTP`; `Gravity Downlifter` restored to `-22.49 LUFS` / `-7.16 dBTP`).

2. **`examples/bloody/dsp.blood` — Stereo Bus 8 Hz DC Blocker & C¹ Soft-Limiter Ceiling:**  
   - **Defect Found:** Six factory presets exceeded the `0.02` DC offset gate (`01 ARTERIAL` `0.0226`, `03 PLASMA PAD` `0.1025`, `09 VENOUS` `0.3327`, `13 MARROW` `0.0970`, `15 TRANSFUSION` `0.1536`, `16 BLOODLINE` `0.0751`), and 8-voice chords reached `+0.74 dBTP` because `soft_limit_f32` asymptoted to `0.75 + 0.35 = 1.10` (`+0.83 dBFS`).  
   - **Root Cause:** Asymmetric `BEND`/`CRUSH` wavetable warping and `PLAQUE` shaping introduced DC bias into the voice bus, which the 8-line Hadamard FDN reverb (`BLEED`) integrated by ~2.6×.  
   - **Result:** Added a transparent 1-pole 8 Hz DC blocker on the stereo voice bus prior to `CLOT`/`VEIN`/`BLEED`, and retuned `soft_limit_f32` above `0.75` to C¹-continuous `0.75 + 0.22 * soft_clip((|x| - 0.75) / 0.22)` (asymptote `0.97` / `-0.26 dBFS`, bit-identical below `0.75`). Max DC across all 24 presets dropped 153× (`0.33270 -> 0.00217`), max 8-voice True Peak dropped to `-0.74 dBTP`, and median preset loudness stayed identical (`-24.12 LUFS`).

3. **`examples/jt4000_editor/jt4000_editor.blood` — Exact ZDF/TPT SVF Solver & Preview Headroom Ceiling:**  
   - **Defect Found:** The 4-voice paraphonic preview synth's resonant VCF used the same missing `+ g` term in `hp` as Awakth, causing default `FATSAW` high-resonance preview chords to peak at `+3.67 dBTP`.  
   - **Result:** Fixed `(k + g) * d.svf_s1` and added a `0.65` headroom trim + C¹ soft-limiter ceiling (`0.86` asymptote), bringing `JT4000Editor` preview output to `-17.75 LUFS` / `-7.07 dBTP` / `DC 0.00013` with `0/0/0/0` safety (verified by `@budget(0)` regression test `jt4000_preview_svf_high_resonance_headroom_bounded`).  
   - `Rack` default 38-module patch also renders cleanly (`-15.26 LUFS`, `-9.60 dBTP`, `DC 0.00403`, `0/0/0/0` safety).

