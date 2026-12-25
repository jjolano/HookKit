#include "HKInlineEngine.h"

#include <stdlib.h>
#include <string.h>

#include "../core/HKHookSpec.h"
#include "../internal/HKPointerAuth.h"
#include "../native/hk_arm64.h"

hk_inline_status_t hk_inline_prepare(uintptr_t target, uintptr_t replacement,
                                     const uint8_t *expected, size_t expected_size,
                                     hk_inline_plan_t *out_plan) {
    if (target == 0 || expected_size > HK_A64_MAX_BRANCH_BYTES) {
        return HK_INLINE_INVALID_ARGUMENT;
    }
    if ((target & 3u) != 0) {
        return HK_INLINE_MISALIGNED;
    }
    hk_inline_plan_t plan = { .address = target, .replacement = replacement };
    memcpy(&plan.original, (const void *)target, sizeof(plan.original));
    if (expected && memcmp(&plan.original, expected,
                           expected_size < sizeof(plan.original)
                               ? expected_size : sizeof(plan.original)) != 0) {
        return HK_INLINE_PRECONDITION_FAILED;
    }
    if (hk_arm64_insn_is_trap(plan.original)) {
        return HK_INLINE_TRAP_STUB;
    }
    if (hk_arm64_branch_size(target, replacement) != sizeof(plan.patch)) {
        return HK_INLINE_NON_ATOMIC;
    }
    (void)hk_arm64_emit_branch(&plan.patch, target, replacement);
    *out_plan = plan;
    return HK_INLINE_OK;
}

bool hk_inline_revalidate(const hk_inline_plan_t *plan) {
    return memcmp((const void *)plan->address, &plan->original,
                  sizeof(plan->original)) == 0;
}

hk_mutation_state_t hk_inline_commit(const hk_inline_plan_t *plan,
                                     hk_engine_write_fn write, void *write_ctx,
                                     hk_artifact_sink_t *sink) {
    if (!hk_inline_revalidate(plan)) {
        return HK_MUTATION_NONE;
    }
    hk_mutation_state_t mutation =
        write(write_ctx, plan->address, (const uint8_t *)&plan->patch, sizeof(plan->patch));
    if (mutation == HK_MUTATION_NONE) {
        return HK_MUTATION_NONE;
    }
    mutation = hk_mutation_normalize(mutation);
    hk_engine_record_entry_patch(sink, plan->address, (const uint8_t *)&plan->original,
                                 sizeof(plan->original), (void *)plan->replacement,
                                 NULL, mutation);
    return mutation;
}

static hk_prepare_result_t refuse(hk_inline_status_t status, hk_prepare_diag_t *diag) {
    switch (status) {
    case HK_INLINE_MISALIGNED:
        return hk_engine_refuse(diag, status,
            "target is not 4-byte aligned, so it is not an A64 entry point");
    case HK_INLINE_TRAP_STUB:
        return hk_engine_refuse(diag, status,
            "entry is a trap stub (BRK/HLT/UDF); there is no original to replace");
    case HK_INLINE_PRECONDITION_FAILED:
        return hk_engine_refuse(diag, status,
            "prologue does not match the bytes the request pinned");
    case HK_INLINE_NON_ATOMIC:
        return hk_engine_refuse_non_atomic(diag);
    case HK_INLINE_INVALID_ARGUMENT:
    case HK_INLINE_OK:
        break;
    }
    return hk_engine_refuse(diag, status, "invalid inline target");
}

static hk_prepare_result_t inline_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                          void **out_prepared,
                                          hk_prepare_diag_t *out_diag) {
    const hk_inline_engine_ctx_t *ctx = engine_ctx;
    const hk_address_target_t *target = &spec->target.address;
    const uintptr_t entry = hk_address_target_entry(target);
    if (!hk_engine_check_address_target(ctx->catalog, target, entry, out_diag)) {
        return HK_PREPARE_FAILED;
    }
    hk_inline_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    const hk_inline_status_t status = hk_inline_prepare(
        entry, hk_pac_strip_code((uintptr_t)spec->replacement),
        target->expected_initial_bytes, target->expected_initial_bytes_size, plan);
    if (status != HK_INLINE_OK) {
        free(plan);
        return refuse(status, out_diag);
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool inline_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                              void *prepared, const hk_predecessor_t *expected) {
    (void)engine_ctx;
    (void)spec;
    (void)expected;
    return hk_inline_revalidate(prepared);
}

static hk_mutation_state_t inline_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                         void *prepared, hk_artifact_sink_t *sink) {
    const hk_inline_engine_ctx_t *ctx = engine_ctx;
    (void)spec;
    return hk_inline_commit(prepared, ctx->write, ctx->write_ctx, sink);
}

static hk_verify_result_t inline_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void *prepared, hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    const hk_inline_plan_t *plan = prepared;
    if (memcmp((const void *)plan->address, &plan->patch, sizeof(plan->patch)) != 0) {
        out_diag->error_message = "inline patch readback does not match the emitted branch";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static void inline_release(void *engine_ctx, void *prepared) {
    (void)engine_ctx;
    free(prepared);
}

const hk_engine_vtable_t hk_inline_engine = {
    .capabilities = {
        .engine_id = "inline-terminal",
        HK_BUILTIN_BACKEND,
        HK_CERTIFIED_64_BIT_IOS_15,
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS),
        .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE),
        .achievable_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE,
        .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION,
    },
    .prepare = inline_prepare,
    .revalidate = inline_revalidate,
    .commit = inline_commit,
    .verify = inline_verify,
    .release = inline_release,
};
