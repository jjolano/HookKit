#!/usr/bin/env bash
set -euo pipefail
# Time Profiler trace of device_bench through xctrace (macOS with Xcode).
# Usage: bash tools/bench/run_instruments.sh <UDID> [device_bench args...]
# Launches the /tmp/device_bench that tools/bench/run_device_bench.sh left on the
# device, so run that first.

if [[ "$(uname -s)" != Darwin ]]; then
  echo "Instruments requires macOS. On Linux, use device_bench signposts directly:" >&2
  echo "  bash tools/bench/run_device_bench.sh <host> && grep signpost" >&2
  exit 0
fi

UDID=${1:-}
if [[ -z "$UDID" ]]; then
  echo "usage: $0 <UDID> [device_bench args...]" >&2
  echo "  xcrun xctrace list devices" >&2
  exit 2
fi
shift

ROOT=$(cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$ROOT"

mkdir -p .theos/bench
OUT=".theos/bench/trace_$(date +%Y%m%d_%H%M%S).trace"

echo "Recording Time Profiler to $OUT ... (device $UDID)"
xcrun xctrace record --template 'Time Profiler' --device "$UDID" --output "$OUT" \
  --launch -- /tmp/device_bench "$@"
echo "Trace at $OUT"
echo "Open with: open $OUT"
