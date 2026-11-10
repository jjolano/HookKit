// Read-only function-pointer slot resolution. See HookKitResolver.h for why
// this does not patch dispatch tables: arm64e C++ vtable and Swift witness
// slots are signed with per-slot discriminators the process cannot recover.

#include "../../include/HookKit/HookKitResolver.h"

#include "../internal/HKPointerAuth.h"
#include "../native/hk_native.h"

hk_status_t hk_resolve_function_slot(const void *const *slot,
                                     hk_function_slot_kind_t kind,
                                     void **out_address) {
    if (!out_address) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_address = NULL;
    if (!slot ||
        (kind != HK_FUNCTION_SLOT_CODE && kind != HK_FUNCTION_SLOT_ASYNC)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }

    if (!hk_native_range_readable(slot, sizeof(*slot))) {
        return HK_STATUS_UNAVAILABLE;
    }

    const uintptr_t raw = (uintptr_t)*slot;
    if (raw == 0) {
        return HK_STATUS_UNAVAILABLE;
    }

    const uintptr_t implementation =
        kind == HK_FUNCTION_SLOT_ASYNC
            ? hk_pac_strip_key(raw, HK_PAC_KEY_DA)
            : hk_pac_strip_code(raw);
    if (implementation == 0 ||
        !hk_native_range_executable((const void *)implementation,
                                    sizeof(uint32_t))) {
        return HK_STATUS_UNAVAILABLE;
    }

    *out_address = (void *)implementation;
    return HK_STATUS_OK;
}
