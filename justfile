# Blood DSP
# Uses Blood 0.0.26 + Clang 22 / 23.1.8+ (avoids Clang 23.1.1 vectorization bug).

set shell := ["bash", "-euo", "pipefail", "-c"]
set positional-arguments

blood_cc      := env_var_or_default("BLOOD_CC", "/opt/homebrew/opt/llvm@22/bin/clang")
wasm_ld       := env_var_or_default("BLOOD_WASM_LD", "/opt/homebrew/bin/wasm-ld")
rt_prefix     := "bloodgain"
lv2lint_bin   := env_var_or_default("LV2LINT", "/Users/helge/.local/bin/lv2lint")
pluginval_bin := env_var_or_default("PLUGINVAL", "/Applications/pluginval.app/Contents/MacOS/pluginval")

[private]
default:
    @just --list --unsorted

# ── build ─────────────────────────────────────────────────────────────

# Build all formats (CLAP, VST3, AUv2, LV2, Standalone) + wasm32 core
[group('build')]
build: build-core
    mkdir -p build/m1 output/Gain.lv2
    bash scripts/fetch_m1_deps.sh
    bash scripts/apply_clap_wrapper_patches.sh
    cmake -S shims/clap_wrapper -B build/m1/clap-wrapper-build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/m1/clap-wrapper-build --target blood_gain_all
    codesign --force --sign - --timestamp=none output/Gain.clap output/Gain.vst3 output/Gain.component
    python3 tools/gen_lv2_ttl.py --out-dir output/Gain.lv2 --binary gain.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX={{rt_prefix}} \
      -dynamiclib \
      -I "$(brew --prefix lv2)/include" \
      -I shims/include \
      shims/lv2/lv2_adapter.c \
      build/m0/libgain_core.a \
      -Wl,-exported_symbol,_lv2_descriptor \
      -o output/Gain.lv2/gain.dylib
    codesign --force --sign - --timestamp=none output/Gain.lv2/gain.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX={{rt_prefix}} \
      -I build/deps/miniaudio \
      -I shims/include \
      shims/standalone/standalone_main.c \
      build/m0/libgain_core.a \
      -framework CoreAudio -framework CoreFoundation -framework AudioToolbox \
      -lpthread -lm \
      -o output/blood_dsp_gain_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_gain_standalone

# Build Blood DSP core libraries (native dylib/staticlib + wasm32)
[group('build')]
build-core: _preflight
    mkdir -p build/m0
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit cdylib --rt-prefix {{rt_prefix}} \
      --emit-header build/m0/gain_native.h \
      -o build/m0/libgain_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit staticlib --rt-prefix {{rt_prefix}} \
      -o build/m0/libgain_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build gain_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix {{rt_prefix}} \
      --emit-header build/m0/gain_wasm32.h \
      -o build/m0/gain_core.wasm

# Remove build and output artifacts (keeps build/deps)
[group('build')]
clean:
    rm -rf build/m0 build/m1 output

# ── run ───────────────────────────────────────────────────────────────

# Build and run the standalone binary
[group('run')]
standalone *args: build
    output/blood_dsp_gain_standalone "$@"

# ── check ─────────────────────────────────────────────────────────────

# Type-check all Blood workspace packages
[group('check')]
check: _preflight
    BLOOD_CC="{{blood_cc}}" blood check

# Run static RT safety linter on pure DSP packages
[group('check')]
lint:
    python3 tools/lint_rt.py

# ── test ──────────────────────────────────────────────────────────────

# Run release unit + @budget(0) tests
[group('test')]
test: _preflight
    BLOOD_CC="{{blood_cc}}" blood test --release

# Run ASan, TSan, and UBSan passes
[group('test')]
sanitizers: _preflight
    BLOOD_CC="{{blood_cc}}" blood test --asan
    BLOOD_CC="{{blood_cc}}" blood test --tsan
    BLOOD_CC="{{blood_cc}}" blood test --ubsan

# Run Blood VM fuzzer
[group('test')]
fuzz secs="5s": _preflight
    BLOOD_CC="{{blood_cc}}" blood test --fuzz {{secs}} -k r1_alias_fuzz

# ── validate ──────────────────────────────────────────────────────────

# Validate all plugin formats (CLAP, VST3, AUv2, LV2)
[group('validate')]
validate: validate-clap validate-vst3 validate-au validate-lv2

# Validate CLAP bundle with clap-validator
[group('validate')]
validate-clap: build
    @test "$(nm -gU output/Gain.clap/Contents/MacOS/Gain | wc -l | tr -d ' ')" -eq 1
    clap-validator validate output/Gain.clap

# Validate VST3 bundle with pluginval (strictness 10)
[group('validate')]
validate-vst3: build
    "{{pluginval_bin}}" --strictness-level 10 --validate-in-process output/Gain.vst3

# Validate AUv2 bundle with plutil, auval -strict, and pluginval
[group('validate')]
validate-au: build
    @plist="$(plutil -p output/Gain.component/Contents/Info.plist)"; \
    echo "$plist" | grep -q '"sandboxSafe" => 1' || { echo "ERROR: AUv2 sandboxSafe missing!" >&2; exit 1; }; \
    if echo "$plist" | grep -q 'resourceUsage'; then echo "ERROR: AUv2 plist contains resourceUsage!" >&2; exit 1; fi
    mkdir -p "$HOME/Library/Audio/Plug-Ins/Components"
    rm -rf "$HOME/Library/Audio/Plug-Ins/Components/Gain.component"
    cp -R output/Gain.component "$HOME/Library/Audio/Plug-Ins/Components/Gain.component"
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    auval -v aufx Gain BlDs -strict
    "{{pluginval_bin}}" --strictness-level 10 --validate-in-process "$HOME/Library/Audio/Plug-Ins/Components/Gain.component"

# Validate LV2 bundle with sord_validate and lv2lint
[group('validate')]
validate-lv2: build
    @test "$(nm -gU output/Gain.lv2/gain.dylib | wc -l | tr -d ' ')" -eq 1
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/Gain.lv2/*.ttl
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/Gain.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-gain

# ── helpers ───────────────────────────────────────────────────────────

[private]
_preflight:
    @if [ ! -x "{{blood_cc}}" ]; then \
      echo "ERROR: BLOOD_CC '{{blood_cc}}' not found. Install llvm@22 or set BLOOD_CC to Clang 22 / 23.1.8+." >&2; exit 1; \
    fi
    @ver="$("{{blood_cc}}" --version | head -n1)"; \
    if echo "$ver" | grep -q "23\.1\.1"; then \
      echo "ERROR: Clang 23.1.1 has an upstream loop-vectorization miscompile with Blood 0.0.26." >&2; exit 1; \
    fi
