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
if [[ -z "${BLOOD_CC:-}" ]]; then
  if [[ -x "/opt/homebrew/opt/llvm@22/bin/clang" ]]; then
    BLOOD_CC="/opt/homebrew/opt/llvm@22/bin/clang"
  elif [[ -x "/usr/local/opt/llvm@22/bin/clang" ]]; then
    BLOOD_CC="/usr/local/opt/llvm@22/bin/clang"
  else
    BLOOD_CC="$(command -v clang-22 || command -v clang || echo clang)"
  fi
fi

NAME="Awakth"
SLUG="awakth"
PFX="bloodawkt"
CORE="$REPO_ROOT/build/core/libawakth_core.a"
MANIFEST="$REPO_ROOT/examples/awakth/plugin.json"
OUT_DIR="$REPO_ROOT/output/auv3"
HAS_CANVAS=1
SUBTYPE_OVERRIDE=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)       NAME="$2"; shift 2 ;;
    --slug)       SLUG="$2"; shift 2 ;;
    --rt-prefix)  PFX="$2"; shift 2 ;;
    --core)       CORE="$2"; shift 2 ;;
    --manifest)   MANIFEST="$2"; shift 2 ;;
    --out-dir)    OUT_DIR="$2"; shift 2 ;;
    --subtype)    SUBTYPE_OVERRIDE="$2"; shift 2 ;;
    --no-canvas)  HAS_CANVAS=0; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

mkdir -p "$REPO_ROOT/build/gen" "$OUT_DIR/${NAME}.appex/Contents/MacOS"
HDR="$REPO_ROOT/build/gen/${SLUG}_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"
python3 "$REPO_ROOT/tools/embed_fonts.py" "$REPO_ROOT/build/gen/blood_default_fonts.h"
python3 "$REPO_ROOT/tools/embed_assets.py" "$REPO_ROOT/build/gen/assets/$SLUG/blood_plugin_assets.h" "$MANIFEST"

SRCS=("$REPO_ROOT/shims/auv3/BloodAuv3AudioUnit.mm")
FLAGS=(
  -ObjC++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror
  -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\""
  -DBLOOD_RT_PREFIX="$PFX"
  -I "$REPO_ROOT/build/gen/assets/$SLUG"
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

python3 - "$MANIFEST" "$REPO_ROOT/shims/auv3/Info.plist.in" "$OUT_DIR/${NAME}.appex/Contents/Info.plist" "$NAME" "$SUBTYPE_OVERRIDE" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text())
p0 = m["plugins"][0] if "plugins" in m else m
tpl = Path(sys.argv[2]).read_text()
subt = sys.argv[5] if len(sys.argv) > 5 and sys.argv[5] else p0.get("auv2_subt", "Blds")
out = (tpl
    .replace("@PLUGIN_NAME@", p0["name"])
    .replace("@PLUGIN_EXEC@", sys.argv[4])
    .replace("@BUNDLE_ID@", p0["id"])
    .replace("@VERSION@", p0.get("version", m.get("version", "0.1.0")))
    .replace("@PLUGIN_DESC@", p0.get("desc", p0["name"]))
    .replace("@AU_MANU@", p0.get("auv2_manufacturer", m.get("auv2_manufacturer", "BlDs")))
    .replace("@VENDOR@", p0.get("vendor", m.get("vendor", "Blood DSP")))
    .replace("@AU_SUBTYPE@", subt)
    .replace("@AU_TYPE@", p0.get("auv2_type", "aufx")))
Path(sys.argv[3]).write_text(out)
PY

codesign --force --sign - --timestamp=none "$OUT_DIR/${NAME}.appex"
SZ="$(stat -f%z "$OUT_DIR/${NAME}.appex/Contents/MacOS/${NAME}")"
echo "[OK] AUv3 appex built: $OUT_DIR/${NAME}.appex (${SZ} bytes)"

# Package inside a minimal signed macOS container .app so pluginkit / AudioComponentRegistrar can host it!
HOST_APP="$OUT_DIR/${NAME}AUv3Host.app"
mkdir -p "$HOST_APP/Contents/MacOS" "$HOST_APP/Contents/PlugIns"
rm -rf "$HOST_APP/Contents/PlugIns/${NAME}.appex"
cp -R "$OUT_DIR/${NAME}.appex" "$HOST_APP/Contents/PlugIns/${NAME}.appex"

HOST_SRC="$REPO_ROOT/build/gen/${SLUG}_auv3_host.m"
cat > "$HOST_SRC" <<'OBJC'
#import <Cocoa/Cocoa.h>
int main(int argc, const char *argv[]) {
    (void)argc; (void)argv;
    @autoreleasepool {
        [NSApplication sharedApplication];
    }
    return 0;
}
OBJC
"$BLOOD_CC" -fobjc-arc -O2 -Wall -Wextra -Werror "$HOST_SRC" -framework Cocoa -o "$HOST_APP/Contents/MacOS/${NAME}AUv3Host"

python3 - "$MANIFEST" "$HOST_APP/Contents/Info.plist" "$NAME" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text())
p0 = m["plugins"][0] if "plugins" in m else m
nm = sys.argv[3]
bid = p0["id"]
ver = p0.get("version", m.get("version", "0.1.0"))
Path(sys.argv[2]).write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>en</string>
    <key>CFBundleExecutable</key><string>{nm}AUv3Host</string>
    <key>CFBundleIdentifier</key><string>{bid}</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleName</key><string>{nm} AUv3 Host</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>{ver}</string>
    <key>CFBundleVersion</key><string>1</string>
    <key>LSMinimumSystemVersion</key><string>14.4</string>
    <key>NSPrincipalClass</key><string>NSApplication</string>
</dict>
</plist>
""", encoding="utf-8")
PY

ENT_PLIST="$REPO_ROOT/build/gen/auv3_sandbox.entitlements"
cat > "$ENT_PLIST" <<'XML'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.app-sandbox</key>
    <true/>
</dict>
</plist>
XML

codesign --force --sign - --entitlements "$ENT_PLIST" --timestamp=none "$HOST_APP/Contents/PlugIns/${NAME}.appex"
codesign --force --sign - --entitlements "$ENT_PLIST" --timestamp=none "$HOST_APP"
echo "[OK] AUv3 container host built: $HOST_APP"
