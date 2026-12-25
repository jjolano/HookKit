#!/usr/bin/env python3
"""Time and allocations of repeating a host suite. Linux only, and says nothing
about scaling with the number of hooks or about devices.

Allocation requests include fixtures and realloc's full requested
size; shared-library internals, allocator overhead and RSS are not measured.
"""
import argparse
import pathlib
import statistics
import subprocess

ROOT = pathlib.Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--trials", type=int, default=5)
parser.add_argument("targets", nargs="*", default=[
    "test-plan-analyze", "test-plan-prepare", "test-plan-commit",
    "test-provider-engine",
])
args = parser.parse_args()
if not 1 <= args.trials <= 100:
    parser.error("--trials must be between 1 and 100")
output = ROOT / ".theos/obj"
output.mkdir(parents=True, exist_ok=True)
subprocess.run(["make", "--no-print-directory", "host-archive", "HOOKKIT_SANITIZE="],
               cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
print("target,repetitions,median_us,min_us,max_us,allocation_calls,requested_bytes,free_calls", flush=True)
for target in args.targets:
    source = "test_" + target.removeprefix("test-").replace("-", "_") + ".c"
    binary = output / ("bench_" + target.removeprefix("test-"))
    command = ["clang", "-Wall", "-Wextra", "-Werror", "-std=c11", "-O2",
               f'-DHK_BENCH_SOURCE="{source}"',
               "-o", str(binary), "tests/host/bench_footprint.c",
               str(output / "host/plain/libhookkit.a"), "-lpthread", "-ldl",
               "-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=aligned_alloc,--wrap=free"]
    subprocess.run(command, cwd=ROOT, check=True)
    for count in (1, 10, 100, 1000):
        rows = []
        for _ in range(args.trials):
            result = subprocess.run([str(binary), str(count)], cwd=ROOT,
                                    capture_output=True, text=True, check=True)
            rows.append(result.stderr.strip().split(","))
        times = [float(row[1]) for row in rows]
        metrics = {tuple(row[2:]) for row in rows}
        assert len(metrics) == 1, (target, count, metrics)
        print(f"{target},{count},{statistics.median(times):.3f},"
              f"{min(times):.3f},{max(times):.3f}," + ",".join(rows[0][2:]), flush=True)
