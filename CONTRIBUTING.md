# Contributing to Blood DSP

Thank you for your interest in contributing to **Blood DSP**!

If you are **building your own audio plugin** using Blood DSP, you do not need to clone this repository — install the CLI and follow the [Plugin Authoring Guide](docs/plugin-authoring-guide.md) and [API Reference](docs/api-reference.md).

This guide is for contributors modifying the **Blood DSP SDK packages, native/web shims, CLI, or reference plugins**.

## Toolchain Requirements

- **Blood `0.0.26`** (pinned in `workspace.blood`)
- **Clang 22** (or Clang 23.1.8+; avoid Clang 23.1.1 due to a known loop-vectorization miscompile on Blood `0.0.26`)
  - macOS: `brew install llvm@22 ninja cmake just lv2 sord lld node` and `export BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang`
  - Linux (Ubuntu 24.04+): `sudo apt-get install git curl clang lld ninja-build cmake pkg-config nodejs libx11-dev libxext-dev libcairo2-dev libpango1.0-dev lv2-dev sordi`
  - Windows: LLVM/Clang (`clang.exe` for `BLOOD_CC`) + Visual Studio 2022 C++ Build Tools (`cl.exe` for native shims) + Git + Node.js
- See [docs/framework-development.md](docs/framework-development.md) for the complete contributor setup and `just` recipes.

## Real-Time Safety Invariants (Non-Negotiable)

All audio-thread code in `packages/` and `examples/` must obey strict real-time safety:

1. **Zero heap allocations, zero locks, zero I/O** on the audio thread — enforce with `@budget(max_heap_allocs: 0, max_buffer_copies: 0)`.
2. **Pure `caps: []` plugin crates** — keep all FFI inside `packages/blood_dsp_cabi` and synthesized/explicit `*_entry` packages.
3. **Trap-safe C-ABI boundary** — every `blood_dsp_v1_*` entry function returns `1` (`BLOOD_OK`) on success and `0` on failure/trap.
4. **Denormal protection** — run audio callbacks under `blood_ftz_enter()` / `blood_ftz_leave()` (`shims/include/blood_rt_guard.h`) and flush feedback states via `blood_dsp_core.math.flush_denormal_f32`.

## Pre-PR Verification Checklist

Run the following before opening a pull request:

```bash
# 1. Static RT-safety linter (including self-tests)
just cli
build/bin/blood-dsp lint-rt --self-test
just lint

# 2. Blood workspace type-check & release unit tests
BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang just check
BLOOD_CC=/opt/homebrew/opt/llvm@22/bin/clang just test

# 3. JavaScript web runtime syntax check
for js in shims/web/runtime/*.js shims/web/wam2/*.js; do
  node --input-type=module --check < "$js"
done
```

For C/C++/Objective-C shim edits, verify clean compilation with `-Wall -Wextra -Werror` (macOS/Linux) and `/W3 /WX` (Windows MSVC), and confirm all GitHub Actions jobs (`macos`, `linux`, `windows`) pass cleanly.

## Reporting Bugs & Proposing Features

- Use the [Bug Report](.github/ISSUE_TEMPLATE/bug_report.yml) template and include your OS, DAW/host, plugin format, and `blood-dsp doctor` output.
- Use the [Feature Request](.github/ISSUE_TEMPLATE/feature_request.yml) template for API, format, or DSP module proposals.

## License

By contributing to Blood DSP, you agree that your contributions will be licensed under the [MIT License](LICENSE).
