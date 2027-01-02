#!/usr/bin/env bash
# Reproducible pure-Blood DSP vs. JUCE / DPF / iPlug2 cross-framework benchmark suite.
# Run from the repository root on Apple Silicon macOS or Linux.
#
# Fetches pinned upstream commits into gitignored `build/compare_suite/`, builds real
# native CLAP binaries for every framework with the same Clang toolchain, verifies
# audio/numerical parity & THD, measures RT latency + OS-level malloc/free counts via
# `alloc_spy`, and records exact raw & stripped binary sizes.
#
# Usage:
#   bash benchmarks/compare/run.sh            # builds & writes build/compare_suite/results.csv
#   bash benchmarks/compare/run.sh --save     # also updates benchmarks/compare/results.csv

set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

SAVE_CSV=0
RUNS=5
WARMUP=2048
BLOCKS=65536
for arg in "$@"; do
    case "$arg" in
        --save) SAVE_CSV=1 ;;
        --quick) RUNS=2; WARMUP=512; BLOCKS=8192 ;;
        *) echo "Unknown argument: $arg" >&2; exit 1 ;;
    esac
done

OS="$(uname -s)"
OUT="$ROOT/build/compare_suite"
SRC="$ROOT/benchmarks/compare"
mkdir -p "$OUT/bin" "$OUT/juce_obj" "$OUT/iplug2_obj"

# Toolchain selection (prefer Homebrew LLVM 22 on macOS to match Blood DSP codegen)
if [[ -n "${BLOOD_CC:-}" ]]; then
    CC_BIN="$BLOOD_CC"
elif [[ -x /opt/homebrew/opt/llvm@22/bin/clang ]]; then
    CC_BIN="/opt/homebrew/opt/llvm@22/bin/clang"
elif [[ -x /usr/local/opt/llvm@22/bin/clang ]]; then
    CC_BIN="/usr/local/opt/llvm@22/bin/clang"
else
    CC_BIN="$(command -v clang-22 || command -v clang)"
fi
CXX_BIN="$(dirname "$CC_BIN")/clang++"
if [[ ! -x "$CXX_BIN" ]]; then
    CXX_BIN="$(command -v clang++-22 || command -v clang++)"
fi

# Pinned upstream commits (clean shallow checkouts into gitignored build/compare_suite/)
JUCE_URL="https://github.com/juce-framework/JUCE.git"
JUCE_REV="e929d107f59a7d14d826236bbe66fcc4ee46fdc8" # v8.0.18-security
DPF_URL="https://github.com/DISTRHO/DPF.git"
DPF_REV="b2db699be0a10fb06690313ac5e097bfb4fe5d66"
IPLUG2_URL="https://github.com/iPlug2/iPlug2.git"
IPLUG2_REV="04619fa22e87946e4a01a95dff5b0c7fb4d91f2b"
CLAP_HELPERS_URL="https://github.com/free-audio/clap-helpers.git"
CLAP_HELPERS_REV="a380c978f429103e08afc1d17e9efbf3e3c96ee2"

checkout() {
    local dir="$OUT/$1" url="$2" rev="$3"
    if [[ ! -d "$dir/.git" ]]; then
        echo "[fetch] $1 @ ${rev:0:12}"
        git init -q "$dir"
        git -C "$dir" fetch -q --depth=1 "$url" "$rev"
        git -C "$dir" checkout -q --detach FETCH_HEAD
    fi
    local head
    head="$(git -C "$dir" rev-parse HEAD)"
    if [[ "$head" != "$rev" ]]; then
        echo "ERROR: $dir is at $head, expected $rev" >&2
        exit 1
    fi
}

checkout juce "$JUCE_URL" "$JUCE_REV"
checkout dpf "$DPF_URL" "$DPF_REV"
checkout iplug2 "$IPLUG2_URL" "$IPLUG2_REV"
checkout clap-helpers "$CLAP_HELPERS_URL" "$CLAP_HELPERS_REV"

# Platform flags
SDK_FLAGS=()
SHARED_FLAGS=()
STRIP_CMD=()
SPY_EXT="so"
if [[ "$OS" == "Darwin" ]]; then
    export TOOLCHAINS="${TOOLCHAINS:-com.apple.dt.toolchain.XcodeDefault}"
    SDK_PATH="$(xcrun --show-sdk-path)"
    SDK_FLAGS=(-isysroot "$SDK_PATH")
    SHARED_FLAGS=(-dynamiclib -Wl,-dead_strip)
    STRIP_CMD=(strip -x)
    SPY_EXT="dylib"
else
    SHARED_FLAGS=(-shared -fPIC -Wl,--gc-sections)
    STRIP_CMD=(strip --strip-unneeded)
    SPY_EXT="so"
fi

COMMON_C=(-O2 -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections "${SDK_FLAGS[@]}")
COMMON_CXX=("${COMMON_C[@]}" -std=c++17)
CLAP_INC=(-I"$ROOT/shims/vendor/clap/include")

echo "=== Toolchain ==="
echo "OS:      $OS ($(uname -m))"
if [[ "$OS" == "Darwin" ]]; then
    echo "CPU:     $(sysctl -n machdep.cpu.brand_string)"
    echo "macOS:   $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
else
    echo "CPU:     $(grep -m1 'model name' /proc/cpuinfo 2>/dev/null | cut -d: -f2- | xargs || uname -m)"
fi
echo "Blood:   $(blood --version)"
echo "Clang:   $("$CC_BIN" --version | head -1)"
echo "JUCE:    $JUCE_REV (8.0.18-security)"
echo "DPF:     $DPF_REV"
echo "iPlug2:  $IPLUG2_REV"
echo ""

# 1. Build OS-level alloc_spy interposer
echo "[build] alloc_spy"
if [[ "$OS" == "Darwin" ]]; then
    TOOLCHAINS=com.apple.dt.toolchain.XcodeDefault clang -O2 -dynamiclib \
        "$SRC/alloc_spy.c" -o "$OUT/bin/liballoc_spy.dylib"
else
    "$CC_BIN" -O2 -shared -fPIC "$SRC/alloc_spy.c" -ldl -o "$OUT/bin/liballoc_spy.so"
fi

# 2. Build Host
echo "[build] host"
HOST_LIBS=(-lm -ldl -lpthread)
if [[ "$OS" == "Darwin" ]]; then HOST_LIBS=(-lm -lpthread); fi
"$CC_BIN" -O2 -DNDEBUG -std=c11 "${SDK_FLAGS[@]}" "${CLAP_INC[@]}" -I"$SRC" \
    "$SRC/host.c" "${HOST_LIBS[@]}" -o "$OUT/bin/host"

# 3. Build Blood DSP (real pure-Blood `blood build --release` + real `clap_entry_shim.c`)
echo "[build] Blood DSP (compare_bench staticlib + clap_entry_shim.c)"
BLOOD_CC="$CC_BIN" blood build compare_bench --release --symbols --emit staticlib \
    --rt-prefix bloodcmp -o "$OUT/libcompare_bench.a"
BLOOD_LINK_LIBS=(-lm -lpthread)
if [[ "$OS" != "Darwin" ]]; then BLOOD_LINK_LIBS+=(-ldl); fi
"$CC_BIN" "${COMMON_C[@]}" "${CLAP_INC[@]}" -I"$ROOT/shims/include" -I"$SRC" \
    -DBLOOD_RT_PREFIX=bloodcmp \
    "-DBLOOD_PLUGIN_MANIFEST_HEADER=\"blood_compare_profile.h\"" \
    "${SHARED_FLAGS[@]}" \
    "$ROOT/shims/clap_entry/clap_entry_shim.c" "$OUT/libcompare_bench.a" \
    "${BLOOD_LINK_LIBS[@]}" -o "$OUT/bin/blood_bench.clap"

# 4. Build JUCE 8.0.18 (`juce_core`, `juce_audio_basics`, `juce_audio_formats`, `juce_dsp`)
echo "[build] JUCE 8.0.18 modules"
JUCE_MOD="$OUT/juce/modules"
JUCE_DEFS=(
    -DJUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
    -DJUCE_STANDALONE_APPLICATION=0
    -DJUCE_DISPLAY_SPLASH_SCREEN=0
    -DJUCE_USE_FLAC=0
    -DJUCE_USE_OGGVORBIS=0
    -DJUCE_USE_MP3AUDIOFORMAT=0
    -DJUCE_USE_LAME_AUDIO_FORMAT=0
    -DJUCE_USE_COREAUDIO_AUDIO_FORMAT=0
    -DJUCE_USE_WINDOWS_MEDIA_FORMAT=0
    -DJUCE_WEB_BROWSER=0
    -DJUCE_USE_CURL=0
    -DJUCE_DSP_ENABLE_SNAP_TO_ZERO=1
)
JUCE_INC=(-I"$JUCE_MOD")
JUCE_LINK=()
if [[ "$OS" == "Darwin" ]]; then
    JUCE_EXT="mm"
    JUCE_LINK=(-framework Foundation -framework CoreFoundation -framework IOKit -framework Security -framework Accelerate -framework Cocoa)
else
    JUCE_EXT="cpp"
    JUCE_LINK=(-lpthread -ldl -lrt -lm)
fi

compile_juce_mod() {
    local mod="$1"
    local src_file="$JUCE_MOD/$mod/${mod}.${JUCE_EXT}"
    local obj_file="$OUT/juce_obj/${mod}.o"
    if [[ ! -f "$obj_file" ]]; then
        echo "  compiling $mod.${JUCE_EXT}..."
        "$CXX_BIN" "${COMMON_CXX[@]}" "${JUCE_DEFS[@]}" "${JUCE_INC[@]}" \
            -Wno-deprecated-declarations -c "$src_file" -o "$obj_file"
    fi
}
compile_juce_mod juce_core
compile_juce_mod juce_audio_basics
compile_juce_mod juce_audio_formats
compile_juce_mod juce_dsp

JUCE_OBJS=(
    "$OUT/juce_obj/juce_core.o"
    "$OUT/juce_obj/juce_audio_basics.o"
    "$OUT/juce_obj/juce_audio_formats.o"
    "$OUT/juce_obj/juce_dsp.o"
)

for wl in "eq4:0" "comp:1" "cab2048:2"; do
    name="${wl%%:*}"
    id="${wl##*:}"
    echo "[build] JUCE $name"
    "$CXX_BIN" "${COMMON_CXX[@]}" "${JUCE_DEFS[@]}" "${JUCE_INC[@]}" "${CLAP_INC[@]}" -I"$SRC" \
        -DBENCH_WORKLOAD="$id" "${SHARED_FLAGS[@]}" \
        "$SRC/juce_bench.cpp" "${JUCE_OBJS[@]}" "${JUCE_LINK[@]}" \
        -o "$OUT/bin/juce_${name}.clap"
done
echo "[build] JUCE cab2048 (NonUniform{64})"
"$CXX_BIN" "${COMMON_CXX[@]}" "${JUCE_DEFS[@]}" "${JUCE_INC[@]}" "${CLAP_INC[@]}" -I"$SRC" \
    -DBENCH_WORKLOAD=2 -DJUCE_CONV_NONUNIFORM=1 "${SHARED_FLAGS[@]}" \
    "$SRC/juce_bench.cpp" "${JUCE_OBJS[@]}" "${JUCE_LINK[@]}" \
    -o "$OUT/bin/juce_cab2048_nu64.clap"

# 5. Build DPF CLAP plugins (`eq4`, `comp`)
DPF_DIR="$OUT/dpf/distrho"
DPF_LINK=(-lm -lpthread)
if [[ "$OS" != "Darwin" ]]; then DPF_LINK+=(-ldl); fi
for wl in "eq4:0" "comp:1"; do
    name="${wl%%:*}"
    id="${wl##*:}"
    echo "[build] DPF $name"
    "$CXX_BIN" "${COMMON_CXX[@]}" -I"$DPF_DIR" -I"$SRC" \
        -DDISTRHO_PLUGIN_TARGET_CLAP -DBENCH_WORKLOAD="$id" \
        "${SHARED_FLAGS[@]}" \
        "$SRC/dpf_bench.cpp" "$DPF_DIR/DistrhoPluginMain.cpp" \
        "${DPF_LINK[@]}" -o "$OUT/bin/dpf_${name}.clap"
done

# 6. Build iPlug2 native headless CLAP plugins (`eq4`, `comp`)
echo "[build] iPlug2 core objects (headless CLAP, NO_IGRAPHICS)"
IPLUG_DIR="$OUT/iplug2/IPlug"
WDL_DIR="$OUT/iplug2/WDL"
CLAP_HELPERS_INC="$OUT/clap-helpers/include"
IPLUG_DEFS=(-DCLAP_API -DNO_IGRAPHICS -DIPLUG_DSP=1 -DIPLUG_EDITOR=0 -DNOMINMAX)
IPLUG_INC=(
    -I"$SRC"
    -I"$IPLUG_DIR"
    -I"$IPLUG_DIR/CLAP"
    -I"$IPLUG_DIR/Extras"
    -I"$WDL_DIR"
    "${CLAP_INC[@]}"
    -I"$CLAP_HELPERS_INC"
    -I"$CLAP_HELPERS_INC/clap/helpers"
)
IPLUG_EXTRA_FLAGS=(-Wno-deprecated-declarations -Wno-multichar)
IPLUG_LINK=()
if [[ "$OS" == "Darwin" ]]; then
    IPLUG_LINK=(-framework CoreFoundation -framework Foundation -framework CoreServices -framework Cocoa)
else
    IPLUG_DEFS+=(-DOS_LINUX)
    IPLUG_EXTRA_FLAGS+=(-fsigned-char -include "$IPLUG_DIR/IPlugLinuxHeaders.h")
    IPLUG_LINK=(-lpthread -ldl -lm)
fi

compile_iplug_obj() {
    local src_file="$1" obj_name="$2" lang_flag="${3:-}"
    local obj_file="$OUT/iplug2_obj/${obj_name}.o"
    if [[ ! -f "$obj_file" ]]; then
        "$CXX_BIN" "${COMMON_CXX[@]}" "${IPLUG_DEFS[@]}" "${IPLUG_INC[@]}" "${IPLUG_EXTRA_FLAGS[@]}" \
            ${lang_flag:+$lang_flag} -c "$src_file" -o "$obj_file"
    fi
}

IPLUG_CORE_OBJS=(
    "$OUT/iplug2_obj/IPlugAPIBase.o"
    "$OUT/iplug2_obj/IPlugParameter.o"
    "$OUT/iplug2_obj/IPlugPaths.o"
    "$OUT/iplug2_obj/IPlugPluginBase.o"
    "$OUT/iplug2_obj/IPlugProcessor.o"
    "$OUT/iplug2_obj/IPlugTimer.o"
)
compile_iplug_obj "$IPLUG_DIR/IPlugAPIBase.cpp" IPlugAPIBase
compile_iplug_obj "$IPLUG_DIR/IPlugParameter.cpp" IPlugParameter
compile_iplug_obj "$IPLUG_DIR/IPlugPaths.cpp" IPlugPaths
compile_iplug_obj "$IPLUG_DIR/IPlugPluginBase.cpp" IPlugPluginBase
compile_iplug_obj "$IPLUG_DIR/IPlugProcessor.cpp" IPlugProcessor
compile_iplug_obj "$IPLUG_DIR/IPlugTimer.cpp" IPlugTimer
if [[ "$OS" == "Darwin" ]]; then
    compile_iplug_obj "$IPLUG_DIR/IPlugPaths.mm" IPlugPaths_mm
    IPLUG_CORE_OBJS+=("$OUT/iplug2_obj/IPlugPaths_mm.o")
fi

# Note: IPlugCLAP.cpp includes config.h (which varies per workload), so compile it per workload.
for wl in "eq4:0" "comp:1"; do
    name="${wl%%:*}"
    id="${wl##*:}"
    echo "[build] iPlug2 $name"
    CLAP_LANG=""
    if [[ "$OS" == "Darwin" ]]; then CLAP_LANG="-x objective-c++"; fi
    "$CXX_BIN" "${COMMON_CXX[@]}" "${IPLUG_DEFS[@]}" "${IPLUG_INC[@]}" "${IPLUG_EXTRA_FLAGS[@]}" \
        -DBENCH_WORKLOAD="$id" $CLAP_LANG -c "$IPLUG_DIR/CLAP/IPlugCLAP.cpp" \
        -o "$OUT/iplug2_obj/IPlugCLAP_${name}.o"
    "$CXX_BIN" "${COMMON_CXX[@]}" "${IPLUG_DEFS[@]}" "${IPLUG_INC[@]}" "${IPLUG_EXTRA_FLAGS[@]}" \
        -DBENCH_WORKLOAD="$id" "${SHARED_FLAGS[@]}" \
        "$SRC/iplug2_bench.cpp" "$OUT/iplug2_obj/IPlugCLAP_${name}.o" \
        "${IPLUG_CORE_OBJS[@]}" "${IPLUG_LINK[@]}" \
        -o "$OUT/bin/iplug2_${name}.clap"
done

# 7. Measure exact raw and stripped binary sizes
echo ""
echo "=== Binary Sizes (raw vs stripped) ==="
SIZE_CSV="$OUT/binary_sizes.csv"
echo "binary,framework,scope,raw_bytes,stripped_bytes,raw_kb,stripped_kb" > "$SIZE_CSV"
printf "%-22s %-10s %-14s %12s %12s\n" "binary" "framework" "scope" "raw_KB" "stripped_KB"

measure_size() {
    local file="$1" fw="$2" scope="$3"
    local base raw_b strip_b raw_kb strip_kb tmp
    base="$(basename "$file")"
    tmp="$OUT/bin/${base}.stripped"
    cp "$file" "$tmp"
    "${STRIP_CMD[@]}" "$tmp"
    if [[ "$OS" == "Darwin" ]]; then
        raw_b="$(stat -f%z "$file")"
        strip_b="$(stat -f%z "$tmp")"
    else
        raw_b="$(stat -c%s "$file")"
        strip_b="$(stat -c%s "$tmp")"
    fi
    raw_kb="$(awk "BEGIN { printf \"%.1f\", $raw_b / 1024.0 }")"
    strip_kb="$(awk "BEGIN { printf \"%.1f\", $strip_b / 1024.0 }")"
    printf "%-22s %-10s %-14s %12s %12s\n" "$base" "$fw" "$scope" "$raw_kb" "$strip_kb"
    echo "$base,$fw,$scope,$raw_b,$strip_b,$raw_kb,$strip_kb" >> "$SIZE_CSV"
}

measure_size "$OUT/bin/blood_bench.clap"      "blood"     "3-plugin-suite"
measure_size "$OUT/bin/juce_eq4.clap"         "juce"      "eq4"
measure_size "$OUT/bin/juce_comp.clap"        "juce"      "comp"
measure_size "$OUT/bin/juce_cab2048.clap"     "juce"      "cab2048"
measure_size "$OUT/bin/juce_cab2048_nu64.clap" "juce_nu64" "cab2048"
measure_size "$OUT/bin/dpf_eq4.clap"          "dpf"       "eq4"
measure_size "$OUT/bin/dpf_comp.clap"         "dpf"       "comp"
measure_size "$OUT/bin/iplug2_eq4.clap"       "iplug2"    "eq4"
measure_size "$OUT/bin/iplug2_comp.clap"      "iplug2"    "comp"
echo ""

# 8. Run all 3 workloads x {64, 128} frames x 5 runs under alloc_spy
RESULTS_CSV="$OUT/results.csv"
rm -f "$RESULTS_CSV"

run_host() {
    if [[ "$OS" == "Darwin" ]]; then
        DYLD_INSERT_LIBRARIES="$OUT/bin/liballoc_spy.dylib" "$OUT/bin/host" "$@"
    else
        LD_PRELOAD="$OUT/bin/liballoc_spy.so" "$OUT/bin/host" "$@"
    fi
}

for frames in 64 128; do
    run_host --workload eq4 --frames "$frames" --runs "$RUNS" --warmup "$WARMUP" --blocks "$BLOCKS" \
        --csv "$RESULTS_CSV" \
        "blood:$OUT/bin/blood_bench.clap:com.helgesverre.blood-dsp.bench.eq4" \
        "juce:$OUT/bin/juce_eq4.clap" \
        "dpf:$OUT/bin/dpf_eq4.clap" \
        "iplug2:$OUT/bin/iplug2_eq4.clap"

    run_host --workload comp --frames "$frames" --runs "$RUNS" --warmup "$WARMUP" --blocks "$BLOCKS" \
        --csv "$RESULTS_CSV" \
        "blood:$OUT/bin/blood_bench.clap:com.helgesverre.blood-dsp.bench.comp" \
        "juce:$OUT/bin/juce_comp.clap" \
        "dpf:$OUT/bin/dpf_comp.clap" \
        "iplug2:$OUT/bin/iplug2_comp.clap"

    run_host --workload cab2048 --frames "$frames" --runs "$RUNS" --warmup "$WARMUP" --blocks "$BLOCKS" \
        --csv "$RESULTS_CSV" \
        "blood:$OUT/bin/blood_bench.clap:com.helgesverre.blood-dsp.bench.cab2048" \
        "juce:$OUT/bin/juce_cab2048.clap" \
        "juce_nu64:$OUT/bin/juce_cab2048_nu64.clap"
done

if [[ "$SAVE_CSV" -eq 1 ]]; then
    cp "$RESULTS_CSV" "$SRC/results.csv"
    echo "[saved] $SRC/results.csv"
fi
echo "[done] Raw CSV: $RESULTS_CSV | Binary sizes: $SIZE_CSV"
