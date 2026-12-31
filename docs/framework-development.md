# Framework Development Guide

This guide is for **Blood DSP framework contributors** and developers who clone this repository to work on the core packages, format shims, or the 15-plugin reference portfolio.

*(If you are building your own audio plugin using Blood DSP, you do **not** need to clone this repository — follow the **[Plugin Authoring & Distribution Guide](plugin-authoring-guide.md)** instead.)*

---

## 1. Clone & Toolchain Setup

```sh
git clone https://github.com/HelgeSverre/blood-dsp.git
cd blood-dsp
```

### macOS Prerequisites
```sh
brew install llvm@22 lld cmake ninja just lv2 sord node
export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang
just cli && build/bin/blood-dsp doctor
```

### Linux (Ubuntu 24.04+) Prerequisites
```sh
sudo apt-get update && sudo apt-get install -y \
  git curl clang lld cmake ninja-build pkg-config nodejs \
  libx11-dev libxext-dev libcairo2-dev libpango1.0-dev lv2-dev sordi
just cli && build/bin/blood-dsp doctor
```

Optional host conformance validators: `clap-validator`, `pluginval`, `lv2lint` (plus macOS `auval`).

---

## 2. Everyday `just` Recipes

Run `just` (with no arguments) to print all categorized recipes:

```sh
# Static RT-safety lint (25 pure packages), workspace typecheck, and all 1,071 release tests
just lint && just check && just test

# Sanitizers (ASan, TSan, UBSan) and Blood VM fuzzer
just sanitizers
just fuzz 5s

# Build all reference bundles (CLAP, VST3, AUv2, LV2, Standalone) + Web (WAM 2.0, WCLAP32)
just build && just build-web

# Install / uninstall all reference bundles in ~/Library/Audio/Plug-Ins/
just install
just uninstall
```

### Launch Any Reference Plugin Standalone (macOS Metal GPU 2× Retina)

```sh
just bloody        # Bloody circulation wavetable synth
just rack          # Rack 38-module modular synthesizer sandbox
just awakth        # Awakth 189-param dual-layer supersaw poly-synth
just post          # POST PC-speaker synth with a text-mode setup-utility editor
just vitriol       # Vitriol acid bass line with a 16-step sequencer
just tourniquet    # Tourniquet bus compressor with sidechain
just relapse       # Relapse three-head tape echo
just biopsy        # Biopsy input sampler, slicer and granulator
just jt4000        # Behringer JT-4000 Micro editor & librarian
just nineohnine    # NineOhNine TR-909 rhythm composer
just reverberb     # Reverberb morphing plate reverb
just spectral      # Spectral Afterimage STFT freeze/warp
just pathogen-fx   # Pathogen | FX 7-unit multi-FX
just pathogen-arp  # Pathogen | ARP 64-pattern arpeggiator
just sausage       # Blood Sausage parody fattener
just file-probe    # File Probe sidechain + WAV file input probe
```

### Launch the 15-Plugin WebAssembly Browser Playground

```sh
just web-demo      # serves http://127.0.0.1:8787 (AudioWorklet SAB + WebMIDI + ARIA)
just web-assets    # regenerate WebP rail thumbnails & WOFF2 font subset
```

---

## 3. Validation, Benchmarking, Screenshots & Release Packaging

```sh
# Multi-format host validation (clap-validator, pluginval L10, auval -strict, sord_validate, lv2lint)
just validate

# Reproducible 48 kHz / 128-sample LUFS, True Peak, DC, T60 & 16-voice CPU benchmark
build/bin/blood-dsp bench --markdown docs/reports/audio-benchmark.md

# Capture 2x Retina Metal GPU PNG screenshots for the reference GUI plugins
build/bin/blood-dsp screenshots --out-dir probes

# Build macOS release installers (.tar.gz, .pkg, .dmg)
just package tarball
just package pkg
just package dmg

# Cross-compile real iOS / iPadOS arm64 AUv3 (.appex + host .app)
build/bin/blood-dsp auv3 --ios \
  --name Bloody --slug bloody --rt-prefix bloodbdy \
  --manifest examples/bloody/plugin.json --subtype Bldy
```

### Rack Generated Tables

`examples/rack/` generates parameter tables and registry code from `docs/design/rack/rack_catalogue.json`:

```sh
just rack-tables        # regenerate tables
just rack-tables-check  # fail if out of date
```

---

## 4. Repository Layout

- `packages/` — 12 independently consumable Blood packages (`blood_dsp_core` through `blood_dsp_test`)
- `shims/` — Thin C11 / ObjC / ObjC++ / Metal / Direct2D / Cairo / WebAssembly format adapters & headers (`shims/include/`)
- `cli/blood_dsp/` — Unified pure-Blood `blood-dsp` CLI (`doctor`, `new`, `bundle`, `validate`, `gen-meta`, `gen-entry`, `lint-rt`, `icons`, `embed-fonts`, `embed-assets`, `package`, `pages`, `serve`, `rack-tables`, `bench`, `screenshots`)
- `scripts/` — `install.sh`, `install.ps1` (consumer CLI/SDK installers), `fetch_deps.sh`, `apply_clap_wrapper_patches.sh`
- `examples/` — 15 reference GUI plugins + headless `gain` utility + `file_probe` probe
- `docs/` — Living framework documentation (`architecture.md`, `plugin-authoring-guide.md`, `api-reference.md`, `framework-development.md`) plus archived pre-build `plans/` and `research/`
