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

2026-12-25, iPhone 7 (iPhone9,3), iOS 15.8.3, rootless, arm64. Commit `80a661d`,
with the `rootless` framework that `make install-theos` staged. Every test ran five
times, each in a new process, and all 160 processes passed.

| Coverage | Linkage |
| --- | --- |
| Image catalog; import rebinding | Source-linked |
| Trampoline lifetime, pool use and simulated failures, 10 modes | Source-linked |
| 2.x bridge with injected failures | Source-linked |
| This probe, 5 modes including `prepare-refusal` | Packaged framework |
| Plan lifecycle, Objective-C, symbol lookup, rebind adapter | Packaged framework |
| Swift: synthetic metadata; a real class by index and by name | Packaged framework |
| Dobby, Gum and ElleKit, also with the trampoline pool used up | Packaged framework |
| 2.x facade, Shadow 3.7.6 profile, 1.x ABI, 16 hooks at once | Packaged framework |
| The provider libraries by themselves | Neither |
| Hooking 32 functions while 3 threads call them (`running-code`) | Source-linked |
| Pausing threads and routing, standalone probe below | Packaged framework |

There were 101 images. The executable regions went from 17 to 20 for an inline hook
and stayed at 17 for memory and Objective-C ones.

Framework SHA-256:
`112e3c9fea8d359b70b7f39813ebdb722eda6697f1a70a122202a972f2824874`.

Hooking a function while other threads run it, 2026-12-25 on the same device:
HookKit's own engine pauses the other threads during the write, as does Gum and
ElleKit; Dobby does not. A standalone probe (own processes, sources not in the
repository) ran 3 threads for 20 ms against a hooked function (`target`) or a
different function on its 16 KB page (`neighbour`):

| Engine | Idle | Neighbour | Target |
| --- | ---: | ---: | ---: |
| HookKit (before pausing) | 30/30 | 0/30 | 1/30 |
| HookKit (pausing) | 10/10 | 10/10 | 10/10 |
| Dobby | 30/30 | 1/30 | 4/30 |
| Gum | 30/30 | 30/30 | 30/30 |
| ElleKit | 30/30 | 30/30 | 30/30 |

The failures were SIGBUS. The thread probe used the rootless package with
pausing and the order Gum, ElleKit, Dobby, SHA-256
`eaaa4520755ec6637ed7e5c18409a7ebcbd33c4f08a4f7681ec77eab9e8864f7`.
Pausing cost 52 us per write against 16 us with no other threads and 278 us
against 46 us with 50. Before the routing change, automatic routing picked Dobby
for the early-process and main-thread contexts: early-process crashed 10/10 in
neighbour and target, and main-thread crashed 10/10 in target and 9/10 in
neighbour (one run survived). It now tries Gum and ElleKit, then HookKit's own
engines, and Dobby after them; on this device it picked Gum in all four contexts
and passed 10/10. `running-code` passed 10/10 in a new process, and once more 5/5
after the routing change. On the 3700 dlsym-resolved executable functions the
probe checked, HookKit's own engine prepared none: 3535 refused as error 200
(no trampoline in branch reach), 138 target too short, 23 trap stubs, 4
misaligned. Before leaf submap protections were read, provider preflight saw the
shared-cache parent as read-only; Gum prepared 283, ElleKit 220 and Dobby
accepted 209.

With Dobby moved after the built-in engines, the final rootless package
(SHA-256
`83520390084152c0eb90c6396c6dd39de8364786c8718c9b4c2dcd6ca25f7ed9`) was verified
on the device. The runtime engine order was `objc`, `fishhook`, `memory`,
`provider-gum`, `provider-ellekit`, `inline-terminal`, `inline-relocating`,
`inline-static`, `objc-entry`, `objc-entry-static`, `provider-dobby`,
`provider-substitute`. Default routing selected `provider-gum`; restricting the
runtime to `HookKit,dobby` selected and committed `inline-relocating`, with the
original callable. `device_provider_lifecycle` passed its new order check and
all three providers (Dobby, Gum, ElleKit). Shadow 4.0.0's suite with the
installed framework (SHA-256
`4f29478222e55b9fececd24f1a270d3068c8d7ab7c960f09cfcfb490b10bc8ca`) and with
this final one both gave `203 passed, 0 failed, 126 skipped, 3 unsupported`;
three runs used the final framework, and the installed one was restored with the
same hash and owner. The final rootless package was then installed on the device
as `me.jjolano.fmwk.hookkit 3.0.5-1`; the installed framework has SHA-256
`83520390084152c0eb90c6396c6dd39de8364786c8718c9b4c2dcd6ca25f7ed9` (`root:wheel
775`).

After searching for trampoline holes above and below the target and reading
leaf submap protections, a temporary run with the next rootless package
(SHA-256
`8d85aa08a57cfa0d358d86b40b55c2518b178e12fa2f39727b47bd19a8e8ecf9`) prepared 309
of the same 3700 functions with HookKit's own engine: error 200 fell from 3535
to 3226, while 138 target-too-short, 23 trap stubs and 4 misaligned remained.
Gum prepared 3696, ElleKit 2804 and Dobby 2661. A temporary hook of
`dispatch_get_current_queue` prepared, committed and verified with
`inline-relocating`; its entry returned the replacement value and the original
slot remained callable. The rootless package was then installed as
`me.jjolano.fmwk.hookkit 3.0.5-1` (`hookkit-rootless.deb` SHA-256
`bb3e163fc9d9fb0de9b8057c65247a78bba0e93b73f454b5b6ccafd8ecbcdd0c`); the
installed framework has SHA-256
`8d85aa08a57cfa0d358d86b40b55c2518b178e12fa2f39727b47bd19a8e8ecf9` (`root:wheel
775`).

The optimized rootless package (`hookkit-rootless.deb` SHA-256
`06a412d458ca7a5d2516cf1a8bb8f292b637a4e98e84ac1f0bf48d3f761e6484`, framework
SHA-256
`8ee041a8b4fee01f4ce8684165b2ea08e86c75ce52793a6fb6b63e0eb68740fd`, `root:wheel
775`) was installed as `me.jjolano.fmwk.hookkit 3.0.5-1`. On the device, the
combined shared-cache range check took 5.56 ms versus 10.77 ms for separate
readable/executable checks; thread-self lookup took 4.4 ns versus 661.9 ns. Code
writes with 0/5/20/50 other threads were within noise: 22.0/65.2/164.9/303.5 us
versus 21.9/77.8/176.7/303.3 us.

Never run on a device: arm64e, armv7 and armv7s, and a kernel that refuses or
fails a write halfway. Hooking a function while another thread executes it is
covered by `running-code` on the device and the live macOS test in CI; the
standalone probe above adds other layouts, engines and write cost.
