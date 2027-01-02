# Blood DSP Documentation

Blood DSP is an MIT-licensed audio plugin framework, DSP standard library, and multi-format build toolchain written in [Blood](https://github.com/anomalyco/blood) (`0.0.28`).

## For Plugin Authors

- **[Plugin Authoring & Distribution Guide](plugin-authoring-guide.md)** — Installing the `blood-dsp` CLI (no repo clone), adding Blood DSP `.Git` packages to `package.blood`, scaffolding zero-FFI plugins (`blood-dsp new`), `plugin.json`, `Canvas2D` GUIs, RT linting, multi-format bundling, and iOS AUv3 cross-compilation.
- **[Pro Tools AAX (Bring-Your-Own-SDK) Guide](aax-pro-tools.md)** — Opt-in MIT-clean Pro Tools AAX target (`--formats aax`) on macOS & Windows x64 using your local Avid AAX SDK (`BLOOD_AAX_SDK_DIR`), PeTE `PageTables` XML generation, DigiShell/Validator verification, and PACE signing order.
- **[Wrapping External Blood DSP Libraries](external-dsp-libraries.md)** — Integrating third-party or internal pure-Blood (`caps: []`) DSP crates via `.Path` / `.Git`, enforcing capability & RT safety (`blood pkg lock`, `blood-dsp lint-rt`), adapting mono/stereo/block APIs, `AssetPipe` + `ReaperCap` asset swaps, `SoftBypass`, and end-to-end CLAP + WASM bundling.
- **[Widget Library](widgets.md)** — Every standard widget with a picture, its parameters and a code example.
- **[API Reference](api-reference.md)** — Source-verified reference for the Blood packages (`blood_dsp_core` through `blood_dsp_test`), the C-ABI headers (`shims/include/`), the WebAudio/Canvas2D/ARIA JS runtime (`shims/web/`), and the `blood-dsp` CLI.
- **[Architecture Overview](architecture.md)** — Capability boundaries (`caps: []` vs quarantined entry), 4-layer real-time safety, `blood_dsp_v1` C-ABI, native/mobile/Web targets, Metal GPU / CoreGraphics / Direct2D / Cairo / HTML5 Canvas2D rendering, and Accessibility.

## For Framework Contributors

- **[Framework Development Guide](framework-development.md)** — Cloning the repository, `just` recipes, running the workspace tests & sanitizers, building and launching the reference plugins + WebAssembly playground, multi-format validation, and release installer packaging.
- **[Portfolio Audio Quality & CPU Benchmark](reports/audio-benchmark.md)** — Reproducible 48 kHz / 128-sample ITU-R BS.1770-4 LUFS, 4× Kaiser-Sinc True Peak, DC offset, T60, unity null, MIDI timing, 16-voice CPU %, and FTZ/DAZ safety report across the benchmarked reference plugins.

## Historical Plans & Primary-Source Research

The files under `docs/plans/` and `docs/research/` capture the initial design rationale, DAW quirk matrices, MIDI 2.0 / SysEx specifications, and Blood `0.0.26` compiler probes produced while designing the framework. For current public APIs and CLI commands, use the documentation above.

- **Architecture Plans:** [Master Plan](plans/00-blood-dsp-master-plan.md) · [C-ABI & Format Adapters](plans/01-abi-and-format-adapters.md) · [DSP Stdlib & RT Safety](plans/02-dsp-stdlib-and-rt-safety.md) · [GUI, Tooling & Verification](plans/03-gui-tooling-and-testing.md) · [Legacy DPF Migration](plans/legacy-dpf-migration.md)
- **Research Archive:** [Index & Empirical Constraints](research/README.md) (`01`–`10`: local plugin audit, Blood language probes, framework survey, format ABIs, GUI/RT safety, Web/WASM, MIDI 1.0/MPE/2.0 UMP, SysEx hardware editors, JT-4000 firmware protocol, acid bass voice).
