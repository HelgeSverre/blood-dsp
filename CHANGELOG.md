# Changelog

All notable changes to **Blood DSP** are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- **Tourniquet (`examples/tourniquet`):** a feed-forward, stereo-linked bus compressor with an external sidechain bus, sidechain high-pass, soft knee, program-dependent auto release and 2 or 5 ms look-ahead reported as latency. The editor is a blood-pressure instrument: an aneroid gauge for gain reduction, a chart-recorder strip that plots detector level and reduction with a draggable threshold, and mercury columns for input and output.
- **Relapse (`examples/relapse`):** a three-head tape echo. One tape loop is read by three heads whose delay is head position divided by tape speed; wow and flutter modulate the read, and feedback passes tape saturation, a tone filter and an optional low cut so repeats darken and compress. Freeze loops the tape, host sync snaps heads to note values, ping-pong alternates heads, and the tail is reported to the host. In the editor the tape path is the interface: drag a head along the tape to set its time.
- **Biopsy (`examples/biopsy`):** an input sampler, slicer and granulator. It records 1, 2 or 4 bars of its input (or loads one of four synthesized specimens), cuts it into 8, 16 or 32 slices at equal divisions or detected hits, and plays slices from MIDI keys with pitch, fade and reverse, or granulates a held slice with position, size, density and spray. The editor draws the sample as a stained section coloured by frequency content, with a loupe on the live grains and a tray of slides, one per slice.
- **Pathogen ARP is audible in the web playground:** the page plays the arpeggiator's note output through a two-oscillator saw synth, scheduled from the worklet's frame counter so notes land on their exact sample. A Demo Chord button holds four keys into it, and it starts with the audio. `onMidiOut` listeners now also receive `{ frame, sampleRate }` for the block the events belong to.
- **Vitriol (`examples/vitriol`):** an acid bass line with a 16-step sequencer. One voice at 4x oversampling: polyBLEP saw or pitch-tracked-duty square, a coupled 4-pole diode ladder solved without a unit delay (tanh at the input pair, high-passed feedback), amplifier and muffler. It carries the controls of the best-known modification of the classic bass line: separate normal and accent decay, soft attack, 60 to 360 ms slide, overdrive up to 66.6x, linear filter tracking, audio-rate filter FM from the amplifier output, a doubled-feedback resonance switch (self-oscillates at mid and high cutoff only), and a three-speed accent-sweep capacitor that keeps its charge between notes. 24 factory patterns, 8 sounds, and a USER pattern held in sixteen step parameters so edits persist, automate and reach the web demo. Internal or host clock, shuffle, keyboard transpose. Research and sources are in `docs/research/10-acid-bass-voice.md`.
- **POST (`examples/post`):** a one-voice PC-speaker synthesizer with a text-mode setup-utility editor. The source is a single 1-bit line: pitch is 1,193,182 Hz divided by a whole number, held keys can be time-multiplexed into arpeggio chords or mixed and re-encoded as pulse widths on a carrier, and a 1-bit pulse fades by narrowing. A speaker and case model follows, keys below C3 play modelled drive mechanics, and a beep-code sequencer gates notes in long/short patterns. The 80 x 25 editor has a boot screen, keyboard and mouse navigation, item help, setup profiles and a live timer readout. `just post` runs it.
- **Blood Sausage example (`examples/blood_sausage`):** a parody fattener. Blood drives a 4x oversampled tanh clipper by up to +30 dB, Spice adds up to +12 dB of high shelf ahead of it, Casing sets the output. The editor is two ink-drawn bitmaps (room and casing) with a vector face on top: Blood widens the grin and splits the casing, Spice heats the eyes and adds pepper and steam, Casing slackens or tightens the skin. `just sausage` runs it; it is in `just build`, `build-web`, `validate`, `lint` and the web playground.
- **Canvas bitmap images:** `Canvas2D.register_image(slot, name)` and `Canvas2D.draw_image(slot, rect, tint)` / `draw_image_region` (opcodes `BLOOD_DRAW_REGISTER_IMAGE = 20`, `BLOOD_DRAW_IMAGE = 21`) draw PNG/JPEG images under the current transform, clip and opacity, with a multiply tint, normalized source sub-rects and optional nearest-neighbour sampling. Implemented in the macOS Metal and CoreGraphics backends, iOS, Linux (Cairo, PNG only), Windows (Direct2D + WIC) and the web runtime.
- **Plugin-embedded assets:** `plugin.json` takes an `"assets"` list of image and font files. `tools/embed_assets.py` compiles them into a per-plugin `blood_plugin_assets.h`, wired into `just build`, the standalone recipes, `blood-dsp bundle` and the direct VST3/AUv2/AUv3 scripts. `register_image` and `register_font` (macOS, iOS, Windows) resolve names against the embedded table first, then the file system, then `$BLOOD_DSP_ASSET_DIR`. The web runtime loads the same names relative to `assetBaseUrl`.
- **Reverberb editor on the original artwork:** `examples/reverberb` is now a port of the original 1672 x 1008 comic editor, drawn from the original bitmap layers and three-plate `KA-DOOOOM!!` type with its Noto Sans labels.
- **Cross-platform `blood-dsp bundle`:** Added Linux `vst3` (`.vst3/Contents/<arch>-linux/<Name>.so` + `moduleinfo.json`, optional X11/Cairo/Pango GUI) & `standalone`, and Windows `clap` (`.clap` DLL), `vst3` (`.vst3/Contents/x86_64-win/<Name>.vst3` + `moduleinfo.json`), and `standalone` (optional Direct2D/DirectWrite GUI) targets.
- **Direct VST3 `IPlugView` GUI on Windows & Linux:** Wired `kPlatformTypeHWND` (Direct2D/DirectWrite) and `kPlatformTypeX11EmbedWindowID` (X11/Cairo/Pango) into `shims/direct_vst3/direct_vst3_shim.c`.
- **Windows DirectWrite embedded OFL fonts:** Loaded `blood_default_fonts.h` in-memory via `IDWriteFactory5::CreateInMemoryFontFileLoader` + `IDWriteFontSetBuilder1` with automatic system-font fallback.
- **Windows UIA & Linux AT-SPI accessibility bridges:** Added `shims/clap_entry/blood_clap_a11y_win32.h` (`WM_GETOBJECT` / `IRawElementProviderSimple` + `IRangeValueProvider` + `IToggleProvider`) and `shims/clap_entry/blood_clap_a11y_linux.h` (keyboard parameter focus + AT-SPI2/D-Bus announcements).
- **Starter Undo/Redo shortcuts:** Wired `Cmd+Z` / `Ctrl+Z` (undo) and `Cmd+Shift+Z` / `Ctrl+Shift+Z` / `Ctrl+Y` (redo) via `gui_key` and `UndoStack` into `blood-dsp new --gui` and its starter test suite.
- **Redesigned WebAssembly Playground:** Upgraded `shims/web/runtime/canvas-demo.html` with studio console styling, WAI-ARIA `tablist` + `toolbar` keyboard navigation, URL deep-linking (`#plugin`), and persistent WebAudio switching.
- **OSS repository infrastructure:** Added `CHANGELOG.md`, `CONTRIBUTING.md`, GitHub issue templates, and hardened macOS/Linux/Windows CI (`/W3 /WX`, live x64 MXCSR + Direct2D WIC offscreen smoke test, consumer installer smoke checks).

### Changed
- **Spectral Afterimage Bend and Body follow the original engine:** Bend uses the log-domain map `pivot * exp(x (1 + a s))` and moves each spectral peak region by one whole-bin shift, with the phase advance corrected for the shift, so a bent partial stays one steady tone. Body applies the original target curves in dB (Hollow: +6 dB at 220 Hz, -12 dB at 900 Hz, +8 dB at 2.4 kHz) and never raises a voice above its captured energy. Both change the sound. The editor's warp preview reads the same functions, shows Memory as a 60 dB decay, and is labelled "Warp preview" while no voice sounds.
- **Spectral Afterimage waterfall:** one trace point per spectrum band (160, was 80) over an 84 dB range, and one row per 64 ms of audio, so the 14 rows span about 0.9 s instead of 0.23 s.

### Fixed
- **Metal path sharpness under magnification:** paths drawn under a transform that scales up by more than 4x were rasterized at 4x and stretched. They now rasterize at the transformed resolution, and the anti-aliasing margin no longer inflates tiles for paths authored in unit space.
- **Spectral Afterimage wet spectrum on the web:** the 160 band magnitudes now reach the GUI instance through `blood_dsp_v1_gui_get_rt_blob` / `gui_set_rt_blob` (664-byte `"SPAF"` blob). Before, only the packed `u64` status crossed from the `AudioWorklet`, so the display fell to a flat line at the first capture. Band magnitudes are also published at true amplitude (Hann coherent gain) instead of 12 dB hot.

## [0.1.0] — 2026-12-30

### Added
- **Pure `caps: []` Blood DSP SDK (`packages/`):**
  - `blood_dsp_core`: Real-time primitives (`@budget(max_heap_allocs: 0)`), FTZ/DAZ denormal guard, oscillators, filters, envelopes, FFT, dynamics, stereo imaging, delay/reverb, and modular routing.
  - `blood_dsp_params`: Lock-free `ParamStore` (with atomic `generation()` counter), `ParamSpec`, formatting/parsing, CRC-32 framed `"BDSP"` state serialization, and `UndoStack`.
  - `blood_dsp_midi`: MIDI 1.0, MIDI 2.0 UMP, MPE, and SysEx framing/routing.
  - `blood_dsp_ui`: Cross-platform Tier-2 `Canvas2D` retained draw stream (`BloodDrawCmdV1`), widgets, embedded OFL typography, and semantic accessibility (`blood_dsp_ui.a11y`).
  - `blood_dsp_cabi` & `blood_dsp_test`: Trap-safe C ABI v1 boundary (`BLOOD_OK == 1`) and offline DSP/RT test harness.
- **Zero-FFI developer CLI (`blood-dsp`) & installers:**
  - macOS/Linux (`scripts/install.sh`) and Windows PowerShell (`scripts/install.ps1`) one-line installers.
  - `blood-dsp new <name> --archetype <fx|synth|midi-fx|hw-editor> [--gui]` scaffolding pure `caps: []` plugins with starter unit tests and automatic ephemeral C-ABI entry synthesis (`tools/gen_entry_blood.py`).
  - `blood-dsp bundle`, `lint-rt`, `test`, `validate`, `install`, `preview --web`, `doctor`, and `update`.
- **Multi-format native & web deployment:** CLAP, Direct VST3 (no GPL/Steinberg SDK required), Direct AUv2, AUv3 (macOS + iOS/iPadOS), LV2, Standalone (`miniaudio`), zero-import `wasm32-unknown` (`AudioWorklet` + `SharedArrayBuffer` / `MessagePort`), WAM 2.0, and WCLAP32.
- **9 Reference Plugins (`examples/`):** Bloody, JT-4000 Micro Hardware Editor, Awakth, NineOhNine, Reverberb, Pathogen FX, Pathogen ARP, Spectral Afterimage, and Rack.
- **Verified across macOS, Linux (Ubuntu 24.04), and Windows (MSVC `/W3 /WX`)** including Ableton Live, Bitwig Studio, FL Studio, iOS Simulator, `clap-validator`, `pluginval` (strictness 10), `auval -strict`, and `sord_validate`.

[Unreleased]: https://github.com/HelgeSverre/blood-dsp/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/HelgeSverre/blood-dsp/releases/tag/v0.1.0
