#!/usr/bin/env bash
# Blood DSP — Phase-2 Zero-C++ Direct C11 AUv2 `.component` Builder
#
# Links `shims/direct_auv2/direct_auv2_shim.c` + Blood core staticlib directly
# into a tiny (~260 KB) macOS AUv2 `.component` with zero C++ & zero clap-wrapper!
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BLOOD_CC="${BLOOD_CC:-/opt/homebrew/opt/llvm@22/bin/clang}"

NAME="GainDirect"
SLUG="gain"
PFX="bloodgain"
CORE="$REPO_ROOT/build/core/libgain_core.a"
MANIFEST="$REPO_ROOT/examples/gain/plugin.json"
SUBTYPE="GnDr"
OUT_DIR="$REPO_ROOT/output/direct"

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)      NAME="$2"; shift 2 ;;
    --slug)      SLUG="$2"; shift 2 ;;
    --rt-prefix) PFX="$2"; shift 2 ;;
    --core)      CORE="$2"; shift 2 ;;
    --manifest)  MANIFEST="$2"; shift 2 ;;
    --subtype)   SUBTYPE="$2"; shift 2 ;;
    --out-dir)   OUT_DIR="$2"; shift 2 ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$REPO_ROOT/build/gen" "$OUT_DIR/${NAME}.component/Contents/MacOS"
HDR="$REPO_ROOT/build/gen/${SLUG}_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"

"$BLOOD_CC" -std=c11 -O2 -Wall -Wextra -Werror -bundle \
  -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" \
  -DBLOOD_RT_PREFIX="$PFX" \
  -I "$REPO_ROOT/shims/include" \
  "$REPO_ROOT/shims/direct_auv2/direct_auv2_shim.c" "$CORE" \
  -Wl,-exported_symbol,_BloodDirectAuv2Factory \
  -framework AudioToolbox -framework CoreFoundation -framework CoreMIDI -lpthread -lm \
  -o "$OUT_DIR/${NAME}.component/Contents/MacOS/${NAME}"

python3 - "$MANIFEST" "$OUT_DIR/${NAME}.component/Contents/Info.plist" "$NAME" "$SUBTYPE" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text())
p0 = m["plugins"][0] if "plugins" in m else m
plist = f'''<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>{sys.argv[3]}</string>
  <key>CFBundleIdentifier</key><string>{p0["id"]}.direct</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>{p0["name"]} Direct</string>
  <key>CFBundlePackageType</key><string>BNDL</string>
  <key>CFBundleShortVersionString</key><string>{p0.get("version", m.get("version", "0.1.0"))}</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>AudioComponents</key>
  <array>
    <dict>
      <key>description</key><string>{p0.get("desc", p0["name"])}</string>
      <key>factoryFunction</key><string>BloodDirectAuv2Factory</string>
      <key>manufacturer</key><string>{p0.get("auv2_manufacturer", m.get("auv2_manufacturer", "BlDs"))}</string>
      <key>name</key><string>{p0.get("vendor", m.get("vendor", "Blood DSP"))}: {p0["name"]} Direct</string>
      <key>sandboxSafe</key><true/>
      <key>subtype</key><string>{sys.argv[4]}</string>
      <key>type</key><string>{p0.get("auv2_type", "aufx")}</string>
      <key>version</key><integer>65536</integer>
    </dict>
  </array>
</dict>
</plist>
'''
Path(sys.argv[2]).write_text(plist)
PY

codesign --force --sign - --timestamp=none "$OUT_DIR/${NAME}.component"
SZ="$(stat -f%z "$OUT_DIR/${NAME}.component/Contents/MacOS/${NAME}")"
echo "[OK] Direct C AUv2 built: $OUT_DIR/${NAME}.component (${SZ} bytes)"
