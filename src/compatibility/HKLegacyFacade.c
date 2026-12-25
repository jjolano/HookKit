#include "HKLegacyFacade.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../core/HKCompat.h"

static hookkit_status_t map_status(hk_status_t status) {
    switch (status) {
    case HK_STATUS_OK:               return HK_OK;
    case HK_STATUS_INVALID_ARGUMENT: return HK_ERR_INVALID_ARGUMENT;
    case HK_STATUS_UNAVAILABLE:      return HK_ERR_NOT_SUPPORTED;
    default:                         return HK_ERR;
    }
}

static hookkit_status_t map_result(const hk_hook_t *hook, void **out_original) {
    hk_hook_result_t result;
    if (hk_hook_copy_result(hook, &result) != HK_STATUS_OK) {
        return HK_ERR;
    }
    if (hk_hook_result_refused_cleanly(&result)) {
        return HK_ERR_NOT_SUPPORTED;
    }
    if (result.outcome == HK_OUTCOME_FAILED_PARTIAL) {
        return HK_ERR_PARTIAL;
    }
    return result.outcome == HK_OUTCOME_ACTIVE &&
                   (!out_original || (result.original_available && *out_original))
               ? HK_OK : HK_ERR;
}

static hk_status_t add_operation(hk_plan_t *plan, const hk_legacy_operation_t *operation,
                                 hk_hook_t **out_hook) {
    // A plan refuses duplicate ids.
    static _Atomic uint64_t counter;
    const bool is_function = operation->selector == NULL;
    char id[48];
    snprintf(id, sizeof(id), "legacy-%s-%llu", is_function ? "function" : "objc",
             (unsigned long long)atomic_fetch_add(&counter, 1) + 1);

    const hk_reachability_t reach =
        is_function ? HK_REACH_ENTRYPOINT : HK_REACH_OBJC_DISPATCH;
    hk_hook_spec_t spec = {
        .struct_size = sizeof(spec),
        .struct_version = HK_ABI_VERSION_3_0,
        .stable_hook_id = id,
        .replacement = operation->replacement,
        .required_reach = reach,
        .preferred_reach = reach,
        .original_requirement =
            !operation->out_original ? HK_ORIGINAL_NONE
            : is_function            ? HK_ORIGINAL_CALLABLE_CONTINUATION
                                     : HK_ORIGINAL_DIRECT_PREDECESSOR,
        .continuation_policy = HK_CONTINUATION_ANY,
        .availability = HK_AVAILABILITY_REQUIRED_NOW,
        .role = HK_OPERATION_MANDATORY,
    };
    if (is_function) {
        spec.target_kind = HK_TARGET_FUNCTION_ADDRESS;
        spec.target.address = (hk_address_target_t){
            .struct_size = sizeof(spec.target.address),
            .struct_version = HK_ABI_VERSION_3_0,
            .address = (uintptr_t)operation->target,
        };
    } else {
        spec.target_kind = HK_TARGET_OBJC_METHOD;
        spec.target.objc = (hk_objc_target_t){
            .struct_size = sizeof(spec.target.objc),
            .struct_version = HK_ABI_VERSION_3_0,
            .cls = operation->target,
            .sel = operation->selector,
            .method_kind = HK_OBJC_INSTANCE_METHOD,
            .inheritance_policy = HK_OBJC_ALLOW_INHERITED_OVERRIDE,
            .availability = HK_AVAILABILITY_REQUIRED_NOW,
        };
    }
    const hk_status_t status = hk_plan_add_hook(plan, &spec, out_hook);
    if (status == HK_STATUS_OK) {
        hk_hook_publish_original_to(*out_hook, operation->out_original);
    }
    return status;
}

hookkit_status_t hk_legacy_apply(hk_legacy_operation_t *operations, size_t count,
                                 const char *backend_ids) {
    if (count == 0) {
        return HK_OK;
    }
    for (size_t i = 0; i < count; i++) {
        if (operations[i].out_original) {
            *operations[i].out_original = NULL;
        }
    }

    hk_runtime_t *runtime = NULL;
    hk_plan_t *plan = NULL;
    hk_hook_t **hooks = calloc(count, sizeof(*hooks));
    hk_status_t setup = hooks
        ? hk_runtime_create_with_backend_override(NULL, backend_ids, &runtime)
        : HK_STATUS_OUT_OF_MEMORY;
    if (setup == HK_STATUS_OK) {
        setup = hk_plan_create(runtime, NULL, &plan);
    }
    for (size_t i = 0; i < count; i++) {
        operations[i].status = map_status(
            setup == HK_STATUS_OK ? add_operation(plan, &operations[i], &hooks[i])
                                  : setup);
    }
    if (setup == HK_STATUS_OK && hk_plan_analyze(plan, NULL) == HK_STATUS_OK &&
        hk_plan_prepare(plan, NULL) == HK_STATUS_OK) {
        (void)hk_plan_commit(plan, NULL);
    }

    size_t succeeded = 0;
    for (size_t i = 0; i < count; i++) {
        if (setup == HK_STATUS_OK && hooks[i]) {
            operations[i].status = map_result(hooks[i], operations[i].out_original);
        }
        succeeded += operations[i].status == HK_OK;
    }
    hk_plan_release(plan);
    hk_runtime_release(runtime);
    free(hooks);

    if (count == 1) {
        return operations[0].status;
    }
    return succeeded == count ? HK_OK : succeeded ? HK_ERR_PARTIAL : HK_ERR;
}
