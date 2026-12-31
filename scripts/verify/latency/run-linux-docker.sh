#!/usr/bin/env bash
# Runs scripts/verify/latency/run.sh in the Linux image of scripts/verify/linux (Ubuntu 24.04).
# The source tree is mounted read-only and copied; build output stays inside the container.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
image="${IMAGE:-blood-dsp-verify-linux}"
docker build -t "$image" "$root/scripts/verify/linux"
exec docker run --rm -v "$root":/src:ro "$image" bash -c '
  set -e
  mkdir -p /work/blood-dsp
  tar -C /src --exclude=./build --exclude=./output --exclude=./.git --exclude=./.claude -cf - . | tar -C /work/blood-dsp -xf -
  cd /work/blood-dsp
  REBUILD_CLI=1 bash scripts/verify/latency/run.sh'
