# HookKit Benchmarks

Host and device benchmarks for the plan lifecycle (1 to 1000 hooks), resolvers,
relocator and providers. Each binary prints a human line and a JSON line.

## Host (no device)

```sh
make bench                          # all host benches
make bench-plan BENCH_ARGS="--iters 500"    # 1/10/100/1000 hooks x symbol/objc/address + mixed 1000
make bench-resolvers                # export trie, macho open, catalog 100/1000, symbol candidates, dyld-cache patch lookups
make bench-reloc                    # hk_arm64_relocate, branch near/far, has_terminator/has_literal
make bench-provider                 # enumerate_backends, runtime create/release
```

Each bench prints a human line and a `{"bench":...,"mean":...}` JSON line.
Generated logs belong under `.theos/bench/`.

Sources: `tools/bench/bench_common.h` (timing and stats);
`tools/bench/bench_plan.c` uses `tests/host/fake_engines.h`;
`tools/bench/bench_resolvers.c` includes the cache 64-importer benchmarks
(`cache_64_importers_per_call`, `cache_64_importers_index`,
`cache_32sym_64imp_index`, `cache_32sym_64imp_missheavy_index`).

## Device (jailbroken, HookKit.framework installed)

```sh
# 1. Build device_bench (real dyld catalog, enumerate, e2e 1/10/100)
make device-bench
# 2. Run on device (rm the old binary before scp: code signing kills overwrite-in-place)
bash tools/bench/run_device_bench.sh mobile@10.0.1.160 --iters-e2e 100
# 3. Opt into one cold 1,000-target memory-patch sample (can take minutes)
bash tools/bench/run_device_bench.sh mobile@10.0.1.160 --include-1000
# logs to .theos/bench/device_bench_*.log

# Custom iters
bash tools/bench/run_device_bench.sh $DEVICE_SSH --iters 5000 --iters-e2e 50 --warmup 10
```

`tests/device/device_bench.c` links `HookKit.framework` like
`tests/device/device_lifecycle_smoke.c`; signposts use `os_signpost` with the
`dev.hookkit` subsystem.

The device call benchmarks measure batches of 256 indirect calls to the same
local function before installation, through the installed hook, and through
its callable original (`device_call_baseline`, `device_call_hooked`, and
`device_call_original`, in ns per 256-call batch). `--iters` controls the
sample count.
The memory-plan `device_analyze`, `device_prepare`, and `device_commit` timings
measure their respective phases. `device_create_add` measures runtime and plan
creation plus hook additions; `device_e2e_total` spans those and the phases,
including report releases between phases.

## Instruments

```sh
# macOS only: Time Profiler with signposts. Run run_device_bench.sh first: it
# leaves the binary on the device.
bash tools/bench/run_instruments.sh <UDID> --iters-e2e 20
# Linux hosts: signposts remain in device_bench output; use ssh sampling instead
```

`tools/bench/run_instruments.sh` wraps
`xcrun xctrace record --template 'Time Profiler'` (see
`Makefile:bench-instruments`). Traces are written under `.theos/bench/`.

## Adding a new bench

1. Include `tools/bench/bench_common.h`, implement a `void fn(void*)`, call `hk_bench_run`.
2. Save it as `tools/bench/bench_<name>.c`. That makes it goal `bench-<name>` and
   part of `make bench`.

Google Benchmark and hyperfine are not used; add one only if `clock_gettime`
variance proves insufficient.
