#!/usr/bin/env sh
# Blood DSP CLI & SDK Installer (100% pure-Blood CLI — zero Python required)
#
# Installs the pure-Blood `blood-dsp` CLI + C/ObjC/JS format shims + Blood SDK packages
# into `$BLOOD_DSP_HOME` (default: ~/.blood-dsp), downloads the SDK and native CLI built
# with Blood 0.0.28, and installs it into `$BLOOD_DSP_BIN` (default: ~/.local/bin).
#
# Usage:
#   curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh
#   curl -fsSL https://raw.githubusercontent.com/HelgeSverre/blood-dsp/main/scripts/install.sh | sh -s -- --version v0.2.0
#   sh scripts/install.sh --uninstall
set -eu

REPO="${BLOOD_DSP_REPO:-HelgeSverre/blood-dsp}"
REF="${BLOOD_DSP_REF:-v0.2.0}"
HOME_DIR="${BLOOD_DSP_HOME:-$HOME/.blood-dsp}"
BIN_DIR="${BLOOD_DSP_BIN:-$HOME/.local/bin}"
UNINSTALL=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --version|--ref)
      [ "$#" -ge 2 ] || { printf 'ERROR: %s requires a value\n' "$1" >&2; exit 2; }
      REF="$2"
      shift 2
      ;;
    --prefix|--home)
      [ "$#" -ge 2 ] || { printf 'ERROR: %s requires a value\n' "$1" >&2; exit 2; }
      HOME_DIR="$2"
      shift 2
      ;;
    --bin-dir)
      [ "$#" -ge 2 ] || { printf 'ERROR: %s requires a value\n' "$1" >&2; exit 2; }
      BIN_DIR="$2"
      shift 2
      ;;
    --repo)
      [ "$#" -ge 2 ] || { printf 'ERROR: %s requires a value\n' "$1" >&2; exit 2; }
      REPO="$2"
      shift 2
      ;;
    --uninstall)
      UNINSTALL=1
      shift
      ;;
    -h|--help)
      cat <<'EOF'
Blood DSP Installer (pure-Blood native CLI)

Options:
  --version <ref>   Release tag (default: v0.2.0) or explicit development ref
  --prefix <dir>    Install directory for SDK & shims (default: ~/.blood-dsp)
  --bin-dir <dir>   Directory for the `blood-dsp` binary (default: ~/.local/bin)
  --uninstall       Remove the installed Blood DSP SDK and binary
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
  if [ -f "$HOME_DIR/sdk/.sdk-ref" ]; then rm -rf "$HOME_DIR/sdk"; fi
  rm -f "$BIN_DIR/blood-dsp"
  rmdir "$HOME_DIR" 2>/dev/null || true
  printf '[OK] Uninstalled Blood DSP from %s and %s/blood-dsp\n' "$HOME_DIR" "$BIN_DIR"
  exit 0
fi

for req in curl tar git; do
  if ! command -v "$req" >/dev/null 2>&1; then
    printf 'ERROR: required tool %s not found in PATH.\n' "$req" >&2
    exit 1
  fi
done

BLOOD_BIN=""
if command -v blood >/dev/null 2>&1; then
  BLOOD_BIN="$(command -v blood)"
elif [ -x "$HOME/.blood/bin/blood" ]; then
  BLOOD_BIN="$HOME/.blood/bin/blood"
elif [ -x "$HOME/.local/bin/blood" ]; then
  BLOOD_BIN="$HOME/.local/bin/blood"
fi
if [ -z "$BLOOD_BIN" ]; then
  printf 'ERROR: blood (0.0.28) not found in PATH. Install Blood first: https://github.com/anomalyco/blood\n' >&2
  exit 1
fi

if [ -z "${BLOOD_CC:-}" ]; then
  if [ -x /opt/homebrew/opt/llvm@22/bin/clang ]; then
    BLOOD_CC="/opt/homebrew/opt/llvm@22/bin/clang"
  elif [ -x /usr/local/opt/llvm@22/bin/clang ]; then
    BLOOD_CC="/usr/local/opt/llvm@22/bin/clang"
  elif command -v clang-22 >/dev/null 2>&1; then
    BLOOD_CC="$(command -v clang-22)"
  elif command -v clang >/dev/null 2>&1; then
    BLOOD_CC="$(command -v clang)"
  fi
  export BLOOD_CC
fi

TMP_INSTALL=""
STAGE_DIR=""
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/blood-dsp-install.XXXXXX")"
cleanup() {
  rm -f "${TMP_INSTALL:-}"
  if [ -n "${STAGE_DIR:-}" ]; then rm -rf "$STAGE_DIR"; fi
  rm -rf "$TMP_DIR"
}
trap cleanup EXIT INT TERM

fail() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }
mkdir -p "$HOME_DIR" "$BIN_DIR"
HOME_DIR="$(cd "$HOME_DIR" && pwd)"
BIN_DIR="$(cd "$BIN_DIR" && pwd)"
SDK_DIR="$HOME_DIR/sdk"
STAGE_DIR="$(mktemp -d "$HOME_DIR/.sdk.staging.XXXXXX")"
OUT_BIN="$STAGE_DIR/bin/blood-dsp"

# The release gate supplies exactly the files about to be published.
get_asset() {
  if [ -n "${BLOOD_DSP_RELEASE_DIR:-}" ]; then
    cp "$BLOOD_DSP_RELEASE_DIR/$1" "$TMP_DIR/$1"
  else
    curl -fsSL "https://github.com/$REPO/releases/download/$REF/$1" -o "$TMP_DIR/$1"
  fi
}

case "$REF" in
  v[0-9]*)
    case "$(uname -s)" in
      Darwin) os=macos ;;
      Linux) os=linux ;;
      *) fail "Unsupported OS for $REF" ;;
    esac
    case "$(uname -m)" in
      arm64|aarch64) arch=arm64 ;;
      x86_64|amd64) arch=x86_64 ;;
      *) fail "Unsupported architecture for $REF" ;;
    esac
    asset="blood-dsp-sdk-$os-$arch.tar.gz"
    get_asset SHA256SUMS.txt || fail "No checksums for $REF. Native releases start at v0.2.0."
    get_asset "$asset" || fail "Missing $asset for $REF"
    expected=$(awk -v f="$asset" '{ sub(/\r$/, ""); name=$2; sub(/^\*/, "", name); if (name == f) print $1 }' "$TMP_DIR/SHA256SUMS.txt")
    [ -n "$expected" ] || fail "Missing checksum for $asset"
    if command -v shasum >/dev/null 2>&1; then
      actual=$(shasum -a 256 "$TMP_DIR/$asset" | awk '{print $1}')
    elif command -v sha256sum >/dev/null 2>&1; then
      actual=$(sha256sum "$TMP_DIR/$asset" | awk '{print $1}')
    else
      fail 'Install shasum or sha256sum first'
    fi
    [ "$actual" = "$expected" ] || fail "Checksum mismatch for $asset"
    tar -xzf "$TMP_DIR/$asset" --strip-components=1 -C "$STAGE_DIR"
    [ "$(cat "$STAGE_DIR/.sdk-ref")" = "$REF" ] || fail "Incorrect SDK ref for $REF"
    ;;
  *)
    # Building from source requires an explicit branch or commit.
    curl -fsSL "https://github.com/$REPO/archive/$REF.tar.gz" -o "$TMP_DIR/source.tar.gz"
    tar -xzf "$TMP_DIR/source.tar.gz" -C "$TMP_DIR"
    src=$(find "$TMP_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)
    [ -f "$src/cli/blood_dsp/package.blood" ] || fail "No native CLI source for $REF"
    mkdir -p "$STAGE_DIR/assets" "$STAGE_DIR/bin"
    for f in cli shims scripts packages assets/fonts package.lock LICENSE; do
      cp -R "$src/$f" "$STAGE_DIR/$f"
    done
    printf '%s\n' "$REF" > "$STAGE_DIR/.sdk-ref"
    (cd "$STAGE_DIR/cli/blood_dsp" && "$BLOOD_BIN" build --release -o "$OUT_BIN")
    ;;
esac
[ -f "$STAGE_DIR/shims/include/blood_dsp_v1.h" ] && [ -f "$STAGE_DIR/packages/blood_dsp_core/package.blood" ] || fail 'Incomplete SDK'
chmod 0755 "$OUT_BIN"
version=$(BLOOD_DSP_SDK_ROOT="$STAGE_DIR" "$OUT_BIN" --version)
case "$REF" in
  v[0-9]*) case "$version" in
    "blood-dsp ${REF#v} (ref=$REF,"*) ;;
    *) fail "CLI version mismatch for $REF" ;;
  esac ;;
esac

# Finish verification and build before replacing a working installation.
TMP_INSTALL=$(mktemp "$BIN_DIR/.blood-dsp.XXXXXX")
cp "$OUT_BIN" "$TMP_INSTALL"
chmod 0755 "$TMP_INSTALL"
backup="$STAGE_DIR.previous"
if [ -d "$SDK_DIR" ]; then mv "$SDK_DIR" "$backup"; fi
if ! mv "$STAGE_DIR" "$SDK_DIR" || ! mv -f "$TMP_INSTALL" "$BIN_DIR/blood-dsp"; then
  if [ -d "$SDK_DIR" ]; then mv "$SDK_DIR" "$STAGE_DIR"; fi
  if [ -d "$backup" ]; then mv "$backup" "$SDK_DIR"; fi
  rm -f "$TMP_INSTALL"
  fail "Installation failed"
fi
rm -rf "$backup"

printf '[OK] Installed Blood DSP SDK (%s) -> %s\n' "$REF" "$SDK_DIR"
printf '[OK] Installed native CLI binary  -> %s/blood-dsp\n' "$BIN_DIR"

if [ "$HOME_DIR" != "$HOME/.blood-dsp" ] && [ "${BLOOD_DSP_HOME:-}" != "$HOME_DIR" ]; then
  printf '\nNote: custom SDK prefix installed; export BLOOD_DSP_HOME so blood-dsp finds its SDK:\n'
  printf '  export BLOOD_DSP_HOME="%s"\n' "$HOME_DIR"
fi

case ":${PATH:-}:" in
  *":$BIN_DIR:"*) ;;
  *)
    printf '\nNote: add %s to your PATH to run blood-dsp directly:\n' "$BIN_DIR"
    printf "  export PATH=\"%s:\$PATH\"\n" "$BIN_DIR"
    ;;
esac

printf '\nVerify your toolchain:\n  blood-dsp doctor\n'
