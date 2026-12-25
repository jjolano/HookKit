# Controlled Observability Baseline

`tests/device/device_observability.m` hooks its own data, class and functions
through the linked framework, one mode per process, and prints what changed in the
process. It checks correctness; it is neither a benchmark nor a measure of how
detectable a hook is.

## Mechanism Matrix

These are mechanism properties, not promises that every observation changes on
every install. Existing smokes are coverage references, not new duplicate suites.

| Mechanism | Unavoidable state on successful installation | Baseline / existing coverage | Gaps |
| --- | --- | --- | --- |
| Memory patch | Requested bytes change; original bytes and ownership/artifacts can remain retained | `memory`: four owned data bytes, expected-byte check, retained original bytes | Not an executable-memory patch; no callable original applies |
| ObjC IMP | Dispatch metadata changes the IMP, or `objc-entry` patches the resolved IMP's entry without touching metadata | `objc`: owned class, dispatch 7 -> 107 via original; `device-objc-smoke` covers deferred availability; `test-objc-entry-wired` covers the entry route | Entry route refuses inherited methods; shared IMPs widen the affected selector set |
| Relocating inline | Entry bytes change; displaced instructions and jump-back code exist in a continuation | `inline`: owned entry 9 -> 109 via original, continuation bytes/image, post-release calls | Near target only; does not force anonymous allocation or pool exhaustion |
| Static continuation | Entry bytes AND an already executable pool slot change; pool/continuation remain visible | `static`: public `inline-static` route, no-dynamic policy; existing `device-static-smoke` exercises internal pool seams | Static is not immutable text, zero memory cost, or unchanged VM topology; far/exhausted/blocked pool may refuse |
| Terminal inline | Entry bytes change; no callable original is supplied | `test-inline-engine`, `test-inline-wired` | No new terminal device mode; do not claim continuation coverage |
| Import rebinding | Selected import-slot pointers change; original entry need not change | `device-rebind-smoke` (`device_rebind.m`), `device-rebind-adapter-smoke` | No new VM/RSS measurements; does not reach saved pointers/direct calls. Future images require an explicit `hk_runtime_refresh_images()` plus drain; no automatic callback |
| Swift vtable | Selected metadata slot changes, not every Swift call site | `device-swift-real-smoke` | No new measurements; direct/inlined/witness dispatch and PAC coverage are separate. Witness slots can be resolved and entry-hooked, but are not table-patched |
| Provider inline | Entry/provider state changes; continuations, image loads or allocations depend on provider | Existing `device-provider*-smoke` targets | Not activated by this harness; provider internals may be only partly reported |

`device_smoke.m` remains legacy coverage, not a new provider matrix: despite its
historical labels, its first two function hooks pin the HookKit backend group,
which routes them to `inline-relocating`. It also contains a system-symbol
scenario, so the isolated runner deliberately does not execute it. Reused smokes
are not all strictly owned-target-only runners.

## What Is Measured

- `OBS` records raw bytes (four data bytes or the first 16 code bytes), current
  IMP/original pointers, dyld image count, executable leaf VM-region count and
  summed virtual sizes, and `MACH_TASK_BASIC_INFO.resident_size` in bytes.
- Phases: before runtime creation, analyzed, prepared, committed, plan/runtime
  released, and snapshots released. The framework, identity checks and target
  setup are already loaded/warmed at the first sample; this is NOT a pre-load
  baseline. No image-count assertion is made.
- VM enumeration uses `vm_region_recurse_64(mach_task_self(), ...)`, descends
  submaps and counts current executable leaf mappings, including shared-cache
  mappings. Counts can split/coalesce without adding executable bytes. This is
  not allocation accounting, private dirty memory, or a trace of transient W/X
  protection changes. Enumeration and dyld counts are not atomic snapshots.
- RSS includes runtime/catalog setup, allocator caching, page faults, output and
  snapshot copies. It is neither a retained-artifact byte count nor a causal
  per-hook cost. No RSS delta assertion or optimization claim is made.
- `RESULT`/`ARTIFACT` are public API reports, not independently verified complete
  process inventories. Numeric enums are in `HookKitResults.h` and
  `HookKitArtifacts.h`; effects print in hex. `ORIGINAL` independently uses
  `dladdr` and `getsectiondata` to report whether the pointer is in `__hktramp`.
- Behavioral assertions require active/complete installation, patched data or
  dispatch, and callable predecessors/continuations after plan/runtime release.
  Retained snapshots and a fresh process snapshot must agree in count; memory
  artifacts must still contain the original bytes. Inline modes additionally
  assert actual pool backing, reserved mapping extent and R-X protection,
  prepare/commit metadata identity, capability versus observed effects, and
  the target artifact's actual replacement pointer. Retained and process
  snapshots repeat those artifact checks after release. This does not validate
  every field of every artifact. Release is NOT unhook: live code, original slots,
  ownership and process artifacts persist. No restoration or trampoline reclaim
  is attempted; process exit is the cleanup boundary.
- A native inline/static clean refusal (NO_ROUTE/FAILED_SAFE, mutation NONE)
  prints `SKIP` and diagnostics, asserts unchanged target/behavior, and exits 77.
  The result is inspected after preparation: a clean refusal bypasses commit
  (including when the plan is FAILED), logging `commit-not-attempted`.
  Partial/unknown mutation and failed behavioral assertions fail the run. The
  runner accepts 77 but preserves it in the log; it is not a success result.
- `prepare-refusal` is a focused regression check, not a hook-success mode. It
  requests mismatched expected bytes on the owned data buffer, asserts analysis
  succeeded followed by FAILED_SAFE/HK_PLAN_FAILED during preparation, then
  checks unchanged bytes/behavior and zero retained/process artifacts after
  release without committing. It exits 0 only when those assertions pass.
  `ARTIFACT` distinguishes `artifact_size` from `mapping_size` in its output.

## Reproduce

Linux/Theos host, SDK 16.5, signed rootless arm64 build, iOS 15 minimum. Run from
the repository root. Builds are serial and never install globally:

```bash
work=$(mktemp -d /tmp/opencode/hookkit-observability.XXXXXX)
mkdir -p "$work/build"
make -j1 test > "$work/host-tests.log" 2>&1
make -j1 all LIBRARY_NAME= ARCHS=arm64 TARGET=iphone:clang:16.5:15.0 \
  THEOS_PACKAGE_SCHEME=rootless FINALPACKAGE=1 THEOS_BUILD_DIR="$work" \
  _THEOS_LOCAL_DATA_DIR="$work/build" > "$work/framework-build.log" 2>&1
make -j1 device-observability THEOS_OBJ_DIR="$work/build/obj" \
  DEVICE_FRAMEWORK_DIR="$work/build/obj" > "$work/probe-build.log" 2>&1
read -rs -p 'Device SSH password: ' SSHPASS
export SSHPASS
bash tools/run-observability.sh "$work/build/obj" mobile@10.0.1.160 \
  > "$work/device-measurements.log" 2>&1
unset SSHPASS
```

The runner needs host `sshpass` for password authentication (omit `SSHPASS` for
SSH keys), Theos `otool`, and device `mktemp`, `tar`, `sha256sum`. It creates a
fresh `/var/jb/tmp/hookkit-observability.*`, immediately logs the validated path
as `REMOTE_DIRECTORY` before transfer, transfers the framework and probe,
compares both SHA-256 hashes, then passes expected paths AND UUIDs for in-process
assertions on every launch. `@executable_path` loads the isolated framework.
Five launches per mode (including `prepare-refusal`) are followed by directory removal and an unchanged-hash
check of the installed framework. No `/var/mobile` executable mapping, global
device/Theos install, respring, preferences, or live trampoline cleanup.
If SSH becomes unreachable, the EXIT trap reports cleanup failure with the
explicit directory path; remove only
the logged temporary directory once connectivity returns.

Compile-only reuse checks (normal recipes link `.theos/obj/HookKit.framework`):

```bash
make -j1 device-objc-smoke device-static-smoke device-smoke \
  device-rebind-smoke device-rebind-adapter-smoke \
  DEVICE_SDK="$THEOS/sdks/iPhoneOS16.5.sdk" DEVICE_MIN=15.0
```

## Last device run

2026-09-07, iPhone 7 (iPhone9,3), iOS 15.8.3, rootless, arm64, before the sources
were reorganized into `src/platform` and one file per engine. **It has not been
repeated since.**

| Coverage | Linkage | Result |
| --- | --- | --- |
| Native lifetime and writer checks | Source-linked | 10 modes x 5 passed |
| This probe, including `prepare-refusal` | Packaged framework | 5 modes x 5 passed |
| Dobby, Gum and ElleKit | Packaged framework | 5 passed each |
| ElleKit with the trampoline pool used up | Packaged framework | 5 passed |
| Rebind writer smoke | Source-linked | 5 passed |
| Rebind adapter smoke | Packaged framework | 5 passed |
| Swift synthetic, real and facade | Packaged framework | 5 passed each |
| 2.x facade | Packaged framework | 5 passed |
| 2.x bridge with injected failures | Source-linked | 5 passed |

There were 101 images. The executable regions went from 17 to 20 for an inline hook
and stayed at 17 for memory and Objective-C ones.

Framework SHA-256, for all but the facade and bridge rows:
`e427d29b06a1ed087decd8525fb39ac6a37b4623933eb0843e88909b6d86bd6a`; for those two
`b5dfbed00b64c1d9897efd584f3f78633aebdc85829762ef3bde6a5b64781d17`.

Never run on a device: arm64e, armv7 and armv7s, a kernel that refuses or fails a
write halfway, and hooking a function while another thread executes it.
