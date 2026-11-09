# HookKit 3.0 — Migrate a generic tweak (2 min)

HookKit 3 is C-first. Pure Logos tweaks migrate with **no source rewrite** for
`%hook`. Raw provider calls need a **manual port** to the C 3.0 plan API; the
old provider-call compatibility shim is gone.

**Already on the retained Objective-C facade?** `HKSubstitutor` keeps exactly
the surface Shadow 3.7.6 uses (type discovery/selection, `initLibraries`,
batching, message/function hooks, image/symbol lookup). The v1 module classes,
Modulous loading, category/strategy routing, memory and Swift facade
selectors, and the old compatibility shim are removed. See
`docs/3.0/LEGACY_ABI.md`. The rest of this document is for Logos/Substrate
tweaks that never used HookKit.

## 1. Install HookKit into Theos (once)

```sh
make install-theos            # all 4 lanes, framework + hookkit Logos generator
# or one lane:
bash tools/release/install-theos.sh rootless
```

Lane → framework path (`README.md:Install into Theos` — do not drift):
* `rootful-modern` → `$THEOS/lib/HookKit.framework` (default)
* `rootful-legacy` → `$THEOS/lib/iphone/rootful-legacy/HookKit.framework`
* `rootless` → `$THEOS/lib/iphone/rootless/HookKit.framework`
* `roothide` → `$THEOS/lib/iphone/roothide/HookKit.framework`

Every lane links `MyTweak_EXTRA_FRAMEWORKS += HookKit`. Legacy needs before `common.mk`:

```make
override THEOS_LIBRARY_PATH := $(THEOS)/lib/iphone/rootful-legacy
include $(THEOS)/makefiles/common.mk
ADDITIONAL_CFLAGS += -F$(THEOS)/lib
ADDITIONAL_LDFLAGS += -F$(THEOS)/lib
```

## 2. Migrate — pick your tweak type

### A. Pure Logos (`%hook` / `%orig`) — no source change

```make
# Tweak.mk — 2 lines, reversible
Tweak_EXTRA_FRAMEWORKS += HookKit
Tweak_LOGOSFLAGS += -c generator=hookkit
```

```objc
// Tweak.x — unchanged
#import <logos/logos.h>
%hook SBApplication
- (void)launch { %orig; NSLog(@"hooked"); }
%end
%ctor { %init; } // hookkit generator emits HookKit plan inline; no CydiaSubstrate link
```

`hookkit` generator replaces `MobileSubstrate`'s `__asm__(".linker_option \"-framework\", \"CydiaSubstrate\"")` with HookKit, and calls `_hk_hookkit_hook_message` (singleton `HK_INSTALL_CONTEXT_EARLY_PROCESS`). Remove the 2 lines → back to Substrate. Verify:

```sh
otool -l .theos/obj/.../Tweak.dylib | grep -A1 LC_LOAD_DYLIB  # shows HookKit, not CydiaSubstrate
```

### B. Raw calls (`MSHookFunction` / `substitute_hook_functions` / `LHHookFunctions` / `LBHookMessage` / memory) — manual C 3.0 port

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
python3 tools/migrate.py --check --all                  # scans *.x *.xm Makefile*
```

`migrate.py` only rewrites the Makefile. Raw provider calls are reported for a
manual C 3.0 port; there is no shim to insert. Idempotent, dry-run by default
(`--check`).

## 4. Recompile & verify

```sh
make clean && make package
make test                    # host tests
bash tools/release/check_exports.sh # packaging/abi/HookKit.tbd unchanged
```

Device: `tests/device/device_lifecycle_smoke.c` /
`tests/device/device_objc_smoke.m` pattern — runtime + plan + orig slot.

## 5. FAQ

* **Routing?** `hk_runtime_create()` auto-routes; `hk_runtime_create_with_backend_override()` pins IDs (`README.md:Backend routing`).
* **Retrying another route?** Only when `hk_hook_result_refused_cleanly(&r)` — i.e. `mutation==HK_MUTATION_NONE && (outcome==HK_OUTCOME_NO_ROUTE||outcome==HK_OUTCOME_FAILED_SAFE)`. Never after `PARTIAL`/`UNKNOWN` (`README.md:Backend routing`).
* **Shared runtime?** `hk_shared_runtime()` is the process singleton (`HK_INSTALL_CONTEXT_EARLY_PROCESS`, `pthread_once` memo). Prefer it over per-TU statics; cuts per-hook `calloc+HKIDs` cost.
* **Import-slot artifacts?** `hk_artifact_is_import_slot(&a)` — iterate `hk_report_copy_artifacts(report,&snap); for(size_t i=0;i<hk_artifact_snapshot_count(snap);i++){hk_artifact_t a; hk_artifact_snapshot_copy_at(snap,i,&a); if(hk_artifact_is_import_slot(&a))/* import slot */; } hk_artifact_snapshot_release(snap);` No new `hk_artifact_t` kind.
* **Calling original?** `%orig` unchanged. Raw: read the installed original with `hk_original_slot_load`.
* **Memory patching?** Use `HK_TARGET_MEMORY_PATCH` with caller-supplied `expected_bytes`; commit revalidates before writing.
* **Back to Logos?** Delete the 2 `Makefile` lines. Theos Logos again emits `CydiaSubstrate` link, source unchanged.
* **Inheritance?** Default `HK_OBJC_LOCAL_METHOD_ONLY` (safe). Opt-in per-method `__attribute__((annotate("hookkit:allow_inherited")))` gated by `%config hook_inheritance=allow_inherited` (i.e. both required). Widening blast radius: an inherited hook may attach to a superclass impl and affect all subclasses — use only when you intend that.
