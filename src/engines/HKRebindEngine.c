#include "HKRebindEngine.h"

#include <stdlib.h>
#include <string.h>

#include "HKEngineCommon.h"

static uint64_t read_slot(uintptr_t address) {
    uint64_t value;
    memcpy(&value, (const void *)address, sizeof(value));
    return value;
}

static hk_rebind_status_t capture_site(const hk_import_use_t *use,
                                       hk_rebind_site_t *out_site) {
    const uint64_t value = read_slot(use->address);
    uintptr_t target = 0;
    if (value == 0) {
        if (!use->weak_import || use->addend != 0) {
            return HK_REBIND_MALFORMED_IMAGE;
        }
    } else if (!hk_pac_slot_matches((uintptr_t)value, &use->schema, use->address)) {
        return HK_REBIND_PAC_MISMATCH;
    } else if (__builtin_sub_overflow(hk_pac_strip_slot((uintptr_t)value, &use->schema),
                                      use->addend, &target)) {
        return HK_REBIND_MALFORMED_IMAGE;
    }
    *out_site = (hk_rebind_site_t){
        .use = *use,
        .original = value,
        .callable_original = hk_pac_make_callable(target),
    };
    return HK_REBIND_OK;
}

hk_rebind_status_t hk_rebind_capture(const hk_import_use_list_t *uses,
                                     hk_rebind_plan_t **out_plan) {
    if (uses->count == 0) {
        return HK_REBIND_NOT_FOUND;
    }
    hk_rebind_plan_t *plan =
        malloc(sizeof(*plan) + uses->count * sizeof(plan->sites[0]));
    if (!plan) {
        return HK_REBIND_OUT_OF_MEMORY;
    }
    plan->count = uses->count;
    plan->originals_agree = true;
    for (size_t i = 0; i < uses->count; i++) {
        const hk_rebind_status_t status = capture_site(&uses->items[i], &plan->sites[i]);
        if (status != HK_REBIND_OK) {
            free(plan);
            return status;
        }
        plan->originals_agree &=
            plan->sites[i].callable_original == plan->sites[0].callable_original;
    }
    plan->original = plan->sites[0].callable_original;
    *out_plan = plan;
    return HK_REBIND_OK;
}

static bool matches_predecessor(const hk_rebind_plan_t *plan,
                                const hk_predecessor_t *expected) {
    return !expected->required ||
           (plan->originals_agree && plan->original == (uintptr_t)expected->head);
}

bool hk_rebind_revalidate(const hk_rebind_plan_t *plan,
                          const hk_predecessor_t *expected) {
    if (!matches_predecessor(plan, expected)) {
        return false;
    }
    for (size_t i = 0; i < plan->count; i++) {
        if (read_slot(plan->sites[i].use.address) != plan->sites[i].original) {
            return false;
        }
    }
    return true;
}

// What the slot must hold to reach the replacement.
static bool slot_value(const hk_rebind_site_t *site, void *replacement,
                       uint64_t *out_value) {
    uintptr_t target;
    if (__builtin_add_overflow(hk_pac_strip_code((uintptr_t)replacement),
                               site->use.addend, &target)) {
        return false;
    }
    *out_value = hk_pac_sign_slot(target, &site->use.schema, site->use.address);
    return true;
}

static void record_site(hk_artifact_sink_t *sink, const hk_rebind_site_t *site,
                        uint64_t value, hk_mutation_state_t mutation) {
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_IMPORT_SLOT, HK_EFFECT_IMPORT_MUTATION, mutation, true);
    artifact.address = site->use.address;
    artifact.import_slot_address = site->use.address;
    artifact.original_pointer = (void *)(uintptr_t)site->original;
    artifact.replacement_pointer = (void *)(uintptr_t)value;
    (void)hk_artifact_sink_record(sink, &artifact);
}

hk_mutation_state_t hk_rebind_commit(const hk_rebind_plan_t *plan, void *replacement,
                                     hk_rebind_write_fn write, void *write_ctx,
                                     hk_artifact_sink_t *sink) {
    if (!matches_predecessor(plan, &sink->predecessor)) {
        return HK_MUTATION_NONE;
    }
    uint64_t value;
    for (size_t i = 0; i < plan->count; i++) {
        if (!slot_value(&plan->sites[i], replacement, &value)) {
            return HK_MUTATION_NONE;
        }
    }
    for (size_t i = 0; i < plan->count; i++) {
        const hk_rebind_site_t *site = &plan->sites[i];
        hk_mutation_state_t mutation = HK_MUTATION_NONE;
        if (read_slot(site->use.address) == site->original) {
            (void)slot_value(site, replacement, &value);
            mutation = write(write_ctx, site->use.address, value);
        }
        if (mutation == HK_MUTATION_NONE) {
            return i == 0 ? HK_MUTATION_NONE : HK_MUTATION_PARTIAL;
        }
        mutation = hk_mutation_normalize(mutation);
        record_site(sink, site, value, mutation);
        if (mutation != HK_MUTATION_COMPLETE) {
            return mutation;
        }
    }
    return HK_MUTATION_COMPLETE;
}

bool hk_rebind_verify(const hk_rebind_plan_t *plan, void *replacement) {
    for (size_t i = 0; i < plan->count; i++) {
        uint64_t value;
        if (!slot_value(&plan->sites[i], replacement, &value) ||
            read_slot(plan->sites[i].use.address) != value) {
            return false;
        }
    }
    return true;
}

static hk_prepare_result_t refuse(hk_rebind_status_t status, hk_prepare_diag_t *diag) {
    switch (status) {
    case HK_REBIND_NOT_FOUND:
        return hk_engine_refuse(diag, status, "the image imports no such symbol");
    case HK_REBIND_MALFORMED_IMAGE:
        return hk_engine_refuse(diag, status,
            "the image's import metadata is structurally invalid");
    case HK_REBIND_METADATA_UNAVAILABLE:
        return hk_engine_refuse(diag, status,
            "authoritative on-disk import metadata is unavailable");
    case HK_REBIND_PAC_MISMATCH:
        return hk_engine_refuse(diag, status,
            "an authenticated import slot does not match its declared PAC schema");
    case HK_REBIND_UNSUPPORTED_FORMAT:
        return hk_engine_refuse(diag, status,
            "the image uses an unsupported chained-fixup or cache-patch format");
    case HK_REBIND_SCOPE_UNREPRESENTABLE:
        return hk_engine_refuse(diag, status,
            "shared-cache GOT uses cannot represent the requested caller scope");
    case HK_REBIND_OUT_OF_MEMORY:
        return hk_engine_refuse(diag, 0, "out of memory");
    case HK_REBIND_INVALID_ARGUMENT:
    case HK_REBIND_OK:
        break;
    }
    return hk_engine_refuse(diag, status, "invalid rebind target");
}

typedef struct {
    const hk_symbol_target_t *target;
    hk_import_use_list_t uses;
    hk_rebind_status_t status;
} catalog_search_t;

static bool find_in_image(void *opaque, const hk_image_entry_t *entry) {
    catalog_search_t *search = opaque;
    hk_rebind_image_t image = {
        .header = entry->header,
        .slide = entry->slide,
        .path = entry->path,
        .uuid_present = entry->uuid_present,
        .include_shared_cache_got =
            search->target->caller_image_scope.kind == HK_IMAGE_ANY_LOADED,
    };
    memcpy(image.uuid, entry->uuid, sizeof(image.uuid));
    search->status = hk_rebind_find_uses(&image, search->target->name,
                                         search->target->name_convention, &search->uses);
    return search->status == HK_REBIND_OK;
}

static hk_prepare_result_t rebind_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                          void **out_prepared,
                                          hk_prepare_diag_t *out_diag) {
    const hk_rebind_engine_ctx_t *ctx = engine_ctx;
    // The slots are the importer's, so caller_image_scope is what selects
    // images. defining_image is not checked: a slot does not say who exports
    // the symbol.
    catalog_search_t search = { .target = &spec->target.symbol };
    hk_image_catalog_match(ctx->catalog, &search.target->caller_image_scope,
                           find_in_image, &search);
    hk_rebind_plan_t *plan = NULL;
    if (search.status == HK_REBIND_OK) {
        search.status = hk_rebind_capture(&search.uses, &plan);
    }
    free(search.uses.items);
    if (search.status != HK_REBIND_OK) {
        return refuse(search.status, out_diag);
    }
    if (spec->original_requirement != HK_ORIGINAL_NONE &&
        (!plan->originals_agree || plan->original == 0)) {
        free(plan);
        return hk_engine_refuse(out_diag, 0, "rebind sites have no single original");
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool rebind_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                              void *prepared, const hk_predecessor_t *expected) {
    (void)engine_ctx;
    (void)spec;
    return hk_rebind_revalidate(prepared, expected);
}

static hk_mutation_state_t rebind_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                         void *prepared, hk_artifact_sink_t *sink) {
    const hk_rebind_engine_ctx_t *ctx = engine_ctx;
    const hk_rebind_plan_t *plan = prepared;
    if (plan->originals_agree && plan->original) {
        hk_artifact_sink_publish_original(sink, (void *)(uintptr_t)plan->original);
    }
    return hk_rebind_commit(plan, spec->replacement, ctx->write, ctx->write_ctx, sink);
}

static hk_verify_result_t rebind_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void *prepared, hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    if (!hk_rebind_verify(prepared, spec->replacement)) {
        out_diag->error_message = "rebind slot readback does not match the replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static void rebind_release(void *engine_ctx, void *prepared) {
    (void)engine_ctx;
    free(prepared);
}

const hk_engine_vtable_t hk_rebind_engine = {
    .capabilities = {
        .engine_id = "fishhook",
        HK_BUILTIN_BACKEND,
        HK_CERTIFIED_64_BIT_IOS_15,
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL),
        .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
                                 HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_DIRECT_PREDECESSOR),
        .achievable_reach = HK_REACH_EXISTING_IMPORTS,
        .commit_effects = HK_EFFECT_IMPORT_MUTATION,
        .chainable = true,
    },
    .prepare = rebind_prepare,
    .revalidate = rebind_revalidate,
    .commit = rebind_commit,
    .verify = rebind_verify,
    .release = rebind_release,
};
