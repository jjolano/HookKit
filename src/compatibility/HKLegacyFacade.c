// Canonical facade bridge. One legacy call is one 3.0 runtime/plan lifecycle;
// a batch is the same lifecycle with N specs.

#include "HKLegacyFacade.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

static hookkit_status_t map_status(hk_status_t status) {
    switch (status) {
        case HK_STATUS_INVALID_ARGUMENT:
            return HK_ERR_INVALID_ARGUMENT;
        case HK_STATUS_UNAVAILABLE:
            return HK_ERR_NOT_SUPPORTED;
        case HK_STATUS_OK:
            return HK_OK;
        default:
            return HK_ERR;
    }
}

static hookkit_status_t map_result(const hk_hook_t *hook, void **out_original) {
    hk_hook_result_t result;
    if (hk_hook_copy_result(hook, &result) != HK_STATUS_OK) {
        return HK_ERR;
    }
    // A live replacement may already use an early-published original. Only
    // proven NONE may clear it, including when preparation backing was freed.
    if (out_original && result.mutation == HK_MUTATION_NONE) {
        *out_original = NULL;
    }
    if (hk_hook_result_refused_cleanly(&result)) {
        return HK_ERR_NOT_SUPPORTED;
    }
    switch (result.outcome) {
        case HK_OUTCOME_ACTIVE:
            if (!out_original) {
                return HK_OK;
            }
            if (!result.original_available) {
                return HK_ERR;
            }
            {
                void *installed =
                    hk_original_slot_load(hk_hook_original_slot(hook));
                if (installed) {
                    *out_original = installed;
                }
            }
            return *out_original ? HK_OK : HK_ERR;
        case HK_OUTCOME_FAILED_PARTIAL:
            return HK_ERR_PARTIAL;
        case HK_OUTCOME_FAILED_UNKNOWN:
            return HK_ERR;
        default:
            return HK_ERR;
    }
}

static _Atomic uint64_t hk_legacy_spec_counter = 0;

static void init_spec(hk_hook_spec_t *spec, const char *stable_id,
                      hk_target_kind_t kind, void *replacement,
                      hk_reachability_t reach,
                      hk_original_requirement_t original) {
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = sizeof(*spec);
    spec->struct_version = HK_ABI_VERSION_3_0;
    spec->stable_hook_id = stable_id;
    spec->target_kind = kind;
    spec->replacement = replacement;
    spec->required_reach = reach;
    spec->preferred_reach = reach;
    spec->original_requirement = original;
    spec->continuation_policy = HK_CONTINUATION_ANY;
    spec->availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec->role = HK_OPERATION_MANDATORY;
}

// Plans validate stable_hook_id uniqueness, so batched specs need distinct
// ids; the buffer is caller-owned and must outlive hk_plan_add_hook.
static void init_spec_id(hk_hook_spec_t *spec, char *id_buf, size_t id_cap,
                         const char *prefix, hk_target_kind_t kind,
                         void *replacement, hk_reachability_t reach,
                         hk_original_requirement_t original) {
    unsigned long long id = (unsigned long long)atomic_fetch_add_explicit(
        &hk_legacy_spec_counter, 1, memory_order_relaxed) + 1;
    snprintf(id_buf, id_cap, "%s-%llu", prefix, id);
    init_spec(spec, id_buf, kind, replacement, reach, original);
}

hookkit_status_t hk_legacy_build_objc_spec(void *dispatch_class,
                                           void *selector,
                                           void *replacement,
                                           void **out_original,
                                           char *id_buf, size_t id_cap,
                                           hk_hook_spec_t *out_spec) {
    if (!dispatch_class || !selector || !replacement || !out_spec) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    init_spec_id(out_spec, id_buf, id_cap, "legacy-objc",
                 HK_TARGET_OBJC_METHOD, replacement, HK_REACH_OBJC_DISPATCH,
                 out_original ? HK_ORIGINAL_DIRECT_PREDECESSOR
                              : HK_ORIGINAL_NONE);
    out_spec->target.objc.struct_size = sizeof(out_spec->target.objc);
    out_spec->target.objc.struct_version = HK_ABI_VERSION_3_0;
    out_spec->target.objc.cls = dispatch_class;
    out_spec->target.objc.sel = selector;
    out_spec->target.objc.method_kind = HK_OBJC_INSTANCE_METHOD;
    out_spec->target.objc.inheritance_policy = HK_OBJC_ALLOW_INHERITED_OVERRIDE;
    out_spec->target.objc.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return HK_OK;
}

hookkit_status_t hk_legacy_build_function_spec(void *function,
                                               void *replacement,
                                               void **out_original,
                                               char *id_buf, size_t id_cap,
                                               hk_hook_spec_t *out_spec) {
    if (!function || !replacement || !out_spec) {
        return HK_ERR_INVALID_ARGUMENT;
    }
    init_spec_id(out_spec, id_buf, id_cap, "legacy-function",
                 HK_TARGET_FUNCTION_ADDRESS, replacement, HK_REACH_ENTRYPOINT,
                 out_original ? HK_ORIGINAL_CALLABLE_CONTINUATION
                              : HK_ORIGINAL_NONE);
    out_spec->target.address.struct_size = sizeof(out_spec->target.address);
    out_spec->target.address.struct_version = HK_ABI_VERSION_3_0;
    out_spec->target.address.address = (uintptr_t)function;
    return HK_OK;
}

hookkit_status_t hk_legacy_apply_specs(const hk_hook_spec_t *specs,
                                       void **const *originals,
                                       size_t count,
                                       hookkit_status_t *out_results,
                                       const char *backend_ids) {
    if (count == 0) {
        return HK_OK;
    }
    if (!specs || !out_results) {
        return HK_ERR_INVALID_ARGUMENT;
    }

    for (size_t i = 0; i < count; i++) {
        out_results[i] = HK_ERR;
        if (originals && originals[i]) {
            *originals[i] = NULL;
        }
    }

    hk_runtime_t *runtime = NULL;
    hk_plan_t *plan = NULL;
    hk_report_t *report = NULL;
    hk_hook_t **hooks = calloc(count, sizeof(*hooks));
    if (!hooks) {
        return HK_ERR;
    }

    hk_runtime_config_t runtime_config;
    memset(&runtime_config, 0, sizeof(runtime_config));
    runtime_config.struct_size = sizeof(runtime_config);
    runtime_config.struct_version = HK_ABI_VERSION_3_0;
    runtime_config.install_context = HK_INSTALL_CONTEXT_EARLY_PROCESS;
    hk_status_t runtime_status = hk_runtime_create_with_backend_override(
        &runtime_config, backend_ids, &runtime);
    if (runtime_status != HK_STATUS_OK || !runtime) {
        hookkit_status_t mapped = map_status(runtime_status);
        free(hooks);
        for (size_t i = 0; i < count; i++) {
            out_results[i] = mapped;
        }
        return mapped;
    }
    if (hk_plan_create(runtime, NULL, &plan) != HK_STATUS_OK || !plan) {
        hk_runtime_release(runtime);
        free(hooks);
        return HK_ERR;
    }

    size_t added = 0;
    for (size_t i = 0; i < count; i++) {
        hk_status_t status = hk_plan_add_hook(plan, &specs[i], &hooks[i]);
        out_results[i] = map_status(status);
        added += hooks[i] != NULL;
    }

    if (added > 0) {
        if (hk_plan_analyze(plan, &report) == HK_STATUS_OK) {
            hk_report_release(report);
            report = NULL;
            if (hk_plan_prepare(plan, &report) == HK_STATUS_OK) {
                hk_report_release(report);
                report = NULL;
                // Engines that can describe a continuation during preparation
                // (ObjC and relocating inline) retain the historical early
                // publication; a provider-owned continuation is published by
                // the commit path.
                for (size_t i = 0; i < count; i++) {
                    if (!hooks[i] || !originals || !originals[i]) {
                        continue;
                    }
                    hk_hook_result_t prepared;
                    if (hk_hook_copy_result(hooks[i], &prepared) ==
                            HK_STATUS_OK &&
                        prepared.outcome == HK_OUTCOME_PREPARED &&
                        prepared.continuation.address) {
                        *originals[i] = (void *)prepared.continuation.address;
                    }
                }
                (void)hk_plan_commit(plan, &report);
            }
        }
    }
    hk_report_release(report);

    size_t succeeded = 0;
    for (size_t i = 0; i < count; i++) {
        if (!hooks[i]) {
            continue;  // hk_plan_add_hook already wrote the per-op status
        }
        out_results[i] = map_result(hooks[i], originals ? originals[i] : NULL);
        succeeded += out_results[i] == HK_OK;
    }

    hk_plan_release(plan);
    hk_runtime_release(runtime);
    free(hooks);

    if (count == 1) {
        return out_results[0];
    }
    if (succeeded == count) {
        return HK_OK;
    }
    return succeeded ? HK_ERR_PARTIAL : HK_ERR;
}

hookkit_status_t hk_legacy_hook_objc(void *dispatch_class, void *selector,
                                     void *replacement, void **out_original,
                                     const char *backend_ids) {
    if (out_original) {
        *out_original = NULL;
    }
    hk_hook_spec_t spec;
    char id_buf[48];
    hookkit_status_t build = hk_legacy_build_objc_spec(
        dispatch_class, selector, replacement, out_original, id_buf,
        sizeof(id_buf), &spec);
    if (build != HK_OK) {
        return build;
    }
    hookkit_status_t result = HK_ERR;
    void **originals[1] = { out_original };
    return hk_legacy_apply_specs(&spec, originals, 1, &result, backend_ids);
}

hookkit_status_t hk_legacy_hook_function(void *function, void *replacement,
                                         void **out_original,
                                         const char *backend_ids) {
    if (out_original) {
        *out_original = NULL;
    }
    hk_hook_spec_t spec;
    char id_buf[48];
    hookkit_status_t build = hk_legacy_build_function_spec(
        function, replacement, out_original, id_buf, sizeof(id_buf), &spec);
    if (build != HK_OK) {
        return build;
    }
    hookkit_status_t result = HK_ERR;
    void **originals[1] = { out_original };
    return hk_legacy_apply_specs(&spec, originals, 1, &result, backend_ids);
}
