# Runtime Footprint

## What stays allocated

- A prepared hook that is never committed, or whose target changed before the
  commit, gives its trampoline back: a pool slot becomes free again, an anonymous
  page is unmapped.
- Once a commit may have written the target (`COMPLETE`, `PARTIAL` or `UNKNOWN`),
  its trampoline and original slot stay for the rest of the process. Releasing the
  plan, hook or runtime does not free them.
- Every relocating hook uses a whole page, 16 KB on current devices. The first 8
  within reach use the pages built into the framework (`src/platform/HKPlatformPages.c`),
  which are file-backed.
- The artifacts of commits are kept in a process-wide ledger that only grows.
- Import rebinding keeps the last 4 mapped image files, the last 8 lookups, and
  one index of the live shared cache (`src/engines/HKRebindUses.c`,
  `src/resolvers/HKDyldCachePatches.c`).

## Measuring

[BENCH.md](BENCH.md) covers time. For allocations, on Linux:

```sh
python3 tests/host/bench_footprint.py --trials 5 test-plan-prepare test-plan-commit
```

This repeats whole test suites in one process and counts allocation calls and
requested bytes. The numbers include the suites' own fixtures and say nothing about
live bytes, RSS or devices. Compare them only between two builds of the same suite.

## Shared-cache lookup

`make bench-resolvers BENCH_ARGS="--iters 100"` on a Linux x86-64 host, with a
synthetic cache of 2048 images:

| Case | Median |
| --- | ---: |
| `cache_64_importers_index`: one symbol in 64 importers | 43.2 us |
| `cache_64_importers_per_call`: the same without the index | 132.5 ms |
| `cache_32sym_64imp_index`: per lookup, 32 symbols in 64 importers | 670 ns |

On a device, page faults in the shared cache add to this.
