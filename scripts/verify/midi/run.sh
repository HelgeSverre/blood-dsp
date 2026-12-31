#!/usr/bin/env bash
# Checks that a MIDI thru plugin passes every message unchanged, in order and at its sample
# offset, through the C ABI and through the CLAP, VST3, LV2 and Audio Unit adapters.
#
#   scripts/verify/midi/run.sh        # macOS or Linux, from a checkout with `blood` on PATH
#
# Test plugin: examples/bloodwork (`pub const MIDI_THRU`, no audio buses, note in and note out).
#
#   C ABI  abi_thru    the generated entry itself: note events with id and float velocity, MIDI,
#                      SysEx through the host's arena, clock and transport messages; 512,000
#                      messages with nobody draining the log; a full output list; an oversized SysEx
#   CLAP   clap_thru   the same events as CLAP note, MIDI and SysEx events; 1500 messages in a
#                      block; no audio ports, no parameter extension
#   VST3   vst3_thru   notes, poly pressure and SysEx as events; controllers, channel pressure,
#                      pitch bend and program change as parameter changes through IMidiMapping;
#                      one silent stereo output
#   AUv2   au_thru     (macOS) MusicDeviceMIDIEvent and MusicDeviceSysEx in, the MIDI output
#                      callback out: controllers, bend, pressure, program, clock, song position,
#                      notes, SysEx, 200 messages in a block
#   LV2    lv2_thru    an atom:Sequence of midi:MidiEvent atoms in, the same out: notes, controllers,
#                      bend, two-byte pressure and program change, one-byte clock and transport,
#                      song position, SysEx, 400 controllers in a block
#   Web    web_thru    the playground worklet on the WASM core in Node: the same traffic comes back
#                      in `midiOut`; a second instance fed only the worklet's rtBlob shows the log
#
# WRAPPED=output also checks the bundles `just build` makes through clap-wrapper.
# Build output goes to $OUT (default build/verify-midi). Exit code 0 when everything passed.
set -uo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
cd "$root" || exit 1
OUT="${OUT:-$root/build/verify-midi}"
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
blood build bloodwork_entry --release --symbols --emit staticlib --rt-prefix bloodblwk -o "$OUT/libbloodwork_core.a" \
  || { echo "core build failed"; exit 1; }
formats="clap,vst3,lv2"
[ "$(uname -s)" = Darwin ] && formats="clap,vst3,auv2,lv2"
build/bin/blood-dsp bundle examples/bloodwork --formats "$formats" --entry-pkg bloodwork_entry --rt-prefix bloodblwk \
  --core "$OUT/libbloodwork_core.a" --out-dir "$OUT/bundle" >"$OUT/bundle.log" 2>&1 \
  || { echo "bundle failed"; tail -n 30 "$OUT/bundle.log"; exit 1; }

# The plugin binary inside a bundle (or the bundle itself when it is a plain file).
binary_of() { # binary_of GLOB
  local hit
  hit="$(find "$OUT/bundle" -maxdepth 1 -name "$1" | head -n 1)"
  [ -n "$hit" ] || return 1
  if [ -f "$hit" ]; then echo "$hit"; return 0; fi
  find "$hit/Contents" -type f \( -path '*/MacOS/*' -o -name '*.so' \) | head -n 1
}
warn="-std=c11 -O2 -Wall -Wextra -Werror"
"$CC" $warn -DBLOOD_RT_PREFIX=bloodblwk -I shims/include "$here/abi_thru.c" "$OUT/libbloodwork_core.a" \
  -o "$OUT/bin/abi_thru" -lpthread -lm || exit 1
"$CC" $warn -I shims/vendor/clap/include "$here/clap_thru.c" -o "$OUT/bin/clap_thru" -ldl || exit 1
"$CC" $warn -I shims/vendor/lv2/include "$here/lv2_thru.c" -o "$OUT/bin/lv2_thru" -ldl || exit 1
if [ "$(uname -s)" = Darwin ]; then
  "$CC" $warn -I shims/direct_vst3 "$here/vst3_thru.c" -o "$OUT/bin/vst3_thru" -framework CoreFoundation || exit 1
  "$CC" $warn "$here/au_thru.c" -o "$OUT/bin/au_thru" -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation || exit 1
else
  "$CC" $warn -I shims/direct_vst3 "$here/vst3_thru.c" -o "$OUT/bin/vst3_thru" -ldl -lpthread -lm || exit 1
fi

run "C ABI: MIDI thru of the generated entry" "$OUT/bin/abi_thru"
run "CLAP: MIDI thru" "$OUT/bin/clap_thru" "$(binary_of '*Bloodwork.clap')"
run "VST3: MIDI thru, controllers through IMidiMapping" "$OUT/bin/vst3_thru" "$(binary_of '*Bloodwork.vst3')"
lv2_dir="$(find "$OUT/bundle" -maxdepth 1 -name '*Bloodwork.lv2' | head -n 1)"
lv2_bin="$(find "$lv2_dir" -type f \( -name 'bloodwork.so' -o -name 'bloodwork.dylib' \) | head -n 1)"
run "LV2: MIDI thru through the atom event ports" "$OUT/bin/lv2_thru" "$lv2_bin" "$lv2_dir/bloodwork.ttl"
if [ "$(uname -s)" = Darwin ]; then
  run "AUv2: MIDI thru through the MIDI output callback" \
    "$OUT/bin/au_thru" "$(binary_of '*Bloodwork.component')" --subtype Blwk --manufacturer BlDs
  run "AUv2: MIDI 2.0 packets arrive as MIDI 1.0 (the unit made to declare the 2.0 protocol)" \
    "$OUT/bin/au_thru" "$(binary_of '*Bloodwork.component')" --subtype Blwk --manufacturer BlDs --midi2
fi

# The same plugin as `just build` makes it, through clap-wrapper (set WRAPPED=output after `just build`).
if [ -n "${WRAPPED:-}" ]; then
  run "VST3 (clap-wrapper): MIDI thru" "$OUT/bin/vst3_thru" "$WRAPPED/Bloodwork.vst3/Contents/MacOS/Bloodwork" --wrapper
  run "CLAP (wrapper build): MIDI thru" "$OUT/bin/clap_thru" "$WRAPPED/Bloodwork.clap/Contents/MacOS/Bloodwork"
  run "AUv2 (clap-wrapper): MIDI thru" \
    "$OUT/bin/au_thru" "$WRAPPED/Bloodwork.component/Contents/MacOS/Bloodwork" --subtype Blwk --manufacturer BlDs --factory wrapAsAUV2_inst0Factory
fi

wasm_ld="${BLOOD_WASM_LD:-$(command -v wasm-ld || command -v wasm-ld-18 || true)}"
if command -v node >/dev/null 2>&1 && [ -n "$wasm_ld" ]; then
  BLOOD_WASM_LD="$wasm_ld" blood build bloodwork_entry --release --target wasm32-unknown --emit cdylib \
    --rt-prefix bloodblwk -o "$OUT/bloodwork_core.wasm" || { echo "wasm build failed"; exit 1; }
  run "Web: MIDI thru in the playground worklet, and the log in a second instance" \
    node "$here/web_thru.mjs" "$OUT/bloodwork_core.wasm"
else
  say "Web: skipped (needs node and wasm-ld)"
fi

say "Result: $failed check(s) failed"
[ "$failed" = 0 ]
