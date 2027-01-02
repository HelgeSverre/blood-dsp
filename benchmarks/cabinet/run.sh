#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

BLOOD_CC="${BLOOD_CC:-$(if [ -x /opt/homebrew/opt/llvm@22/bin/clang ]; then echo /opt/homebrew/opt/llvm@22/bin/clang; else echo clang; fi)}"
mkdir -p build/bench
BLOOD_CC="$BLOOD_CC" blood build cabinet_bench --release --symbols --emit staticlib --rt-prefix cabbench -o build/bench/libcab_bench.a

if [ "$(uname -s)" = "Darwin" ]; then
  TOOLCHAINS=com.apple.dt.toolchain.XcodeDefault clang -O3 -dynamiclib probes/alloc_spy.c -o build/bench/liballoc_spy.dylib 2>/dev/null || true
  TOOLCHAINS=com.apple.dt.toolchain.XcodeDefault clang -O3 benchmarks/cabinet/main.c build/bench/libcab_bench.a -lm -lpthread -o build/bench/cab_bench
  if [ -f build/bench/liballoc_spy.dylib ]; then
    DYLD_INSERT_LIBRARIES="$ROOT/build/bench/liballoc_spy.dylib" ./build/bench/cab_bench
  else
    ./build/bench/cab_bench
  fi
else
  cc -O3 benchmarks/cabinet/main.c build/bench/libcab_bench.a -lm -lpthread -o build/bench/cab_bench
  ./build/bench/cab_bench
fi
