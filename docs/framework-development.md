# Framework Development Guide

This guide is for **Blood DSP framework contributors** and developers who clone this repository to work on the core packages, format shims, or the reference portfolio (17 reference plugins across 16 bundles).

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
# Static RT-safety lint (26 pure packages), workspace typecheck, and all workspace release tests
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
just examples             # list the keys
just run bloody           # Bloody circulation wavetable synth
just run rack             # Rack modular synthesizer sandbox
just run pathogen_fx      # any key from `just examples`
just run vitriol --snapshot /tmp/vitriol.png --scale 1   # arguments go to the standalone
```

### The Example Registry

`examples/examples.json` is the single list of example plugins. It holds only what a `plugin.json` does not say: bundle name, entry package, runtime prefix, kind of editor (`none`, `canvas`, `canvas_key`, `canvas_hw_midi`), the standalone window title and the web playground card. Audio Unit codes, LV2 URIs, buses and parameter counts are read from each manifest.

Everything reads it through `blood-dsp examples <view>`: the justfile (`build`, `build-core`, `build-web`, `install`, `validate-*`, `run`), the CLAP wrapper's `CMakeLists.txt` (which parses the JSON itself), `blood-dsp wclap`, `pages`, `lint-rt` and `screenshots`, and the playground page (through the generated `build/gen/examples.web.json`). No other file names the examples.

To add an example:

1. Create the plugin and entry packages (`blood-dsp new <name> --dir examples --workspace-deps --emit-entry`) and list both in `workspace.blood`.
2. Add one entry to `examples/examples.json`. Give it a `web` block if it should appear in the playground.
3. `just screenshot <key>` takes `assets/examples/<key>.png` from the standalone and makes the web thumbnail. A plugin whose editor is empty until something happens gives its registry entry a `"shot"` list: standalone arguments (`--midi`, `--note`, `--audio`, `--click` ...) that set the scene before the snapshot (see `bloodwork`). Add the screenshot to the README gallery.
4. `just examples-check` fails with the exact line that is missing: a workspace member, a manifest, a screenshot, a thumbnail or the README entry. CI runs it.

`"dev": true` marks a framework probe (File Probe): it has a standalone and can be opened in the playground by URL, but it is not bundled or shown in the rail.

### Launch the WebAssembly Browser Playground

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
just bench-cores
build/bin/blood-dsp bench --check --markdown docs/reports/audio-benchmark.md

# Capture 2x Retina Metal GPU PNG screenshots for all reference GUI plugins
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

### Plugin downloads for the next release

The release workflow reads the [example registry](../examples/examples.json) and skips development probes. Each native bundle gets one ZIP on macOS and Windows and one tarball per Linux architecture. Extract a single download to copy only the formats you use. Pathogen FX and ARP share one binary and one download. Gain has no standalone app.

The suite starts with all plugins and plugin formats selected. **Standalone apps start unchecked** and apply only to the plugins you select. Deselecting a format skips it for this install. It does not uninstall earlier copies.

| System | Selectable suite | Alternative |
| --- | --- | --- |
| macOS on Apple silicon | In the PKG, expand **Plugin Formats** and **Plugins**. Click a row to read its description. Both groups show the same install size broken down in different ways. | Open the DMG for manual copying. |
| Windows x64 | Run the setup EXE. Expand Formats and Plugins to change the selection. | Extract the ZIP for manual copying. |
| Linux x86-64 and ARM64 | Extract the suite tarball. Run `./install.sh` as your own user and follow the prompts. | Install the DEB for all plugin formats system-wide, without standalone apps. |

On Linux, choose plugin numbers or IDs separated by commas, then formats such as `clap,vst3`. Answer `y` at the last prompt to include apps. To install only apps, enter `none` for formats and answer `y`. Plugins go in `~/.clap`, `~/.vst3` and `~/.lv2`. Apps go in `~/.local/bin` with launchers and icons under `~/.local/share`. Add the plugin folders to the host's scan paths if needed.

The separate SDK archives and the developer installers in `scripts/install.sh` and `scripts/install.ps1` contain no prebuilt reference plugins. The Linux suite's `install.sh` is the menu for the downloaded plugins.

### macOS release signing

Version tags require signed and notarized macOS downloads. Windows setup and Windows plugins ship unsigned. A manual workflow run builds with ad hoc signatures on macOS unless you enable **Rehearse Apple signing and notarization**. Only select that option on a trusted ref.

For a local signed build, start with a clean release directory and a freshly built `build/bin/blood-dsp`. Find the full Developer ID Application and Developer ID Installer names with `security find-identity -v`. Both identities must belong to the same team. Use a Keychain profile that works with `xcrun notarytool history --keychain-profile "$APPLE_NOTARY_PROFILE"`.

```sh
export APPLE_TEAM_ID='YOURTEAMID'
export APPLE_APPLICATION_SIGNING_IDENTITY='Developer ID Application: Your Name (YOURTEAMID)'
export APPLE_INSTALLER_SIGNING_IDENTITY='Developer ID Installer: Your Name (YOURTEAMID)'
export APPLE_NOTARY_PROFILE='your-notary-profile'
node scripts/release/build.mjs v0.2.0 --sign-macos
```

Replace the tag with the version in `cli/blood_dsp/package.blood`. The command signs the CLI in place and submits the compiled code to Apple. It checks Apple's tickets against the signed binaries, staples the plugin and app bundles, then builds the individual downloads and SDK. Loose LV2 libraries and the CLI use online tickets. The PKG and DMG each get a separate signature, notarization, stapled ticket and Gatekeeper assessment before checksums are calculated.

On GitHub, configure these Actions settings before pushing a release tag.

| Setting | Names |
| --- | --- |
| Variables | `APPLE_TEAM_ID`, `APPLE_APPLICATION_SIGNING_IDENTITY`, `APPLE_INSTALLER_SIGNING_IDENTITY`, `APPLE_NOTARY_KEY_ID`, `APPLE_NOTARY_ISSUER_ID` |
| Secrets for the two base64-encoded PKCS#12 exports and their passwords | `APPLE_APPLICATION_CERTIFICATE_BASE64`, `APPLE_APPLICATION_CERTIFICATE_PASSWORD`, `APPLE_INSTALLER_CERTIFICATE_BASE64`, `APPLE_INSTALLER_CERTIFICATE_PASSWORD` |
| Secret for the base64-encoded App Store Connect team API key (.p8) | `APPLE_NOTARY_KEY_BASE64` |

The workflow compiles everything before importing the identities and notarization profile into a temporary Keychain. It deletes the Keychain when packaging finishes. A missing identity or rejected submission blocks publication.

### Release gates

Run `just audio-equivalence` to build and compare Gain and Post, or pass a directory of candidate plugins to `node scripts/verify/audio/run.mjs`. The release workflow checks the files from the installer payload. Each host renders the same 4,096 frames at 48 kHz with 63, 128 and 512 frame blocks, including the last partial block.

Run `just midi-thru` (`scripts/verify/midi/run.sh`) after touching event handling in `gen-entry` or an adapter. It builds Bloodwork, which declares `MIDI_THRU`, and checks that every message comes back unchanged, in order and at its sample offset: `abi_thru` links the core and drives the C ABI (notes with id and float velocity, MIDI, SysEx, clock; 512,000 controller messages with nobody draining the log; a full output list; an oversized SysEx), `clap_thru` and `vst3_thru` load the bundles (VST3 controllers go in as parameter changes through `IMidiMapping` and come back as `LegacyMIDICCOutEvent`), `au_thru` (macOS) registers the component for its own process and reads the MIDI output callback (a second run with `--midi2` sets `BLOOD_AU_MIDI_PROTOCOL=2`, which makes the direct adapter declare the MIDI 2.0 protocol, and checks that MIDI 2.0 packets arrive as MIDI 1.0), and `web_thru.mjs` runs the playground worklet in Node and hands its `rtBlob` to a second instance to check the editor's log. `WRAPPED=output just midi-thru` also checks the CLAP, VST3 and Audio Unit that `just build` makes through clap-wrapper; `scripts/verify/midi/run-linux-docker.sh` runs the C ABI, CLAP and VST3 checks on Linux. There is no LV2 host in this set.

| Scene | Inputs | Compared with the native C ABI | Maximum absolute error | RMS error |
| --- | --- | --- | --- | --- |
| Gain | Stereo, gain steps and bypass crossfades | CLAP, VST3 in both queue orders, LV2, macOS AUv2, WASM via MessagePort and SharedArrayBuffer | 0 | 0 |
| Post | Overlapping note on/off events | CLAP, VST3, LV2, macOS AUv2, WASM via MessagePort and SharedArrayBuffer | 0.00001 | 0.000001 |

Offsets come from a single absolute timeline. Post uses velocities on the MIDI 1.0 grid so LV2 MIDI atoms and AUv2 MIDI events match the other paths. LV2 control ports have block resolution, so the LV2 host splits its calls at automation boundaries. Node runs the shipped AudioWorklet processor with simulated browser endpoints. These offline probes cover selected DSP and adapter behavior. Browser scheduling, editors, physical devices, other plugins and DAW compatibility need separate tests.

A missing or silent reference, nonfinite sample, length mismatch or error above either limit fails the run. Inspect `build/audio/report.json` for peak, RMS and the first differing frame. Failed comparisons save a float32 difference file. The workflow attaches failed renders and timelines for diagnosis. A generated consumer effect also checks the exact expected stereo values before, during and after a mute at frames 8–89.

Pushes to main and pull requests also exercise the published stable SDK on macOS, Linux and Windows.

The [release workflow](../.github/workflows/release.yml) builds on macOS arm64, Ubuntu 24.04 x86-64 and ARM64, and Windows x64. A manual dispatch rehearses the selected commit with a temporary Git tag. A version tag push uses the public Git dependency and is the only path to publication.

1. Test the CLI, build every reference plugin, and produce separate SDK archives and native installers. The release tag must match the CLI package and binary.
2. Install from staged checksums outside the checkout, explicitly and by default. Reject a damaged SDK, verify the binary and resolved commit, run doctor and project tests, bundle and load CLAP and VST3, then uninstall.
3. Extract every individual download, compare each file to the build and reject unexpected bundles. Exercise default and custom suite selections. Check the macOS payload, signatures and DMG, Windows shortcuts and uninstall, and Linux launchers, icons and DEB. The system installs run only on disposable hosted runners. Run the audio gate against the packaged binaries.
4. After all four targets pass, verify every expected filename and checksum, generate direct download links from the verified files and publish the artifacts, comparison reports and combined `SHA256SUMS.txt` together. Test a published SDK locally with `node scripts/release/smoke.mjs v0.2.0`.

For comparative performance work, see the [same-kernel CLAP benchmark](../benchmarks/clap/README.md). It reports the raw filter separately from each adapter's callback.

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
- `examples/` — the reference plugins, listed in `examples/examples.json`
- `docs/` — Living framework documentation (`architecture.md`, `plugin-authoring-guide.md`, `api-reference.md`, `framework-development.md`) plus archived pre-build `plans/` and `research/`
