#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CW_DIR="$ROOT/build/deps/clap-wrapper"
PATCH_DIR="$ROOT/shims/clap_wrapper/patches"

if [ ! -d "$CW_DIR/.git" ]; then
    echo "ERROR: $CW_DIR not found. Run scripts/fetch_m1_deps.sh first." >&2
    exit 1
fi

for patch in "$PATCH_DIR"/*.patch; do
    name="$(basename "$patch")"
    if git -C "$CW_DIR" apply --reverse --check "$patch" 2>/dev/null; then
        echo "[OK] Already applied: $name"
    elif git -C "$CW_DIR" apply --check "$patch" 2>/dev/null; then
        git -C "$CW_DIR" apply "$patch"
        echo "[OK] Applied patch: $name"
    else
        echo "ERROR: Patch $name neither applies cleanly nor appears already applied!" >&2
        exit 1
    fi
done
