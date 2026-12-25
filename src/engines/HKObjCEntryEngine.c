#include "HKObjCEntryEngine.h"

#include <stdlib.h>

typedef struct {
    hk_objc_plan_t method;
    // The relocating engine's request and preparation.
    hk_hook_spec_t entry_spec;
    void *entry;
} entry_plan_t;

static hk_prepare_result_t entry_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                         void **out_prepared,
                                         hk_prepare_diag_t *out_diag) {
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    hk_objc_plan_t method;
    hk_prepare_result_t result = hk_objc_prepare_result(
        hk_objc_prepare(ctx->runtime, &spec->target.objc, &method), out_diag);
    if (result != HK_PREPARE_OK) {
        return result;
    }
    // ALLOW_INHERITED_OVERRIDE does not opt into patching code every subclass
    // of the ancestor runs. Callers who want that target the ancestor.
    if (!method.is_local) {
        return hk_engine_refuse(out_diag, HK_OBJC_INHERITED_REFUSED,
            "objc-entry refuses an inherited method: the ancestor IMP is shared by every subclass");
    }
    entry_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    plan->method = method;

    plan->entry_spec = *spec;
    plan->entry_spec.target_kind = HK_TARGET_FUNCTION_ADDRESS;
    plan->entry_spec.target.address = (hk_address_target_t){
        .struct_size = sizeof(hk_address_target_t),
        .struct_version = HK_ABI_VERSION_3_0,
        .address = (uintptr_t)method.original_imp,
        .may_strip_pac_or_thumb_state = true,
    };
    result = hk_reloc_inline_engine.prepare(ctx->reloc, &plan->entry_spec, &plan->entry,
                                            out_diag);
    if (result != HK_PREPARE_OK) {
        free(plan);
        return result;
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool entry_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                             void *prepared, const hk_predecessor_t *expected) {
    (void)spec;
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    const entry_plan_t *plan = prepared;
    return hk_objc_revalidate(ctx->runtime, &plan->method, expected) &&
           hk_reloc_inline_engine.revalidate(ctx->reloc, &plan->entry_spec, plan->entry,
                                             expected);
}

static hk_mutation_state_t entry_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void *prepared, hk_artifact_sink_t *sink) {
    (void)spec;
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    const entry_plan_t *plan = prepared;
    if (!hk_objc_revalidate(ctx->runtime, &plan->method, &sink->predecessor)) {
        return HK_MUTATION_NONE;
    }
    return hk_reloc_inline_engine.commit(ctx->reloc, &plan->entry_spec, plan->entry, sink);
}

static hk_verify_result_t entry_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                       void *prepared, hk_verify_diag_t *out_diag) {
    (void)spec;
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    const entry_plan_t *plan = prepared;
    const hk_predecessor_t any = {0};
    if (!hk_objc_revalidate(ctx->runtime, &plan->method, &any)) {
        out_diag->error_message =
            "objc method no longer resolves to the IMP captured at prepare";
        return HK_VERIFY_FAILED;
    }
    return hk_reloc_inline_engine.verify(ctx->reloc, &plan->entry_spec, plan->entry,
                                         out_diag);
}

static bool entry_inspect_continuation(void *engine_ctx, void *prepared,
                                       hk_continuation_info_t *out) {
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    return hk_reloc_inline_engine.inspect_continuation(
        ctx->reloc, ((entry_plan_t *)prepared)->entry, out);
}

static void entry_release(void *engine_ctx, void *prepared) {
    const hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    hk_reloc_inline_engine.release(ctx->reloc, ((entry_plan_t *)prepared)->entry);
    free(prepared);
}

// Lookup still finds the same IMP, so this is ENTRYPOINT reach and never
// OBJC_DISPATCH. The original is a trampoline, never a direct predecessor.
#define ENTRY_CAPABILITIES \
    HK_BUILTIN_BACKEND, \
    HK_CERTIFIED_64_BIT_IOS_15, \
    .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD), \
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION), \
    .achievable_reach = HK_REACH_ENTRYPOINT

#define ENTRY_FUNCTIONS \
    .prepare = entry_prepare, \
    .revalidate = entry_revalidate, \
    .commit = entry_commit, \
    .verify = entry_verify, \
    .release = entry_release, \
    .inspect_continuation = entry_inspect_continuation

const hk_engine_vtable_t hk_objc_entry_engine = {
    .capabilities = {
        .engine_id = "objc-entry",
        ENTRY_CAPABILITIES,
        .prepare_effects = HK_RELOC_DYNAMIC_EFFECTS,
        .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION | HK_RELOC_DYNAMIC_EFFECTS,
    },
    ENTRY_FUNCTIONS,
};

const hk_engine_vtable_t hk_objc_entry_static_engine = {
    .capabilities = {
        .engine_id = "objc-entry-static",
        ENTRY_CAPABILITIES,
        .prepare_effects = HK_EFFECT_STATIC_CONTINUATION_USE,
        .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                          HK_EFFECT_STATIC_CONTINUATION_USE,
    },
    ENTRY_FUNCTIONS,
};
