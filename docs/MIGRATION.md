# Migrating a Tweak to HookKit 3

HookKit 3 is C-first. Pure Logos tweaks migrate with no source rewrite for
`%hook`. Raw provider calls need a manual port to the C 3.0 plan API; the old
provider-call compatibility shim is gone.

On the retained Objective-C facade? `HKSubstitutor` keeps only the surface
Shadow 3.7.6 uses. See `docs/3.0/LEGACY_ABI.md`. The rest of this document is
for Logos and Substrate tweaks that did not use HookKit.

## 1. Install HookKit into Theos (once)

```sh
make install-theos            # all 4 lanes, framework + hookkit Logos generator
# or one lane:
bash tools/release/install-theos.sh rootless
```

See the [lane framework paths](../README.md#install-into-theos).

Every lane links `MyTweak_EXTRA_FRAMEWORKS += HookKit`. Legacy needs this
before `common.mk`:

```make
override THEOS_LIBRARY_PATH := $(THEOS)/lib/iphone/rootful-legacy
include $(THEOS)/makefiles/common.mk
ADDITIONAL_CFLAGS += -F$(THEOS)/lib
ADDITIONAL_LDFLAGS += -F$(THEOS)/lib
```

## 2. Migrate by tweak type

### A. Pure Logos (`%hook` / `%orig`): no source change

```make
# Tweak.mk: 2 lines, reversible
Tweak_EXTRA_FRAMEWORKS += HookKit
Tweak_LOGOSFLAGS += -c generator=hookkit
```

```objc
// Tweak.x: unchanged
#import <logos/logos.h>
%hook SBApplication
- (void)launch { %orig; NSLog(@"hooked"); }
%end
%ctor { %init; } // hookkit generator emits HookKit plan inline; no CydiaSubstrate link
```

The `hookkit` generator replaces MobileSubstrate's
`__asm__(".linker_option \"-framework\", \"CydiaSubstrate\"")` with HookKit and
calls `_hk_hookkit_hook_message` with an `HK_INSTALL_CONTEXT_EARLY_PROCESS`
runtime. Remove the 2 lines to go back to Substrate. Verify:

```sh
otool -l .theos/obj/.../Tweak.dylib | grep -A1 LC_LOAD_DYLIB  # shows HookKit, not CydiaSubstrate
```

### B. Raw calls (`MSHookFunction`, `substitute_hook_functions`, `LHHookFunctions`, `LBHookMessage`, memory): manual C 3.0 port

There is no hijack header. Rewrite each raw call as an explicit HookKit plan:

```objc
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
// `spec` is a fully initialized hk_hook_spec_t; see tests/device for examples
hk_plan_add_hook(plan, &spec, &hook);
hk_plan_analyze(plan, NULL);
hk_plan_prepare(plan, NULL);
hk_plan_commit(plan, NULL);

hk_hook_result_t result;
hk_hook_copy_result(hook, &result);
if (result.outcome == HK_OUTCOME_ACTIVE) {
    void *original = hk_original_slot_load(hk_hook_original_slot(hook));
}
```

For several hooks, add every spec to the same plan and commit once. Inspect
each hook result; the plan's aggregate API status is not a per-target verdict.

## 3. Automated

```sh
python3 tools/migrate.py --check Tweak.x Makefile       # report counts, what would change
python3 tools/migrate.py --apply Tweak.x Makefile       # adds the 2 Makefile lines
python3 tools/migrate.py --revert Tweak.x Makefile      # removes them
python3 tools/migrate.py --check --all                  # scans *.x *.xm *.m *.mm Makefile *.mk
```

`migrate.py` only rewrites the Makefile. It reports raw provider calls for a
manual C 3.0 port; there is no shim to insert. It is idempotent and dry-run by
default (`--check`).

## 4. Recompile and verify

```sh
make clean && make package
make test                    # host tests
bash tools/release/check_exports.sh # verifies the export allowlist
```

Device: `tests/device/device_lifecycle_smoke.c` and
`tests/device/device_objc_smoke.m` show the runtime, plan and original-slot
pattern.

## 5. FAQ

* **Routing?** `hk_runtime_create()` auto-routes;
  `hk_runtime_create_with_backend_override()` pins IDs
  (`README.md#backend-routing`).
* **Retrying another route?** Only when `hk_hook_result_refused_cleanly(&r)` is
  true. Never after `PARTIAL` or `UNKNOWN`
  (`README.md#backend-routing`).
* **Shared runtime?** `hk_shared_runtime()` returns the process singleton; see
  `HookKitRuntime.h`.
* **Import-slot artifacts?** `hk_artifact_is_import_slot(&a)` filters the
  snapshot from `hk_report_copy_artifacts(report, &snap)`.
* **Calling the original?** `%orig` is unchanged. Raw code reads the installed
  original with `hk_original_slot_load()`.
* **Back to Logos?** Delete the 2 `Makefile` lines. Theos Logos again emits the
  `CydiaSubstrate` link and the source is unchanged.
* **Inheritance?** See `HookKitObjC.h`; an inherited hook needs both the
  `hookkit:allow_inherited` annotation and
  `%config hook_inheritance=allow_inherited`.
