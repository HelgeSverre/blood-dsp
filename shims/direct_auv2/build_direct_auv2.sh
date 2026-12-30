#!/usr/bin/env bash
# Blood DSP — Phase-2 Zero-C++ Direct C11 AUv2 `.component` Builder
#
# Links `shims/direct_auv2/direct_auv2_shim.c` + Blood core staticlib directly
# into a compact macOS AUv2 `.component` (`aufx`, `aumu`, `aumf`, `aumi`) with
# zero C++, zero `AudioUnitSDK`, and zero `clap-wrapper`!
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

NAME="GainDirect"
SLUG="gain"
PFX="bloodgain"
CORE="$REPO_ROOT/build/core/libgain_core.a"
MANIFEST="$REPO_ROOT/examples/gain/plugin.json"
SUBTYPE=""
AU_TYPE=""
OUT_DIR="$REPO_ROOT/output/direct"
HAS_GUI=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --name)      NAME="$2"; shift 2 ;;
    --slug)      SLUG="$2"; shift 2 ;;
    --rt-prefix) PFX="$2"; shift 2 ;;
    --core)      CORE="$2"; shift 2 ;;
    --manifest)  MANIFEST="$2"; shift 2 ;;
    --subtype)   SUBTYPE="$2"; shift 2 ;;
    --type)      AU_TYPE="$2"; shift 2 ;;
    --out-dir)   OUT_DIR="$2"; shift 2 ;;
    --has-gui)   HAS_GUI=1; shift ;;
    *) echo "Unknown arg: $1" >&2; exit 2 ;;
  esac
done

BUNDLE="$OUT_DIR/${NAME}.component"
mkdir -p "$REPO_ROOT/build/gen" "$BUNDLE/Contents/MacOS"
HDR="$REPO_ROOT/build/gen/${SLUG}_direct_auv2_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"

if [[ "$HAS_GUI" -eq 1 ]]; then
  python3 "$REPO_ROOT/tools/embed_fonts.py" "$REPO_ROOT/build/gen/blood_default_fonts.h"
  python3 "$REPO_ROOT/tools/embed_assets.py" "$REPO_ROOT/build/gen/assets/$SLUG/blood_plugin_assets.h" "$MANIFEST"
  KEY_FLAG="-DBLOOD_UI_NO_KEY=1"
  if nm -g "$CORE" 2>/dev/null | grep -q "blood_dsp_v1_gui_key"; then
    KEY_FLAG="-DBLOOD_UI_KEY_INPUT=1"
  fi
  "$BLOOD_CC" -O2 -Wall -Wextra -Werror -fobjc-arc -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" \
    -DBLOOD_RT_PREFIX="$PFX" \
    -DBLOOD_DIRECT_AUV2_HAS_GUI=1 -DBLOOD_UI_METAL=1 "$KEY_FLAG" \
    -I "$REPO_ROOT/build/gen/assets/$SLUG" -I "$REPO_ROOT/build/gen" -I "$REPO_ROOT/shims/include" \
    -I "$REPO_ROOT/shims/direct_auv2" -I "$REPO_ROOT/shims/ui_native" -I "$REPO_ROOT/shims/clap_entry" \
    "$REPO_ROOT/shims/direct_auv2/direct_auv2_shim.c" \
    "$REPO_ROOT/shims/direct_auv2/direct_auv2_ui_macos.m" \
    "$REPO_ROOT/shims/clap_entry/blood_clap_gui_macos.m" \
    "$REPO_ROOT/shims/ui_native/blood_ui_macos.m" \
    "$REPO_ROOT/shims/ui_native/blood_ui_metal.m" \
    "$CORE" \
    -Wl,-exported_symbol,_BloodDirectAuv2Factory \
    -framework AudioToolbox -framework CoreFoundation -framework CoreMIDI \
    -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -lpthread -lm \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
else
  "$BLOOD_CC" -std=c11 -O2 -Wall -Wextra -Werror -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" \
    -DBLOOD_RT_PREFIX="$PFX" \
    -I "$REPO_ROOT/shims/include" \
    "$REPO_ROOT/shims/direct_auv2/direct_auv2_shim.c" "$CORE" \
    -Wl,-exported_symbol,_BloodDirectAuv2Factory \
    -framework AudioToolbox -framework CoreFoundation -framework CoreMIDI -lpthread -lm \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
fi

python3 - "$MANIFEST" "$BUNDLE/Contents/Info.plist" "$NAME" "$SUBTYPE" "$AU_TYPE" <<'PY'
import json, sys
from pathlib import Path
from xml.sax.saxutils import escape

m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
plist_path = Path(sys.argv[2])
exec_name = sys.argv[3]
subt_override = sys.argv[4]
type_override = sys.argv[5]

plugins = m["plugins"] if "plugins" in m else [m]
p0 = plugins[0]
ver = p0.get("version", m.get("version", "0.1.0"))
default_vendor = m.get("vendor", "Blood DSP")
default_manu = m.get("auv2_manufacturer", "BlDs")

comp_dicts = []
for idx, p in enumerate(plugins):
    vendor = p.get("vendor", default_vendor)
    manu = p.get("auv2_manufacturer", default_manu)
    subt = subt_override if (subt_override and len(plugins) == 1) else p.get("auv2_subt", "GnDr")
    au_type = type_override if (type_override and len(plugins) == 1) else p.get("auv2_type", "aufx")
    desc = p.get("desc", p["name"])
    comp_name = f"{vendor}: {p['name']} Direct"
    comp_dicts.append(f"""    <dict>
      <key>description</key><string>{escape(desc)}</string>
      <key>factoryFunction</key><string>BloodDirectAuv2Factory</string>
      <key>manufacturer</key><string>{escape(manu)}</string>
      <key>name</key><string>{escape(comp_name)}</string>
      <key>sandboxSafe</key><true/>
      <key>subtype</key><string>{escape(subt)}</string>
      <key>type</key><string>{escape(au_type)}</string>
      <key>version</key><integer>65536</integer>
    </dict>""")

comps_xml = "\n".join(comp_dicts)
plist = f'''<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>CFBundleExecutable</key><string>{escape(exec_name)}</string>
  <key>CFBundleIdentifier</key><string>{escape(p0["id"])}.direct</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>{escape(p0["name"])} Direct</string>
  <key>CFBundlePackageType</key><string>BNDL</string>
  <key>CFBundleShortVersionString</key><string>{escape(ver)}</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>AudioComponents</key>
  <array>
{comps_xml}
  </array>
</dict>
</plist>
'''
plist_path.write_text(plist, encoding="utf-8")
PY

codesign --force --sign - --timestamp=none "$BUNDLE"
SZ="$(stat -f%z "$BUNDLE/Contents/MacOS/${NAME}")"
echo "[OK] Direct C AUv2 built: $BUNDLE (${SZ} bytes, ZERO C++)"
