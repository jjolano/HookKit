// Minimal loaded-image symbol lookup for native HookKit 3 consumers.

#ifndef HOOKKIT_RESOLVER_H
#define HOOKKIT_RESOLVER_H

#include <string.h>

#include "HookKitBase.h"
#include "HookKitPlan.h"
#include "HookKitRuntime.h"

#ifdef __cplusplus
extern "C" {
#endif

// Finds a symbol in a currently loaded image without creating a hook.
// `image_path == NULL` searches the loaded-image set; otherwise the match is
// an exact loaded path. Names use the same C/Mach-O normalization as HookKit
// symbol targets, and private symbols are allowed. Returns HK_STATUS_UNAVAILABLE
// when the image or symbol cannot be resolved.
hk_status_t hk_runtime_find_symbol(
    hk_runtime_t *runtime,
    const char *image_path,
    const char *symbol_name,
    void **out_address);

// A dispatch-table slot can be read without mutating it. The caller then
// feeds the returned implementation pointer to an ordinary address target;
// the relocating entry engine handles the actual hook. That composition is
// deliberate: C++ vtable and Swift witness slots are PAC-signed on arm64e
// with per-slot discriminators the process cannot recover, so patching the
// table itself would require caller-supplied signing metadata. Reading the
// slot and hooking the implementation entry works on both arm64 and arm64e.

typedef enum {
    // Ordinary function pointer: ptrauth key IA when authenticated.
    HK_FUNCTION_SLOT_CODE = 0,
    // Swift async witness entry: the runtime signs these with the data key.
    HK_FUNCTION_SLOT_ASYNC = 1,
} hk_function_slot_kind_t;

// Reads `*slot`, strips pointer authentication, and verifies the result is
// executable. Returns HK_STATUS_UNAVAILABLE when the slot or implementation
// is unreadable/non-executable. `*out_address` is cleared on failure.
// The returned pointer is a hook target, not a directly callable original;
// use the hook's published original for calls.
hk_status_t hk_resolve_function_slot(const void *const *slot,
                                     hk_function_slot_kind_t kind,
                                     void **out_address);

// C++ Itanium ABI vtable address point. `vtable` is the pointer used by the
// object (or the `_ZTV...` symbol address); `slot_index` is zero-based into
// the virtual-function entries and must be inside the real table -- the
// helper guards address-arithmetic overflow, not object bounds.
// Direct/non-virtual calls still need an entrypoint hook; this resolves the
// virtual-dispatch implementation.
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

// Swift protocol witness table. `requirement_index` is zero-based into the
// protocol's requirements; slot 0 of the table is the conformance descriptor,
// so this helper does not expose raw table indexing. `asynchronous` selects
// the data-key recipe used by async witness entries. The caller must ensure
// the requirement index is inside the actual witness table.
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

// Builds an address-target spec for a resolved implementation. The target
// requires entrypoint reach and asks for a callable continuation, which is
// what the relocating engine provides. Returns false for a null entry or
// replacement; the caller still owns `stable_hook_id` and the strings.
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
