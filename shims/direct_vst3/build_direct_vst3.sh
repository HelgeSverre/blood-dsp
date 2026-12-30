#!/usr/bin/env bash
# Blood DSP — Phase-2 Zero-C++ Pure-C11 VST3 3.8.1+ Bundle Builder
#
# Packages `shims/direct_vst3/direct_vst3_shim.c` + compiled Blood staticlib
# (+ optional macOS 2x Retina `IPlugView` via `blood_clap_gui_macos.m`) into a
# standalone `.vst3` macOS bundle with standard VST3 3.7.5+ `moduleinfo.json`,
# ZERO C++ and ZERO `clap-wrapper`.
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
mkdir -p "$REPO_ROOT/build/gen" "$BUNDLE/Contents/MacOS" "$BUNDLE/Contents/Resources"
HDR="$REPO_ROOT/build/gen/${SLUG}_direct_vst3_profile.h"
python3 "$REPO_ROOT/tools/gen_plugin_meta.py" --manifest "$MANIFEST" --emit-c-header "$HDR"

VST3_EMAIL="$(python3 - "$MANIFEST" <<'PY'
import json, sys
from pathlib import Path
m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
print(m.get("email", ""))
PY
)"

if [[ "$HAS_GUI" -eq 1 ]]; then
  python3 "$REPO_ROOT/tools/embed_fonts.py" "$REPO_ROOT/build/gen/blood_default_fonts.h"
  python3 "$REPO_ROOT/tools/embed_assets.py" "$REPO_ROOT/build/gen/assets/$SLUG/blood_plugin_assets.h" "$MANIFEST"
  KEY_FLAG="-DBLOOD_UI_NO_KEY=1"
  if nm -g "$CORE" 2>/dev/null | grep -q "blood_dsp_v1_gui_key"; then
    KEY_FLAG="-DBLOOD_UI_KEY_INPUT=1"
  fi
  "$BLOOD_CC" -O2 -Wall -Wextra -Werror -fobjc-arc -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" -DBLOOD_RT_PREFIX="$PFX" \
    -DBLOOD_VST3_EMAIL="\"${VST3_EMAIL}\"" \
    -DBLOOD_DIRECT_VST3_HAS_GUI=1 -DBLOOD_UI_METAL=1 "$KEY_FLAG" \
    -I "$REPO_ROOT/build/gen/assets/$SLUG" -I "$REPO_ROOT/build/gen" -I "$REPO_ROOT/shims/include" \
    -I "$REPO_ROOT/shims/direct_vst3" -I "$REPO_ROOT/shims/ui_native" -I "$REPO_ROOT/shims/clap_entry" \
    "$REPO_ROOT/shims/direct_vst3/direct_vst3_shim.c" \
    "$REPO_ROOT/shims/clap_entry/blood_clap_gui_macos.m" \
    "$REPO_ROOT/shims/ui_native/blood_ui_macos.m" \
    "$REPO_ROOT/shims/ui_native/blood_ui_metal.m" \
    "$CORE" \
    -framework Cocoa -framework CoreGraphics -framework CoreText -framework Metal -framework QuartzCore -framework ImageIO -lpthread -lm \
    -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
else
  "$BLOOD_CC" -std=c11 -O2 -Wall -Wextra -Werror -bundle \
    -DBLOOD_PLUGIN_MANIFEST_HEADER="\"${HDR}\"" -DBLOOD_RT_PREFIX="$PFX" \
    -DBLOOD_VST3_EMAIL="\"${VST3_EMAIL}\"" \
    -I "$REPO_ROOT/shims/include" -I "$REPO_ROOT/shims/direct_vst3" \
    "$REPO_ROOT/shims/direct_vst3/direct_vst3_shim.c" "$CORE" -lpthread -lm \
    -Wl,-exported_symbol,_GetPluginFactory -Wl,-exported_symbol,_bundleEntry -Wl,-exported_symbol,_bundleExit \
    -o "$BUNDLE/Contents/MacOS/${NAME}"
fi

printf 'BNDL????' > "$BUNDLE/Contents/PkgInfo"
python3 - "$MANIFEST" "$BUNDLE/Contents/Info.plist" "$BUNDLE/Contents/Resources/moduleinfo.json" "$NAME" <<'PY'
import hashlib, json, sys
from pathlib import Path

m = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))
plist_path = Path(sys.argv[2])
modinfo_path = Path(sys.argv[3])
nm = sys.argv[4]

plugins = m["plugins"] if "plugins" in m else [m]
p0 = plugins[0]
bid = p0["id"] + ".direct.vst3"
ver = p0.get("version", m.get("version", "0.1.0"))
vendor = p0.get("vendor", m.get("vendor", "Blood DSP"))
url = p0.get("url", m.get("url", ""))
email = p0.get("email", m.get("email", ""))

plist_path.write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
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

def cid_hex(p: dict) -> str:
    raw = p.get("vst3_cid")
    if isinstance(raw, list) and len(raw) == 16:
        b = bytes(int(x) & 0xFF for x in raw)
    elif isinstance(raw, str) and len(raw.replace("-", "").replace(" ", "")) == 32:
        b = bytes.fromhex(raw.replace("-", "").replace(" ", ""))
    else:
        b = hashlib.sha256(p["id"].encode("utf-8")).digest()[:16]
    return b.hex().upper()

classes = []
for p in plugins:
    feats_raw = p.get("vst3_features", "Fx")
    sub_cats = [s.strip() for s in feats_raw.split("|") if s.strip()]
    if not sub_cats:
        sub_cats = ["Fx"]
    classes.append({
        "CID": cid_hex(p),
        "Category": "Audio Module Class",
        "Name": p["name"],
        "Vendor": p.get("vendor", vendor),
        "Version": p.get("version", ver),
        "SDKVersion": "VST 3.8.1",
        "Sub Categories": sub_cats,
        "Class Flags": 0,
        "Cardinality": 2147483647,
        "Snapshots": [],
    })

moduleinfo = {
    "Name": nm,
    "Version": ver,
    "Factory Info": {
        "Vendor": vendor,
        "URL": url,
        "E-Mail": email,
        "Flags": {
            "Unicode": True,
            "Classes Discardable": False,
            "Component Non Discardable": False,
        },
    },
    "Classes": classes,
}
rendered = json.dumps(moduleinfo, indent=2) + "\n"
# Validate round-trip JSON before writing
parsed = json.loads(rendered)
assert len(parsed["Classes"]) == len(plugins), "moduleinfo.json class count mismatch"
modinfo_path.write_text(rendered, encoding="utf-8")
PY

codesign --force --sign - --timestamp=none "$BUNDLE"
SZ="$(stat -f%z "$BUNDLE/Contents/MacOS/${NAME}")"
echo "[OK] Direct Pure-C11 VST3 built: $BUNDLE (${SZ} bytes, ZERO C++, moduleinfo.json verified)"
