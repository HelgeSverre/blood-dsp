#!/usr/bin/env bash
# Builds the Linux standalone of examples/file_probe in Docker and checks file input under Xvfb:
# --file, XDND drops (GTK-style and Qt-style sources, with and without a window manager), the open
# dialog through BLOOD_FILE_DIALOG_RESULT, BLOOD_FILE_DIALOG_CMD and a real zenity. Then editor
# export: COPY and SAVE through the BLOOD_EXPORT_* overrides, a real xclip and a real zenity.
#
#   scripts/verify/linux/run.sh            # build image, run every check
#   KEEP=1 scripts/verify/linux/run.sh     # leave a shell open in the container afterwards
#
# The source tree is mounted read-only; build output stays inside the container.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
image="${IMAGE:-blood-dsp-verify-linux}"
docker build -t "$image" "$here"
if [ "${KEEP:-0}" = "1" ]; then
  exec docker run --rm -it -v "$root":/src:ro "$image" bash -c 'bash /src/scripts/verify/linux/checks.sh; exec bash'
fi
exec docker run --rm -v "$root":/src:ro "$image" bash /src/scripts/verify/linux/checks.sh
