# Blood DSP Documentation

Blood DSP is an MIT-licensed audio plugin framework, DSP standard library, and multi-format build toolchain written in [Blood](https://github.com/anomalyco/blood) (`0.0.26`).

## Framework Documentation

- **[Architecture Overview](architecture.md)** — How Blood DSP separates pure `caps: []` Blood code from quarantined C-ABI / WASM entry points and platform shims; 4-layer real-time safety; native, iOS AUv3, and WebAudio/WASM targets; Metal GPU / CoreGraphics / Direct2D / Cairo / HTML5 rendering; and Accessibility.
- **[Plugin Authoring & Distribution Guide](plugin-authoring-guide.md)** — End-to-end walkthrough for scaffolding a zero-FFI plugin (`blood-dsp new`), writing pure Blood DSP and Canvas2D UI, configuring `plugin.json`, testing and validating, consuming Blood DSP as external Git packages (`package.blood` + `blood pkg lock`), and building installers.
- **[API Reference](api-reference.md)** — Source-verified reference for all 12 Blood packages (`blood_dsp_core` through `blood_dsp_test`), the 4 C-ABI headers (`shims/include/`), the WebAudio/Canvas2D/ARIA JS runtime (`shims/web/`), and the `blood-dsp` CLI (`tools/blood_dsp_cli.py`).
- **[Portfolio Audio Quality & CPU Benchmark](reports/audio-benchmark.md)** — Reproducible 48 kHz / 128-sample ITU-R BS.1770-4 LUFS, 4× Kaiser-Sinc True Peak, DC offset, T60, unity null, MIDI timing, 16-voice CPU %, and FTZ/DAZ safety audit across all 10 plugins (`python3 tools/blood_dsp_cli.py bench`).

## Historical Plans & Primary-Source Research

The files under `docs/plans/` and `docs/research/` capture the initial design rationale, DAW quirk matrices, MIDI 2.0 / SysEx specifications, and Blood `0.0.26` compiler probes produced while designing the framework. For current public APIs and CLI commands, use the framework documentation above.

- **Architecture Plans:** [Master Plan](plans/00-blood-dsp-master-plan.md) · [C-ABI & Format Adapters](plans/01-abi-and-format-adapters.md) · [DSP Stdlib & RT Safety](plans/02-dsp-stdlib-and-rt-safety.md) · [GUI, Tooling & Verification](plans/03-gui-tooling-and-testing.md) · [Legacy DPF Migration](plans/legacy-dpf-migration.md)
- **Research Archive:** [Index & Empirical Constraints](research/README.md) (`01`–`09`: local plugin audit, Blood language probes, framework survey, format ABIs, GUI/RT safety, Web/WASM, MIDI 1.0/MPE/2.0 UMP, SysEx hardware editors, JT-4000 firmware protocol).
