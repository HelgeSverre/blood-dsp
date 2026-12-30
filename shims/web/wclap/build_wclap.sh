#!/usr/bin/env bash
# Blood DSP — Plugin-Agnostic Zero-Import WCLAP32 Builder (`--formats wclap`)
#
# Compiles `shims/clap_entry/clap_entry_shim.c` (`--target=wasm32-unknown-unknown`,
# freestanding) and links it via `BLOOD_WASM_LD=wasm_ld_wclap.sh` directly inside
# `blood build --target wasm32-unknown --emit cdylib` into a 0-import
# `.wclap.wasm`, `.wclap/module.wasm`, and `.wclap.tar.gz` — ZERO Emscripten/WASI-SDK!
#
# Usage:
#   bash shims/web/wclap/build_wclap.sh                # builds all workspace examples
#   bash shims/web/wclap/build_wclap.sh \
#     --manifest path/to/plugin.json --pkg my_entry --rt-prefix mypfx \
#     --name MyPlugin --out-dir output/wclap [--max-memory 268435456]
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
if [[ -z "${BLOOD_CC:-}" ]]; then
  if [[ -x "/opt/homebrew/opt/llvm@22/bin/clang" ]]; then
    BLOOD_CC="/opt/homebrew/opt/llvm@22/bin/clang"
  elif [[ -x "/usr/local/opt/llvm@22/bin/clang" ]]; then
    BLOOD_CC="/usr/local/opt/llvm@22/bin/clang"
  else
    BLOOD_CC="$(command -v clang-22 || command -v clang || echo clang)"
  fi
fi
WASM_LD_WRAPPER="$REPO_ROOT/shims/web/wclap/wasm_ld_wclap.sh"
chmod +x "$WASM_LD_WRAPPER"

build_one() {
  local name="$1" slug="$2" manifest="$3" pkg="$4" pfx="$5" out_dir="$6" max_mem="${7:-}"
  local work_dir="$REPO_ROOT/build/wclap/$slug"
  local gen_hdr="$work_dir/${slug}_profile.h"
  mkdir -p "$work_dir" "$out_dir/${name}.wclap"

  python3 "$REPO_ROOT/tools/gen_plugin_meta.py" \
    --manifest "$manifest" --emit-c-header "$gen_hdr"

  # 1. Compile freestanding plugin-agnostic clap_entry_shim.c to wasm32 object
  #    (also validates all wasm32 `_Static_assert` ABI offsets at compile time!)
  "$BLOOD_CC" --target=wasm32-unknown-unknown -O2 -ffreestanding -fno-builtin -std=c11 \
    -Wall -Wextra -Werror \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${gen_hdr}\"" \
    -DBLOOD_RT_PREFIX="$pfx" \
    -I "$REPO_ROOT/shims/vendor/clap/include" \
    -I "$REPO_ROOT/shims/include" \
    -I "$REPO_ROOT/shims/clap_entry" \
    -c "$REPO_ROOT/shims/clap_entry/clap_entry_shim.c" \
    -o "$work_dir/clap_shim.o"

  # 2. Link Blood wasm32 cdylib + clap_shim.o into 0-import WCLAP32 via BLOOD_WASM_LD wrapper
  BLOOD_CC="$BLOOD_CC" \
  BLOOD_WASM_LD="$WASM_LD_WRAPPER" \
  BLOOD_WCLAP_SHIM_OBJ="$work_dir/clap_shim.o" \
  BLOOD_WCLAP_MAX_MEMORY="$max_mem" \
    blood build "$pkg" --release --target wasm32-unknown --emit cdylib \
    --rt-prefix "$pfx" -o "$out_dir/${name}.wclap.wasm"

  cp "$out_dir/${name}.wclap.wasm" "$out_dir/${name}.wclap/module.wasm"
  tar -czf "$out_dir/${name}.wclap.tar.gz" -C "$out_dir" "${name}.wclap"
  local sz
  sz="$(stat -f%z "$out_dir/${name}.wclap.wasm" 2>/dev/null || stat -c%s "$out_dir/${name}.wclap.wasm")"
  echo "[OK] WCLAP32 built: $out_dir/${name}.wclap.wasm (${sz} bytes)"
}

if [[ $# -eq 0 ]]; then
  OUT_DIR="$REPO_ROOT/output/wclap"
  mkdir -p "$OUT_DIR"
  MAX_MEM="${BLOOD_WCLAP_MAX_MEMORY:-}"
  build_one "Gain"               "gain"                "$REPO_ROOT/examples/gain/plugin.json"                "gain_entry"                "bloodgain" "$OUT_DIR" "$MAX_MEM"
  build_one "Reverberb"          "reverberb"           "$REPO_ROOT/examples/reverberb/plugin.json"           "reverberb_entry"           "bloodrvrb" "$OUT_DIR" "$MAX_MEM"
  build_one "PathogenSuite"      "pathogen_suite"      "$REPO_ROOT/examples/pathogen_suite_entry/plugin.json" "pathogen_suite_entry"     "bloodptgn" "$OUT_DIR" "$MAX_MEM"
  build_one "NineOhNine"         "nineohnine"          "$REPO_ROOT/examples/nineohnine/plugin.json"          "nineohnine_entry"          "blood909"  "$OUT_DIR" "$MAX_MEM"
  build_one "SpectralAfterimage" "spectral_afterimage" "$REPO_ROOT/examples/spectral_afterimage/plugin.json" "spectral_afterimage_entry" "bloodspaf" "$OUT_DIR" "$MAX_MEM"
  build_one "Awakth"             "awakth"              "$REPO_ROOT/examples/awakth/plugin.json"              "awakth_entry"              "bloodawkt" "$OUT_DIR" "$MAX_MEM"
  build_one "JT4000Editor"       "jt4000_editor"       "$REPO_ROOT/examples/jt4000_editor/plugin.json"       "jt4000_editor_entry"       "bloodjt4k" "$OUT_DIR" "$MAX_MEM"
  build_one "Bloody"             "bloody"              "$REPO_ROOT/examples/bloody/plugin.json"              "bloody_entry"              "bloodbdy"  "$OUT_DIR" "$MAX_MEM"
  build_one "Rack"               "rack"                "$REPO_ROOT/examples/rack/plugin.json"                "rack_entry"                "bloodrack" "$OUT_DIR" "$MAX_MEM"
  exit 0
fi

NAME="" SLUG="" MANIFEST="" PKG="" PFX="" OUT_DIR="$REPO_ROOT/output/wclap" MAX_MEM=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)       NAME="$2"; shift 2 ;;
    --slug)       SLUG="$2"; shift 2 ;;
    --manifest)   MANIFEST="$2"; shift 2 ;;
    --pkg)        PKG="$2"; shift 2 ;;
    --rt-prefix)  PFX="$2"; shift 2 ;;
    --out-dir)    OUT_DIR="$2"; shift 2 ;;
    --max-memory) MAX_MEM="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done
SLUG="${SLUG:-$(echo "$NAME" | tr '[:upper:]' '[:lower:]')}"
build_one "$NAME" "$SLUG" "$MANIFEST" "$PKG" "$PFX" "$OUT_DIR" "$MAX_MEM"
