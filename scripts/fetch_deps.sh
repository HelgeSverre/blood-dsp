#!/usr/bin/env bash
# Reproducible third-party permissive SDK fetcher (stages into git-ignored build/deps/)
# Licenses:
#   - free-audio/clap-wrapper v0.14.0  (MIT)
#   - steinbergmedia/vst3sdk  v3.8.1+  (MIT since 3.8.0; pinned >= 3.8.1 for IMidiMapping2 ABI fix)
#   - apple/AudioUnitSDK               (Apache-2.0)
#   - mackron/miniaudio                (MIT-0 / Public Domain)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEPS="$ROOT/build/deps"
mkdir -p "$DEPS"

if [ ! -d "$DEPS/clap-wrapper" ]; then
  echo "Fetching free-audio/clap-wrapper v0.14.0..."
  git clone --depth 1 --branch v0.14.0 https://github.com/free-audio/clap-wrapper.git "$DEPS/clap-wrapper"
fi

if [ ! -d "$DEPS/vst3sdk" ]; then
  TAG="$(git ls-remote --tags --sort=-v:refname https://github.com/steinbergmedia/vst3sdk.git 'refs/tags/v3.8.*' | grep -v '\^{}' | head -n1 | awk -F/ '{print $3}')"
  echo "Fetching steinbergmedia/vst3sdk ($TAG)..."
  git clone --depth 1 --branch "$TAG" --recurse-submodules --shallow-submodules \
    https://github.com/steinbergmedia/vst3sdk.git "$DEPS/vst3sdk"
fi

if [ ! -d "$DEPS/AudioUnitSDK" ]; then
  echo "Fetching apple/AudioUnitSDK (AudioUnitSDK-1.1.0)..."
  git clone --depth 1 --branch AudioUnitSDK-1.1.0 https://github.com/apple/AudioUnitSDK.git "$DEPS/AudioUnitSDK"
fi

if [ ! -f "$DEPS/miniaudio/miniaudio.h" ]; then
  echo "Fetching mackron/miniaudio (single header)..."
  mkdir -p "$DEPS/miniaudio"
  curl -fsSL https://raw.githubusercontent.com/mackron/miniaudio/0.11.21/miniaudio.h -o "$DEPS/miniaudio/miniaudio.h"
fi

echo "All third-party dependencies ready in $DEPS"
