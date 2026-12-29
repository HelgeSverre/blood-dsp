#!/usr/bin/env bash
# Blood DSP — macOS AUv3 App Extension (.appex) Builder
#
# Usage:
#   bash shims/auv3/build_auv3.sh \
#     --name Awakth --slug awakth --rt-prefix bloodawkt \
#     --core build/core/libawakth_core.a --manifest examples/awakth/plugin.json \
#     [--has-canvas] [--out-dir output/auv3]
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BLOOD_CC="${BLOOD_CC:-/opt/homebrew/opt/llvm@22/bin/clang}"

NAME="Awakth"
SLUG="awakth"
PFX="bloodawkt"
CORE="$REPO_ROOT/build/core/libawakth_core.a"
MANIFEST="$REPO_ROOT/examples/awakth/plugin.json"
OUT_DIR="$REPO_ROOT/output/auv3"
HAS_CANVAS=1

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)       NAME="$2"; shift 2 ;;
    --slug)       SLUG="$2"; shift 2 ;;
    --rt-prefix)  PFX="$2"; shift 2 ;;
    --core)       CORE="$2"; shift 2 ;;
    --manifest)   MANIFEST="$2"; shift 2 ;;
    --out-dir)    OUT_DIR="$2"; shift 2 ;;
    --no-canvas)  HAS_CANVAS=0; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$REPO_ROOT/build/gen" "$OUT_DIR/${NAME}.appex/Contents/MacOS"
HDR="$REPO_ROOT/build/gen/${SLUG}_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"
python3 "$REPO_ROOT/tools/embed_fonts.py" "$REPO_ROOT/build/gen/blood_default_fonts.h"

SRCS=("$REPO_ROOT/shims/auv3/BloodAuv3AudioUnit.mm")
FLAGS=(
  -ObjC++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror
  -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\""
  -DBLOOD_RT_PREFIX="$PFX"
  -I "$REPO_ROOT/build/gen"
  -I "$REPO_ROOT/shims/include"
  -I "$REPO_ROOT/shims/ui_native"
  -I "$REPO_ROOT/shims/auv3"
)

if [[ "$HAS_CANVAS" -eq 1 ]]; then
  SRCS+=("$REPO_ROOT/shims/auv3/BloodAuv3ViewController.mm" "$REPO_ROOT/shims/ui_native/blood_ui_macos.m")
fi

# Compile as a real macOS AUv3 appex executable (entry: _NSExtensionMain from Foundation)
"$BLOOD_CC" "${FLAGS[@]}" "${SRCS[@]}" "$CORE" \
  -e _NSExtensionMain \
  -framework Foundation -framework AudioToolbox -framework AVFoundation \
  -framework CoreAudioKit -framework CoreMIDI -framework Cocoa \
  -framework CoreGraphics -framework CoreText -lc++ -lpthread -lm \
  -o "$OUT_DIR/${NAME}.appex/Contents/MacOS/${NAME}"

python3 - "$MANIFEST" "$REPO_ROOT/shims/auv3/Info.plist.in" "$OUT_DIR/${NAME}.appex/Contents/Info.plist" "$NAME" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text())
p0 = m["plugins"][0] if "plugins" in m else m
tpl = Path(sys.argv[2]).read_text()
out = (tpl
    .replace("@PLUGIN_NAME@", p0["name"])
    .replace("@PLUGIN_EXEC@", sys.argv[4])
    .replace("@BUNDLE_ID@", p0["id"])
    .replace("@VERSION@", p0.get("version", m.get("version", "0.1.0")))
    .replace("@PLUGIN_DESC@", p0.get("desc", p0["name"]))
    .replace("@AU_MANU@", p0.get("auv2_manufacturer", m.get("auv2_manufacturer", "BlDs")))
    .replace("@VENDOR@", p0.get("vendor", m.get("vendor", "Blood DSP")))
    .replace("@AU_SUBTYPE@", p0.get("auv2_subt", "Blds"))
    .replace("@AU_TYPE@", p0.get("auv2_type", "aufx")))
Path(sys.argv[3]).write_text(out)
PY

codesign --force --sign - --timestamp=none "$OUT_DIR/${NAME}.appex"
SZ="$(stat -f%z "$OUT_DIR/${NAME}.appex/Contents/MacOS/${NAME}")"
echo "[OK] AUv3 appex built: $OUT_DIR/${NAME}.appex (${SZ} bytes)"
