#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "$0")/../.." && pwd)"
shadow_dir="${1:-$root/../shadow}"
shadow_tag=v3.7.6

# The facade contract is exactly Shadow v3.7.6's HKSubstitutor usage plus the
# current Shadow C 3.0 API. This check verifies both sides: Shadow still calls
# the retained selectors/macros, and this tree's compatibility header exposes
# exactly them (and none of the retired surface).

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

git -C "$shadow_dir" rev-parse --is-inside-work-tree >/dev/null 2>&1 ||
    fail "Shadow checkout not found: $shadow_dir"
shadow_pin="$(git -C "$shadow_dir" rev-parse "$shadow_tag:vendor/HookKit.framework" 2>/dev/null)" ||
    fail "Shadow tag $shadow_tag has no HookKit submodule pin"

require_shadow() {
    git -C "$shadow_dir" grep -Fq "$1" "$shadow_tag" -- \
        Shadow.dylib ShadowSettings.bundle ||
        fail "Shadow $shadow_tag no longer uses expected facade marker: $1"
}

require_header() {
    grep -Fq "$1" "$root/include/HookKit.h" ||
        fail "HookKit facade no longer exposes: $1"
}

reject_header() {
    if grep -Fq "$1" "$root/include/HookKit.h"; then
        fail "HookKit facade still exposes retired surface: $1"
    fi
}

# Shadow's own usage. MSHookFunction is Shadow's macro, not ours; require the
# hookFunction: selector it expands to instead of the Shadow-side #define.
for marker in \
    '#import <HookKit.h>' \
    'getAvailableSubstitutorTypes' \
    'getSubstitutorTypeInfo:' \
    'defaultSubstitutor' \
    'setTypes:' \
    'initLibraries' \
    'hookFunction:a withReplacement:b outOldPtr:c' \
    'HKEnableBatching()' \
    'HKDisableBatching()' \
    'HKExecuteBatch()' \
    'HKHookMessage' \
    'HKOpenImage' \
    'HKFindSymbol' \
    'HKCloseImage' \
    'HK_LIB_NONE'; do
    require_shadow "$marker"
done

# The retained header surface.
for marker in \
    '#ifndef hookkit_h' \
    '#import <HookKit/HookKitLegacyTypes.h>' \
    'HK_LIB_NONE' \
    'getAvailableSubstitutorTypes' \
    'getSubstitutorTypeInfo:' \
    'defaultSubstitutor' \
    'hookkit_lib_t types;' \
    'BOOL batching;' \
    'initLibraries' \
    'hookMessageInClass:' \
    'hookFunction:' \
    'openImage:' \
    'closeImage:' \
    'findSymbolInImage:' \
    'executeHooks' \
    'HKEnableBatching' \
    'HKDisableBatching' \
    'HKExecuteBatch' \
    'HKHookMessage' \
    'HKOpenImage' \
    'HKFindSymbol' \
    'HKCloseImage' \
    'HK_SUBSTITUTOR'; do
    require_header "$marker"
done

for marker in \
    'getAvailableCategories' \
    'getAvailableBackendIDs' \
    'substitutorWith' \
    'activeType' \
    'activeStrategy' \
    'HKHookFunction' \
    'HKHookMemory' \
    'HK_CAT_' \
    'HKStrategy' \
    'hookMemory:' \
    'getLibErrno:' \
    'findSymbolsInImage:' \
    'HookKitCore' \
    'HookKitModule' \
    'HookKitClassHook' \
    'HookKitFunctionHook' \
    'HookKitMemoryHook'; do
    reject_header "$marker"
done

grep -Fq 'hookkit_status_t' "$root/include/HookKit/HookKitLegacyTypes.h" ||
    fail "HookKitLegacyTypes.h does not define hookkit_status_t"
grep -Fq 'HKImageRef' "$root/include/HookKit/HookKitLegacyTypes.h" ||
    fail "HookKitLegacyTypes.h does not define HKImageRef"

printf 'PASS: Shadow %s pin %s facade markers all present in this tree\n' \
    "$shadow_tag" "$shadow_pin"
