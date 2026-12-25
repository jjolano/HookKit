#include "HKMemoryEngine.h"

#include <stdlib.h>
#include <string.h>

#include "../core/HKHookSpec.h"

static bool masked_equal(const uint8_t *current, const uint8_t *expected,
                         const uint8_t *mask, size_t size) {
    for (size_t i = 0; i < size; i++) {
        const uint8_t bits = mask ? mask[i] : 0xffu;
        if ((current[i] & bits) != (expected[i] & bits)) {
            return false;
        }
    }
    return true;
}

hk_mempatch_status_t hk_mempatch_prepare(uintptr_t address, size_t size,
                                         hk_bytes_view_t expected,
                                         hk_bytes_view_t mask,
                                         hk_mempatch_plan_t *out_plan) {
    if (address == 0 || size == 0 || !expected.data) {
        return HK_MEMPATCH_INVALID_ARGUMENT;
    }
    if (size > HK_MEMPATCH_MAX) {
        return HK_MEMPATCH_TOO_LARGE;
    }
    if (expected.size != size || (mask.data && mask.size != size)) {
        return HK_MEMPATCH_INVALID_ARGUMENT;
    }
    out_plan->address = address;
    out_plan->size = size;
    memcpy(out_plan->original, (const void *)address, size);
    return masked_equal(out_plan->original, expected.data, mask.data, size)
        ? HK_MEMPATCH_OK : HK_MEMPATCH_PRECONDITION_FAILED;
}

bool hk_mempatch_revalidate(const hk_mempatch_plan_t *plan) {
    return memcmp((const void *)plan->address, plan->original, plan->size) == 0;
}

hk_mutation_state_t hk_mempatch_commit(const hk_mempatch_plan_t *plan,
                                       hk_bytes_view_t replacement,
                                       hk_engine_write_fn write, void *write_ctx,
                                       hk_artifact_sink_t *sink) {
    if (!replacement.data || replacement.size != plan->size ||
        !hk_mempatch_revalidate(plan)) {
        return HK_MUTATION_NONE;
    }
    hk_mutation_state_t mutation =
        write(write_ctx, plan->address, replacement.data, plan->size);
    if (mutation == HK_MUTATION_NONE) {
        return HK_MUTATION_NONE;
    }
    mutation = hk_mutation_normalize(mutation);
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_MEMORY_PATCH, HK_EFFECT_MEMORY_MUTATION, mutation, true);
    artifact.address = plan->address;
    hk_artifact_set_original_bytes(&artifact, plan->original, plan->size);
    (void)hk_artifact_sink_record(sink, &artifact);
    return mutation;
}

static hk_prepare_result_t refuse(hk_mempatch_status_t status, hk_prepare_diag_t *diag) {
    switch (status) {
    case HK_MEMPATCH_PRECONDITION_FAILED:
        return hk_engine_refuse(diag, status,
            "the region does not hold the bytes the request expected");
    case HK_MEMPATCH_TOO_LARGE:
        return hk_engine_refuse(diag, status,
            "the region is larger than the engine can capture");
    case HK_MEMPATCH_INVALID_ARGUMENT:
    case HK_MEMPATCH_OK:
        break;
    }
    return hk_engine_refuse(diag, status, "invalid memory-patch target");
}

static hk_prepare_result_t memory_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                          void **out_prepared,
                                          hk_prepare_diag_t *out_diag) {
    const hk_memory_engine_ctx_t *ctx = engine_ctx;
    const hk_memory_target_t *target = &spec->target.memory;
    const uintptr_t address = target->address +
        (target->address_is_image_relative ? ctx->image_base : 0);
    if (hk_spec_has_image_scope(spec) &&
        !hk_engine_in_scope(hk_image_scope_check(ctx->catalog, &target->base_image,
                                                 NULL, address), out_diag)) {
        return HK_PREPARE_FAILED;
    }
    hk_mempatch_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    const hk_mempatch_status_t status = hk_mempatch_prepare(
        address, target->size, target->expected_bytes, target->expected_mask, plan);
    if (status != HK_MEMPATCH_OK) {
        free(plan);
        return refuse(status, out_diag);
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool memory_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                              void *prepared, const hk_predecessor_t *expected) {
    (void)engine_ctx;
    (void)spec;
    (void)expected;
    return hk_mempatch_revalidate(prepared);
}

static hk_mutation_state_t memory_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                         void *prepared, hk_artifact_sink_t *sink) {
    const hk_memory_engine_ctx_t *ctx = engine_ctx;
    return hk_mempatch_commit(prepared, spec->target.memory.replacement_bytes,
                              ctx->write, ctx->write_ctx, sink);
}

static hk_verify_result_t memory_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void *prepared, hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    const hk_mempatch_plan_t *plan = prepared;
    if (memcmp((const void *)plan->address,
               spec->target.memory.replacement_bytes.data, plan->size) != 0) {
        out_diag->error_message = "memory patch readback does not match the replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static void memory_release(void *engine_ctx, void *prepared) {
    (void)engine_ctx;
    free(prepared);
}

const hk_engine_vtable_t hk_memory_engine = {
    .capabilities = {
        .engine_id = "memory",
        HK_BUILTIN_BACKEND,
        HK_CERTIFIED_64_BIT_IOS_15,
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_MEMORY_PATCH),
        .achievable_reach = HK_REACH_EXACT_MEMORY | HK_REACH_EXACT_IMAGE_SCOPE,
        // The public constraints have no bit that forbids this one.
        .commit_effects = HK_EFFECT_MEMORY_MUTATION,
    },
    .prepare = memory_prepare,
    .revalidate = memory_revalidate,
    .commit = memory_commit,
    .verify = memory_verify,
    .release = memory_release,
};
