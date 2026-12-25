// Finding the address to hook when all you have is a name or a table slot.

#ifndef HOOKKIT_RESOLVER_H
#define HOOKKIT_RESOLVER_H

#include <string.h>

#include "HookKitBase.h"
#include "HookKitPlan.h"
#include "HookKitRuntime.h"

#ifdef __cplusplus
extern "C" {
#endif

// Looks in the loaded image with exactly that path, or in all of them when it is
// NULL. `symbol_name` may leave out the leading underscore, and private symbols
// are found too.
hk_status_t hk_runtime_find_symbol(
    hk_runtime_t *runtime,
    const char *image_path,
    const char *symbol_name,
    void **out_address);

// C++ vtable and Swift witness table slots are signed on arm64e in ways that
// cannot be found out from the slot, so HookKit does not patch them. Read the slot
// and hook the function it leads to instead. Calls the compiler made direct are
// covered that way too.

typedef enum {
    HK_FUNCTION_SLOT_CODE = 0,
    // Swift async functions, whose pointers are signed as data.
    HK_FUNCTION_SLOT_ASYNC = 1,
} hk_function_slot_kind_t;

// The address is one to hook, not to call: it is not signed. NULL, and
// HK_STATUS_UNAVAILABLE, when the slot cannot be read or does not lead to code.
hk_status_t hk_resolve_function_slot(const void *const *slot,
                                     hk_function_slot_kind_t kind,
                                     void **out_address);

// `vtable` is what an object points at, and `slot_index` counts virtual functions
// from there. Whether the vtable has that many cannot be checked.
static inline hk_status_t hk_cxx_vtable_entry(const void *const *vtable,
                                              uint32_t slot_index,
                                              void **out_address) {
    if (!vtable || !out_address ||
        (uint64_t)slot_index > ((uint64_t)SIZE_MAX / sizeof(void *)) - 1) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    return hk_resolve_function_slot(vtable + slot_index,
                                    HK_FUNCTION_SLOT_CODE, out_address);
}

// `requirement_index` counts the protocol's requirements, which follow the
// conformance descriptor. Whether the table has that many cannot be checked.
static inline hk_status_t hk_swift_witness_entry(const void *const *witness_table,
                                                 uint32_t requirement_index,
                                                 bool asynchronous,
                                                 void **out_address) {
    if (!witness_table || !out_address ||
        (uint64_t)requirement_index > ((uint64_t)SIZE_MAX / sizeof(void *)) - 2) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    return hk_resolve_function_slot(
        witness_table + (size_t)requirement_index + 1,
        asynchronous ? HK_FUNCTION_SLOT_ASYNC : HK_FUNCTION_SLOT_CODE,
        out_address);
}

// Fills in a hook of a resolved function that keeps the original callable. False
// if `entry` or `replacement` is NULL.
static inline bool hk_resolved_entry_spec_init(hk_hook_spec_t *spec,
                                               const char *stable_hook_id,
                                               void *entry,
                                               void *replacement) {
    if (!spec || !entry || !replacement) {
        return false;
    }
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = sizeof(*spec);
    spec->struct_version = HK_ABI_VERSION_3_0;
    spec->stable_hook_id = stable_hook_id;
    spec->target_kind = HK_TARGET_FUNCTION_ADDRESS;
    spec->target.address.struct_size = sizeof(spec->target.address);
    spec->target.address.struct_version = HK_ABI_VERSION_3_0;
    spec->target.address.address = (uintptr_t)entry;
    spec->target.address.may_strip_pac_or_thumb_state = true;
    spec->replacement = replacement;
    spec->required_reach = HK_REACH_ENTRYPOINT;
    spec->preferred_reach = HK_REACH_ENTRYPOINT;
    spec->original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    spec->continuation_policy = HK_CONTINUATION_ANY;
    spec->availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec->role = HK_OPERATION_MANDATORY;
    return true;
}

#ifdef __cplusplus
}
#endif

#endif // HOOKKIT_RESOLVER_H
