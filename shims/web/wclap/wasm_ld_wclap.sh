#!/usr/bin/env bash
# Blood DSP — Zero-Emscripten WCLAP32 `BLOOD_WASM_LD` Wrapper
#
# Invoked by `blood build --target wasm32-unknown --emit cdylib`:
# links the compiled `clap_entry_shim.o` alongside Blood's wasm32 objects and
# appends WCLAP32 ABI exports (`clap_entry`, `malloc`, growable indirect table)
# plus optional iOS Safari `--max-memory=<bytes>`.
set -euo pipefail

if [[ -n "${BLOOD_WASM_LD_REAL:-}" ]]; then
  WASM_LD_BIN="$BLOOD_WASM_LD_REAL"
elif command -v wasm-ld >/dev/null 2>&1; then
  WASM_LD_BIN="$(command -v wasm-ld)"
elif [[ -x "/opt/homebrew/bin/wasm-ld" ]]; then
  WASM_LD_BIN="/opt/homebrew/bin/wasm-ld"
elif [[ -x "/opt/homebrew/opt/lld/bin/wasm-ld" ]]; then
  WASM_LD_BIN="/opt/homebrew/opt/lld/bin/wasm-ld"
else
  WASM_LD_BIN="wasm-ld"
fi
EXTRA_ARGS=(
  --export=clap_entry
  --export=malloc
  --export=free
  --export=__wasm_call_ctors
  --export-table
  --growable-table
)
if [[ -n "${BLOOD_WCLAP_MAX_MEMORY:-}" ]]; then
  EXTRA_ARGS+=("--max-memory=${BLOOD_WCLAP_MAX_MEMORY}")
fi
if [[ -n "${BLOOD_WCLAP_SHIM_OBJ:-}" ]]; then
  EXTRA_ARGS+=("${BLOOD_WCLAP_SHIM_OBJ}")
fi

exec "$WASM_LD_BIN" "${EXTRA_ARGS[@]}" "$@"
