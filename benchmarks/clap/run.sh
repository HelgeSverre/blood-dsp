#!/usr/bin/env bash
# Run at the repository root on Apple Silicon. Uses an isolated build directory.
set -euo pipefail
out="$PWD/build/compare"
src="$PWD/benchmarks/clap"
cc="${BLOOD_CC:-/opt/homebrew/opt/llvm@22/bin/clang}"
cxx="$(dirname "$cc")/clang++"
mkdir -p "$out"
checkout() {
    local dir="$out/$1" url="$2" rev="$3"
    if [[ ! -d "$dir/.git" ]]; then
        git init -q "$dir"
        git -C "$dir" fetch -q --depth=1 "$url" "$rev"
        git -C "$dir" checkout -q --detach FETCH_HEAD
    fi
    [[ "$(git -C "$dir" rev-parse HEAD)" == "$rev" && -z "$(git -C "$dir" status --porcelain)" ]]
}
checkout vessel https://github.com/krismuniz/ichor.git 89e96c4fdcf975f545a9aaad8489b0321e45c1bb
checkout dpf https://github.com/DISTRHO/DPF.git b2db699be0a10fb06690313ac5e097bfb4fe5d66
checkout cplug https://github.com/Tremus/CPLUG.git b8b964b805fae6728203a05782d90bb4d39f6696

common=(-O2 -ffp-contract=off -fno-fast-math -fvisibility=hidden)
opts=("${common[@]}" -DNDEBUG)
clap=(-Ishims/vendor/clap/include)
"$cc" "${common[@]}" -c "$src/kernel.c" -o "$out/filter.o"
"$cc" "${common[@]}" "${clap[@]}" "$src/host.c" "$out/filter.o" -o "$out/host"
"$cc" "${opts[@]}" -I"$out/cplug/src" -include "$src/cplug_config.h" -dynamiclib "$out/cplug/src/cplug_clap.c" "$src/cplug.c" "$out/filter.o" -o "$out/cplug.clap"
dpf="$out/dpf/distrho"
"$cxx" "${opts[@]}" -std=c++17 -I"$dpf" -I"$src" -DDISTRHO_PLUGIN_TARGET_CLAP -dynamiclib \
    "$src/dpf.cpp" "$dpf/DistrhoPluginMain.cpp" "$out/filter.o" -o "$out/dpf.clap"

vessel="$out/vessel/vessel"
mkdir -p "$out/apps/probe"
echo '{"id":"org.example.probe","name":"Probe","vendor":"Probe","version":"1.0","kernel":"probe","kind":"effect","features":["audio-effect","stereo"]}' > "$out/apps/probe/plugin.json"
echo '{"params":[]}' > "$out/apps/probe/params.json"
node "$vessel/tools/gen.mjs" "$out/apps/probe"
"$cc" "${opts[@]}" "${clap[@]}" -I"$out/build/probe/gen" -c "$vessel/clap/plugin.c" -o "$out/plugin.o"
"$cc" "${opts[@]}" -I"$vessel/clap" -c "$src/vessel.c" -o "$out/vessel.o"
"$cxx" "${opts[@]}" "${clap[@]}" -dynamiclib "$vessel/clap/entry.cpp" "$out/plugin.o" "$out/vessel.o" "$out/filter.o" -o "$out/vessel.clap"

build/bin/blood-dsp gen-meta --manifest examples/gain/plugin.json --emit-c-header "$out/gain.h"
BLOOD_CC="$cc" blood build gain_entry --release --symbols --emit staticlib --rt-prefix bloodgain -o "$out/gain.a"
"$cc" "${opts[@]}" "${clap[@]}" -Ishims/include -DBLOOD_RT_PREFIX=bloodgain -Dblood_dsp_v1_process=probe_process \
    "-DBLOOD_PLUGIN_MANIFEST_HEADER=\"$out/gain.h\"" -dynamiclib shims/clap_entry/clap_entry_shim.c \
    "$src/blood.c" "$out/gain.a" "$out/filter.o" -o "$out/blood.clap"

cd "$out"
"$cc" --version | head -1
sysctl -n machdep.cpu.brand_string
./host ./blood.clap ./vessel.clap ./cplug.clap ./dpf.clap
