#!/usr/bin/env bash
set -euo pipefail
# Build and run device_bench on a jailbroken device.
# Usage: bash tools/bench/run_device_bench.sh [user@host] [device_bench args...]
# The host may also be given through DEVICE_SSH.

DEVICE_SSH=${DEVICE_SSH:-}
EXTRA_ARGS=()
for arg in "$@"; do
  case "$arg" in
    *@*|*.*.*.*) DEVICE_SSH="$arg" ;;
    *) EXTRA_ARGS+=("$arg") ;;
  esac
done
if [[ -z "$DEVICE_SSH" ]]; then
  echo "usage: $0 <user@host> [--iters N] ..." >&2
  echo "  or set DEVICE_SSH env" >&2
  exit 2
fi

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$ROOT"

make device-bench

BIN=".theos/obj/device_bench"
if [[ ! -f "$BIN" ]]; then
  echo "device_bench binary not found at $BIN" >&2
  exit 1
fi

# Remove the old binary first; executing an overwritten Mach-O leaves a stale
# code-signature cache.
ssh "$DEVICE_SSH" "rm -f /tmp/device_bench" || true
scp "$BIN" "$DEVICE_SSH:/tmp/device_bench"
mkdir -p .theos/bench
# shellcheck disable=SC2029 # remote args are expanded locally on purpose
ssh "$DEVICE_SSH" "/tmp/device_bench ${EXTRA_ARGS[*]:-}" | tee ".theos/bench/device_bench_$(date +%Y%m%d_%H%M%S).log"
