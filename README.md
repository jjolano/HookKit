# HookKit

HookKit is a C-first iOS hooking runtime. A caller creates a runtime, builds a
plan, then analyzes, prepares, and commits explicit hook requests. Results
state exactly whether a target changed.

```c
#include <HookKit/HookKit.h>

hk_runtime_t *runtime = NULL;
hk_plan_t *plan = NULL;
hk_hook_t *hook = NULL;

hk_runtime_config_t config = {
    .struct_size = sizeof(config),
    .struct_version = HK_ABI_VERSION_3_0,
    .install_context = HK_INSTALL_CONTEXT_EARLY_PROCESS,
};

hk_runtime_create(&config, &runtime);
hk_plan_create(runtime, NULL, &plan);
hk_plan_add_hook(plan, &spec, &hook); // `spec` is a fully initialized hk_hook_spec_t
hk_plan_analyze(plan, NULL);
hk_plan_prepare(plan, NULL);
hk_plan_commit(plan, NULL);
```

Read `hk_hook_result_t` with `hk_hook_copy_result()` after each stage. API
status says whether a call completed; `outcome` and `mutation` say what
happened to the individual target.

## Backend routing

`hk_runtime_create()` uses normal automatic routing. Discover currently
available IDs with `hk_runtime_enumerate_backends()`.

`hk_runtime_create_with_backend_override()` accepts a comma/space-separated,
strict per-runtime ID list. Only those function/memory engines remain
eligible; the built-in Objective-C engine remains eligible. An empty or
all-invalid list intentionally leaves no function/memory route. `NULL` means
automatic routing.

```c
hk_runtime_create_with_backend_override(
    &config, "ellekit", &runtime);
```

Strict selection does not fall through to an unselected engine. A caller may
only retry another route after the failed hook result reports
`HK_MUTATION_NONE`; `PARTIAL` and `UNKNOWN` are terminal because the target
may have changed.

## Engines

The runtime includes built-in Objective-C dispatch, Objective-C entry
(`objc-entry` and `objc-entry-static`, for direct IMP calls), import-rebinding
(`fishhook`), memory-patch (`memory`), terminal inline (`inline-terminal`),
relocating inline (`inline-relocating`) and static continuation
(`inline-static`) engines, plus provider adapters where available. Swift
vtables use the separate `HookKitSwift.h` API. C++ vtable and Swift witness
slots are resolved to their implementation with `hk_resolve_function_slot()`
and hooked as function entries; HookKit does not write those dispatch tables.
Dobby is excluded from the iOS 9–13 lane; the optional Frida Gum provider is
packaged separately on modern lanes.

Inline patching needs the process permissions appropriate for executable page
writes. HookKit's own engines pause the process's other threads while they write,
so the target may be running. Automatic routing tries Gum, ElleKit, then Dobby
and HookKit's own engines. Dobby does not pause other threads and faults one
running on the page it writes; without Gum or ElleKit it is still selected before
the built-in engines, so it is only safe at load time, before other threads run
code near the target. Function-entry engines report a clean refusal when they
can prove they have not changed a target; inspect the per-hook mutation state
rather than inferring it from a generic error.

## Headers

Use `<HookKit/HookKit.h>` for the C 3.0 umbrella. `<HookKit/HookKitObjC.h>`
is an opt-in typed `Class`/`SEL` convenience header; it is intentionally not
pulled into the C umbrella. `<HookKit.h>` is the Objective-C compatibility
umbrella and exposes exactly the `HKSubstitutor` surface Shadow 3.7.6 uses.
It does not import v1 module headers or a compatibility shim. New C code
wants `<HookKit/HookKit.h>`, not this one.

## Legacy compatibility

The retained Objective-C contract is exactly Shadow 3.7.6's `HKSubstitutor`
usage: type discovery and selection, `initLibraries`, batching, message and
function hooks, and image/symbol lookup. Current Shadow uses the C 3.0 API
instead. The six v1 module classes, Modulous bundle loading, category and
strategy routing, memory/Swift facade selectors, and the old provider-call
shim are removed; binaries or sources that used them must port to the retained
surface or the C 3.0 API.

```objc
#import <HookKit.h>

HKSubstitutor *hooks = [HKSubstitutor defaultSubstitutor];
void *original = NULL;
[hooks hookFunction:(void *)target withReplacement:(void *)replacement
          outOldPtr:&original];
HKHookMessage(cls, sel, (void *)imp, &original);
```

`docs/3.0/LEGACY_ABI.md` is the authoritative contract. Current compatibility
is covered by the shipped facade and headers, exact current export checks,
public-header compile tests, and device compatibility smokes. Historical
selector/type-encoding snapshots are not release-gated.

## Building

Requires [Theos](https://theos.dev). Build each package lane independently:

```sh
./build.sh rootful-legacy
./build.sh rootful-modern
./build.sh rootless
./build.sh roothide
```

`rootful-legacy` retains the iOS 9–13 architecture/toolchain lane. It is an
OS-support lane, not a pre-3.0 API package. Modern lanes build the optional
Gum provider package separately. Every lane runs host tests, package checks,
and exact export checks.

## Install into Theos

Run `make install-theos` to build all lanes and install their verified
frameworks beneath `$THEOS/lib`:

| Lane | Framework path | Consumer setup |
| --- | --- | --- |
| `rootful-modern` | `$THEOS/lib/HookKit.framework` | Default/rootful Theos scheme; no extra search path. |
| `rootful-legacy` | `$THEOS/lib/iphone/rootful-legacy/HookKit.framework` | Use the legacy library-root override below. |
| `rootless` | `$THEOS/lib/iphone/rootless/HookKit.framework` | `THEOS_PACKAGE_SCHEME=rootless`; resolved automatically. |
| `roothide` | `$THEOS/lib/iphone/roothide/HookKit.framework` | `THEOS_PACKAGE_SCHEME=roothide`; resolved automatically. |

Link every lane with `MyTweak_EXTRA_FRAMEWORKS += HookKit`. Modern rootful owns
the default path. Legacy deliberately lives separately: its old arm64e ABI
cannot share a framework with the modern rootful binary. Put this before the
consumer's `common.mk` include:

```make
override THEOS_LIBRARY_PATH := $(THEOS)/lib/iphone/rootful-legacy
include $(THEOS)/makefiles/common.mk

# Keep ordinary local frameworks available after HookKit is selected.
ADDITIONAL_CFLAGS += -F$(THEOS)/lib
ADDITIONAL_LDFLAGS += -F$(THEOS)/lib
```

Rootful and rootless binaries use `@rpath/HookKit.framework/HookKit`; Roothide
uses its required
`@loader_path/.jbroot/Library/Frameworks/HookKit.framework/HookKit` identity.

## Migrate an existing tweak

```sh
make install-theos                    # installs framework + hookkit Logos generator
```

* Pure Logos (`%hook`/`%orig`): add 2 lines to `Tweak.mk`: `Tweak_EXTRA_FRAMEWORKS += HookKit` and `Tweak_LOGOSFLAGS += -c generator=hookkit`. No source change.
* Raw `MSHookFunction`/`LHHookFunctions`/`substitute_hook_functions`/`LBHookMessage`/`MSHookMemory`/`LHPatchMemory`: port to the C 3.0 plan API (`<HookKit/HookKit.h>`); there is no compatibility shim.

* Legacy `HKSubstitutor` consumer: use the retained surface above, or port to the C 3.0 API.

See `docs/MIGRATION.md` (quick-start, C 3.0 port, `migrate.py`, revert).

## Verification

```sh
make test
bash tools/release/check_exports.sh
```

The public ABI is declared under `include/HookKit/`.
`packaging/abi/HookKit.tbd` and
`packaging/exports/export-HookKit.list` are the current release export
contract. Compatibility device smokes live under `tests/device/`.
