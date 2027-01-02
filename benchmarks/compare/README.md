# Cross-Framework Real-DSP Benchmark Suite (Blood DSP vs. JUCE, DPF & iPlug2)

Unlike [`benchmarks/clap/`](../clap/README.md) (which redirected `blood_dsp_v1_process` to a shared C filter kernel to isolate CLAP adapter overhead), this suite benchmarks **real pure-Blood DSP compiled with `blood build --release`** (`caps: []`, running through Blood DSP's real `shims/clap_entry/clap_entry_shim.c` CLAP 1.2.11 adapter and `std.hot` handle dispatch) side-by-side against **real compiled C++ implementations using pinned upstream checkouts of JUCE (`juce_dsp`), DPF, and iPlug2**.

Every workload is verified for **audio/numerical parity**, **measured algorithmic latency**, **1 kHz coherent THD**, **exact OS-level real-time heap allocations** (`alloc_spy` via `DYLD_INSERT_LIBRARIES` / `LD_PRELOAD`), and **stripped binary size**.

---

## Executive Summary

Measured on **Apple M2 Max** (`arm64`, macOS 15.6 `24G84`), **Blood 0.0.28 (`#43475fb3`)**, **Homebrew Clang 22.1.8**, 48 kHz stereo audio. Every row summarizes **5 runs × 65,536 measured callbacks = 327,680 timed callbacks** (after 2,048 warm-up blocks per run, call order rotated every block, `CLOCK_MONOTONIC_RAW`). Full per-run raw data is in [`results.csv`](results.csv).

- **Zero RT heap allocations across all 7.2+ million measured callbacks** (`malloc = 0`, `free = 0` for every framework, verified with active OS-level libc interposition).
- **4-Band Parametric EQ (`eq4`)**: Pure Blood `blood_dsp_core.biquad.Biquad` (`f64` TDF-II) is **1.54× faster than JUCE (`juce::dsp::IIR::Filter<float>`) at 64 frames** (`1.083 µs` vs. `1.667 µs`) and **2.26× faster at 128 frames** (`1.791 µs` vs. `4.042 µs`), while matching DPF and iPlug2's fused `double` C++ TDF-II output bit-for-bit (`0.000e+00` error) and staying within `0.08%` of the real-time deadline.
- **Stereo Bus Compressor (`comp`)**: Pure Blood `blood_dsp_core.dynamics.Compressor` takes `3.917 µs` (64f, `0.29%` of budget) and `7.583 µs` (128f, `0.28%` of budget) vs. `1.000 µs` / `1.958 µs` for JUCE `juce::dsp::Compressor<float>` and `0.71–0.75 µs` / `1.42 µs` for minimal C++ VCA in DPF/iPlug2. See [Caveats & Architectural Differences](#honest-methodology--caveats) for why Blood's full-featured multi-topology compressor does more work per sample than textbook single-mode compressors.
- **2,048-Tap Zero-Delay Cabinet IR (`cab2048`)**: Pure Blood `blood_dsp_core.cabinet.CabinetConvolver` (`4.334 µs` at 64f, `8.500 µs` at 128f — `0.32%` of budget, **0 samples latency**, `8.03e-10` RMS IR error, **zero external FFT libraries**) is **faster than JUCE `Convolution(NonUniform { 64 })`** (`4.833 µs` / `9.333 µs`), while **JUCE's default zero-latency uniform `Convolution()`** (`2.875 µs` / `4.334 µs`) is 1.51–1.96× faster by delegating to Apple's `Accelerate.framework` (`vDSP_fft_zrip`) with block-scaled 256/512-point FFT partitions.
- **Zero-dependency standalone native binary**: `blood_bench.clap` (`247.3 KB` stripped for all 3 plugins + Blood runtime + full CLAP 1.2.11 adapter) links **only `/usr/lib/libSystem.B.dylib`** — no `libc++`, no `libobjc`, no Apple frameworks.

---

## Measured Results (48 kHz, 5 runs × 65,536 callbacks)

`p50` and `p99` are the medians of the 5 runs' respective percentiles. `Max` is the single worst callback across all 5 runs (`327,680` callbacks). `Misses`, `RT Mallocs`, and `RT Frees` are totals across all 5 runs.

### Workload 1: 4-Band Parametric Stereo EQ (`eq4`)

HPF 80 Hz (`Q=0.7071`) + Bell 250 Hz (`Q=1.2`, `-3 dB`) + Bell 2500 Hz (`Q=1.0`, `+4 dB`) + High-Shelf 8000 Hz (`Q=0.7071`, `+2 dB`).

#### 64 frames (1.333 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.biquad.Biquad` (`f64` TDF-II, real CLAP) | 1.083 | 1.292 | 67.541 | 0.081% | 0 | 0 / 0 |
| **JUCE 8.0.18** | `juce::dsp::ProcessorChain` + `IIR::Filter<float>` | 1.667 | 2.041 | 170.333 | 0.125% | 0 | 0 / 0 |
| **DPF** | `DISTRHO/DPF` CLAP + C++ `double` RBJ TDF-II | 0.583 | 0.708 | 82.500 | 0.044% | 0 | 0 / 0 |
| **iPlug2** | `iPlug2` headless `IPlugCLAP` + C++ `double` RBJ TDF-II | 0.750 | 0.916 | 76.541 | 0.056% | 0 | 0 / 0 |

#### 128 frames (2.667 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.biquad.Biquad` (`f64` TDF-II, real CLAP) | 1.791 | 2.333 | 818.166 | 0.067% | 0 | 0 / 0 |
| **JUCE 8.0.18** | `juce::dsp::ProcessorChain` + `IIR::Filter<float>` | 4.042 | 6.083 | 281.125 | 0.152% | 0 | 0 / 0 |
| **DPF** | `DISTRHO/DPF` CLAP + C++ `double` RBJ TDF-II | 1.125 | 1.500 | 184.291 | 0.042% | 0 | 0 / 0 |
| **iPlug2** | `iPlug2` headless `IPlugCLAP` + C++ `double` RBJ TDF-II | 1.500 | 1.959 | 226.750 | 0.056% | 0 | 0 / 0 |

---

### Workload 2: Stereo Feed-Forward Bus Compressor (`comp`)

Threshold `-18 dB`, Ratio `4:1`, Attack `10 ms`, Release `120 ms`, hard knee (`0 dB`), makeup `0 dB`, peak detector.

#### 64 frames (1.333 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.dynamics.Compressor` (VCA, real CLAP) | 3.917 | 4.959 | 370.917 | 0.294% | 0 | 0 / 0 |
| **JUCE 8.0.18** | `juce::dsp::Compressor<float>` | 1.000 | 1.250 | 61.958 | 0.075% | 0 | 0 / 0 |
| **DPF** | `DISTRHO/DPF` CLAP + C++ `double` linked VCA | 0.750 | 0.917 | 165.250 | 0.056% | 0 | 0 / 0 |
| **iPlug2** | `iPlug2` headless `IPlugCLAP` + C++ `double` linked VCA | 0.709 | 0.916 | 104.209 | 0.053% | 0 | 0 / 0 |

#### 128 frames (2.667 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.dynamics.Compressor` (VCA, real CLAP) | 7.583 | 10.292 | 252.292 | 0.284% | 0 | 0 / 0 |
| **JUCE 8.0.18** | `juce::dsp::Compressor<float>` | 1.958 | 2.375 | 116.000 | 0.073% | 0 | 0 / 0 |
| **DPF** | `DISTRHO/DPF` CLAP + C++ `double` linked VCA | 1.417 | 1.750 | 101.709 | 0.053% | 0 | 0 / 0 |
| **iPlug2** | `iPlug2` headless `IPlugCLAP` + C++ `double` linked VCA | 1.417 | 1.750 | 234.542 | 0.053% | 0 | 0 / 0 |

---

### Workload 3: 2,048-Tap Zero-Delay Cabinet IR Convolver (`cab2048`)

Deterministic 2,048-sample mono cabinet IR (`h[0] = 0.35`, rational-envelope damped xorshift64 tail across `h[1..2047]`) convolved with channel 0 and duplicated to stereo L/R output.

#### 64 frames (1.333 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines* | Latency (rep/meas) | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.cabinet.CabinetConvolver` (64 direct SIMD + 31×64 portable FFT) | 4.334 | 8.041 | 2,211.416 | 0.325% | 2 | 0 / 0 | 0 / 0 |
| **JUCE 8.0.18 (uniform)** | `juce::dsp::Convolution()` (zero-latency 256-pt Accelerate vDSP FFT) | 2.875 | 5.542 | 17,563.500 | 0.216% | 3 | 0 / 0 | 0 / 0 |
| **JUCE 8.0.18 (`NonUniform{64}`)** | `juce::dsp::Convolution(NonUniform{64})` (Accelerate vDSP FFT) | 4.833 | 9.042 | 6,859.541 | 0.362% | 3 | 0 / 0 | 0 / 0 |

#### 128 frames (2.667 ms real-time budget)

| Framework | DSP Implementation | p50 (µs) | p99 (µs) | Max (µs) | % Budget (p50) | Missed Deadlines | Latency (rep/meas) | RT Malloc / Free |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Blood DSP** | `blood_dsp_core.cabinet.CabinetConvolver` (64 direct SIMD + 31×64 portable FFT) | 8.500 | 9.666 | 295.166 | 0.319% | 0 | 0 / 0 | 0 / 0 |
| **JUCE 8.0.18 (uniform)** | `juce::dsp::Convolution()` (zero-latency 512-pt Accelerate vDSP FFT) | 4.334 | 5.084 | 880.333 | 0.163% | 0 | 0 / 0 | 0 / 0 |
| **JUCE 8.0.18 (`NonUniform{64}`)** | `juce::dsp::Convolution(NonUniform{64})` (Accelerate vDSP FFT) | 9.333 | 10.875 | 164.584 | 0.350% | 0 | 0 / 0 | 0 / 0 |

*\*All 8 deadline misses in `cab2048` @ 64f occurred simultaneously across Blood, JUCE, and `juce_nu64` during two desktop OS preemption events in runs 1 and 3 on ordinary (non-RT) process priority; runs 2, 4, and 5 had 0 misses across all three engines (`max <= 476 µs`).*

---

## Audio & Numerical Parity Verification

Verified automatically on every run by `host.c` (any tolerance violation aborts the run with a non-zero exit code):

| Workload | Framework | Parity Check vs. Reference | 1 kHz Gain / GR | Coherent 1 kHz THD | Latency (rep / meas) |
| --- | --- | --- | --- | ---: | ---: |
| `eq4` | Blood DSP | Reference (`0.000e+00`) | `+0.5972 dB` | `0.000001%` | `0 / 0` |
| `eq4` | JUCE 8.0.18 | RMS `7.11e-06`, Max `2.43e-05` (`< 1e-4` PASS) | `+0.5972 dB` | `0.000004%` | `0 / 0` |
| `eq4` | DPF | RMS `0.000e+00`, Max `0.000e+00` (bit-exact PASS) | `+0.5972 dB` | `0.000001%` | `0 / 0` |
| `eq4` | iPlug2 | RMS `0.000e+00`, Max `0.000e+00` (bit-exact PASS) | `+0.5972 dB` | `0.000001%` | `0 / 0` |
| `comp` | Blood DSP | Reference (`0.0000 dB`), unity `-24 dBFS`: `+0.0000 dB` | `8.0103 dB` GR | `0.0379%` | `0 / 0` |
| `comp` | JUCE 8.0.18 | Diff `0.2143 dB` (`< 0.5 dB` PASS), unity: `+0.0000 dB` | `8.2246 dB` GR | `0.1821%` | `0 / 0` |
| `comp` | DPF | Diff `0.0000 dB` (`< 0.5 dB` PASS), unity: `+0.0000 dB` | `8.0103 dB` GR | `0.0379%` | `0 / 0` |
| `comp` | iPlug2 | Diff `0.0000 dB` (`< 0.5 dB` PASS), unity: `+0.0000 dB` | `8.0103 dB` GR | `0.0379%` | `0 / 0` |
| `cab2048` | Blood DSP | RMS `8.03e-10`, Max `5.59e-09`, head/tail `±0.00000 dB`, L-R `0` | Linear FIR | `0.000002%` | `0 / 0` |
| `cab2048` | JUCE (uniform) | RMS `1.38–1.54e-09`, Max `1.68–2.98e-08`, head/tail `±0.00000 dB`, L-R `0` | Linear FIR | `0.000002–0.000003%` | `0 / 0` |
| `cab2048` | JUCE (`NonUniform{64}`) | RMS `1.26–1.50e-09`, Max `9.31e-09–2.98e-08`, head/tail `±0.00000 dB`, L-R `0` | Linear FIR | `0.000001–0.000004%` | `0 / 0` |

---

## Binary Size & Dynamic Dependency Footprint

All binaries built with `-O2 -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections -Wl,-dead_strip`, then stripped with `strip -x` (macOS arm64):

| Binary | Framework | Scope | Raw (KB) | Stripped (KB) | Dynamic Dependencies (`otool -L`) |
| --- | --- | --- | ---: | ---: | --- |
| `blood_bench.clap` | **Blood DSP** | **All 3 plugins** (EQ4 + Comp + Cab2048) + Blood runtime + full CLAP 1.2.11 adapter | 330.6 | **247.3** | **1** (`libSystem.B.dylib` only) |
| `juce_eq4.clap` | JUCE 8.0.18 | Headless `eq4` (`juce_dsp`-only minimal CLAP shim, no GUI / `AudioProcessor`)* | 96.4 | 83.9 | 12 (`libc++`, `libobjc`, `Foundation`, `CoreFoundation`, `Accelerate`, `Cocoa`, `AppKit`, `IOKit`, `Security`, …) |
| `juce_comp.clap` | JUCE 8.0.18 | Headless `comp` (`juce_dsp`-only minimal CLAP shim)* | 77.7 | 68.1 | 12 (same as above) |
| `juce_cab2048.clap` | JUCE 8.0.18 | Headless `cab2048` (`juce_dsp`-only minimal CLAP shim)* | 152.3 | 123.1 | 12 (same as above) |
| `dpf_eq4.clap` | DPF | Single-plugin headless `eq4` (native DPF CLAP) | 77.6 | 68.0 | 2 (`libSystem`, `libc++`) |
| `dpf_comp.clap` | DPF | Single-plugin headless `comp` (native DPF CLAP) | 77.5 | 68.0 | 2 (`libSystem`, `libc++`) |
| `iplug2_eq4.clap` | iPlug2 | Single-plugin headless `eq4` (`NO_IGRAPHICS`, native `IPlugCLAP`) | 172.1 | 105.5 | 7 (`libSystem`, `libc++`, `libobjc`, `CoreFoundation`, `Foundation`, `CoreServices`, `Cocoa`) |
| `iplug2_comp.clap` | iPlug2 | Single-plugin headless `comp` (`NO_IGRAPHICS`, native `IPlugCLAP`) | 172.0 | 105.5 | 7 (same as above) |

*\*JUCE 8 does not include a built-in CLAP adapter in upstream `juce-framework/JUCE`. Here `juce_*.clap` links only headless `juce_core` + `juce_audio_basics` + `juce_audio_formats` (FLAC/Ogg/CoreAudio disabled) + `juce_dsp` behind a minimal 160-line CLAP shim, without `juce_audio_processors`, `juce_gui_basics`, or `clap-juce-extensions`. These numbers therefore represent a **lower bound** for JUCE binary size; full shipping JUCE plugins are typically several megabytes.*

---

## Honest Methodology & Caveats

1. **Same compiler backend**: Every framework (Blood DSP via `BLOOD_CC`, JUCE, DPF, iPlug2, and the host harness) is compiled with **Homebrew Clang 22.1.8** at `-O2 -DNDEBUG` (`--release` for Blood).
2. **Real Blood DSP & real CLAP shim**: Blood DSP runs unmodified `packages/blood_dsp_core` (`biquad.blood`, `dynamics.blood`, `cabinet.blood`) through `benchmarks/compare/bench_plugins.blood` and the real `shims/clap_entry/clap_entry_shim.c` CLAP 1.2.11 adapter (`std.hot` typed handle dispatch + FTZ guard + event/bus marshaling).
3. **Why Blood beats JUCE on `eq4`**: Blood's `Eq4Channel.process` fuses all 4 cascaded `f64` TDF-II sections in registers in a single pass per sample. JUCE's idiomatic `ProcessorChain<ProcessorDuplicator<IIR::Filter<float>, Coefficients<float>>, ...>` executes 4 separate block passes across the stereo buffer (8 per-channel inner loops + `snapToZero()` calls per block), which adds memory traffic and loop overhead — particularly at 128 frames (`4.04 µs` vs. Blood's `1.79 µs`). Meanwhile JUCE's `float` TDF-II quantization at 80 Hz accounts for the `7.11e-6` RMS difference against Blood/DPF/iPlug2's `f64` TDF-II.
4. **Why Blood is slower on `comp` (and why the 0.21 dB GR difference exists)**:
   - `blood_dsp_core.dynamics.Compressor` is a full-featured studio dynamics processor (VCA/Opto/FET topologies, Peak/RMS detection, optional Cytomic SVF sidechain HPF, continuous `0..1` stereo link, soft knee, auto-release, pre-allocated 10 ms look-ahead `StereoDelayRing`, parallel dry/wet mix, makeup gain). On every sample it runs two independent channel gain computers (`lin_to_db_f64` + `comp_step_channel` + `exp` × 2) plus a look-ahead ring tick, even when `stereo_link = 1.0` and `lookahead = 0`.
   - `juce::dsp::Compressor<float>` is a minimal 25-line linear-domain `BallisticsFilter` + `std::pow` (no look-ahead, no stereo link, no soft knee, no sidechain HPF, no mix/makeup). DPF and iPlug2 run a minimal single-linked VCA in `bench_common.h`.
   - The `0.2143 dB` steady-state GR difference (and JUCE's higher `0.182%` vs. `0.038%` 1 kHz THD) comes directly from JUCE's linear-domain `exp(-2π / (τ·Fs))` ballistics versus Blood's dB-domain `1 - exp(-1 / (τ·Fs))` ballistics.
   - Despite running a heavier feature set, Blood's compressor uses only **0.29% of a 64-frame real-time budget** (`3.92 µs` / `1,333 µs`), and adding a stereo-linked zero-lookahead fast path in `blood_dsp_core.dynamics.Compressor` is a clear future optimization opportunity.
5. **Why JUCE uniform beats Blood on `cab2048` while Blood beats JUCE `NonUniform{64}`**:
   - On macOS, JUCE's `juce_dsp` compiles with `JUCE_USE_VDSP_FRAMEWORK=1`, delegating FFTs and vector MACs to Apple's hardware-tuned proprietary `Accelerate.framework` (`vDSP_fft_zrip`). Its default zero-latency uniform engine scales FFT size to the host's `maxBlockSize` (256-pt / 11 partitions at 64f; 512-pt / 6 partitions at 128f).
   - Blood's `CabinetConvolver` is 100% pure portable Blood (`caps: []`, zero external FFT dependencies) using a fixed 64-tap `f32x4` SIMD direct head + 31 × 64-tap 128-point overlap-save FFT tail partitions. That fixed 64-sample hop guarantees 0 samples of algorithmic delay even under arbitrary irregular host block sizes (`1, 7, 32, 63, 64, 128, ...`).
   - JUCE's `Convolution(NonUniform{64})` runs both a head and tail vDSP FFT engine at 64-sample cadence and is slower than Blood (`4.83 µs` vs. `4.33 µs` at 64f; `9.33 µs` vs. `8.50 µs` at 128f).
6. **DPF and iPlug2 DSP kernels**: Neither DPF nor iPlug2 ships built-in parametric EQ, bus compressor, or zero-delay cabinet convolver widgets comparable to `blood_dsp_core` and `juce_dsp`. Both run identical clean C++ reference kernels from [`bench_common.h`](bench_common.h) inside their genuine upstream CLAP adapters (`DISTRHO/DPF/distrho/DistrhoPluginMain.cpp` and `iPlug2/IPlug/CLAP/IPlugCLAP.cpp` + `IPlugProcessor.cpp` with `NO_IGRAPHICS`). Note that iPlug2's `IPlugProcessor` converts CLAP's 32-bit float buffers to 64-bit `double` (`iplug::sample`) internally on every block, which explains its small `+0.17–0.38 µs` delta over DPF on `eq4`.
7. **Host priority**: The offline benchmark host runs at normal desktop priority on macOS; tail maximums (`max_us`) include OS scheduling jitter.

---

## Pinned Upstream Revisions & Toolchain

All upstream SDKs are fetched cleanly at pinned commits into gitignored `build/compare_suite/` (nothing third-party is committed to this repository):

- **Blood toolchain**: `blood 0.0.28 (#43475fb3, store vintage #b6a0044a)`
- **C / C++ compiler**: `Homebrew clang version 22.1.8` (`arm64-apple-darwin24.6.0`)
- **JUCE**: [`juce-framework/JUCE@e929d107f59a`](https://github.com/juce-framework/JUCE/tree/e929d107f59a7d14d826236bbe66fcc4ee46fdc8) (`v8.0.18-security`)
- **DPF**: [`DISTRHO/DPF@b2db699be0a1`](https://github.com/DISTRHO/DPF/tree/b2db699be0a10fb06690313ac5e097bfb4fe5d66)
- **iPlug2**: [`iPlug2/iPlug2@04619fa22e87`](https://github.com/iPlug2/iPlug2/tree/04619fa22e87946e4a01a95dff5b0c7fb4d91f2b)
- **clap-helpers** (required by `iPlug2` `IPlugCLAP`): [`free-audio/clap-helpers@a380c978f429`](https://github.com/free-audio/clap-helpers/tree/a380c978f429103e08afc1d17e9efbf3e3c96ee2)

---

## Reproduce in One Command

Requires `blood` (`0.0.28`), Clang 22 (`BLOOD_CC`), and `git` (plus macOS Command Line Tools on macOS):

```sh
# Apple Silicon macOS
TOOLCHAINS=com.apple.dt.toolchain.XcodeDefault \
BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang \
bash benchmarks/compare/run.sh

# Linux
bash benchmarks/compare/run.sh

# Fast smoke run (2 runs x 8,192 callbacks)
bash benchmarks/compare/run.sh --quick

# Re-run and overwrite committed benchmarks/compare/results.csv
bash benchmarks/compare/run.sh --save
```
