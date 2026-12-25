#!/usr/bin/env bash
# Build the two tiny dylibs the CI conformance step runs the resolver harness
# over:
#   hkhello.dylib   exports hk_hello_add (export-trie and symtab resolve)
#   hkhello2.dylib  imports printf (import slots, plus the local export)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${1:-$ROOT/.theos/conformance-fixtures}"
THEOS="${THEOS:?THEOS must point to Theos}"
TC="$THEOS/toolchain/linux/iphone/bin"
lane_target=$("$THEOS/bin/lane.sh" get rootless TARGET)
sdk=$(printf '%s\n' "$lane_target" | cut -d: -f3)
min=$(printf '%s\n' "$lane_target" | cut -d: -f4)

mkdir -p "$OUT"
for fixture in hkhello hkhello2; do
    "$TC/clang" -target "arm64-apple-ios$min" -isysroot "$THEOS/sdks/iPhoneOS$sdk.sdk" \
        -dynamiclib -o "$OUT/$fixture.dylib" "$ROOT/tools/conformance/fixtures/$fixture.c"
done
printf '%s\n' "$OUT/hkhello.dylib" "$OUT/hkhello2.dylib"
