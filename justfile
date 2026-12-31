# Blood DSP
# Uses Blood 0.0.26 + Clang 22 / 23.1.8+ (avoids Clang 23.1.1 vectorization bug).

set shell := ["bash", "-euo", "pipefail", "-c"]
set positional-arguments

blood_cc      := env_var_or_default("BLOOD_CC", `if [ -x /opt/homebrew/opt/llvm@22/bin/clang ]; then echo /opt/homebrew/opt/llvm@22/bin/clang; elif [ -x /usr/local/opt/llvm@22/bin/clang ]; then echo /usr/local/opt/llvm@22/bin/clang; else command -v clang-22 || command -v clang || echo clang; fi`)
wasm_ld       := env_var_or_default("BLOOD_WASM_LD", `command -v wasm-ld || ([ -x /opt/homebrew/bin/wasm-ld ] && echo /opt/homebrew/bin/wasm-ld) || ([ -x /opt/homebrew/opt/lld/bin/wasm-ld ] && echo /opt/homebrew/opt/lld/bin/wasm-ld) || echo wasm-ld`)
lv2lint_bin   := env_var_or_default("LV2LINT", `command -v lv2lint || ([ -x "$HOME/.local/bin/lv2lint" ] && echo "$HOME/.local/bin/lv2lint") || echo lv2lint`)
pluginval_bin := env_var_or_default("PLUGINVAL", `command -v pluginval || echo /Applications/pluginval.app/Contents/MacOS/pluginval`)

bundles := "Gain Reverberb PathogenSuite NineOhNine SpectralAfterimage Awakth JT4000Editor Bloody Rack BloodSausage Post Vitriol Tourniquet Relapse Biopsy"

[private]
default:
    @just --list --unsorted

# ── build ─────────────────────────────────────────────────────────────

# Build all reference plugins
[group('build')]
build: build-core _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/wrappers build/gen
    plugin_specs=(
      "Gain:gain:examples/gain/plugin.json:gain.dylib:bloodgain:build/core/libgain_core.a"
      "Reverberb:reverberb:examples/reverberb/plugin.json:reverberb.dylib:bloodrvrb:build/core/libreverberb_core.a"
      "PathogenSuite:pathogen_suite:examples/pathogen_suite_entry/plugin.json:pathogen_suite.dylib:bloodptgn:build/core/libpathogen_suite_core.a"
      "NineOhNine:nineohnine:examples/nineohnine/plugin.json:nineohnine.dylib:blood909:build/core/libnineohnine_core.a"
      "SpectralAfterimage:spectral_afterimage:examples/spectral_afterimage/plugin.json:spectral_afterimage.dylib:bloodspaf:build/core/libspectral_afterimage_core.a"
      "Awakth:awakth:examples/awakth/plugin.json:awakth.dylib:bloodawkt:build/core/libawakth_core.a"
      "JT4000Editor:jt4000_editor:examples/jt4000_editor/plugin.json:jt4000_editor.dylib:bloodjt4k:build/core/libjt4000_editor_core.a"
      "Bloody:bloody:examples/bloody/plugin.json:bloody.dylib:bloodbdy:build/core/libbloody_core.a"
      "Rack:rack:examples/rack/plugin.json:rack.dylib:bloodrack:build/core/librack_core.a"
      "BloodSausage:blood_sausage:examples/blood_sausage/plugin.json:blood_sausage.dylib:bloodsaus:build/core/libblood_sausage_core.a"
      "Tourniquet:tourniquet:examples/tourniquet/plugin.json:tourniquet.dylib:bloodtrnq:build/core/libtourniquet_core.a"
      "Relapse:relapse:examples/relapse/plugin.json:relapse.dylib:bloodrlps:build/core/librelapse_core.a"
      "Biopsy:biopsy:examples/biopsy/plugin.json:biopsy.dylib:bloodbpsy:build/core/libbiopsy_core.a"
      "Post:post:examples/post/plugin.json:post.dylib:bloodpost:build/core/libpost_core.a"
      "Vitriol:vitriol:examples/vitriol/plugin.json:vitriol.dylib:bloodvitr:build/core/libvitriol_core.a"
    )
    for spec in "${plugin_specs[@]}"; do
      IFS=: read -r bname slug manifest dylib pfx core <<< "$spec"
      if [[ "$bname" != "Gain" ]]; then
        build/bin/blood-dsp gen-meta --manifest "$manifest" \
          --emit-c-header "build/gen/${slug}_profile.h" \
          --emit-lv2 "output/${bname}.lv2" --lv2-binary "$dylib" --lv2-ui-binary "${slug}_ui.dylib"
      else
        build/bin/blood-dsp gen-meta --manifest "$manifest" \
          --emit-c-header "build/gen/${slug}_profile.h" \
          --emit-lv2 "output/${bname}.lv2" --lv2-binary "$dylib"
      fi
      build/bin/blood-dsp embed-assets "build/gen/assets/${slug}/blood_plugin_assets.h" "$manifest"
    done
    bash scripts/fetch_deps.sh
    bash scripts/apply_clap_wrapper_patches.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    cmake -S shims/clap_wrapper -B build/wrappers/clap-wrapper -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/wrappers/clap-wrapper --target blood_all_plugins
    for spec in "${plugin_specs[@]}"; do
      IFS=: read -r bname slug manifest dylib pfx core <<< "$spec"
      build/bin/blood-dsp gen-meta --manifest "$manifest" \
        --emit-presets "output/${bname}.clap/Contents/Resources/Presets"
    done
    for p in {{bundles}}; do
      codesign --force --sign - --timestamp=none "output/${p}.clap" "output/${p}.vst3" "output/${p}.component"
    done
    lv2_inc="$(brew --prefix lv2 2>/dev/null)/include"
    if [[ ! -f "${lv2_inc}/lv2/core/lv2.h" ]]; then
      lv2_inc="shims/vendor/lv2/include"
    fi
    for spec in "${plugin_specs[@]}"; do
      IFS=: read -r bname slug manifest dylib pfx core <<< "$spec"
      hdr="$(pwd)/build/gen/${slug}_profile.h"
      "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror \
        -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${hdr}\"" -DBLOOD_RT_PREFIX="$pfx" -dynamiclib \
        -I "$lv2_inc" -I shims/include shims/lv2/lv2_adapter.c "$core" \
        -Wl,-exported_symbol,_lv2_descriptor -o "output/${bname}.lv2/${dylib}"
      codesign --force --sign - --timestamp=none "output/${bname}.lv2/${dylib}"
      if [[ "$bname" != "Gain" ]]; then
        key_def="-DBLOOD_UI_NO_KEY=1"
        if [[ "$bname" == "Bloody" || "$bname" == "JT4000Editor" || "$bname" == "Rack" || "$bname" == "Post" || "$bname" == "Vitriol" || "$bname" == "Tourniquet" || "$bname" == "Relapse" || "$bname" == "Biopsy" ]]; then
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
    done
    just _standalone-gain _standalone-reverberb _standalone-nineohnine _standalone-pathogen-fx _standalone-pathogen-arp _standalone-spectral _standalone-awakth _standalone-jt4000 _standalone-bloody _standalone-rack _standalone-blood-sausage _standalone-post _standalone-vitriol _standalone-tourniquet _standalone-relapse _standalone-biopsy

# Build the core libraries
[group('build')]
build-core: _preflight
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/core
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit cdylib --rt-prefix bloodgain --emit-header build/core/gain_native.h -o build/core/libgain_core.dylib
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols \
      --emit staticlib --rt-prefix bloodgain -o build/core/libgain_core.a
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build gain_entry --release \
      --target wasm32-unknown --emit cdylib --rt-prefix bloodgain --emit-header build/core/gain_wasm32.h -o build/core/gain_core.wasm
    core_specs=(
      "reverberb_entry:reverberb:bloodrvrb"
      "pathogen_suite_entry:pathogen_suite:bloodptgn"
      "nineohnine_entry:nineohnine:blood909"
      "spectral_afterimage_entry:spectral_afterimage:bloodspaf"
      "awakth_entry:awakth:bloodawkt"
      "jt4000_editor_entry:jt4000_editor:bloodjt4k"
      "bloody_entry:bloody:bloodbdy"
      "rack_entry:rack:bloodrack"
      "blood_sausage_entry:blood_sausage:bloodsaus"
      "tourniquet_entry:tourniquet:bloodtrnq"
      "relapse_entry:relapse:bloodrlps"
      "biopsy_entry:biopsy:bloodbpsy"
      "post_entry:post:bloodpost"
      "vitriol_entry:vitriol:bloodvitr"
    )
    for spec in "${core_specs[@]}"; do
      IFS=: read -r pkg name pfx <<< "$spec"
      BLOOD_CC="{{blood_cc}}" blood build "$pkg" --release --symbols --emit cdylib --rt-prefix "$pfx" -o "build/core/lib${name}_core.dylib"
      BLOOD_CC="{{blood_cc}}" blood build "$pkg" --release --symbols --emit staticlib --rt-prefix "$pfx" -o "build/core/lib${name}_core.a"
      BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" blood build "$pkg" --release --target wasm32-unknown --emit cdylib --rt-prefix "$pfx" -o "build/core/${name}_core.wasm"
    done

# Build the web bundles
[group('build')]
build-web: build-core _ensure-cli
    #!/usr/bin/env bash
    set -euo pipefail
    mkdir -p build/gen output/wam2 output/wclap
    web_specs=(
      "gain:examples/gain/plugin.json:build/core/gain_core.wasm:gain_entry:bloodgain"
      "reverberb:examples/reverberb/plugin.json:build/core/reverberb_core.wasm:reverberb_entry:bloodrvrb"
      "pathogen_suite:examples/pathogen_suite_entry/plugin.json:build/core/pathogen_suite_core.wasm:pathogen_suite_entry:bloodptgn"
      "nineohnine:examples/nineohnine/plugin.json:build/core/nineohnine_core.wasm:nineohnine_entry:blood909"
      "spectral_afterimage:examples/spectral_afterimage/plugin.json:build/core/spectral_afterimage_core.wasm:spectral_afterimage_entry:bloodspaf"
      "awakth:examples/awakth/plugin.json:build/core/awakth_core.wasm:awakth_entry:bloodawkt"
      "jt4000_editor:examples/jt4000_editor/plugin.json:build/core/jt4000_editor_core.wasm:jt4000_editor_entry:bloodjt4k"
      "bloody:examples/bloody/plugin.json:build/core/bloody_core.wasm:bloody_entry:bloodbdy"
      "rack:examples/rack/plugin.json:build/core/rack_core.wasm:rack_entry:bloodrack"
      "blood_sausage:examples/blood_sausage/plugin.json:build/core/blood_sausage_core.wasm:blood_sausage_entry:bloodsaus"
      "tourniquet:examples/tourniquet/plugin.json:build/core/tourniquet_core.wasm:tourniquet_entry:bloodtrnq"
      "relapse:examples/relapse/plugin.json:build/core/relapse_core.wasm:relapse_entry:bloodrlps"
      "biopsy:examples/biopsy/plugin.json:build/core/biopsy_core.wasm:biopsy_entry:bloodbpsy"
      "post:examples/post/plugin.json:build/core/post_core.wasm:post_entry:bloodpost"
      "vitriol:examples/vitriol/plugin.json:build/core/vitriol_core.wasm:vitriol_entry:bloodvitr"
    )
    for spec in "${web_specs[@]}"; do
      IFS=: read -r slug manifest wasm pkg pfx <<< "$spec"
      build/bin/blood-dsp gen-meta --manifest "$manifest" \
        --emit-c-header "build/gen/${slug}_profile.h" \
        --emit-wam2 output/wam2 --wasm "$wasm"
    done
    BLOOD_CC="{{blood_cc}}" BLOOD_WASM_LD="{{wasm_ld}}" build/bin/blood-dsp wclap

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
    for p in {{bundles}}; do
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
uninstall:
    #!/usr/bin/env bash
    set -euo pipefail
    for p in {{bundles}}; do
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

# ── run ───────────────────────────────────────────────────────────────

# Run Gain
[group('run')]
standalone *args: _standalone-gain
    output/blood_dsp_gain_standalone "$@"

# Run Awakth
[group('run')]
awakth *args: _standalone-awakth
    output/blood_dsp_awakth_standalone "$@"

# Run POST
[group('run')]
post *args: _standalone-post
    output/blood_dsp_post_standalone "$@"

# Run File Probe (framework probe: file input and sidechain)
[group('run')]
file-probe *args: _standalone-file-probe
    output/blood_dsp_file_probe_standalone "$@"

# Run Vitriol
[group('run')]
vitriol *args: _standalone-vitriol
    output/blood_dsp_vitriol_standalone "$@"

# Run Tourniquet
[group('run')]
tourniquet *args: _standalone-tourniquet
    output/blood_dsp_tourniquet_standalone "$@"

# Run Relapse
[group('run')]
relapse *args: _standalone-relapse
    output/blood_dsp_relapse_standalone "$@"

# Run Biopsy
[group('run')]
biopsy *args: _standalone-biopsy
    output/blood_dsp_biopsy_standalone "$@"

# Run the JT-4000 editor
[group('run')]
jt4000 *args: _standalone-jt4000
    output/blood_dsp_jt4000_editor_standalone "$@"

# Run Reverberb
[group('run')]
reverberb *args: _standalone-reverberb
    output/blood_dsp_reverberb_standalone "$@"

# Run NineOhNine
[group('run')]
nineohnine *args: _standalone-nineohnine
    output/blood_dsp_nineohnine_standalone "$@"

# Run PathogenFx
[group('run')]
pathogen-fx *args: _standalone-pathogen-fx
    output/blood_dsp_pathogen_fx_standalone "$@"

# Run PathogenArp
[group('run')]
pathogen-arp *args: _standalone-pathogen-arp
    output/blood_dsp_pathogen_arp_standalone "$@"

# Run Spectral Afterimage
[group('run')]
spectral *args: _standalone-spectral
    output/blood_dsp_spectral_afterimage_standalone "$@"

# Run Blood Sausage
[group('run')]
sausage *args: _standalone-blood-sausage
    output/blood_dsp_blood_sausage_standalone "$@"

# Run Bloody
[group('run')]
bloody *args: _standalone-bloody
    output/blood_dsp_bloody_standalone "$@"

# Run Rack
[group('run')]
rack *args: _standalone-rack
    output/blood_dsp_rack_standalone "$@"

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

# Check that the Rack tables are up to date
[group('check')]
rack-tables-check: _ensure-cli
    build/bin/blood-dsp rack-tables --check

# Serve the web playground
[group('run')]
web-demo port="8787": _ensure-cli
    build/bin/blood-dsp serve --port "{{port}}"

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

# ── test ──────────────────────────────────────────────────────────────

# Run the tests
[group('test')]
test: _preflight
    BLOOD_CC="{{blood_cc}}" blood test --release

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
    for p in {{bundles}}; do \
      test "$(nm -gU "output/${p}.clap/Contents/MacOS/${p}" | wc -l | tr -d ' ')" -eq 1; \
      clap-validator validate "output/${p}.clap"; \
    done

# Validate the VST3 bundles
[group('validate')]
validate-vst3: build
    for p in {{bundles}}; do \
      "{{pluginval_bin}}" --strictness-level 10 --validate-in-process "output/${p}.vst3"; \
    done

# Validate the AUv2 bundles
[group('validate')]
validate-au: build
    mkdir -p "$HOME/Library/Audio/Plug-Ins/Components"
    for p in {{bundles}}; do \
      plist="$(plutil -p "output/${p}.component/Contents/Info.plist")"; \
      echo "$plist" | grep -q '"sandboxSafe" => 1' || { echo "ERROR: ${p} AUv2 sandboxSafe missing!" >&2; exit 1; }; \
      if echo "$plist" | grep -q 'resourceUsage'; then echo "ERROR: ${p} AUv2 plist contains resourceUsage!" >&2; exit 1; fi; \
      rm -rf "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
      cp -R "output/${p}.component" "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
    done
    killall -9 AudioComponentRegistrar 2>/dev/null || true
    for au in "aufx:Gain" "aufx:Rvrb" "aufx:Pfx1" "aumi:Par1" "aumu:N9o9" "aufx:SpAf" "aumu:Awkt" "aumu:Jt4k" "aumu:Bldy" "aumu:Rack" "aufx:Saus" "aumu:Post" "aumu:Vitr" "aufx:Trnq" "aufx:Rlps" "aumf:Bpsy"; do \
      IFS=: read -r ty sub <<< "$au"; \
      auval -v "$ty" "$sub" BlDs -strict; \
    done
    for p in {{bundles}}; do \
      "{{pluginval_bin}}" --strictness-level 10 --validate-in-process "$HOME/Library/Audio/Plug-Ins/Components/${p}.component"; \
    done

# Validate the LV2 bundles
[group('validate')]
validate-lv2: build
    #!/usr/bin/env bash
    set -euo pipefail
    lv2_pfx="$(brew --prefix lv2)"
    lv2_bins=(
      "Gain:gain.dylib:blood-dsp-gain"
      "Reverberb:reverberb.dylib:blood-dsp-reverberb"
      "PathogenSuite:pathogen_suite.dylib:blood-dsp-pathogen-fx,blood-dsp-pathogen-arp"
      "NineOhNine:nineohnine.dylib:blood-dsp-nineohnine"
      "SpectralAfterimage:spectral_afterimage.dylib:blood-dsp-spectral-afterimage"
      "Awakth:awakth.dylib:blood-dsp-awakth"
      "JT4000Editor:jt4000_editor.dylib:blood-dsp-jt4000-editor"
      "Bloody:bloody.dylib:blood-dsp-bloody"
      "Rack:rack.dylib:blood-dsp-rack"
      "BloodSausage:blood_sausage.dylib:blood-dsp-blood-sausage"
      "Tourniquet:tourniquet.dylib:blood-dsp-tourniquet"
      "Relapse:relapse.dylib:blood-dsp-relapse"
      "Biopsy:biopsy.dylib:blood-dsp-biopsy"
      "Post:post.dylib:blood-dsp-post"
      "Vitriol:vitriol.dylib:blood-dsp-vitriol"
    )
    for spec in "${lv2_bins[@]}"; do
      IFS=: read -r bname dylib uris <<< "$spec"
      test "$(nm -gU "output/${bname}.lv2/${dylib}" | wc -l | tr -d ' ')" -eq 1
      sord_validate "${lv2_pfx}"/lib/lv2/*/*.ttl "output/${bname}.lv2"/*.ttl
      IFS=, read -ra ulist <<< "$uris"
      for u in "${ulist[@]}"; do
        LV2_PATH="${lv2_pfx}/lib/lv2" "{{lv2lint_bin}}" -I "$(pwd)/output/${bname}.lv2/" -Ewarn "https://helge.audio/plugins/${u}"
      done
    done

# ── helpers ───────────────────────────────────────────────────────────

[private]
_standalone-gain: _preflight
    mkdir -p build/core output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    BLOOD_CC="{{blood_cc}}" blood build gain_entry --release --symbols --emit staticlib --rt-prefix bloodgain -o build/core/libgain_core.a
    "{{blood_cc}}" -std=c11 -O2 -Wall -Wextra -Werror -Wno-deprecated-declarations \
      -DBLOOD_RT_PREFIX=bloodgain -I build/deps/miniaudio -I shims/include \
      shims/standalone/standalone_main.c build/core/libgain_core.a \
      -framework CoreAudio -framework CoreFoundation -framework AudioToolbox \
      -lpthread -lm -o output/blood_dsp_gain_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_gain_standalone

[private]
_standalone-canvas pkg slug pfx title plugin_idx="0" audio_in="0" audio_out="2": _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets "build/gen/assets/{{slug}}/blood_plugin_assets.h" "examples/{{slug}}/plugin.json"
    BLOOD_CC="{{blood_cc}}" blood build "{{pkg}}" --release --symbols --emit staticlib --rt-prefix "{{pfx}}" -o "build/core/lib{{slug}}_core.a"
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX={{pfx}} \
      -DBLOOD_UI_CANVAS=1 \
      -DBLOOD_UI_METAL=1 \
      -DBLOOD_STANDALONE_AUDIO=1 \
      -DBLOOD_STANDALONE_PLUGIN_INDEX={{plugin_idx}}u \
      -DBLOOD_STANDALONE_AUDIO_IN={{audio_in}}u \
      -DBLOOD_STANDALONE_AUDIO_OUT={{audio_out}}u \
      -DBLOOD_STANDALONE_TITLE="\"{{title}}\"" \
      -I "build/gen/assets/{{slug}}" -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m "build/core/lib{{slug}}_core.a" \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o "output/blood_dsp_{{slug}}_standalone"
    codesign --force --sign - --timestamp=none "output/blood_dsp_{{slug}}_standalone"

[private]
_standalone-awakth:
    just _standalone-canvas awakth_entry awakth bloodawkt "Awakth" 0 0 2

[private]
_standalone-post: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/post/blood_plugin_assets.h examples/post/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build post_entry --release --symbols --emit staticlib --rt-prefix bloodpost -o build/core/libpost_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodpost -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=0u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"POST Setup Utility\"" \
      -I build/gen/assets/post -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libpost_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_post_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_post_standalone

[private]
_standalone-vitriol: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/vitriol/blood_plugin_assets.h examples/vitriol/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build vitriol_entry --release --symbols --emit staticlib --rt-prefix bloodvitr -o build/core/libvitriol_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodvitr -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=0u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"Vitriol\"" \
      -I build/gen/assets/vitriol -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libvitriol_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_vitriol_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_vitriol_standalone

[private]
_standalone-tourniquet: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/tourniquet/blood_plugin_assets.h examples/tourniquet/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build tourniquet_entry --release --symbols --emit staticlib --rt-prefix bloodtrnq -o build/core/libtourniquet_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodtrnq -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=2u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"TOURNIQUET — Bus Compressor\"" \
      -I build/gen/assets/tourniquet -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libtourniquet_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_tourniquet_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_tourniquet_standalone

[private]
_standalone-relapse: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/relapse/blood_plugin_assets.h examples/relapse/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build relapse_entry --release --symbols --emit staticlib --rt-prefix bloodrlps -o build/core/librelapse_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodrlps -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=2u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"RELAPSE — Three-Head Tape Echo\"" \
      -I build/gen/assets/relapse -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/librelapse_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_relapse_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_relapse_standalone

[private]
_standalone-biopsy: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/biopsy/blood_plugin_assets.h examples/biopsy/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build biopsy_entry --release --symbols --emit staticlib --rt-prefix bloodbpsy -o build/core/libbiopsy_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodbpsy -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=2u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"BIOPSY — Sample Slicer\"" \
      -I build/gen/assets/biopsy -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libbiopsy_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_biopsy_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_biopsy_standalone
[private]
_standalone-file-probe:
    just _standalone-canvas file_probe_entry file_probe bloodfprb "File Probe" 0 4 2

[private]
_standalone-reverberb:
    just _standalone-canvas reverberb_entry reverberb bloodrvrb "Reverberb — KA-DOOOOM Plate" 0 2 2

[private]
_standalone-nineohnine:
    just _standalone-canvas nineohnine_entry nineohnine blood909 "NineOhNine — Rhythm Composer" 0 0 2

[private]
_standalone-spectral:
    just _standalone-canvas spectral_afterimage_entry spectral_afterimage bloodspaf "Spectral Afterimage" 0 2 2

[private]
_standalone-blood-sausage:
    just _standalone-canvas blood_sausage_entry blood_sausage bloodsaus "BLOOD SAUSAGE — Fattener of Last Resort" 0 2 2

[private]
_standalone-bloody: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/bloody/blood_plugin_assets.h examples/bloody/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build bloody_entry --release --symbols --emit staticlib --rt-prefix bloodbdy -o build/core/libbloody_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodbdy -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=0u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"BLOODY — Circulation Synthesizer\"" \
      -I build/gen/assets/bloody -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libbloody_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_bloody_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_bloody_standalone

[private]
_standalone-rack: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/rack/blood_plugin_assets.h examples/rack/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build rack_entry --release --symbols --emit staticlib --rt-prefix bloodrack -o build/core/librack_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodrack -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_AUDIO=1 -DBLOOD_STANDALONE_PLUGIN_INDEX=0u \
      -DBLOOD_STANDALONE_AUDIO_IN=0u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"RACK — Modular Sandbox\"" \
      -I build/gen/assets/rack -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/librack_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_rack_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_rack_standalone

[private]
_standalone-pathogen-fx: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/pathogen_suite/blood_plugin_assets.h examples/pathogen_suite_entry/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build pathogen_suite_entry --release --symbols --emit staticlib --rt-prefix bloodptgn -o build/core/libpathogen_suite_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodptgn -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_STANDALONE_AUDIO=1 \
      -DBLOOD_STANDALONE_PLUGIN_INDEX=0u -DBLOOD_STANDALONE_AUDIO_IN=4u -DBLOOD_STANDALONE_AUDIO_OUT=2u \
      -DBLOOD_STANDALONE_TITLE="\"Pathogen | FX\"" \
      -I build/gen/assets/pathogen_suite -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libpathogen_suite_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_pathogen_fx_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_pathogen_fx_standalone

[private]
_standalone-pathogen-arp: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/pathogen_suite/blood_plugin_assets.h examples/pathogen_suite_entry/plugin.json
    BLOOD_CC="{{blood_cc}}" blood build pathogen_suite_entry --release --symbols --emit staticlib --rt-prefix bloodptgn -o build/core/libpathogen_suite_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodptgn -DBLOOD_UI_CANVAS=1 -DBLOOD_UI_METAL=1 -DBLOOD_STANDALONE_AUDIO=1 \
      -DBLOOD_STANDALONE_PLUGIN_INDEX=1u -DBLOOD_STANDALONE_AUDIO_IN=0u -DBLOOD_STANDALONE_AUDIO_OUT=0u \
      -DBLOOD_STANDALONE_TITLE="\"Pathogen | ARP\"" \
      -I build/gen/assets/pathogen_suite -I build/gen -I build/deps/miniaudio -I shims/include -I shims/ui_native \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/standalone/blood_standalone_gui_macos.m build/core/libpathogen_suite_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -framework CoreAudio \
      -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation \
      -lpthread -lm -o output/blood_dsp_pathogen_arp_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_pathogen_arp_standalone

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
_standalone-jt4000: _preflight _ensure-cli
    mkdir -p build/core build/gen output
    test -d build/deps/miniaudio || bash scripts/fetch_deps.sh
    build/bin/blood-dsp embed-fonts build/gen/blood_default_fonts.h
    build/bin/blood-dsp embed-assets build/gen/assets/jt4000_editor/blood_plugin_assets.h examples/jt4000_editor/plugin.json
    build/bin/blood-dsp icons --manifest examples/jt4000_editor/plugin.json --header build/gen/assets/jt4000_editor/blood_plugin_icon.h
    BLOOD_CC="{{blood_cc}}" blood build jt4000_editor_entry --release --symbols --emit staticlib --rt-prefix bloodjt4k -o build/core/libjt4000_editor_core.a
    "{{blood_cc}}" -fobjc-arc -O2 -Wall -Wextra -Werror \
      -DBLOOD_RT_PREFIX=bloodjt4k \
      -DBLOOD_UI_CANVAS=1 \
      -DBLOOD_UI_METAL=1 \
      -DBLOOD_UI_KEY_INPUT=1 \
      -DBLOOD_STANDALONE_HW_MIDI=1 \
      -DBLOOD_STANDALONE_TITLE="\"JT-4000 MICRO — Editor & Patch Librarian\"" \
      -I build/gen/assets/jt4000_editor -I build/gen -I shims/include -I shims/ui_native -I shims/midi_hw \
      shims/ui_native/blood_ui_macos.m shims/ui_native/blood_ui_metal.m shims/midi_hw/blood_midi_hw_macos.m \
      shims/standalone/blood_standalone_gui_macos.m build/core/libjt4000_editor_core.a \
      -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO \
      -framework CoreMIDI -framework CoreFoundation -framework UniformTypeIdentifiers \
      -lpthread -lm -o output/blood_dsp_jt4000_editor_standalone
    codesign --force --sign - --timestamp=none output/blood_dsp_jt4000_editor_standalone
    rm -rf output/JT4000Editor.app
    build/bin/blood-dsp icons --manifest examples/jt4000_editor/plugin.json \
      --macos-app output/JT4000Editor.app \
      --binary output/blood_dsp_jt4000_editor_standalone \
      --name JT4000Editor
    chmod -R a+rX output/JT4000Editor.app
    chmod 0755 output/JT4000Editor.app/Contents/MacOS/JT4000Editor
    codesign --force --sign - --timestamp=none output/JT4000Editor.app

[private]
_preflight:
    @if [ ! -x "{{blood_cc}}" ]; then \
      echo "ERROR: BLOOD_CC '{{blood_cc}}' not found. Install llvm@22 or set BLOOD_CC to Clang 22 / 23.1.8+." >&2; exit 1; \
    fi
    @ver="$("{{blood_cc}}" --version | head -n1)"; \
    if echo "$ver" | grep -q "23\.1\.1"; then \
      echo "ERROR: Clang 23.1.1 has an upstream loop-vectorization miscompile with Blood 0.0.26." >&2; exit 1; \
    fi
