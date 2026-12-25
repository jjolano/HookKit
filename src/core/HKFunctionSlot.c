#include "../../include/HookKit/HookKitResolver.h"

#include "../internal/HKPointerAuth.h"
#include "../native/hk_native.h"

hk_status_t hk_resolve_function_slot(const void *const *slot,
                                     hk_function_slot_kind_t kind,
                                     void **out_address) {
    if (out_address) {
        *out_address = NULL;
    }
    if (!out_address || !slot ||
        (kind != HK_FUNCTION_SLOT_CODE && kind != HK_FUNCTION_SLOT_ASYNC)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (!hk_native_range_readable(slot, sizeof(*slot))) {
        return HK_STATUS_UNAVAILABLE;
    }
    // An async slot points at a descriptor, so it is signed as data.
    const uintptr_t implementation = hk_pac_strip_key(
        (uintptr_t)*slot,
        kind == HK_FUNCTION_SLOT_ASYNC ? HK_PAC_KEY_DA : HK_PAC_KEY_IA);
    if (!hk_native_range_executable((const void *)implementation, 4)) {
        return HK_STATUS_UNAVAILABLE;
    }
    *out_address = (void *)implementation;
    return HK_STATUS_OK;
}
