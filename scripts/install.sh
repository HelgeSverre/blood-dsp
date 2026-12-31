#!/usr/bin/env sh
# Blood DSP CLI & SDK Installer (100% pure-Blood CLI — zero Python required)
#
# Installs the pure-Blood `blood-dsp` CLI + C/ObjC/JS format shims + Blood SDK packages
# into `$BLOOD_DSP_HOME` (default: ~/.blood-dsp), compiles the native `blood-dsp` binary
# with Blood 0.0.26, and installs it into `$BLOOD_DSP_BIN` (default: ~/.local/bin).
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
Blood DSP Installer (pure-Blood native CLI)

Options:
  --version <ref>   Git tag or branch to install (default: main)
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
  rm -rf "$HOME_DIR" "$BIN_DIR/blood-dsp"
  printf '[OK] Uninstalled Blood DSP from %s and %s/blood-dsp\n' "$HOME_DIR" "$BIN_DIR"
  exit 0
fi

for req in curl tar git; do
  if ! command -v "$req" >/dev/null 2>&1; then
    printf 'ERROR: required tool `%s` not found in PATH.\n' "$req" >&2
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
  printf 'ERROR: `blood` (0.0.26) not found in PATH. Install Blood first: https://github.com/anomalyco/blood\n' >&2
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
if [ -z "$SRC_DIR" ] || [ ! -f "$SRC_DIR/cli/blood_dsp/package.blood" ]; then
  printf 'ERROR: downloaded archive did not contain cli/blood_dsp/package.blood\n' >&2
  exit 1
fi

SDK_DIR="$HOME_DIR/sdk"
STAGE_DIR="$HOME_DIR/.sdk.staging.$$"
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/assets" "$BIN_DIR"

# Copy only SDK packages, pure-Blood CLI source, format shims, fonts, and helper scripts
# (omits portfolio examples/, screenshots, and research docs).
cp -R "$SRC_DIR/cli" "$STAGE_DIR/cli"
cp -R "$SRC_DIR/shims" "$STAGE_DIR/shims"
cp -R "$SRC_DIR/scripts" "$STAGE_DIR/scripts"
cp -R "$SRC_DIR/packages" "$STAGE_DIR/packages"
if [ -d "$SRC_DIR/assets/fonts" ]; then
  cp -R "$SRC_DIR/assets/fonts" "$STAGE_DIR/assets/fonts"
fi
for f in package.lock LICENSE; do
  if [ -f "$SRC_DIR/$f" ]; then
    cp "$SRC_DIR/$f" "$STAGE_DIR/$f"
  fi
done
printf '%s\n' "$REF" > "$STAGE_DIR/.sdk-ref"
chmod +x "$STAGE_DIR/scripts/"*.sh 2>/dev/null || true

rm -rf "$SDK_DIR"
mv "$STAGE_DIR" "$SDK_DIR"

OUT_BIN="$SDK_DIR/bin/blood-dsp"
mkdir -p "$SDK_DIR/bin"

PREBUILT_OK=0
case "$REF" in
  v*)
    OS_TAG=""
    case "$(uname -s)" in
      Darwin) OS_TAG="macos" ;;
      Linux)  OS_TAG="linux" ;;
    esac
    ARCH_TAG=""
    case "$(uname -m)" in
      arm64|aarch64) ARCH_TAG="arm64" ;;
      x86_64|amd64)  ARCH_TAG="x86_64" ;;
    esac
    if [ -n "$OS_TAG" ] && [ -n "$ARCH_TAG" ]; then
      ASSET="blood-dsp-${OS_TAG}-${ARCH_TAG}.tar.gz"
      PRE_URL="https://github.com/${REPO}/releases/download/${REF}/${ASSET}"
      PRE_TAR="$TMP_DIR/$ASSET"
      if curl -fsSL "$PRE_URL" -o "$PRE_TAR" 2>/dev/null; then
        SUM_URL="https://github.com/${REPO}/releases/download/${REF}/SHA256SUMS.txt"
        SUM_OK=1
        if curl -fsSL "$SUM_URL" -o "$TMP_DIR/SHA256SUMS.txt" 2>/dev/null; then
          EXP="$(awk -v f="$ASSET" '$2 == f {print $1}' "$TMP_DIR/SHA256SUMS.txt")"
          if [ -n "$EXP" ]; then
            if command -v shasum >/dev/null 2>&1; then
              ACT="$(shasum -a 256 "$PRE_TAR" | awk '{print $1}')"
            elif command -v sha256sum >/dev/null 2>&1; then
              ACT="$(sha256sum "$PRE_TAR" | awk '{print $1}')"
            else
              ACT="$EXP"
            fi
            if [ "$ACT" != "$EXP" ]; then
              printf 'WARN: SHA-256 mismatch for %s; falling back to source build.\n' "$ASSET" >&2
              SUM_OK=0
            fi
          fi
        fi
        if [ "$SUM_OK" -eq 1 ] && tar -xzf "$PRE_TAR" -C "$SDK_DIR/bin" blood-dsp 2>/dev/null && [ -f "$OUT_BIN" ]; then
          chmod 0755 "$OUT_BIN"
          if "$OUT_BIN" --version >/dev/null 2>&1; then
            PREBUILT_OK=1
            printf '[OK] Downloaded prebuilt native `blood-dsp` (%s-%s)\n' "$OS_TAG" "$ARCH_TAG"
          fi
        fi
      fi
    fi
    ;;
esac

if [ "$PREBUILT_OK" -eq 0 ]; then
  printf '[..] Compiling native pure-Blood `blood-dsp` CLI...\n'
  (cd "$SDK_DIR/cli/blood_dsp" && "$BLOOD_BIN" build --release -o "$OUT_BIN")
fi
chmod 0755 "$OUT_BIN"
# Atomic replacement avoids Linux ETXTBSY when `blood-dsp update` replaces itself while running.
TMP_INSTALL="$BIN_DIR/.blood-dsp.tmp.$$"
cp "$OUT_BIN" "$TMP_INSTALL"
chmod 0755 "$TMP_INSTALL"
mv -f "$TMP_INSTALL" "$BIN_DIR/blood-dsp"

printf '[OK] Installed Blood DSP SDK (%s) -> %s\n' "$REF" "$SDK_DIR"
printf '[OK] Installed native CLI binary  -> %s/blood-dsp\n' "$BIN_DIR"

if [ "$HOME_DIR" != "$HOME/.blood-dsp" ] && [ "${BLOOD_DSP_HOME:-}" != "$HOME_DIR" ]; then
  printf '\nNote: custom SDK prefix installed; export BLOOD_DSP_HOME so `blood-dsp` finds its SDK:\n'
  printf '  export BLOOD_DSP_HOME="%s"\n' "$HOME_DIR"
fi

case ":${PATH:-}:" in
  *":$BIN_DIR:"*) ;;
  *)
    printf '\nNote: add %s to your PATH to run `blood-dsp` directly:\n' "$BIN_DIR"
    printf '  export PATH="%s:$PATH"\n' "$BIN_DIR"
    ;;
esac

printf '\nVerify your toolchain:\n  blood-dsp doctor\n'
