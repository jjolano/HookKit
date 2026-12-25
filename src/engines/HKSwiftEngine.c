#include "../../include/HookKit/HookKitSwift.h"

#include <stdlib.h>

#include "../core/HKOwnership.h"
#include "../native/hk_swift.h"

#if defined(__APPLE__)
#include <objc/runtime.h>
#endif

struct hk_swift_plan {
    hk_swift_slot_plan_t slot;
};

static Class target_class(const hk_swift_target_t *target) {
#if defined(__APPLE__)
    if (!target->metadata && target->class_name) {
        return (Class)objc_getClass(target->class_name);
    }
#endif
    return (Class)target->metadata;
}

hk_status_t hk_swift_prepare(const hk_swift_target_t *target,
                             hk_swift_plan_t **out_plan) {
    if (out_plan) {
        *out_plan = NULL;
    }
    if (!target || !out_plan || target->struct_size < sizeof(*target) ||
        (target->name_kind != HK_SWIFT_NAME_MANGLED_EXACT &&
         target->name_kind != HK_SWIFT_NAME_DEMANGLED_SUBSTRING &&
         target->name_kind != HK_SWIFT_NAME_SLOT_INDEX)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    Class cls = hk_native_supported() ? target_class(target) : NULL;
    uint32_t index = target->slot_index;
    if (!cls || (target->name_kind != HK_SWIFT_NAME_SLOT_INDEX &&
                 !hk_swift_find_slot(cls, target->method_name, target->name_kind,
                                     target->require_unique, &index))) {
        return HK_STATUS_UNAVAILABLE;
    }
    hk_swift_plan_t *plan = calloc(1, sizeof(*plan));
    if (!plan) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    if (!hk_swift_prepare_slot(cls, index, &plan->slot)) {
        free(plan);
        return HK_STATUS_INTERNAL_ERROR;
    }
    *out_plan = plan;
    return HK_STATUS_OK;
}

hk_status_t hk_swift_commit(hk_swift_plan_t *plan, void *replacement,
                            void **out_original) {
    if (out_original) {
        *out_original = NULL;
    }
    if (!plan || !replacement) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    hk_ownership_lock();
    const bool committed = hk_swift_commit_slot(&plan->slot, replacement, out_original);
    hk_ownership_unlock();
    return committed ? HK_STATUS_OK : HK_STATUS_INTERNAL_ERROR;
}

void hk_swift_plan_release(hk_swift_plan_t *plan) {
    free(plan);
}

hk_status_t hk_swift_hook(const hk_swift_target_t *target, void *replacement,
                          void **out_original) {
    if (out_original) {
        *out_original = NULL;
    }
    if (!target || !replacement) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    hk_swift_plan_t *plan = NULL;
    hk_status_t status = hk_swift_prepare(target, &plan);
    if (status == HK_STATUS_OK) {
        status = hk_swift_commit(plan, replacement, out_original);
    }
    hk_swift_plan_release(plan);
    return status;
}

int hk_swift_last_error_code(void) {
    return hk_swift_last_error();
}
