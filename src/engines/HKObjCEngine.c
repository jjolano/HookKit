#include "HKObjCEngine.h"

#include <stdlib.h>

#include "HKEngineCommon.h"

hk_objc_status_t hk_objc_prepare(const hk_objc_runtime_t *runtime,
                                 const hk_objc_target_t *target,
                                 hk_objc_plan_t *out_plan) {
    const bool required = target->availability == HK_AVAILABILITY_REQUIRED_NOW;

    void *cls = target->cls;
    if (!cls) {
        if (!target->class_name) {
            return HK_OBJC_INVALID_ARGUMENT;
        }
        cls = runtime->get_class(runtime->ctx, target->class_name);
    }
    if (cls && target->method_kind == HK_OBJC_CLASS_METHOD) {
        cls = runtime->get_metaclass(runtime->ctx, cls);
    }
    if (!cls) {
        return required ? HK_OBJC_CLASS_NOT_FOUND : HK_OBJC_NOT_APPLICABLE;
    }

    void *sel = target->sel;
    if (!sel && target->selector_name) {
        sel = runtime->register_selector(runtime->ctx, target->selector_name);
    }
    if (!sel) {
        return HK_OBJC_INVALID_ARGUMENT;
    }
    void *method = runtime->get_instance_method(runtime->ctx, cls, sel);
    if (!method) {
        return required ? HK_OBJC_METHOD_NOT_FOUND : HK_OBJC_NOT_APPLICABLE;
    }

    // Lookup searches ancestors, so an inherited method is found from the
    // superclass as well.
    void *superclass = runtime->get_superclass(runtime->ctx, cls);
    const bool is_local =
        runtime->get_instance_method(runtime->ctx, superclass, sel) != method;
    if (!is_local && target->inheritance_policy == HK_OBJC_LOCAL_METHOD_ONLY) {
        return HK_OBJC_INHERITED_REFUSED;
    }
    void *imp = runtime->method_get_imp(runtime->ctx, method);
    if (!imp) {
        return HK_OBJC_NO_IMPLEMENTATION;
    }
    const char *types = runtime->method_get_types(runtime->ctx, method);
    *out_plan = (hk_objc_plan_t){
        .cls = cls,
        .sel = sel,
        .original_imp = imp,
        // Some runtime paths require an encoding even where the method has none.
        .types = types ? types : "@:@",
        .is_local = is_local,
    };
    return HK_OBJC_OK;
}

hk_prepare_result_t hk_objc_prepare_result(hk_objc_status_t status,
                                           hk_prepare_diag_t *diag) {
    switch (status) {
    case HK_OBJC_OK:
        return HK_PREPARE_OK;
    case HK_OBJC_NOT_APPLICABLE:
        return HK_PREPARE_NOT_APPLICABLE;
    case HK_OBJC_CLASS_NOT_FOUND:
        return hk_engine_refuse(diag, status, "class not found");
    case HK_OBJC_METHOD_NOT_FOUND:
        return hk_engine_refuse(diag, status,
            "selector not found on the class or its ancestors");
    case HK_OBJC_INHERITED_REFUSED:
        return hk_engine_refuse(diag, status,
            "method is inherited and the request required a local method");
    case HK_OBJC_NO_IMPLEMENTATION:
        return hk_engine_refuse(diag, status,
            "method has no implementation to publish as the original");
    case HK_OBJC_INVALID_ARGUMENT:
        break;
    }
    return hk_engine_refuse(diag, status, "invalid objc target");
}

static void *current_imp(const hk_objc_runtime_t *runtime, const hk_objc_plan_t *plan) {
    void *method = runtime->get_instance_method(runtime->ctx, plan->cls, plan->sel);
    return method ? runtime->method_get_imp(runtime->ctx, method) : NULL;
}

bool hk_objc_revalidate(const hk_objc_runtime_t *runtime, const hk_objc_plan_t *plan,
                        const hk_predecessor_t *expected) {
    return (!expected->required || plan->original_imp == expected->head) &&
           current_imp(runtime, plan) == plan->original_imp;
}

hk_mutation_state_t hk_objc_commit(const hk_objc_runtime_t *runtime,
                                   const hk_objc_plan_t *plan, void *replacement,
                                   hk_artifact_sink_t *sink) {
    if (!hk_objc_revalidate(runtime, plan, &sink->predecessor)) {
        return HK_MUTATION_NONE;
    }
    hk_artifact_sink_publish_original(sink, plan->original_imp);
    void *replaced = runtime->replace_method(runtime->ctx, plan->cls, plan->sel,
                                             replacement, plan->types);
    // The runtime is a better witness than the earlier read.
    if (replaced && replaced != plan->original_imp) {
        hk_artifact_sink_publish_original(sink, replaced);
    }
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_OBJC_METHOD_CHANGE, HK_EFFECT_OBJC_METADATA_MUTATION,
        HK_MUTATION_COMPLETE, plan->is_local);
    artifact.original_pointer = sink->published_original;
    artifact.replacement_pointer = replacement;
    (void)hk_artifact_sink_record(sink, &artifact);
    return HK_MUTATION_COMPLETE;
}

static hk_prepare_result_t objc_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void **out_prepared,
                                        hk_prepare_diag_t *out_diag) {
    hk_objc_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    const hk_prepare_result_t result = hk_objc_prepare_result(
        hk_objc_prepare(engine_ctx, &spec->target.objc, plan), out_diag);
    if (result != HK_PREPARE_OK) {
        free(plan);
        return result;
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool objc_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                            void *prepared, const hk_predecessor_t *expected) {
    (void)spec;
    return hk_objc_revalidate(engine_ctx, prepared, expected);
}

static hk_mutation_state_t objc_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                       void *prepared, hk_artifact_sink_t *sink) {
    return hk_objc_commit(engine_ctx, prepared, spec->replacement, sink);
}

static hk_verify_result_t objc_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                      void *prepared, hk_verify_diag_t *out_diag) {
    if (current_imp(engine_ctx, prepared) != spec->replacement) {
        out_diag->error_message = "objc method readback does not match the replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static bool objc_inspect_continuation(void *engine_ctx, void *prepared,
                                      hk_continuation_info_t *out) {
    (void)engine_ctx;
    const hk_objc_plan_t *plan = prepared;
    *out = (hk_continuation_info_t){
        .struct_size = sizeof(*out),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = HK_CONTINUATION_KIND_DIRECT_PREDECESSOR,
        .address = (uintptr_t)plan->original_imp,
        .mapping_kind = HK_MAPPING_UNKNOWN,
        .readable = true,
        .mechanically_reversible = plan->is_local,
        .safe_to_reverse_after_activation = plan->is_local,
        .fully_inspected = true,
    };
    return true;
}

static void objc_release(void *engine_ctx, void *prepared) {
    (void)engine_ctx;
    free(prepared);
}

const hk_engine_vtable_t hk_objc_engine = {
    .capabilities = {
        .engine_id = "objc",
        HK_BUILTIN_BACKEND,
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD),
        .certified_architectures = HK_ENGINE_ARCHITECTURE_ALL,
        .minimum_ios_version = HK_ENGINE_IOS_VERSION(9, 0, 0),
        // Method replacement has no compare-and-exchange, so the caller must
        // serialize installs.
        .install_contexts =
            HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) |
            HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED) |
            HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_RUNTIME_SERIALIZED),
        .achievable_reach = HK_REACH_OBJC_DISPATCH,
        .commit_effects = HK_EFFECT_OBJC_METADATA_MUTATION,
        .chainable = true,
        .always_eligible = true,
    },
    .prepare = objc_prepare,
    .revalidate = objc_revalidate,
    .commit = objc_commit,
    .verify = objc_verify,
    .release = objc_release,
    .inspect_continuation = objc_inspect_continuation,
};
