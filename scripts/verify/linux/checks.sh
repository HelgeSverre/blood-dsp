#!/usr/bin/env bash
# Runs inside the image from scripts/verify/linux/Dockerfile (see run.sh). Also runs on any Linux
# machine that has the same packages: SRC=/path/to/blood-dsp bash checks.sh
set -uo pipefail

SRC="${SRC:-/src}"
WORK="${WORK:-/work/blood-dsp}"
T="${TMPDIR:-/tmp}/blood-file-check"
pass=0
fail=0

say()  { printf '\n== %s\n' "$*"; }
ok()   { pass=$((pass + 1)); printf 'PASS  %s\n' "$*"; }
bad()  { fail=$((fail + 1)); printf 'FAIL  %s\n' "$*"; }

# check NAME COMMAND... : passes when the command succeeds
check() {
  local name="$1"; shift
  if "$@"; then ok "$name"; else bad "$name"; fi
}
# expect_rc NAME WANT COMMAND... : passes when the command exits with WANT
expect_rc() {
  local name="$1" want="$2"; shift 2
  "$@"; local got=$?
  if [ "$got" = "$want" ]; then ok "$name"; else bad "$name (exit $got, want $want)"; fi
}
# in_log NAME FILE FIXED_STRING
in_log() {
  if grep -qF -- "$3" "$2"; then ok "$1"; else bad "$1 (missing: $3)"; printf '      log: %s\n' "$(tr '\n' '|' < "$2")"; fi
}
not_in_log() {
  if grep -qF -- "$3" "$2"; then bad "$1 (unexpected: $3)"; else ok "$1"; fi
}

say "Copy sources and build"
rm -rf "$WORK" "$T"
mkdir -p "$WORK" "$T"
tar -C "$SRC" --exclude=./build --exclude=./output --exclude=./.git --exclude=./.claude -cf - . | tar -C "$WORK" -xf -
cd "$WORK" || exit 1
mkdir -p build/bin
(cd cli/blood_dsp && blood build --release -o ../../build/bin/blood-dsp) || { echo "CLI build failed"; exit 1; }
build/bin/blood-dsp --version
build/bin/blood-dsp bundle examples/file_probe --formats standalone --entry-pkg file_probe_entry --rt-prefix bloodfprb \
  || { echo "standalone build failed"; exit 1; }
APP="$(find "$WORK/output" -type f -name '*_standalone' | head -n 1)"
[ -x "$APP" ] || { echo "no standalone binary under output/"; exit 1; }
echo "standalone: $APP"
clang -std=c11 -O2 -Wall -Wextra -Werror scripts/verify/linux/xdnd_send.c -o "$T/xdnd_send" $(pkg-config --cflags --libs x11) \
  || { echo "xdnd_send build failed"; exit 1; }

say "An existing plugin without file_types (it has embedded assets) still builds and runs"
build/bin/blood-dsp bundle examples/reverberb --formats standalone --entry-pkg reverberb_entry --rt-prefix bloodrvrb >"$T/reverberb-build.log" 2>&1
OLD="$(find "$WORK/output" -type f -name '*everberb*_standalone' | head -n 1)"
if [ -n "$OLD" ] && [ -x "$OLD" ]; then
  ok "reverberb standalone builds"
  "$OLD" --file /nonexistent.wav --snapshot "$T/reverberb.png" 2>"$T/reverberb.log"
  check "reverberb snapshot renders" test -s "$T/reverberb.png"
  in_log "reverberb ignores --file with a warning" "$T/reverberb.log" "the plugin declares no file_types"
  if grep -qa 'blood-file' "$OLD"; then bad "reverberb binary contains file-input code"; else ok "reverberb binary contains no file-input code"; fi
  if grep -qa 'blood-export' "$OLD"; then bad "reverberb binary contains editor-export code"; else ok "reverberb binary contains no editor-export code"; fi
else
  bad "reverberb standalone builds"; tail -n 20 "$T/reverberb-build.log"
fi

say "Test files"
python3 - "$T" <<'PY'
import math, struct, sys, os
d = sys.argv[1]
n = 48000
pcm = b"".join(struct.pack("<hh", int(12000 * math.sin(2 * math.pi * 440 * i / 44100)), int(12000 * math.sin(2 * math.pi * 440 * i / 44100))) for i in range(n))
wav = b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 2, 44100, 44100 * 4, 4, 16) + b"data" + struct.pack("<I", len(pcm)) + pcm
os.makedirs(os.path.join(d, "dir with space"), exist_ok=True)
open(os.path.join(d, "dir with space", "tone 440 ø.wav"), "wb").write(wav)
open(os.path.join(d, "tone.wav"), "wb").write(wav)
open(os.path.join(d, "junk.wav"), "wb").write(b"%" * 900)
open(os.path.join(d, "notes.txt"), "wb").write(b"not audio\n")
PY
WAV="$T/dir with space/tone 440 ø.wav"
TITLE="Blood DSP File Probe" # "name" in examples/file_probe/plugin.json
export BLOOD_FILE_LOG=1

say "--file (no X server)"
"$APP" --file "$WAV" --snapshot "$T/cli.png" 2>"$T/cli.log"
in_log "--file accepts a WAV" "$T/cli.log" 'via=cli name="tone 440 ø.wav" bytes=192044 result=accepted'
check "--file snapshot written" test -s "$T/cli.png"
"$APP" --file "$T/junk.wav" --snapshot "$T/x.png" 2>"$T/cli2.log"
in_log "--file reports a rejected file" "$T/cli2.log" 'name="junk.wav" bytes=900 result=rejected'
"$APP" --file "$T/notes.txt" --snapshot "$T/x.png" 2>"$T/cli3.log"
in_log "--file refuses another extension" "$T/cli3.log" 'name="notes.txt" bytes=0 result=bad-type'
"$APP" --file "$T/missing.wav" --snapshot "$T/x.png" 2>"$T/cli4.log"
in_log "--file reports a missing file" "$T/cli4.log" 'name="missing.wav" bytes=0 result=unreadable'

say "Start Xvfb"
export DISPLAY=:99
Xvfb :99 -screen 0 1280x800x24 -nolisten tcp >"$T/xvfb.log" 2>&1 &
XVFB_PID=$!
for _ in $(seq 1 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
xdpyinfo >/dev/null 2>&1 || { echo "Xvfb did not start"; cat "$T/xvfb.log"; exit 1; }

APP_PID=0
start_app() { # start_app LOG [ENV=VALUE...]
  local log="$1"; shift
  env "$@" "$APP" --quit-after-ms 60000 2>"$log" &
  APP_PID=$!
  WID=""
  for _ in $(seq 1 100); do
    WID="$(xdotool search --name "^$TITLE\$" 2>/dev/null | head -n 1)"
    [ -n "$WID" ] && break
    sleep 0.1
  done
  [ -n "$WID" ] || { echo "window did not appear"; cat "$log"; return 1; }
  # The editor marks the top-level once it knows which window that is (a window manager reparents it).
  for _ in $(seq 1 50); do
    xprop -id "$WID" XdndAware 2>/dev/null | grep -q 'XdndAware(ATOM)' && break
    sleep 0.1
  done
  sleep 0.3
}
stop_app() {
  if [ "$APP_PID" != 0 ]; then kill "$APP_PID" 2>/dev/null; wait "$APP_PID" 2>/dev/null; APP_PID=0; fi
}
click_load() { xdotool mousemove --window "$WID" 72 256 click 1; sleep 0.6; }
wait_log() { # wait_log FILE FIXED_STRING [TENTHS]
  for _ in $(seq 1 "${3:-50}"); do grep -qF -- "$2" "$1" && return 0; sleep 0.1; done
  return 1
}

drop_checks() { # drop_checks LABEL
  local label="$1" log="$T/drop-$1.log"
  start_app "$log" || { bad "$label: app starts"; return; }
  xprop -id "$WID" XdndAware XdndProxy 2>/dev/null | sed 's/^/      /'
  if xprop -id "$WID" XdndProxy 2>/dev/null | grep -q 'window id'; then ok "$label: top-level is XdndAware with a proxy"; else bad "$label: top-level is XdndAware with a proxy"; fi

  expect_rc "$label: drop, top-level lookup (GTK style)" 0 "$T/xdnd_send" --name "$TITLE" "$WAV"
  in_log "$label: drop delivered" "$log" 'via=drop name="tone 440 ø.wav" bytes=192044 result=accepted'
  expect_rc "$label: drop, deepest-window lookup (Qt style)" 0 "$T/xdnd_send" --name "$TITLE" --descend "$T/tone.wav"
  in_log "$label: second drop delivered" "$log" 'via=drop name="tone.wav" bytes=192044 result=accepted'
  expect_rc "$label: file://localhost and a comment line" 0 "$T/xdnd_send" --name "$TITLE" "# comment" "file://localhost$T/tone.wav"
  expect_rc "$label: first acceptable file of several" 0 "$T/xdnd_send" --name "$TITLE" "$T/notes.txt" "$T/tone.wav"
  expect_rc "$label: undecodable file reports failure" 3 "$T/xdnd_send" --name "$TITLE" "$T/junk.wav"
  in_log "$label: undecodable file reached the plugin" "$log" 'via=drop name="junk.wav" bytes=900 result=rejected'
  expect_rc "$label: other extension reports failure" 3 "$T/xdnd_send" --name "$TITLE" "$T/notes.txt"
  expect_rc "$label: remote URI reports failure" 3 "$T/xdnd_send" --name "$TITLE" "file://otherhost$T/tone.wav"
  expect_rc "$label: missing file reports failure" 3 "$T/xdnd_send" --name "$TITLE" "$T/missing.wav"
  expect_rc "$label: drop outside the editor is refused" 2 "$T/xdnd_send" --name "$TITLE" --at 2000,2000 "$T/tone.wav"
  expect_rc "$label: still accepts after refusals" 0 "$T/xdnd_send" --name "$TITLE" "$T/tone.wav"
  check "$label: app still running" kill -0 "$APP_PID"
  stop_app
}

say "XDND drops, no window manager"
drop_checks "bare"

say "XDND drops, under a reparenting window manager (openbox)"
openbox >"$T/openbox.log" 2>&1 &
WM_PID=$!
sleep 1
drop_checks "openbox"

say "Open dialog: request answered from BLOOD_FILE_DIALOG_RESULT"
start_app "$T/dlg-result.log" BLOOD_FILE_DIALOG_RESULT="$WAV" && {
  click_load
  check "LOAD click delivers the override path" wait_log "$T/dlg-result.log" 'via=dialog name="tone 440 ø.wav" bytes=192044 result=accepted'
  stop_app
}

say "Open dialog: helper process replaced by BLOOD_FILE_DIALOG_CMD"
printf '#!/bin/sh\nsleep 0.3\nprintf "%%s\\n" "%s"\n' "$WAV" >"$T/fake-dialog.sh"
chmod +x "$T/fake-dialog.sh"
start_app "$T/dlg-cmd.log" BLOOD_FILE_DIALOG_CMD="$T/fake-dialog.sh" && {
  click_load
  check "helper output is delivered" wait_log "$T/dlg-cmd.log" 'via=dialog name="tone 440 ø.wav" bytes=192044 result=accepted'
  in_log "helper was started as a process" "$T/dlg-cmd.log" 'dialog: started /bin/sh'
  stop_app
}
start_app "$T/dlg-cancel.log" BLOOD_FILE_DIALOG_CMD="exit 1" && {
  click_load; sleep 0.5
  not_in_log "cancelled dialog delivers nothing" "$T/dlg-cancel.log" 'via=dialog'
  check "app survives a cancelled dialog" kill -0 "$APP_PID"
  expect_rc "drop still works after a cancelled dialog" 0 "$T/xdnd_send" --name "$TITLE" "$T/tone.wav"
  stop_app
}
start_app "$T/dlg-open.log" BLOOD_FILE_DIALOG_CMD="sleep 30" && {
  click_load
  check "helper still open" wait_log "$T/dlg-open.log" 'dialog: started'
  HELPER="$(pgrep -f '^sleep 30$' | head -n 1)"
  stop_app
  sleep 0.3
  if [ -n "$HELPER" ] && kill -0 "$HELPER" 2>/dev/null; then bad "helper is closed when the editor closes"; else ok "helper is closed when the editor closes"; fi
}

say "Open dialog: real zenity, driven with xdotool"
cp "$T/tone.wav" /zz-tone.wav
start_app "$T/dlg-zenity.log" && {
  click_load
  ZWIN=""
  for _ in $(seq 1 100); do
    ZWIN="$(xdotool search --class zenity 2>/dev/null | tail -n 1)"
    [ -n "$ZWIN" ] && break
    sleep 0.1
  done
  if [ -n "$ZWIN" ]; then
    ok "zenity window opened"
    in_log "zenity was the helper" "$T/dlg-zenity.log" 'dialog: started /usr/bin/zenity'
    sleep 1.5
    xdotool windowactivate "$ZWIN" 2>/dev/null; xdotool windowfocus "$ZWIN" 2>/dev/null
    sleep 0.5
    xdotool key --window "$ZWIN" ctrl+l
    sleep 0.5
    # Pasted, not typed: GTK's inline completion edits the entry while xdotool is still typing.
    printf '%s' "/zz-tone.wav" | xclip -selection clipboard
    xdotool key --window "$ZWIN" ctrl+v
    sleep 0.8
    xdotool key Return
    if wait_log "$T/dlg-zenity.log" 'via=dialog name="zz-tone.wav" bytes=192044 result=accepted' 80; then
      ok "zenity selection is delivered"
    else
      bad "zenity selection is delivered"
      echo "      focus: $(xdotool getwindowfocus getwindowname 2>&1)"
      xwininfo -root -tree 2>/dev/null | grep -i -E 'zenity|File Probe|Open' | sed 's/^/      /'
      sed 's/^/      log: /' "$T/dlg-zenity.log"
    fi
  else
    bad "zenity window opened"
  fi
  stop_app
}

# ---------------------------------------------------------------------------------------------
# Editor export: COPY (clipboard text) and SAVE (file through the save dialog) of the File Probe.
# ---------------------------------------------------------------------------------------------
export BLOOD_EXPORT_LOG=1
click_copy() { xdotool mousemove --window "$WID" 260 245 click 1; sleep 0.6; }
click_save() { xdotool mousemove --window "$WID" 260 267 click 1; sleep 0.6; }
same_text() { # same_text NAME FILE EXPECTED
  if [ -f "$2" ] && [ "$(cat "$2")" = "$3" ]; then ok "$1"; else bad "$1 (got: $(cat "$2" 2>&1 | tr '\n' '|'))"; fi
}

say "Export: answered from BLOOD_EXPORT_CLIPBOARD_FILE and BLOOD_EXPORT_SAVE_RESULT"
start_app "$T/exp-env.log" BLOOD_EXPORT_CLIPBOARD_FILE="$T/exp-clip.txt" BLOOD_EXPORT_SAVE_RESULT="$T/dir with space/exp ø.txt" && {
  click_copy
  check "COPY is logged" wait_log "$T/exp-env.log" 'kind=clipboard name="" bytes=8 result=copied'
  same_text "COPY text written to the override file" "$T/exp-clip.txt" "no file"
  "$T/xdnd_send" --name "$TITLE" "$T/tone.wav" >/dev/null 2>&1
  click_save
  check "SAVE is logged" wait_log "$T/exp-env.log" 'kind=save name="file-probe.txt" bytes=35 result=saved'
  # 48000 source frames at 44100 Hz, counted at the session rate.
  if grep -qE '^tone\.wav: [0-9]{5} frames at 44100 Hz$' "$T/dir with space/exp ø.txt" 2>/dev/null; then ok "SAVE wrote the report to the override path"; else bad "SAVE wrote the report to the override path (got: $(cat "$T/dir with space/exp ø.txt" 2>&1))"; fi
  stop_app
}
start_app "$T/exp-bad.log" BLOOD_EXPORT_SAVE_RESULT="$T/no-such-dir/x.txt" && {
  click_save
  check "an unwritable path is reported as failed" wait_log "$T/exp-bad.log" 'kind=save name="file-probe.txt" bytes=8 result=failed'
  check "app survives a failed save" kill -0 "$APP_PID"
  stop_app
}

say "Export: helper processes replaced by BLOOD_EXPORT_DIALOG_CMD and BLOOD_EXPORT_CLIPBOARD_CMD"
printf '#!/bin/sh\nsleep 0.3\nprintf "%%s\\n" "%s/exp-$BLOOD_EXPORT_NAME"\n' "$T" >"$T/fake-save.sh"
chmod +x "$T/fake-save.sh"
start_app "$T/exp-cmd.log" BLOOD_EXPORT_DIALOG_CMD="$T/fake-save.sh" BLOOD_EXPORT_CLIPBOARD_CMD="cat > '$T/exp-clip-cmd.txt'" && {
  click_save
  check "SAVE through the helper is logged" wait_log "$T/exp-cmd.log" 'kind=save name="file-probe.txt" bytes=8 result=saved'
  same_text "the helper's path received the file" "$T/exp-file-probe.txt" "no file"
  click_copy
  check "COPY through the helper is logged" wait_log "$T/exp-cmd.log" 'kind=clipboard name="" bytes=8 result=copied'
  sleep 0.3
  same_text "the helper's stdin received the text" "$T/exp-clip-cmd.txt" "no file"
  stop_app
}
start_app "$T/exp-cancel.log" BLOOD_EXPORT_DIALOG_CMD="exit 1" && {
  click_save
  check "a cancelled save dialog is reported" wait_log "$T/exp-cancel.log" 'kind=save name="file-probe.txt" bytes=8 result=cancelled'
  check "app survives a cancelled save dialog" kill -0 "$APP_PID"
  stop_app
}
start_app "$T/exp-open.log" BLOOD_EXPORT_DIALOG_CMD="sleep 31" && {
  click_save; sleep 0.3
  HELPER="$(pgrep -f '^sleep 31$' | head -n 1)"
  if [ -n "$HELPER" ]; then ok "save helper is running"; else bad "save helper is running"; fi
  stop_app
  sleep 0.3
  if [ -n "$HELPER" ] && kill -0 "$HELPER" 2>/dev/null; then bad "save helper is closed when the editor closes"; else ok "save helper is closed when the editor closes"; fi
}

say "Export: real xclip owns the clipboard"
printf 'before' | xclip -selection clipboard
start_app "$T/exp-xclip.log" && {
  click_copy
  check "COPY through xclip is logged" wait_log "$T/exp-xclip.log" 'kind=clipboard name="" bytes=8 result=copied'
  sleep 0.5
  GOT="$(timeout 5 xclip -selection clipboard -o 2>&1)"
  if [ "$GOT" = "no file" ]; then ok "the X11 clipboard holds the text"; else bad "the X11 clipboard holds the text (got: $GOT)"; fi
  stop_app
  sleep 0.3
  GOT="$(timeout 5 xclip -selection clipboard -o 2>&1)"
  if [ "$GOT" = "no file" ]; then ok "the text survives the editor closing"; else bad "the text survives the editor closing (got: $GOT)"; fi
}

say "Export: real zenity save dialog, driven with xdotool"
rm -f /zz-export.txt
start_app "$T/exp-zenity.log" && {
  click_save
  ZWIN=""
  for _ in $(seq 1 100); do
    ZWIN="$(xdotool search --class zenity 2>/dev/null | tail -n 1)"
    [ -n "$ZWIN" ] && break
    sleep 0.1
  done
  if [ -n "$ZWIN" ]; then
    ok "zenity save window opened"
    sleep 1.5
    xdotool windowactivate "$ZWIN" 2>/dev/null; xdotool windowfocus "$ZWIN" 2>/dev/null
    sleep 0.5
    # The name field has the focus and holds the suggested name: replace it with a full path.
    xdotool key --window "$ZWIN" ctrl+a
    printf '%s' "/zz-export.txt" | xclip -selection clipboard
    xdotool key --window "$ZWIN" ctrl+v
    sleep 0.8
    xdotool key Return
    if wait_log "$T/exp-zenity.log" 'kind=save name="file-probe.txt" bytes=8 result=saved path="/zz-export.txt"' 80; then
      ok "zenity's path received the file"
      same_text "the saved file holds the report" /zz-export.txt "no file"
    else
      bad "zenity's path received the file"
      echo "      focus: $(xdotool getwindowfocus getwindowname 2>&1)"
      sed 's/^/      log: /' "$T/exp-zenity.log"
    fi
  else
    bad "zenity save window opened"
  fi
  stop_app
}

kill "$WM_PID" "$XVFB_PID" 2>/dev/null
say "Result: $pass passed, $fail failed"
[ "$fail" = 0 ]
