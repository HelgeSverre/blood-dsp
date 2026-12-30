#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CW_DIR="$ROOT/build/deps/clap-wrapper"
PATCH_DIR="$ROOT/shims/clap_wrapper/patches"
STAMP="$CW_DIR/.blood_patches_sha256"

if [ ! -d "$CW_DIR/.git" ]; then
    echo "ERROR: $CW_DIR not found. Run scripts/fetch_deps.sh first." >&2
    exit 1
fi

if command -v shasum >/dev/null 2>&1; then
    SERIES_HASH="$(cat "$PATCH_DIR"/*.patch | shasum -a 256 | awk '{print $1}')"
else
    SERIES_HASH="$(cat "$PATCH_DIR"/*.patch | sha256sum | awk '{print $1}')"
fi
if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$SERIES_HASH" ] && ! git -C "$CW_DIR" diff --quiet; then
    echo "[OK] Patch series up to date ($(ls -1 "$PATCH_DIR"/*.patch | wc -l | tr -d ' ') patches)"
    exit 0
fi

git -C "$CW_DIR" checkout -- .
for patch in "$PATCH_DIR"/*.patch; do
    name="$(basename "$patch")"
    git -C "$CW_DIR" apply "$patch"
    echo "[OK] Applied patch: $name"
done
printf '%s\n' "$SERIES_HASH" > "$STAMP"
