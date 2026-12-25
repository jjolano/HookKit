// Objective-C entry wrapper. See HKObjCEntryVtable.h.
//
// Two vtables share this implementation, exactly as the dynamic and static
// relocating engines do: only the declaration and the registered reloc seams
// differ. The wrapper never calls class_replaceMethod, so both variants leave
// ObjC metadata untouched.

#include "HKObjCEntryVtable.h"

#include <stdlib.h>
#include <string.h>

#include "HKObjCVtable.h"

typedef struct {
    hk_objc_plan_t objc;
    void *inner;
} objc_entry_prepared_t;

static hk_engine_capabilities_t entry_capabilities(
    const hk_engine_vtable_t *inner, const char *engine_id) {
    hk_engine_capabilities_t caps = inner->describe();
    caps.engine_id = engine_id;
    caps.backend_group = "HookKit";
    caps.display_name = "HookKit";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD);
    caps.exact_image_scope_targets = 0;
    // The mutation is the resolved implementation's entry. Method metadata
    // and lookup are untouched, so this is ENTRYPOINT reach, never
    // OBJC_DISPATCH (which means objc_msgSend resolves a different IMP).
    caps.achievable_reach = HK_REACH_ENTRYPOINT;
    // The inner relocating engine publishes its original_entry (a trampoline
    // body), never an untouched direct predecessor. Do not claim otherwise.
    caps.original_requirements =
        HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
        HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION);
    caps.chainable_target_kinds = 0;
    // Unlike the metadata objc engine, this route writes code. A strict
    // backend override should be able to exclude it; include "HookKit" or
    // "objc-entry" when that is intended.
    caps.always_eligible = false;
    return caps;
}

static hk_engine_capabilities_t entry_dynamic_describe(void) {
    return entry_capabilities(hk_reloc_inline_vtable(), "objc-entry");
}

static hk_engine_capabilities_t entry_static_describe(void) {
    return entry_capabilities(hk_static_inline_vtable(), "objc-entry-static");
}

// The inner engine only understands address targets. Keep every outer field
// (replacement, constraints, original requirement) and replace only the
// target union; the resolved IMP is the address the entry patch goes to.
static hk_hook_spec_t inner_spec(const hk_hook_spec_t *spec,
                                 const hk_objc_plan_t *plan) {
    hk_hook_spec_t inner = *spec;
    inner.target_kind = HK_TARGET_FUNCTION_ADDRESS;
    memset(&inner.target, 0, sizeof(inner.target));
    inner.target.address.struct_size = sizeof(inner.target.address);
    inner.target.address.struct_version = HK_ABI_VERSION_3_0;
    inner.target.address.address = (uintptr_t)plan->original_imp;
    inner.target.address.may_strip_pac_or_thumb_state = true;
    inner.required_reach = HK_REACH_ENTRYPOINT;
    inner.preferred_reach = HK_REACH_ENTRYPOINT;
    return inner;
}

static hk_prepare_result_t entry_prepare(void *engine_ctx,
                                         const hk_hook_spec_t *spec,
                                         void **out_prepared,
                                         hk_prepare_diag_t *out_diag) {
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    if (!ctx || !ctx->inner || !spec || !out_prepared ||
        spec->target_kind != HK_TARGET_OBJC_METHOD) {
        out_diag->error_message =
            "objc-entry engine invoked without seams or with a non-objc target";
        return HK_PREPARE_FAILED;
    }

    objc_entry_prepared_t *prepared = calloc(1, sizeof(*prepared));
    if (!prepared) {
        out_diag->error_message = "out of memory";
        return HK_PREPARE_FAILED;
    }

    hk_objc_status_t st =
        hk_objc_prepare(&ctx->runtime, &spec->target.objc, &prepared->objc);
    hk_prepare_result_t result = hk_objc_prepare_result(st, out_diag);
    if (result != HK_PREPARE_OK) {
        free(prepared);
        return result;
    }

    // Entry mode patches the resolved IMP itself, not a metadata override.
    // For an inherited method that IMP belongs to the ancestor and is shared
    // with every subclass; ALLOW_INHERITED_OVERRIDE is not an opt-in for that
    // wider blast radius. Callers that need it should target the ancestor.
    if (!prepared->objc.is_local) {
        out_diag->error_code = HK_OBJC_INHERITED_REFUSED;
        out_diag->error_message =
            "objc-entry refuses an inherited method: the ancestor IMP is shared by every subclass";
        free(prepared);
        return HK_PREPARE_FAILED;
    }

    hk_hook_spec_t inner = inner_spec(spec, &prepared->objc);
    void *inner_prepared = NULL;
    result = ctx->inner->prepare_one_ctx_status(
        &ctx->reloc, &inner, &inner_prepared, out_diag);
    if (result != HK_PREPARE_OK) {
        free(prepared);
        return result;
    }

    prepared->inner = inner_prepared;
    *out_prepared = prepared;
    return HK_PREPARE_OK;
}

static bool entry_revalidate(void *engine_ctx,
                             const hk_hook_spec_t *spec,
                             void *opaque_prepared,
                             const hk_artifact_sink_t *expected) {
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    objc_entry_prepared_t *prepared = opaque_prepared;
    return ctx && ctx->inner && prepared && prepared->inner &&
           hk_objc_revalidate(&ctx->runtime, &prepared->objc, expected) &&
           ctx->inner->revalidate_one_ctx(&ctx->reloc, spec, prepared->inner,
                                          expected);
}

static hk_mutation_state_t entry_commit(void *engine_ctx,
                                        const hk_hook_spec_t *spec,
                                        void *opaque_prepared,
                                        hk_artifact_sink_t *sink) {
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    objc_entry_prepared_t *prepared = opaque_prepared;
    if (!ctx || !ctx->inner || !spec || !prepared || !prepared->inner) {
        return HK_MUTATION_NONE;
    }
    // Revalidate before the inner engine writes anything: if another hook
    // replaced the method after prepare, the IMP we planned to patch is stale.
    if (!hk_objc_revalidate(&ctx->runtime, &prepared->objc, sink)) {
        return HK_MUTATION_NONE;
    }

    hk_hook_spec_t inner = inner_spec(spec, &prepared->objc);
    return ctx->inner->commit_one_ctx(
        &ctx->reloc, &inner, prepared->inner, sink);
}

static hk_verify_result_t entry_verify(void *engine_ctx,
                                       const hk_hook_spec_t *spec,
                                       void *opaque_prepared,
                                       hk_verify_diag_t *out_diag) {
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    objc_entry_prepared_t *prepared = opaque_prepared;
    if (!ctx || !ctx->inner || !spec || !prepared || !prepared->inner) {
        out_diag->error_message =
            "objc-entry verification received invalid prepared state";
        return HK_VERIFY_FAILED;
    }
    if (!hk_objc_revalidate(&ctx->runtime, &prepared->objc, NULL)) {
        out_diag->error_message =
            "objc method no longer resolves to the IMP captured at prepare";
        return HK_VERIFY_FAILED;
    }
    return ctx->inner->verify_one_ctx(
        &ctx->reloc, spec, prepared->inner, out_diag);
}

static hk_verify_result_t entry_inspect_continuation(
    void *engine_ctx, const hk_hook_spec_t *spec, void *opaque_prepared,
    hk_continuation_info_t *out_info, hk_verify_diag_t *out_diag) {
    (void)spec;
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    objc_entry_prepared_t *prepared = opaque_prepared;
    if (!ctx || !ctx->inner || !prepared || !prepared->inner || !out_info) {
        out_diag->error_code = HK_STATUS_INVALID_ARGUMENT;
        out_diag->error_message =
            "objc-entry continuation inspection received invalid prepared state";
        return HK_VERIFY_FAILED;
    }
    hk_reloc_describe_continuation(
        (const hk_reloc_plan_t *)prepared->inner, out_info);
    return HK_VERIFY_OK;
}

static void entry_release_prepared(void *engine_ctx, void *opaque_prepared) {
    hk_objc_entry_engine_ctx_t *ctx = engine_ctx;
    objc_entry_prepared_t *prepared = opaque_prepared;
    if (ctx && ctx->inner && prepared && prepared->inner) {
        ctx->inner->release_prepared(&ctx->reloc, prepared->inner);
    }
    free(prepared);
}

static const hk_engine_vtable_t g_entry_dynamic = {
    .describe = entry_dynamic_describe,
    .prepare_one_ctx_status = entry_prepare,
    .revalidate_one_ctx = entry_revalidate,
    .commit_one_ctx = entry_commit,
    .verify_one_ctx = entry_verify,
    .release_prepared = entry_release_prepared,
    .inspect_continuation = entry_inspect_continuation,
};

static const hk_engine_vtable_t g_entry_static = {
    .describe = entry_static_describe,
    .prepare_one_ctx_status = entry_prepare,
    .revalidate_one_ctx = entry_revalidate,
    .commit_one_ctx = entry_commit,
    .verify_one_ctx = entry_verify,
    .release_prepared = entry_release_prepared,
    .inspect_continuation = entry_inspect_continuation,
};

const hk_engine_vtable_t *hk_objc_entry_vtable(void) {
    return &g_entry_dynamic;
}

const hk_engine_vtable_t *hk_objc_entry_static_vtable(void) {
    return &g_entry_static;
}
