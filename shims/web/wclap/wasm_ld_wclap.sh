#!/usr/bin/env bash
# Blood DSP — Zero-Emscripten WCLAP32 `BLOOD_WASM_LD` Wrapper
#
# Invoked by `blood build --target wasm32-unknown --emit cdylib`:
# links the compiled `clap_entry_shim.o` alongside Blood's wasm32 objects and
# appends WCLAP32 ABI exports (`clap_entry`, `malloc`, growable indirect table)
# plus optional iOS Safari `--max-memory=<bytes>`.
set -euo pipefail

WASM_LD_BIN="${BLOOD_WASM_LD_REAL:-/opt/homebrew/bin/wasm-ld}"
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
