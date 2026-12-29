# Blood DSP
# Uses Blood 0.0.26 + Clang 22 / 23.1.8+ (avoids Clang 23.1.1 vectorization bug).

set shell := ["bash", "-euo", "pipefail", "-c"]
set positional-arguments

blood_cc      := env_var_or_default("BLOOD_CC", "/opt/homebrew/opt/llvm@22/bin/clang")
wasm_ld       := env_var_or_default("BLOOD_WASM_LD", "/opt/homebrew/bin/wasm-ld")
lv2lint_bin   := env_var_or_default("LV2LINT", "/Users/helge/.local/bin/lv2lint")
pluginval_bin := env_var_or_default("PLUGINVAL", "/Applications/pluginval.app/Contents/MacOS/pluginval")

[private]
default:
    @just --list --unsorted

# ── build ─────────────────────────────────────────────────────────────

# Build all reference plugins & suites (CLAP, VST3, AUv2, LV2, Standalone) + wasm32 cores
[group('build')]
build: build-core
    mkdir -p build/m1 output/Gain.lv2 output/Reverberb.lv2 output/ThreeOhThree.lv2 output/PathogenSuite.lv2 output/NineOhNine.lv2 output/SpectralAfterimage.lv2
    bash scripts/fetch_m1_deps.sh
    bash scripts/apply_clap_wrapper_patches.sh
    cmake -S shims/clap_wrapper -B build/m1/clap-wrapper-build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/m1/clap-wrapper-build --target blood_all_plugins
    for p in Gain Reverberb ThreeOhThree PathogenSuite NineOhNine SpectralAfterimage; do \
      codesign --force --sign - --timestamp=none "output/${p}.clap" "output/${p}.vst3" "output/${p}.component"; \
    done
    # LV2 bundles (auto-generated TTL + strict single-symbol dylibs)
    python3 tools/gen_lv2_ttl.py --plugin gain --out-dir output/Gain.lv2 --binary gain.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=1 -DBLOOD_RT_PREFIX=bloodgain -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m0/libgain_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/Gain.lv2/gain.dylib
    python3 tools/gen_lv2_ttl.py --plugin reverberb --out-dir output/Reverberb.lv2 --binary reverberb.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=2 -DBLOOD_RT_PREFIX=bloodrvrb -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m2/libreverberb_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/Reverberb.lv2/reverberb.dylib
    python3 tools/gen_lv2_ttl.py --plugin threeohthree --out-dir output/ThreeOhThree.lv2 --binary threeohthree.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=3 -DBLOOD_RT_PREFIX=blood303 -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m2/libthreeohthree_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/ThreeOhThree.lv2/threeohthree.dylib
    python3 tools/gen_lv2_ttl.py --plugin pathogen-suite --out-dir output/PathogenSuite.lv2 --binary pathogen_suite.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=4 -DBLOOD_RT_PREFIX=bloodptgn -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m3/libpathogen_suite_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/PathogenSuite.lv2/pathogen_suite.dylib
    python3 tools/gen_lv2_ttl.py --plugin nineohnine --out-dir output/NineOhNine.lv2 --binary nineohnine.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=5 -DBLOOD_RT_PREFIX=blood909 -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m4/libnineohnine_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/NineOhNine.lv2/nineohnine.dylib
    python3 tools/gen_lv2_ttl.py --plugin spectral-afterimage --out-dir output/SpectralAfterimage.lv2 --binary spectral_afterimage.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_PLUGIN_PROFILE=6 -DBLOOD_RT_PREFIX=bloodspaf -dynamiclib \
      -I "$(brew --prefix lv2)/include" -I shims/include \
      shims/lv2/lv2_adapter.c build/m4/libspectral_afterimage_core.a \
      -Wl,-exported_symbol,_lv2_descriptor -o output/SpectralAfterimage.lv2/spectral_afterimage.dylib
    codesign --force --sign - --timestamp=none \
      output/Gain.lv2/gain.dylib output/Reverberb.lv2/reverberb.dylib \
      output/ThreeOhThree.lv2/threeohthree.dylib output/PathogenSuite.lv2/pathogen_suite.dylib \
      output/NineOhNine.lv2/nineohnine.dylib output/SpectralAfterimage.lv2/spectral_afterimage.dylib
    # Standalone miniaudio host
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodgain -I build/deps/miniaudio -I shims/include \
      shims/standalone/standalone_main.c build/m0/libgain_core.a \
      -framework CoreAudio -framework CoreFoundation -framework AudioToolbox \
      -lpthread -lm -o output/blood_dsp_gain_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_gain_standalone

# Build Blood DSP core libraries (native dylib/staticlib + wasm32)
[group('build')]
build-core: _preflight
    mkdir -p build/m0 build/m2 build/m3 build/m4
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit cdylib --rt-prefix bloodgain --emit-header build/m0/gain_native.h -o build/m0/libgain_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit staticlib --rt-prefix bloodgain -o build/m0/libgain_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build gain_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix bloodgain --emit-header build/m0/gain_wasm32.h -o build/m0/gain_core.wasm
    BLOOD_CC="{{blood_cc}}" blood build reverberb_entry --release --symbols \
      --emit cdylib --rt-prefix bloodrvrb -o build/m2/libreverberb_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build reverberb_entry --release --symbols \
      --emit staticlib --rt-prefix bloodrvrb -o build/m2/libreverberb_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build reverberb_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix bloodrvrb -o build/m2/reverberb_core.wasm
    BLOOD_CC="{{blood_cc}}" blood build threeohthree_entry --release --symbols \
      --emit cdylib --rt-prefix blood303 -o build/m2/libthreeohthree_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build threeohthree_entry --release --symbols \
      --emit staticlib --rt-prefix blood303 -o build/m2/libthreeohthree_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build threeohthree_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix blood303 -o build/m2/threeohthree_core.wasm
    BLOOD_CC="{{blood_cc}}" blood build pathogen_suite_entry --release --symbols \
      --emit cdylib --rt-prefix bloodptgn -o build/m3/libpathogen_suite_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build pathogen_suite_entry --release --symbols \
      --emit staticlib --rt-prefix bloodptgn -o build/m3/libpathogen_suite_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build pathogen_suite_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix bloodptgn -o build/m3/pathogen_suite_core.wasm
    BLOOD_CC="{{blood_cc}}" blood build nineohnine_entry --release --symbols \
      --emit cdylib --rt-prefix blood909 -o build/m4/libnineohnine_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build nineohnine_entry --release --symbols \
      --emit staticlib --rt-prefix blood909 -o build/m4/libnineohnine_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build nineohnine_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix blood909 -o build/m4/nineohnine_core.wasm
    BLOOD_CC="{{blood_cc}}" blood build spectral_afterimage_entry --release --symbols \
      --emit cdylib --rt-prefix bloodspaf -o build/m4/libspectral_afterimage_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build spectral_afterimage_entry --release --symbols \
      --emit staticlib --rt-prefix bloodspaf -o build/m4/libspectral_afterimage_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build spectral_afterimage_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix bloodspaf -o build/m4/spectral_afterimage_core.wasm

# Remove build and output artifacts (keeps build/deps)
[group('build')]
clean:
    rm -rf build/m0 build/m1 build/m2 build/m3 build/m4 output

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

# Validate all plugin formats (CLAP, VST3, AUv2, LV2) across all reference plugins & suites
[group('validate')]
validate: validate-clap validate-vst3 validate-au validate-lv2

# Validate CLAP bundles with clap-validator and symbol-export checks
[group('validate')]
validate-clap: build
    for p in Gain Reverberb ThreeOhThree PathogenSuite NineOhNine SpectralAfterimage; do \
      test "$(nm -gU "output/${p}.clap/Contents/MacOS/${p}" | wc -l | tr -d ' ')" -eq 1; \
      clap-validator validate "output/${p}.clap"; \
    done

# Validate VST3 bundles with pluginval (strictness 10)
[group('validate')]
validate-vst3: build
    for p in Gain Reverberb ThreeOhThree PathogenSuite NineOhNine SpectralAfterimage; do \
      "{{pluginval_bin}}" --strictness-level 10 --validate-in-process "output/${p}.vst3"; \
    done

# Validate AUv2 bundles with plutil, auval -strict, and pluginval
[group('validate')]
validate-au: build
    mkdir -p "$HOME/Library/Audio/Plug-Ins/Components"
    for p in Gain Reverberb ThreeOhThree PathogenSuite NineOhNine SpectralAfterimage; do \
      plist="$(plutil -p "output/${p}.component/Contents/Info.plist")"; \
      echo "$plist" | grep -q '"sandboxSafe" => 1' || { echo "ERROR: ${p} AUv2 sandboxSafe missing!" >&2; exit 1; }; \
      if echo "$plist" | grep -q 'resourceUsage'; then echo "ERROR: ${p} AUv2 plist contains resourceUsage!" >&2; exit 1; fi; \
      rm -rf "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
      cp -R "output/${p}.component" "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
    done
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    auval -v aufx Gain BlDs -strict
    auval -v aufx Rvrb BlDs -strict
    auval -v aumu 303B BlDs -strict
    auval -v aufx Pfx1 BlDs -strict
    auval -v aumi Par1 BlDs -strict
    auval -v aumu N9o9 BlDs -strict
    auval -v aufx SpAf BlDs -strict
    for p in Gain Reverberb ThreeOhThree PathogenSuite NineOhNine SpectralAfterimage; do \
      "{{pluginval_bin}}" --strictness-level 10 --validate-in-process "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
    done

# Validate LV2 bundles with sord_validate and lv2lint
[group('validate')]
validate-lv2: build
    @test "$(nm -gU output/Gain.lv2/gain.dylib | wc -l | tr -d ' ')" -eq 1
    @test "$(nm -gU output/Reverberb.lv2/reverberb.dylib | wc -l | tr -d ' ')" -eq 1
    @test "$(nm -gU output/ThreeOhThree.lv2/threeohthree.dylib | wc -l | tr -d ' ')" -eq 1
    @test "$(nm -gU output/PathogenSuite.lv2/pathogen_suite.dylib | wc -l | tr -d ' ')" -eq 1
    @test "$(nm -gU output/NineOhNine.lv2/nineohnine.dylib | wc -l | tr -d ' ')" -eq 1
    @test "$(nm -gU output/SpectralAfterimage.lv2/spectral_afterimage.dylib | wc -l | tr -d ' ')" -eq 1
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/Gain.lv2/*.ttl
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/Reverberb.lv2/*.ttl
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/ThreeOhThree.lv2/*.ttl
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/PathogenSuite.lv2/*.ttl
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/NineOhNine.lv2/*.ttl
    sord_validate "$(brew --prefix lv2)"/lib/lv2/*/*.ttl output/SpectralAfterimage.lv2/*.ttl
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/Gain.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-gain
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/Reverberb.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-reverberb
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/ThreeOhThree.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-threeohthree
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/PathogenSuite.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-pathogen-fx
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/PathogenSuite.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-pathogen-arp
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/NineOhNine.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-nineohnine
    LV2_PATH="$(brew --prefix lv2)/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/SpectralAfterimage.lv2/" -Ewarn https://helge.audio/plugins/blood-dsp-spectral-afterimage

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
