#!/usr/bin/env bash
# Checks that every plugin format tells its host when latency (and tail) change while running.
#
#   scripts/verify/latency/run.sh              # macOS or Linux, from a checkout with `blood` on PATH
#   scripts/verify/latency/run-linux-docker.sh # the same inside the Linux image
#
# Test plugins: examples/tourniquet (look-ahead parameter 9 changes the latency: 0, 96 or 240
# samples at 48 kHz) and examples/relapse (feedback parameter 1 changes the tail).
#
#   CLAP   clap_latency_host    request_callback -> request_restart -> latency.changed in activate;
#                               tail.changed during process
#   VST3   vst3_latency_host    restartComponent(kLatencyChanged) on the main thread
#   AUv2   au_latency_host      property-changed for Latency / TailTime on the main thread (macOS)
#   LV2    lv2_latency_host     the lv2:reportsLatency port follows, with no stray values
#   Web    web_latency_check    WAM getCompensationDelay + wam-info; playground "latency" message
#
# Build output goes to $OUT (default build/verify-latency). Exit code 0 when everything passed.
set -uo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
cd "$root" || exit 1
OUT="${OUT:-$root/build/verify-latency}"
CC="${BLOOD_CC:-clang}"
export BLOOD_CC="$CC"
mkdir -p "$OUT/bin" "$OUT/bundle" build/bin
failed=0
say() { printf '\n== %s\n' "$*"; }
run() { # run LABEL COMMAND...
  local label="$1"; shift
  say "$label"
  if "$@"; then :; else failed=$((failed + 1)); echo "FAILED: $label"; fi
}

say "Build"
if [ ! -x build/bin/blood-dsp ] || [ "${REBUILD_CLI:-0}" = 1 ]; then
  (cd cli/blood_dsp && blood build --release -o ../../build/bin/blood-dsp) || { echo "CLI build failed"; exit 1; }
fi
case "$(uname -s)" in
  Darwin) formats="clap,vst3,auv2,lv2" ;;
  *)      formats="clap,vst3,lv2" ;;
esac
for spec in "tourniquet:bloodtrnq:$formats" "relapse:bloodrlps:clap$( [ "$(uname -s)" = Darwin ] && echo ,auv2 )"; do
  IFS=: read -r slug pfx fmts <<< "$spec"
  # The core is built from the workspace root, then handed to the bundler.
  blood build "${slug}_entry" --release --symbols --emit staticlib --rt-prefix "$pfx" -o "$OUT/lib${slug}_core.a" \
    || { echo "core build failed: $slug"; exit 1; }
  build/bin/blood-dsp bundle "examples/$slug" --formats "$fmts" --entry-pkg "${slug}_entry" --rt-prefix "$pfx" \
    --core "$OUT/lib${slug}_core.a" --out-dir "$OUT/bundle" >"$OUT/bundle-$slug.log" 2>&1 \
    || { echo "bundle failed: $slug"; tail -n 30 "$OUT/bundle-$slug.log"; exit 1; }
done

# The plugin binary inside a bundle (or the bundle itself when it is a plain file).
binary_of() { # binary_of GLOB
  local hit
  hit="$(find "$OUT/bundle" -maxdepth 1 -name "$1" | head -n 1)"
  [ -n "$hit" ] || return 1
  if [ -f "$hit" ]; then echo "$hit"; return 0; fi
  find "$hit/Contents" -type f \( -path '*/MacOS/*' -o -name '*.so' \) | head -n 1
}
warn="-std=c11 -O2 -Wall -Wextra -Werror"
"$CC" $warn -I shims/vendor/clap/include "$here/clap_latency_host.c" -o "$OUT/bin/clap_latency_host" -ldl || exit 1
"$CC" $warn -I shims/vendor/lv2/include "$here/lv2_latency_host.c" -o "$OUT/bin/lv2_latency_host" -ldl || exit 1
if [ "$(uname -s)" = Darwin ]; then
  "$CC" $warn -I shims/direct_vst3 "$here/vst3_latency_host.c" -o "$OUT/bin/vst3_latency_host" -framework CoreFoundation || exit 1
  "$CC" $warn "$here/au_latency_host.c" -o "$OUT/bin/au_latency_host" -framework AudioToolbox -framework CoreFoundation || exit 1
else
  "$CC" $warn -I shims/direct_vst3 "$here/vst3_latency_host.c" -o "$OUT/bin/vst3_latency_host" -ldl -lpthread || exit 1
fi

run "CLAP: latency (Tourniquet, look-ahead)" \
  "$OUT/bin/clap_latency_host" "$(binary_of '*Tourniquet.clap')" --param 9 --value 2 --back 0
run "CLAP: tail (Relapse, feedback)" \
  "$OUT/bin/clap_latency_host" "$(binary_of '*Relapse.clap')" --param 1 --value 0.9 --expect tail
run "VST3: latency (Tourniquet, look-ahead)" \
  "$OUT/bin/vst3_latency_host" "$(binary_of '*Tourniquet.vst3')" --param 9 --value 2 --back 0
if [ "$(uname -s)" = Darwin ]; then
  run "AUv2: latency (Tourniquet, look-ahead)" \
    "$OUT/bin/au_latency_host" "$(binary_of '*Tourniquet.component')" --subtype Trnq --manufacturer BlDs --param 9 --value 2 --back 0
  run "AUv2: tail (Relapse, feedback)" \
    "$OUT/bin/au_latency_host" "$(binary_of '*Relapse.component')" --subtype Rlps --manufacturer BlDs --param 1 --value 0.9 --expect tail
fi
lv2_dir="$(find "$OUT/bundle" -maxdepth 1 -name '*Tourniquet.lv2' | head -n 1)"
lv2_bin="$(find "$lv2_dir" -type f \( -name 'tourniquet.so' -o -name 'tourniquet.dylib' \) | head -n 1)"
run "LV2: latency port (Tourniquet, look-ahead)" \
  "$OUT/bin/lv2_latency_host" "$lv2_bin" "$lv2_dir/tourniquet.ttl" --symbol lookahead --value 2 --back 0

wasm_ld="${BLOOD_WASM_LD:-$(command -v wasm-ld || command -v wasm-ld-18 || true)}"
if command -v node >/dev/null 2>&1 && [ -n "$wasm_ld" ]; then
  BLOOD_WASM_LD="$wasm_ld" blood build tourniquet_entry --release --target wasm32-unknown --emit cdylib \
    --rt-prefix bloodtrnq -o "$OUT/tourniquet_core.wasm" || { echo "wasm build failed"; exit 1; }
  run "Web: WAM 2.0 and playground worklet (Tourniquet, look-ahead)" \
    node "$here/web_latency_check.mjs" "$OUT/tourniquet_core.wasm" examples/tourniquet/plugin.json --symbol lookahead --value 2 --back 0
else
  say "Web: skipped (needs node and wasm-ld)"
fi

say "Result: $failed check(s) failed"
[ "$failed" = 0 ]
