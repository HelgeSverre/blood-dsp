# Blood DSP
# Uses Blood 0.0.28 + Clang 22 / 23.1.8+ (avoids Clang 23.1.1 vectorization bug).

set shell := ["bash", "-euo", "pipefail", "-c"]
set positional-arguments

blood_cc      := env_var_or_default("BLOOD_CC", `if [ -x /opt/homebrew/opt/llvm@22/bin/clang ]; then echo /opt/homebrew/opt/llvm@22/bin/clang; elif [ -x /usr/local/opt/llvm@22/bin/clang ]; then echo /usr/local/opt/llvm@22/bin/clang; else command -v clang-22 || command -v clang || echo clang; fi`)
wasm_ld       := env_var_or_default("BLOOD_WASM_LD", `command -v wasm-ld || ([ -x /opt/homebrew/bin/wasm-ld ] && echo /opt/homebrew/bin/wasm-ld) || ([ -x /opt/homebrew/opt/lld/bin/wasm-ld ] && echo /opt/homebrew/opt/lld/bin/wasm-ld) || echo wasm-ld`)
lv2lint_bin   := env_var_or_default("LV2LINT", `command -v lv2lint || ([ -x "$HOME/.local/bin/lv2lint" ] && echo "$HOME/.local/bin/lv2lint") || echo lv2lint`)
pluginval_bin := env_var_or_default("PLUGINVAL", `command -v pluginval || echo /Applications/pluginval.app/Contents/MacOS/pluginval`)

# Every list of example plugins comes from examples/examples.json through `blood-dsp examples`.

[private]
default:
    @just --list --unsorted

# ── build ─────────────────────────────────────────────────────────────

# Build all reference plugins
[group('build')]
build: build-core-native _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/wrappers build/gen
    while IFS=$'\t' read -r bname slug manifest dylib pfx core ui entry wasm <&3; do
      if [[ "$ui" != "none" ]]; then
        build/bin/blood-dsp gen-meta --manifest "$manifest" \
          --emit-c-header "build/gen/${slug}_profile.h" \
          --emit-lv2 "output/${bname}.lv2" --lv2-binary "$dylib" --lv2-ui-binary "${slug}_ui.dylib"
      else
        build/bin/blood-dsp gen-meta --manifest "$manifest" \
          --emit-c-header "build/gen/${slug}_profile.h" \
          --emit-lv2 "output/${bname}.lv2" --lv2-binary "$dylib"
      fi
      build/bin/blood-dsp embed-assets "build/gen/assets/${slug}/blood_plugin_assets.h" "$manifest"
    done 3< <(build/bin/blood-dsp examples plugins)
    bash scripts/fetch_deps.sh
    bash scripts/apply_clap_wrapper_patches.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    cmake -S shims/clap_wrapper -B build/wrappers/clap-wrapper -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/wrappers/clap-wrapper --target blood_all_plugins
    lv2_inc="$(brew --prefix lv2 2>/dev/null)/include"
    if [[ ! -f "${lv2_inc}/lv2/core/lv2.h" ]]; then
      lv2_inc="shims/vendor/lv2/include"
    fi
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 2)"
    max_cc_jobs="$(( ncpu < 4 ? ncpu : 4 ))"
    pids=()
    while IFS=$'\t' read -r bname slug manifest dylib pfx core ui entry wasm <&3; do
      while [ "$(jobs -rp | wc -l | tr -d ' ')" -ge "$max_cc_jobs" ]; do sleep 0.1; done
      (
        build/bin/blood-dsp gen-meta --manifest "$manifest" \
          --emit-presets "output/${bname}.clap/Contents/Resources/Presets"
        codesign --force --sign - --timestamp=none "output/${bname}.clap" "output/${bname}.vst3" "output/${bname}.component"
        hdr="$(pwd)/build/gen/${slug}_profile.h"
        "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
          -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${hdr}\"" -DBLOOD_RT_PREFIX="$pfx" -dynamiclib \
          -I "$lv2_inc" -I shims/include shims/lv2/lv2_adapter.c "$core" \
          -Wl,-exported_symbol,_lv2_descriptor -o "output/${bname}.lv2/${dylib}"
        codesign --force --sign - --timestamp=none "output/${bname}.lv2/${dylib}"
        if [[ "$ui" != "none" ]]; then
          key_def="-DBLOOD_UI_NO_KEY=1"
          if [[ "$ui" == "canvas_key" || "$ui" == "canvas_hw_midi" ]]; then
            key_def="-DBLOOD_UI_KEY_INPUT=1"
          fi
          "{{blood_cc}}" -O2 -Wall -Wextra -Werror -fobjc-arc \
            -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${hdr}\"" -DBLOOD_RT_PREFIX="$pfx" -DBLOOD_UI_METAL=1 "$key_def" -dynamiclib \
            -I "build/gen/assets/${slug}" -I "$lv2_inc" -I build/gen -I shims/include -I shims/ui_native -I shims/clap_entry \
            shims/lv2/lv2_ui_macos.m \
            shims/clap_entry/blood_clap_gui_macos.m shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m "$core" \
            -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -lpthread -lm \
            -Wl,-exported_symbol,_lv2ui_descriptor \
            -o "output/${bname}.lv2/${slug}_ui.dylib"
          codesign --force --sign - --timestamp=none "output/${bname}.lv2/${slug}_ui.dylib"
        fi
      ) 3<&- &
      pids+=($!)
    done 3< <(build/bin/blood-dsp examples plugins)
    fail=0
    for pid in "${pids[@]}"; do wait "$pid" || fail=1; done
    if [[ "$fail" -ne 0 ]]; then exit "$fail"; fi
    while IFS=$'\t' read -r key stem ui kind <&3; do
      if [[ "$kind" == "bundled" ]]; then BLOOD_SKIP_CORE_REBUILD=1 just _standalone "$key"; fi
    done 3< <(build/bin/blood-dsp examples keys)

# Build the native staticlib core libraries (and gain_native.h)
[group('build')]
build-core-native: _preflight _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/core
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 2)"
    default_jobs="$(if [[ -n "${CI:-}" ]]; then echo 2; else half="$(( ncpu / 2 ))"; (( half < 2 )) && half=2; (( half > 4 )) && half=4; echo "$half"; fi)"
    max_jobs="${BLOOD_BUILD_JOBS:-$default_jobs}"
    pids=()
    while IFS=$'\t' read -r bname slug manifest dylib pfx core ui entry wasm <&3; do
      while [ "$(jobs -rp | wc -l | tr -d ' ')" -ge "$max_jobs" ]; do sleep 0.2; done
      (
        if [[ "$slug" == "gain" ]]; then
          BLOOD_CC="{{blood_cc}}" blood build "$entry" --release --symbols --emit staticlib --rt-prefix "$pfx" --emit-header build/core/gain_native.h -o "$core"
        else
          BLOOD_CC="{{blood_cc}}" blood build "$entry" --release --symbols --emit staticlib --rt-prefix "$pfx" -o "$core"
        fi
      ) 3<&- &
      pids+=($!)
    done 3< <(build/bin/blood-dsp examples plugins)
    fail=0
    for pid in "${pids[@]}"; do wait "$pid" || fail=1; done
    exit "$fail"

# Build the wasm32 core libraries (and gain_wasm32.h)
[group('build')]
build-core-wasm: _preflight _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/core
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 2)"
    default_jobs="$(if [[ -n "${CI:-}" ]]; then echo 2; else half="$(( ncpu / 2 ))"; (( half < 2 )) && half=2; (( half > 4 )) && half=4; echo "$half"; fi)"
    max_jobs="${BLOOD_BUILD_JOBS:-$default_jobs}"
    pids=()
    while IFS=$'\t' read -r bname slug manifest dylib pfx core ui entry wasm <&3; do
      while [ "$(jobs -rp | wc -l | tr -d ' ')" -ge "$max_jobs" ]; do sleep 0.2; done
      (
        if [[ "$slug" == "gain" ]]; then
          BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build "$entry" --release --target wasm32-unknown --emit cdylib --rt-prefix "$pfx" --emit-header build/core/gain_wasm32.h -o "$wasm"
        else
          BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build "$entry" --release --target wasm32-unknown --emit cdylib --rt-prefix "$pfx" -o "$wasm"
        fi
      ) 3<&- &
      pids+=($!)
    done 3< <(build/bin/blood-dsp examples plugins)
    fail=0
    for pid in "${pids[@]}"; do wait "$pid" || fail=1; done
    exit "$fail"

# Build all native and wasm32 core libraries
[group('build')]
build-core: build-core-native build-core-wasm

# Build the web bundles
[group('build')]
build-web: build-core-wasm _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/gen output/wam2 output/wclap
    ncpu="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 2)"
    default_jobs="$(if [[ -n "${CI:-}" ]]; then echo 2; else half="$(( ncpu / 2 ))"; (( half < 2 )) && half=2; (( half > 4 )) && half=4; echo "$half"; fi)"
    max_jobs="${BLOOD_BUILD_JOBS:-$default_jobs}"
    pids=()
    while IFS=$'\t' read -r bname slug manifest dylib pfx core ui entry wasm <&3; do
      build/bin/blood-dsp gen-meta --manifest "$manifest" \
        --emit-c-header "build/gen/${slug}_profile.h" \
        --emit-wam2 output/wam2 --wasm "$wasm"
      while [ "$(jobs -rp | wc -l | tr -d ' ')" -ge "$max_jobs" ]; do sleep 0.2; done
      (
        BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" build/bin/blood-dsp wclap \
          --name "$bname" --slug "$slug" --manifest "$manifest" --pkg "$entry" --rt-prefix "$pfx"
      ) 3<&- &
      pids+=($!)
    done 3< <(build/bin/blood-dsp examples plugins)
    build/bin/blood-dsp examples web-json
    fail=0
    for pid in "${pids[@]}"; do wait "$pid" || fail=1; done
    exit "$fail"

# Package the plugins into installers
[group('build')]
package installer="tarball" out="output/dist": build _ensure-cli
    build/bin/blood-dsp package --installer "{{installer}}" --out-dir "{{out}}"

# Install the plugins into ~/Library/Audio/Plug-Ins/
[group('build')]
install: build
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p "$HOME/Library/Audio/Plug-Ins/CLAP" \
             "$HOME/Library/Audio/Plug-Ins/VST3" \
             "$HOME/Library/Audio/Plug-Ins/Components" \
             "$HOME/Library/Audio/Plug-Ins/LV2"
    for p in $(build/bin/blood-dsp examples bundles); do
      rm -rf "$HOME/Library/Audio/Plug-Ins/CLAP/${p}.clap" \
             "$HOME/Library/Audio/Plug-Ins/VST3/${p}.vst3" \
             "$HOME/Library/Audio/Plug-Ins/Components/${p}.component" \
             "$HOME/Library/Audio/Plug-Ins/LV2/${p}.lv2"
      cp -R "output/${p}.clap"      "$HOME/Library/Audio/Plug-Ins/CLAP/${p}.clap"
      cp -R "output/${p}.vst3"      "$HOME/Library/Audio/Plug-Ins/VST3/${p}.vst3"
      cp -R "output/${p}.component" "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"
      cp -R "output/${p}.lv2"       "$HOME/Library/Audio/Plug-Ins/LV2/${p}.lv2"
    done
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    echo "[OK] Installed the Blood DSP bundles into ~/Library/Audio/Plug-Ins/"

# Remove the plugins from ~/Library/Audio/Plug-Ins/
[group('build')]
uninstall: _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    for p in $(build/bin/blood-dsp examples bundles); do
      rm -rf "$HOME/Library/Audio/Plug-Ins/CLAP/${p}.clap" \
             "$HOME/Library/Audio/Plug-Ins/VST3/${p}.vst3" \
             "$HOME/Library/Audio/Plug-Ins/Components/${p}.component" \
             "$HOME/Library/Audio/Plug-Ins/LV2/${p}.lv2"
    done
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    echo "[OK] Removed Blood DSP bundles from ~/Library/Audio/Plug-Ins/"

# Remove build and output artifacts
[group('build')]
clean:
    rm -rf build/core build/gen build/wclap build/wrappers output

# Build only the Rack CLAP bundle
[group('build')]
rack-clap: _preflight _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/core build/gen build/wrappers output
    BLOOD_CC="{{blood_cc}}" blood build rack_entry --release --symbols --emit staticlib --rt-prefix bloodrack -o build/core/librack_core.a
    build/bin/blood-dsp gen-meta --manifest examples/rack/plugin.json --emit-c-header build/gen/rack_profile.h
    build/bin/blood-dsp embed-assets build/gen/assets/rack/blood_plugin_assets.h examples/rack/plugin.json
    bash scripts/fetch_deps.sh
    bash scripts/apply_clap_wrapper_patches.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    cmake -S shims/clap_wrapper -B build/wrappers/clap-wrapper -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/wrappers/clap-wrapper --target blood_rack_clap
    build/bin/blood-dsp gen-meta --manifest examples/rack/plugin.json --emit-presets output/Rack.clap/Contents/Resources/Presets
    codesign --force --sign - --timestamp=none output/Rack.clap

# Regenerate the Rack tables
[group('build')]
rack-tables: _ensure-cli
    build/bin/blood-dsp rack-tables

# ── run ───────────────────────────────────────────────────────────────

# Run an example's standalone: `just run vitriol`. `just examples` lists the keys
[group('run')]
run key *args: (_standalone key)
    #!/usr/bin/env bash
    set -euo pipefail
    eval "$(build/bin/blood-dsp examples standalone "{{key}}")"
    shift
    exec "$EX_BIN" "$@"

# List the example plugins
[group('run')]
examples: _ensure-cli
    @{ printf 'KEY\tBUNDLE\tUI\tTITLE\n'; build/bin/blood-dsp examples list; } | column -t -s "$(printf '\t')"

# Build what changed for the web and serve the playground
[group('run')]
web-demo port="8787": build-core-wasm
    build/bin/blood-dsp serve --port "{{port}}"

# Retake an example's README screenshot from its standalone, then its web thumbnail
[group('run')]
screenshot key: (_standalone key)
    #!/usr/bin/env bash
    set -euo pipefail
    eval "$(build/bin/blood-dsp examples standalone "{{key}}")"
    "$EX_BIN" --scale 1 ${EX_SHOT[@]+"${EX_SHOT[@]}"} --snapshot "assets/examples/{{key}}.png"
    cwebp -quiet -q 82 -resize 400 0 "assets/examples/{{key}}.png" -o "assets/examples/thumbs/{{key}}.webp"
    echo "[OK] assets/examples/{{key}}.png and thumbs/{{key}}.webp"

_widget-gallery: _ensure-cli _preflight
    BLOOD_CC="{{blood_cc}}" build/bin/blood-dsp bundle docs/widget-gallery --formats standalone --rt-prefix bloodwgal --out-dir build/widget-gallery

# Open a window with every standard widget; keys 1 to 4 change the look
[group('run')]
widget-gallery: _widget-gallery
    "{{justfile_directory()}}/build/widget-gallery/Widget Gallery_standalone"

# Retake the pictures in docs/widgets/ from the widget gallery
[group('run')]
widget-shots: _widget-gallery
    uv run --quiet scripts/docs/widget_shots.py "{{justfile_directory()}}/build/widget-gallery/Widget Gallery_standalone" docs/widgets

# Regenerate the web demo's thumbnails and WOFF2 fonts
[group('run')]
web-assets:
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p assets/examples/thumbs assets/fonts/woff2
    for f in assets/examples/*.png; do
        cwebp -quiet -q 82 -resize 400 0 "$f" -o "assets/examples/thumbs/$(basename "$f" .png).webp"
    done
    for f in assets/fonts/*.ttf; do
        case "$f" in */instrument-sans-* | */archivo-*) continue ;; esac # a plugin asset, loaded as TTF
        uvx --quiet --from fonttools --with brotli fonttools ttLib.woff2 compress -o "assets/fonts/woff2/$(basename "$f" .ttf).woff2" "$f"
    done

# ── check ─────────────────────────────────────────────────────────────

# Type-check the workspace
[group('check')]
check: _preflight
    BLOOD_CC="{{blood_cc}}" blood check

# Run the RT safety linter
[group('check')]
lint: _ensure-cli
    build/bin/blood-dsp lint-rt

# Check that the example registry agrees with the workspace, manifests, screenshots and README
[group('check')]
examples-check: _ensure-cli
    build/bin/blood-dsp examples check

# Check that the Rack tables are up to date
[group('check')]
rack-tables-check: _ensure-cli
    build/bin/blood-dsp rack-tables --check

# ── test ──────────────────────────────────────────────────────────────

# Run the tests
[group('test')]
test: _preflight
    BLOOD_CC="{{blood_cc}}" blood test --release

# Compare identical event timelines through native DSP, the AudioWorklet and plugin hosts
[group('test')]
audio-equivalence: _ensure-cli
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" node scripts/verify/audio/run.mjs

# Check that a MIDI thru plugin (Bloodwork) passes every message unchanged: C ABI, CLAP, VST3, web
[group('test')]
midi-thru: _ensure-cli
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" scripts/verify/midi/run.sh

# Prepare the shared libraries used by the portfolio benchmark on macOS
[group('test')]
bench-cores: _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/core
    while IFS=$'\t' read -r name slug manifest dylib prefix core ui entry wasm <&3; do
      BLOOD_CC="{{blood_cc}}" blood build "$entry" --release --emit cdylib --rt-prefix "$prefix" -o "build/core/lib${slug}_core.dylib"
    done 3< <(build/bin/blood-dsp examples plugins)

# Run the sanitizer passes
[group('test')]
sanitizers: _preflight
    BLOOD_CC="{{blood_cc}}" blood test --asan
    BLOOD_CC="{{blood_cc}}" blood test --tsan
    BLOOD_CC="{{blood_cc}}" blood test --ubsan

# Run the fuzzer
[group('test')]
fuzz secs="5s": _preflight
    BLOOD_CC="{{blood_cc}}" blood test --fuzz {{secs}} -k r1_alias_fuzz

# ── validate ──────────────────────────────────────────────────────────

# Validate all plugin formats
[group('validate')]
validate: validate-clap validate-vst3 validate-au validate-lv2

# Validate the CLAP bundles
[group('validate')]
validate-clap: build
    for p in $(build/bin/blood-dsp examples bundles); do \
      test "$(nm -gU "output/${p}.clap/Contents/MacOS/${p}" | wc -l | tr -d ' ')" -eq 1; \
      clap-validator validate "output/${p}.clap"; \
    done

# Validate the VST3 bundles
[group('validate')]
validate-vst3: build
    #!/usr/bin/env bash
    set -euo pipefail
    bundles=()
    for p in $(build/bin/blood-dsp examples bundles); do bundles+=("output/${p}.vst3"); done
    just _pluginval "${bundles[@]}"

# pluginval mostly waits, so the bundles run side by side. Prints the log of each one that fails.
_pluginval +bundles:
    #!/usr/bin/env bash
    set -euo pipefail
    logs="$(mktemp -d)"
    export logs PLUGINVAL_BIN="{{pluginval_bin}}"
    printf '%s\0' {{bundles}} | xargs -0 -n 1 -P "${PLUGINVAL_JOBS:-6}" bash -c '
      log="$logs/$(basename "$1").log"
      if "$PLUGINVAL_BIN" --strictness-level 10 --validate-in-process "$1" >"$log" 2>&1; then
        echo "[PASS] $1"
      else
        echo "[FAIL] $1"; tail -80 "$log"; exit 1
      fi' _

# Validate the AUv2 bundles
[group('validate')]
validate-au: build
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p "$HOME/Library/Audio/Plug-Ins/Components"
    for p in $(build/bin/blood-dsp examples bundles); do
      plist="$(plutil -p "output/${p}.component/Contents/Info.plist")"
      # Newer plutil versions print booleans as true instead of 1.
      echo "$plist" | grep -qE '"sandboxSafe" => (1|true)' || { echo "ERROR: ${p} AUv2 sandboxSafe missing!" >&2; exit 1; }
      if echo "$plist" | grep -q 'resourceUsage'; then echo "ERROR: ${p} AUv2 plist contains resourceUsage!" >&2; exit 1; fi
      rm -rf "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"
      cp -R "output/${p}.component" "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"
    done
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    while IFS=$'\t' read -r ty sub manu <&3; do
      auval -v "$ty" "$sub" "$manu" -strict
    done 3< <(build/bin/blood-dsp examples au)
    bundles=()
    for p in $(build/bin/blood-dsp examples bundles); do bundles+=("$HOME/Library/Audio/Plug-Ins/Components/${p}.component"); done
    just _pluginval "${bundles[@]}"

# Validate the LV2 bundles
[group('validate')]
validate-lv2: build
    #!/usr/bin/env bash
    set -euo pipefail
    lv2_pfx="$(brew --prefix lv2)"
    while IFS=$'\t' read -r bname dylib uris <&3; do
      test "$(nm -gU "output/${bname}.lv2/${dylib}" | wc -l | tr -d ' ')" -eq 1
      sord_validate "${lv2_pfx}"/lib/lv2/*/*.ttl "output/${bname}.lv2"/*.ttl
      for u in $uris; do
        LV2_PATH="${lv2_pfx}/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/${bname}.lv2/" -Ewarn "$u"
      done
    done 3< <(build/bin/blood-dsp examples lv2)

# ── helpers ───────────────────────────────────────────────────────────

# Builds one example's standalone. The registry says which kind: no editor, a canvas editor
# (with or without key input), or a canvas editor that talks to hardware over MIDI.
[private]
_standalone key: _preflight _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    eval "$(build/bin/blood-dsp examples standalone "{{key}}")"
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    core="build/core/lib${EX_SLUG}_core.a"
    if [[ -z "${BLOOD_SKIP_CORE_REBUILD:-}" || ! -f "$core" ]]; then
      BLOOD_CC="{{blood_cc}}" blood build "$EX_ENTRY" --release --symbols --emit staticlib --rt-prefix "$EX_PFX" -o "$core"
    fi
    if [[ "$EX_UI" == "none" ]]; then
      "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
        -DBLOOD_RT_PREFIX="$EX_PFX" \
        -DBLOOD_STANDALONE_AUDIO_IN="${EX_IN}u" -DBLOOD_STANDALONE_MAIN_IN_CH="${EX_MAIN_IN}u" \
        -DBLOOD_STANDALONE_AUDIO_OUT="${EX_OUT}u" -DBLOOD_STANDALONE_MAIN_OUT_CH="${EX_MAIN_OUT}u" \
        -I build/deps/miniaudio -I shims/include -I shims/standalone \
        shims/standalone/standalone_main.c "$core" \
        -framework CoreAudio -framework CoreFoundation -framework AudioToolbox \
        -lpthread -lm -o "$EX_BIN"
      codesign --force --sign - --timestamp=none "$EX_BIN"
      exit 0
    fi
    assets="build/gen/assets/${EX_SLUG}"
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets "${assets}/blood_plugin_assets.h" "$EX_MANIFEST"
    if [[ "$EX_UI" == "canvas_hw_midi" ]]; then
      build/bin/blood-dsp icons --manifest "$EX_MANIFEST" --header "${assets}/blood_plugin_icon.h"
      "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
        -DBLOOD_RT_PREFIX="$EX_PFX" -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
        -DBLOOD_STANDALONE_HW_MIDI=1 \
        -DBLOOD_STANDALONE_TITLE="\"${EX_TITLE}\"" \
        -I "$assets" -I build/gen -I shims/include -I shims/ui_native -I shims/midi_hw \
        shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/midi_hw/blood_midi_hw_macos.m \
        shims/standalone/blood_standalone_gui_macos.m "$core" \
        -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO \
        -framework CoreMIDI -framework CoreFoundation -framework UniformTypeIdentifiers \
        -lpthread -lm -o "$EX_BIN"
      codesign --force --sign - --timestamp=none "$EX_BIN"
      app="output/${EX_BUNDLE}.app"
      rm -rf "$app"
      build/bin/blood-dsp icons --manifest "$EX_MANIFEST" --macos-app "$app" --binary "$EX_BIN" --name "$EX_BUNDLE"
      chmod -R a+rX "$app"
      chmod 0755 "${app}/Contents/MacOS/${EX_BUNDLE}"
      codesign --force --sign - --timestamp=none "$app"
      exit 0
    fi
    key_def=""
    if [[ "$EX_UI" == "canvas_key" ]]; then key_def="-DBLOOD_UI_KEY_INPUT=1"; fi
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX="$EX_PFX" -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 $key_def \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX="${EX_INDEX}u" \
      -DBLOOD_STANDALONE_AUDIO_IN="${EX_IN}u" -DBLOOD_STANDALONE_MAIN_IN_CH="${EX_MAIN_IN}u" \
      -DBLOOD_STANDALONE_AUDIO_OUT="${EX_OUT}u" -DBLOOD_STANDALONE_MAIN_OUT_CH="${EX_MAIN_OUT}u" \
      -DBLOOD_STANDALONE_TITLE="\"${EX_TITLE}\"" \
      -I "$assets" -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native -I shims/standalone \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m "$core" \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o "$EX_BIN"
    codesign --force --sign - --timestamp=none "$EX_BIN"

# Build the pure-Blood blood-dsp CLI binary
[group('build')]
cli: _ensure-cli

[private]
_ensure-cli: _preflight
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/bin
    need_build=0
    if [[ ! -x build/bin/blood-dsp ]]; then
      need_build=1
    else
      for f in cli/blood_dsp/*.blood cli/blood_dsp/package.blood; do
        if [[ "$f" -nt build/bin/blood-dsp ]]; then need_build=1; break; fi
      done
    fi
    if [[ "$need_build" -eq 1 ]]; then
      (cd cli/blood_dsp && BLOOD_CC="{{blood_cc}}" blood build --release -o ../../build/bin/blood-dsp)
    fi

[private]
_preflight:
    @if [ ! -x "{{blood_cc}}" ]; then \
      echo "ERROR: BLOOD_CC '{{blood_cc}}' not found. Install llvm@22 or set BLOOD_CC to Clang 22 / 23.1.8+." >&2; exit 1; \
    fi
    @ver="$("{{blood_cc}}" --version | head -n1)"; \
    if echo "$ver" | grep -q "23\.1\.1"; then \
      echo "ERROR: Clang 23.1.1 has an upstream loop-vectorization miscompile with Blood." >&2; exit 1; \
    fi
