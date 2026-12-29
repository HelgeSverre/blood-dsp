# Blood DSP — M0 Developer & CI Build/Verification Runner
# Enforces Blood 0.0.26 + Clang 22 / 23.1.8+ (avoiding Clang 23.1.1 vectorization warning).

set shell := ["bash", "-euo", "pipefail", "-c"]

blood_cc := env_var_or_default("BLOOD_CC", "/opt/homebrew/opt/llvm@22/bin/clang")
wasm_ld  := env_var_or_default("BLOOD_WASM_LD", "/opt/homebrew/bin/wasm-ld")
rt_prefix := "bloodgain"

# Preflight: ensure BLOOD_CC exists and is not Clang 23.1.1
preflight:
    @if [ ! -x "{{blood_cc}}" ]; then \
      echo "ERROR: BLOOD_CC '{{blood_cc}}' not found. Install llvm@22 or set BLOOD_CC to Clang 22 / 23.1.8+." >&2; exit 1; \
    fi
    @ver="$("{{blood_cc}}" --version | head -n1)"; \
    echo "Compiler: $ver"; \
    if echo "$ver" | grep -q "23\.1\.1"; then \
      echo "ERROR: Clang 23.1.1 has an upstream loop-vectorization miscompile with Blood 0.0.26. Use Clang 22 or 23.1.8+." >&2; exit 1; \
    fi

# Type-check all Blood workspace packages
check: preflight
    BLOOD_CC="{{blood_cc}}" blood check

# Run Layer-4 static RT safety linter
lint-rt:
    python3 tools/lint_rt.py

# Run release unit + full-path @budget(0) tests
test: preflight
    BLOOD_CC="{{blood_cc}}" blood test --release

# Run ASan, TSan, and UBSan as separate passes (Blood 0.0.26 rejects combining sanitizers)
sanitizers: preflight
    BLOOD_CC="{{blood_cc}}" blood test --asan
    BLOOD_CC="{{blood_cc}}" blood test --tsan
    BLOOD_CC="{{blood_cc}}" blood test --ubsan

# Run Blood VM fuzzing with explicit budget
fuzz secs="5s": preflight
    BLOOD_CC="{{blood_cc}}" blood test --fuzz {{secs}} -k r1_alias_fuzz

# Build M0 artifacts: native arm64 cdylib/staticlib + headers, wasm32-unknown cdylib + header, and Gain.clap bundle
build-m0: preflight
    mkdir -p build/m0 output/Gain.clap/Contents/MacOS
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
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX={{rt_prefix}} \
      -bundle \
      -I shims/vendor/clap/include \
      -I shims/include \
      shims/clap_entry/clap_entry_shim.c \
      build/m0/libgain_core.a \
      -Wl,-exported_symbol,_clap_entry \
      -o output/Gain.clap/Contents/MacOS/Gain
    printf '%s\n' \
      '<?xml version="1.0" encoding="UTF-8"?>' \
      '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
      '<plist version="1.0"><dict>' \
      '  <key>CFBundleExecutable</key><string>Gain</string>' \
      '  <key>CFBundleIdentifier</key><string>com.helgesverre.blood-dsp.gain</string>' \
      '  <key>CFBundleName</key><string>Blood DSP Gain</string>' \
      '  <key>CFBundlePackageType</key><string>BNDL</string>' \
      '  <key>CFBundleVersion</key><string>0.1.0</string>' \
      '  <key>CFBundleShortVersionString</key><string>0.1.0</string>' \
      '  <key>LSMinimumSystemVersion</key><string>14.4</string>' \
      '</dict></plist>' > output/Gain.clap/Contents/Info.plist
    codesign --force --sign - --timestamp=none output/Gain.clap
    @echo "Built output/Gain.clap ($(du -h output/Gain.clap/Contents/MacOS/Gain | cut -f1)) & build/m0/gain_core.wasm ($(du -h build/m0/gain_core.wasm | cut -f1))"

# Run M0 ABI layout checks (64-bit native & wasm32), OS malloc/free spy probe & Node v22 WASM probe
probe-m0: build-m0
    "{{blood_cc}}" -std=c11 -fsyntax-only -Wall -Wextra -Werror \
      -I shims/include -I build/m0 \
      tests/probes/m0_abi_layout_check.c
    @echo "[OK] 64-bit native C-vs-Blood _Static_assert layout parity passed"
    "{{blood_cc}}" --target=wasm32 -std=c11 -fsyntax-only -Wall -Wextra -Werror \
      -I shims/include -I build/m0 \
      tests/probes/m0_abi_layout_check.c
    @echo "[OK] 32-bit wasm32 C-vs-Blood _Static_assert layout parity passed"
    "{{blood_cc}}" -shared -fPIC -O2 tests/probes/alloc_spy.c -o build/m0/liballoc_spy.dylib
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
      -I shims/include -I build/m0 \
      tests/probes/m0_rt_host_probe.c \
      build/m0/libgain_core.dylib build/m0/liballoc_spy.dylib \
      -Wl,-rpath,"$(pwd)/build/m0" -lpthread \
      -o build/m0/m0_rt_host_probe
    DYLD_INSERT_LIBRARIES="$(pwd)/build/m0/liballoc_spy.dylib" build/m0/m0_rt_host_probe
    node tests/probes/m0_wasm32_probe.mjs build/m0/gain_core.wasm

# Validate staged Gain.clap bundle with clap-validator and verify clean symbol table
validate-m0: build-m0
    @syms="$(nm -gU output/Gain.clap/Contents/MacOS/Gain)"; \
    echo "Exported symbols in Gain.clap:"; echo "$syms"; \
    test "$(echo "$syms" | wc -l | tr -d ' ')" -eq 1
    clap-validator validate output/Gain.clap

# Full M0 gate suite (every single M0 acceptance criterion!)
m0: lint-rt check test sanitizers fuzz probe-m0 validate-m0
    @echo "=== ALL M0 ACCEPTANCE GATES PASSED ==="
