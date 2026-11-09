# HookKit 3.0 — Legacy Compatibility Policy

Status: **reduced to the Shadow contract**. The only Objective-C compatibility
surface is the `HKSubstitutor` API that Shadow 3.7.6 actually calls. Current
Shadow uses the C 3.0 API (`<HookKit/HookKit.h>`) directly. Everything else
from the v1/v2 surface is removed: the six v1 module classes, Modulous plugin
loading, category/strategy routing, memory and Swift facade selectors, and
the old provider-call shim.

## Retained Objective-C surface

`#import <HookKit.h>` exposes `hookkit_status_t`, `hookkit_lib_t`,
`HKImageRef`, and `HKSubstitutor`:

- `+ getAvailableSubstitutorTypes`
- `+ getSubstitutorTypeInfo:`
- `+ defaultSubstitutor`
- `@property types` (`setTypes:`)
- `- initLibraries`
- `- hookMessageInClass:withSelector:withReplacement:outOldPtr:`
- `- hookFunction:withReplacement:outOldPtr:`
- `- openImage:`, `- closeImage:`, `- findSymbolInImage:symbolName:`
- `@property batching`, `- executeHooks`

Macros: `HK_SUBSTITUTOR`, `HKEnableBatching`, `HKDisableBatching`,
`HKExecuteBatch`, `HKHookMessage`, `HKOpenImage`, `HKFindSymbol`,
`HKCloseImage`.

The header guard remains `hookkit_h`; Shadow tests it with
`#ifdef hookkit_h`.

## Behavior

- Type tokens from `getAvailableSubstitutorTypes` are opaque per-engine bits.
  `getSubstitutorTypeInfo:` returns `id`, `name`, `type`, `selectable` rows.
  `setTypes:` selects one of those bits for the instance; `HK_LIB_NONE`
  leaves automatic routing. `initLibraries` is a compatibility no-op.
- Message hooks are facade-native and dispatch class methods through the
  metaclass. Function hooks are C function-address hooks.
- Batching is queue-always: while `batching` is `YES`, every message/function
  call is queued and returns `HK_OK` meaning accepted. `executeHooks` drains
  the queue through one plan lifecycle and publishes `old_ptr` only for
  successful or early-published operations. `HK_ERR_PARTIAL` means
  some-but-not-all succeeded.
- A clean refusal reports `HK_ERR_NOT_SUPPORTED` and clears the caller's
  `old_ptr`. `HK_ERR_PARTIAL` and `HK_ERR` from a mutating call are terminal.
- `openImage:` returns an owned handle for a currently loaded image, or
  `NULL`. Handles are single-threaded and closed exactly once. Symbol lookup
  uses the shared HookKit runtime catalog; `image == NULL` searches all loaded
  images. Names are Substrate-style (C symbols without the leading
  underscore).

## Removed surface

- The six v1 module classes and their headers. No v1 module ABI is
  preserved.
- The old provider-call hijack shim and its C entry points.
- Category and strategy routing, all convenience constructors, active
  type/strategy reporting, memory and Swift facade selectors, multi-symbol
  lookup, and last-error reporting.
- Modulous bundle loading and provider identity.

Source or binaries that used the removed selectors must port to the retained
`HKSubstitutor` surface or the C 3.0 API.

## Framework identity

Canonical 3.0 build: `@rpath/HookKit.framework/HookKit`,
`current_version = 3.0.5`, `compatibility_version = 2.5.1`. The only legacy
Objective-C class exported is `HKSubstitutor`; the `hk_*` C ABI is exported in
full. `packaging/exports/export-HookKit.list` is the enforced release
contract (`tools/release/check_exports.sh`); `packaging/abi/HookKit.tbd`
records the matching linker-visible surface.

Every package is version `3.0.5-1`. Canonical modern packages conflict with
and replace `me.jjolano.fmwk.hookkit.legacy`; the legacy package reciprocally
conflicts with, replaces, and provides `me.jjolano.fmwk.hookkit`.

## Test system pointer

`tests/device/device_shadow376_compat.m` models the actual Shadow 3.7.6 call
profile. `tests/device/device_legacy_abi.m` and
`tests/device/device_legacy_facade.m` cover the retained `HKSubstitutor`
surface. `tests/host/test_legacy_bridge.c` covers the facade's single and
batched function path against a fake relocating-inline engine.
`tools/release/check_shadow376_compat.sh` checks the retained markers against
Shadow 3.7.6 and rejects retired selectors in the header. Historical ABI
snapshots and selector/type-encoding comparisons are not release-gated.
