#!/usr/bin/env sh
# Blood DSP CLI & SDK Installer
#
# Installs the `blood-dsp` CLI + C/ObjC/JS format shims + Blood SDK packages into
# `$BLOOD_DSP_HOME` (default: ~/.blood-dsp) and places an executable `blood-dsp`
# launcher into `$BLOOD_DSP_BIN` (default: ~/.local/bin) — no git clone required.
#
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh
#   curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh -s -- --version v0.1.0
#   sh scripts/install.sh --uninstall
set -eu

REPO="${BLOOD_DSP_REPO:-HelgeSverre/blood-dsp}"
REF="${BLOOD_DSP_REF:-main}"
HOME_DIR="${BLOOD_DSP_HOME:-$HOME/.blood-dsp}"
BIN_DIR="${BLOOD_DSP_BIN:-$HOME/.local/bin}"
UNINSTALL=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --version|--ref)
      REF="$2"
      shift 2
      ;;
    --prefix|--home)
      HOME_DIR="$2"
      shift 2
      ;;
    --bin-dir)
      BIN_DIR="$2"
      shift 2
      ;;
    --repo)
      REPO="$2"
      shift 2
      ;;
    --uninstall)
      UNINSTALL=1
      shift
      ;;
    -h|--help)
      cat <<'EOF'
Blood DSP Installer

Options:
  --version <ref>   Git tag or branch to install (default: main)
  --prefix <dir>    Install directory for SDK & shims (default: ~/.blood-dsp)
  --bin-dir <dir>   Directory for the `blood-dsp` launcher (default: ~/.local/bin)
  --uninstall       Remove the installed Blood DSP SDK and launcher
EOF
      exit 0
      ;;
    *)
      printf 'ERROR: unknown option: %s\n' "$1" >&2
      exit 2
      ;;
  esac
done

if [ "$UNINSTALL" -eq 1 ]; then
  rm -rf "$HOME_DIR" "$BIN_DIR/blood-dsp"
  printf '[OK] Uninstalled Blood DSP from %s and %s/blood-dsp\n' "$HOME_DIR" "$BIN_DIR"
  exit 0
fi

for req in curl tar python3; do
  if ! command -v "$req" >/dev/null 2>&1; then
    printf 'ERROR: required tool `%s` not found in PATH.\n' "$req" >&2
    exit 1
  fi
done

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/blood-dsp-install.XXXXXX")"
cleanup() { rm -rf "$TMP_DIR"; }
trap cleanup EXIT INT TERM

ARCHIVE="$TMP_DIR/blood-dsp.tar.gz"
URL_TAG="https://github.com/${REPO}/archive/refs/tags/${REF}.tar.gz"
URL_HEAD="https://github.com/${REPO}/archive/refs/heads/${REF}.tar.gz"
URL_SHA="https://github.com/${REPO}/archive/${REF}.tar.gz"

printf '[..] Downloading Blood DSP (%s @ %s)...\n' "$REPO" "$REF"
if ! curl -fsSL "$URL_TAG" -o "$ARCHIVE" 2>/dev/null; then
  if ! curl -fsSL "$URL_HEAD" -o "$ARCHIVE" 2>/dev/null; then
    if ! curl -fsSL "$URL_SHA" -o "$ARCHIVE"; then
      printf 'ERROR: failed to download Blood DSP ref `%s` from https://github.com/%s\n' "$REF" "$REPO" >&2
      exit 1
    fi
  fi
fi

tar -xzf "$ARCHIVE" -C "$TMP_DIR"
SRC_DIR="$(find "$TMP_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
if [ -z "$SRC_DIR" ] || [ ! -f "$SRC_DIR/tools/blood_dsp_cli.py" ]; then
  printf 'ERROR: downloaded archive did not contain tools/blood_dsp_cli.py\n' >&2
  exit 1
fi

SDK_DIR="$HOME_DIR/sdk"
STAGE_DIR="$HOME_DIR/.sdk.staging.$$"
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/assets" "$BIN_DIR"

# Copy only SDK packages, CLI tools, format shims, fonts, and helper scripts
# (omits portfolio examples/, screenshots, and research docs).
cp -R "$SRC_DIR/tools" "$STAGE_DIR/tools"
cp -R "$SRC_DIR/shims" "$STAGE_DIR/shims"
cp -R "$SRC_DIR/scripts" "$STAGE_DIR/scripts"
cp -R "$SRC_DIR/packages" "$STAGE_DIR/packages"
if [ -d "$SRC_DIR/assets/fonts" ]; then
  cp -R "$SRC_DIR/assets/fonts" "$STAGE_DIR/assets/fonts"
fi
for f in workspace.blood package.lock LICENSE; do
  if [ -f "$SRC_DIR/$f" ]; then
    cp "$SRC_DIR/$f" "$STAGE_DIR/$f"
  fi
done
printf '%s\n' "$REF" > "$STAGE_DIR/.sdk-ref"
chmod +x "$STAGE_DIR/tools/blood_dsp_cli.py" "$STAGE_DIR/scripts/"*.sh 2>/dev/null || true

rm -rf "$SDK_DIR"
mv "$STAGE_DIR" "$SDK_DIR"

cat > "$BIN_DIR/blood-dsp" <<EOF
#!/usr/bin/env sh
exec python3 "\${BLOOD_DSP_HOME:-$HOME_DIR}/sdk/tools/blood_dsp_cli.py" "\$@"
EOF
chmod +x "$BIN_DIR/blood-dsp"

printf '[OK] Installed Blood DSP SDK (%s) -> %s\n' "$REF" "$SDK_DIR"
printf '[OK] Installed CLI launcher      -> %s/blood-dsp\n' "$BIN_DIR"

case ":${PATH:-}:" in
  *":$BIN_DIR:"*) ;;
  *)
    printf '\nNote: add %s to your PATH to run `blood-dsp` directly:\n' "$BIN_DIR"
    printf '  export PATH="%s:$PATH"\n' "$BIN_DIR"
    ;;
esac

printf '\nVerify your toolchain:\n  blood-dsp doctor\n'
