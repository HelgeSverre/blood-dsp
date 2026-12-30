#!/usr/bin/env bash
# Blood DSP — iOS / iPadOS AUv3 App Extension (.appex) + Container (.app) Builder
#
# Usage:
#   bash shims/auv3/build_auv3_ios.sh \
#     --name Bloody --slug bloody --pkg bloody_entry --rt-prefix bloodbdy \
#     --manifest examples/bloody/plugin.json \
#     [--core build/core_ios/libbloody_core.a] \
#     [--sdk iphoneos|iphonesimulator] \
#     [--target aarch64-apple-ios|aarch64-apple-ios-simulator] \
#     [--min-ios 17.4] [--subtype Bld3] [--no-canvas] \
#     [--out-dir output/auv3_ios]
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

NAME="Bloody"
SLUG="bloody"
PKG=""
PFX="bloodbdy"
CORE=""
MANIFEST="$REPO_ROOT/examples/bloody/plugin.json"
OUT_DIR="$REPO_ROOT/output/auv3_ios"
SDK="iphoneos"
TARGET_OVERRIDE=""
MIN_IOS="17.4"
HAS_CANVAS=1
SUBTYPE_OVERRIDE=""
REBUILD_CORE=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)         NAME="$2"; shift 2 ;;
    --slug)         SLUG="$2"; shift 2 ;;
    --pkg)          PKG="$2"; shift 2 ;;
    --rt-prefix)    PFX="$2"; shift 2 ;;
    --core)         CORE="$2"; shift 2 ;;
    --manifest)     MANIFEST="$2"; shift 2 ;;
    --out-dir)      OUT_DIR="$2"; shift 2 ;;
    --sdk)          SDK="$2"; shift 2 ;;
    --target)       TARGET_OVERRIDE="$2"; shift 2 ;;
    --min-ios)      MIN_IOS="$2"; shift 2 ;;
    --subtype)      SUBTYPE_OVERRIDE="$2"; shift 2 ;;
    --no-canvas)    HAS_CANVAS=0; shift ;;
    --rebuild-core) REBUILD_CORE=1; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

case "$SDK" in
  iphoneos)
    DEFAULT_BLOOD_TARGET="aarch64-apple-ios"
    VERSION_MIN_FLAG="-miphoneos-version-min=${MIN_IOS}"
    SUPPORTED_PLATFORM="iPhoneOS"
    DT_PLATFORM_NAME="iphoneos"
    CORE_SUFFIX="ios"
    ;;
  iphonesimulator)
    DEFAULT_BLOOD_TARGET="aarch64-apple-ios-simulator"
    VERSION_MIN_FLAG="-mios-simulator-version-min=${MIN_IOS}"
    SUPPORTED_PLATFORM="iPhoneSimulator"
    DT_PLATFORM_NAME="iphonesimulator"
    CORE_SUFFIX="iossim"
    ;;
  *)
    echo "Unsupported --sdk '$SDK' (expected iphoneos or iphonesimulator)" >&2
    exit 2
    ;;
esac

BLOOD_TARGET="${TARGET_OVERRIDE:-$DEFAULT_BLOOD_TARGET}"
# Accept shorthand 'aarch64-apple-ios-sim' and map to Blood's exact triple.
if [[ "$BLOOD_TARGET" == "aarch64-apple-ios-sim" ]]; then
  BLOOD_TARGET="aarch64-apple-ios-simulator"
fi

if [[ -z "$PKG" ]]; then
  PKG="${SLUG}_entry"
fi

if [[ -z "$CORE" ]]; then
  CORE="$REPO_ROOT/build/core_${CORE_SUFFIX}/lib${SLUG}_core.a"
fi

SDK_PATH="$(xcrun --sdk "$SDK" --show-sdk-path)"
if [[ ! -d "$SDK_PATH" ]]; then
  echo "ERROR: iOS SDK '$SDK' not found via xcrun" >&2
  exit 1
fi

GEN_DIR="$REPO_ROOT/build/gen_ios"
mkdir -p "$GEN_DIR" "$(dirname "$CORE")" "$OUT_DIR"

# Cross-compile Blood staticlib if missing or --rebuild-core requested.
if [[ ! -f "$CORE" || "$REBUILD_CORE" -eq 1 ]]; then
  echo "[BUILD] Cross-compiling Blood package '${PKG}' for ${BLOOD_TARGET} -> ${CORE}"
  BLOOD_CC="$BLOOD_CC" blood build "$PKG" --release \
    --target "$BLOOD_TARGET" \
    --emit staticlib \
    --rt-prefix "$PFX" \
    -o "$CORE"
fi

HDR="$GEN_DIR/${SLUG}_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"
python3 "$REPO_ROOT/tools/embed_assets.py" "$GEN_DIR/assets/$SLUG/blood_plugin_assets.h" "$MANIFEST"

if [[ "$HAS_CANVAS" -eq 1 ]]; then
  if [[ -f "$REPO_ROOT/build/gen/blood_default_fonts.h" ]]; then
    FONTS_INC="$REPO_ROOT/build/gen"
  else
    python3 "$REPO_ROOT/tools/embed_fonts.py" "$GEN_DIR/blood_default_fonts.h"
    FONTS_INC="$GEN_DIR"
  fi
else
  FONTS_INC="$GEN_DIR"
fi

APPEX_DIR="$OUT_DIR/${NAME}.appex"
rm -rf "$APPEX_DIR"
mkdir -p "$APPEX_DIR"

SRCS=(
  "$REPO_ROOT/shims/auv3/BloodAuv3AudioUnit.mm"
  "$REPO_ROOT/shims/auv3/BloodAuv3ViewController.mm"
)
FRAMEWORKS=(
  -framework Foundation
  -framework AudioToolbox
  -framework AVFoundation
  -framework CoreAudioKit
  -framework CoreMIDI
  -framework UIKit
)
EXTRA_DEFS=()

if [[ "$HAS_CANVAS" -eq 1 ]]; then
  SRCS+=("$REPO_ROOT/shims/auv3/BloodAuv3View_iOS.mm")
  FRAMEWORKS+=(
    -framework CoreGraphics
    -framework CoreText
    -framework QuartzCore
  )
else
  EXTRA_DEFS+=(-DBLOOD_AUV3_NO_CANVAS=1)
fi

FLAGS=(
  -std=c++17 -fobjc-arc -fapplication-extension -O2 -Wall -Wextra -Werror
  -arch arm64
  "$VERSION_MIN_FLAG"
  -isysroot "$SDK_PATH"
  -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\""
  -DBLOOD_RT_PREFIX="$PFX"
  ${EXTRA_DEFS[@]+"${EXTRA_DEFS[@]}"}
  -I "$GEN_DIR/assets/$SLUG"
  -I "$GEN_DIR"
  -I "$REPO_ROOT/shims/ui_native"
  -I "$FONTS_INC"
  -I "$REPO_ROOT/shims/include"
  -I "$REPO_ROOT/shims/auv3"
)

# Compile & link real iOS AUv3 appex executable (entry: _NSExtensionMain from Foundation)
xcrun --sdk "$SDK" clang++ "${FLAGS[@]}" "${SRCS[@]}" "$CORE" \
  -e _NSExtensionMain \
  "${FRAMEWORKS[@]}" -lpthread -lm \
  -o "$APPEX_DIR/${NAME}"

# Render iOS AUv3 .appex Info.plist
python3 - "$MANIFEST" "$REPO_ROOT/shims/auv3/Info_iOS.plist.in" "$APPEX_DIR/Info.plist" \
  "$NAME" "$SUBTYPE_OVERRIDE" "$MIN_IOS" "$SUPPORTED_PLATFORM" "$DT_PLATFORM_NAME" <<'PY'
import json, sys
from pathlib import Path
from xml.sax.saxutils import escape

m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
p0 = m["plugins"][0] if "plugins" in m else m
tpl = Path(sys.argv[2]).read_text(encoding="utf-8")
exec_name = sys.argv[4]
subt = sys.argv[5] if sys.argv[5] else p0.get("auv2_subt", "Blds")
min_ios = sys.argv[6]
supported_platform = sys.argv[7]
dt_platform = sys.argv[8]
au_type = p0.get("auv2_type", "aufx")
tag_map = {
    "aumu": "Synthesizer",
    "aufx": "Effects",
    "aumi": "MIDI Processor",
    "aumf": "Music Effect",
}
au_tag = tag_map.get(au_type, "Effects")

out = (tpl
    .replace("@PLUGIN_NAME@", escape(p0["name"]))
    .replace("@PLUGIN_EXEC@", escape(exec_name))
    .replace("@BUNDLE_ID@", escape(p0["id"]))
    .replace("@VERSION@", escape(p0.get("version", m.get("version", "0.1.0"))))
    .replace("@PLUGIN_DESC@", escape(p0.get("desc", p0["name"])))
    .replace("@AU_MANU@", escape(p0.get("auv2_manufacturer", m.get("auv2_manufacturer", "BlDs"))))
    .replace("@VENDOR@", escape(p0.get("vendor", m.get("vendor", "Blood DSP"))))
    .replace("@AU_SUBTYPE@", escape(subt))
    .replace("@AU_TYPE@", escape(au_type))
    .replace("@AU_TAG@", escape(au_tag))
    .replace("@MIN_IOS_VERSION@", escape(min_ios))
    .replace("@SUPPORTED_PLATFORM@", escape(supported_platform))
    .replace("@DT_PLATFORM_NAME@", escape(dt_platform)))
Path(sys.argv[3]).write_text(out, encoding="utf-8")
PY

plutil -lint "$APPEX_DIR/Info.plist" >/dev/null

ENT_PLIST="$GEN_DIR/auv3_ios_sandbox.entitlements"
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
plutil -lint "$ENT_PLIST" >/dev/null

codesign --force --sign - --entitlements "$ENT_PLIST" --timestamp=none "$APPEX_DIR"
SZ="$(stat -f%z "$APPEX_DIR/${NAME}")"
echo "[OK] iOS AUv3 appex built: $APPEX_DIR (${SZ} bytes, sdk=${SDK}, target=${BLOOD_TARGET})"

# Package inside an iOS/iPadOS container .app (<Name>iOSHost.app/PlugIns/<Name>.appex)
HOST_APP="$OUT_DIR/${NAME}iOSHost.app"
rm -rf "$HOST_APP"
mkdir -p "$HOST_APP/PlugIns"
cp -R "$APPEX_DIR" "$HOST_APP/PlugIns/${NAME}.appex"

HOST_META="$(python3 - "$MANIFEST" "$SUBTYPE_OVERRIDE" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
p0 = m["plugins"][0] if "plugins" in m else m
au_type = p0.get("auv2_type", "aufx")
au_subt = sys.argv[2] if sys.argv[2] else p0.get("auv2_subt", "Blds")
au_manu = p0.get("auv2_manufacturer", m.get("auv2_manufacturer", "BlDs"))
print(f"{au_type}|{au_subt}|{au_manu}")
PY
)"
IFS='|' read -r HOST_AU_TYPE HOST_AU_SUBT HOST_AU_MANU <<< "$HOST_META"

xcrun --sdk "$SDK" clang++ -std=c++17 -fobjc-arc -O2 -Wall -Wextra -Werror \
  -arch arm64 "$VERSION_MIN_FLAG" -isysroot "$SDK_PATH" \
  -DBLOOD_AUV3_HOST_NAME="\"${NAME}\"" \
  -DBLOOD_AUV3_HOST_TYPE_STR="\"${HOST_AU_TYPE}\"" \
  -DBLOOD_AUV3_HOST_SUBT_STR="\"${HOST_AU_SUBT}\"" \
  -DBLOOD_AUV3_HOST_MANU_STR="\"${HOST_AU_MANU}\"" \
  "$REPO_ROOT/shims/auv3/BloodAuv3HostApp_iOS.mm" \
  -framework UIKit -framework Foundation -framework AVFoundation \
  -framework AudioToolbox -framework CoreAudioKit \
  -o "$HOST_APP/${NAME}iOSHost"

python3 - "$MANIFEST" "$HOST_APP/Info.plist" "$NAME" "$MIN_IOS" "$SUPPORTED_PLATFORM" "$DT_PLATFORM_NAME" <<'PY'
import json, sys
from pathlib import Path
from xml.sax.saxutils import escape

m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
p0 = m["plugins"][0] if "plugins" in m else m
nm = escape(sys.argv[3])
bid = escape(p0["id"])
ver = escape(p0.get("version", m.get("version", "0.1.0")))
min_ios = escape(sys.argv[4])
supported_platform = escape(sys.argv[5])
dt_platform = escape(sys.argv[6])

Path(sys.argv[2]).write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key>
    <string>en</string>
    <key>CFBundleDisplayName</key>
    <string>{nm}</string>
    <key>CFBundleExecutable</key>
    <string>{nm}iOSHost</string>
    <key>CFBundleIdentifier</key>
    <string>{bid}</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>{nm} iOS Host</string>
    <key>CFBundlePackageType</key>
    <string>APPL</string>
    <key>CFBundleShortVersionString</key>
    <string>{ver}</string>
    <key>CFBundleSupportedPlatforms</key>
    <array>
        <string>{supported_platform}</string>
    </array>
    <key>CFBundleVersion</key>
    <string>1</string>
    <key>DTPlatformName</key>
    <string>{dt_platform}</string>
    <key>LSRequiresIPhoneOS</key>
    <true/>
    <key>MinimumOSVersion</key>
    <string>{min_ios}</string>
    <key>UIDeviceFamily</key>
    <array>
        <integer>1</integer>
        <integer>2</integer>
    </array>
    <key>UILaunchScreen</key>
    <dict/>
    <key>UIRequiredDeviceCapabilities</key>
    <array>
        <string>arm64</string>
    </array>
    <key>UISupportedInterfaceOrientations</key>
    <array>
        <string>UIInterfaceOrientationPortrait</string>
        <string>UIInterfaceOrientationLandscapeLeft</string>
        <string>UIInterfaceOrientationLandscapeRight</string>
    </array>
    <key>UISupportedInterfaceOrientations~ipad</key>
    <array>
        <string>UIInterfaceOrientationPortrait</string>
        <string>UIInterfaceOrientationPortraitUpsideDown</string>
        <string>UIInterfaceOrientationLandscapeLeft</string>
        <string>UIInterfaceOrientationLandscapeRight</string>
    </array>
</dict>
</plist>
""", encoding="utf-8")
PY

plutil -lint "$HOST_APP/Info.plist" >/dev/null
codesign --force --sign - --entitlements "$ENT_PLIST" --timestamp=none "$HOST_APP/PlugIns/${NAME}.appex"
codesign --force --sign - --entitlements "$ENT_PLIST" --timestamp=none "$HOST_APP"
echo "[OK] iOS AUv3 container host built: $HOST_APP"
