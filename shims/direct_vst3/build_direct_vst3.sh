#!/usr/bin/env bash
# Blood DSP — Phase-2 Zero-C++ Pure-C11 VST3 3.8.1+ Bundle Builder
#
# Packages `shims/direct_vst3/direct_vst3_shim.c` + compiled Blood staticlib
# (+ optional macOS 2x Retina `IPlugView` via `blood_clap_gui_macos.m`) into a
# standalone `.vst3` macOS bundle with ZERO C++ and ZERO `clap-wrapper`.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BLOOD_CC="${BLOOD_CC:-/opt/homebrew/opt/llvm@22/bin/clang}"

NAME="GainDirect"
SLUG="gain"
PFX="bloodgain"
CORE="$REPO_ROOT/build/core/libgain_core.a"
MANIFEST="$REPO_ROOT/examples/gain/plugin.json"
OUT_DIR="$REPO_ROOT/output/direct"
HAS_GUI=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)      NAME="$2"; shift 2 ;;
    --slug)      SLUG="$2"; shift 2 ;;
    --rt-prefix) PFX="$2"; shift 2 ;;
    --core)      CORE="$2"; shift 2 ;;
    --manifest)  MANIFEST="$2"; shift 2 ;;
    --out-dir)   OUT_DIR="$2"; shift 2 ;;
    --has-gui)   HAS_GUI=1; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

BUNDLE="$OUT_DIR/${NAME}.vst3"
mkdir -p "$REPO_ROOT/build/gen" "$BUNDLE/Contents/MacOS"
HDR="$REPO_ROOT/build/gen/${SLUG}_direct_vst3_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"

if [[ "$HAS_GUI" -eq 1 ]]; then
  python3 "$REPO_ROOT/tools/embed_fonts.py" "$REPO_ROOT/build/gen/blood_default_fonts.h"
  "$BLOOD_CC" -O2 -Wall -Wextra -Werror -fobjc-arc -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" -DBLOOD_RT_PREFIX="$PFX" \
    -DBLOOD_DIRECT_VST3_HAS_GUI=1 \
    -I "$REPO_ROOT/build/gen" -I "$REPO_ROOT/shims/include" \
    -I "$REPO_ROOT/shims/direct_vst3" -I "$REPO_ROOT/shims/ui_native" -I "$REPO_ROOT/shims/clap_entry" \
    "$REPO_ROOT/shims/direct_vst3/direct_vst3_shim.c" \
    "$REPO_ROOT/shims/clap_entry/blood_clap_gui_macos.m" \
    "$REPO_ROOT/shims/ui_native/blood_ui_macos.m" \
    "$CORE" \
    -framework Cocoa -framework CoreGraphics -framework CoreText -lpthread -lm \
    -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
else
  "$BLOOD_CC" -std=c11 -O2 -Wall -Wextra -Werror -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" -DBLOOD_RT_PREFIX="$PFX" \
    -I "$REPO_ROOT/shims/include" -I "$REPO_ROOT/shims/direct_vst3" \
    "$REPO_ROOT/shims/direct_vst3/direct_vst3_shim.c" "$CORE" -lpthread -lm \
    -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
fi

printf 'BNDL????' > "$BUNDLE/Contents/PkgInfo"
python3 - "$MANIFEST" "$BUNDLE/Contents/Info.plist" "$NAME" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text())
p0 = m["plugins"][0] if "plugins" in m else m
nm = sys.argv[3]
bid = p0["id"] + ".direct.vst3"
ver = p0.get("version", m.get("version", "0.1.0"))
Path(sys.argv[2]).write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>en</string>
    <key>CFBundleExecutable</key><string>{nm}</string>
    <key>CFBundleIdentifier</key><string>{bid}</string>
    <key>CFBundleName</key><string>{nm}</string>
    <key>CFBundlePackageType</key><string>BNDL</string>
    <key>CFBundleShortVersionString</key><string>{ver}</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>CFBundleSignature</key><string>????</string>
</dict>
</plist>
""", encoding="utf-8")
PY

codesign --force --sign - --timestamp=none "$BUNDLE"
SZ="$(stat -f%z "$BUNDLE/Contents/MacOS/${NAME}")"
echo "[OK] Direct Pure-C11 VST3 built: $BUNDLE (${SZ} bytes, ZERO C++)"
