#include "HKRelocInlineEngine.h"

#include <stdlib.h>
#include <string.h>

#include "../core/HKHookSpec.h"
#include "../core/HKIDs.h"
#include "../internal/HKPointerAuth.h"

hk_reloc_status_t hk_reloc_build_continuation(uintptr_t target, size_t span,
                                              const uint8_t *expected,
                                              size_t expected_size,
                                              uintptr_t thunk_to,
                                              const hk_reloc_pages_t *pages,
                                              hk_reloc_continuation_t *out) {
    if (target == 0 || span == 0 || span > HK_RELOC_MAX_PATCH || (span & 3u) != 0 ||
        expected_size > HK_RELOC_MAX_PATCH) {
        return HK_RELOC_INVALID_ARGUMENT;
    }
    if ((target & 3u) != 0) {
        return HK_RELOC_MISALIGNED;
    }
    hk_reloc_continuation_t built = { .target = target, .span = span };
    memcpy(built.displaced, (const void *)target, span);
    if (expected && memcmp(built.displaced, expected,
                           expected_size < span ? expected_size : span) != 0) {
        return HK_RELOC_PRECONDITION_FAILED;
    }
    uint32_t first;
    memcpy(&first, built.displaced, sizeof(first));
    if (hk_arm64_insn_is_trap(first)) {
        return HK_RELOC_TRAP_STUB;
    }
    // The whole span: unlike a terminal patch, these instructions run again.
    if (hk_arm64_has_early_terminator(built.displaced, span)) {
        return HK_RELOC_TARGET_TOO_SHORT;
    }
    // Relocated instructions use absolute addresses, so only the jump back
    // depends on where the page lands.
    uint32_t body[HK_RELOC_BODY_BYTES / 4u];
    const size_t relocated = hk_arm64_relocate((const uint32_t *)built.displaced, target,
                                               span / 4u, body, sizeof(body));
    if (relocated == 0) {
        return HK_RELOC_UNRELOCATABLE;
    }

    built.page = pages->alloc(pages->ctx, HK_RELOC_PAGE_BYTES, target, &built.mapping);
    if (built.page == 0) {
        return HK_RELOC_NO_TRAMPOLINE;
    }
    built.original_entry = built.page + HK_RELOC_THUNK_BYTES;
    const size_t jump_back = hk_arm64_emit_branch(
        body + relocated / 4u, built.original_entry + relocated, target + span);
    memcpy((void *)built.original_entry, body, relocated + jump_back);
    if (thunk_to != 0) {
        uint32_t thunk[HK_RELOC_THUNK_BYTES / 4u];
        const size_t size = hk_arm64_emit_branch(thunk, built.page, thunk_to);
        memcpy((void *)built.page, thunk, size);
    }
    if (!pages->seal(pages->ctx, built.page, HK_RELOC_PAGE_BYTES)) {
        hk_reloc_free_continuation(&built, pages);
        return HK_RELOC_NO_TRAMPOLINE;
    }
    built.mapping.struct_size = sizeof(built.mapping);
    built.mapping.struct_version = HK_ABI_VERSION_3_0;
    built.mapping.mapping_id = hk_id_generate();
    built.mapping.protection = (hk_vm_protection_t){ .read = true, .execute = true };
    *out = built;
    return HK_RELOC_OK;
}

void hk_reloc_free_continuation(const hk_reloc_continuation_t *continuation,
                                const hk_reloc_pages_t *pages) {
    pages->free_page(pages->ctx, continuation->page, HK_RELOC_PAGE_BYTES);
}

static bool is_static(const hk_reloc_continuation_t *continuation) {
    return continuation->mapping.kind == HK_MAPPING_STATIC_HOOKKIT_SECTION;
}

hk_effects_t hk_reloc_continuation_effect(const hk_reloc_continuation_t *continuation) {
    return is_static(continuation) ? HK_EFFECT_STATIC_CONTINUATION_USE
                                   : HK_EFFECT_EXECUTABLE_ALLOCATION;
}

hk_continuation_info_t hk_reloc_describe_continuation(
    const hk_reloc_continuation_t *continuation) {
    return (hk_continuation_info_t){
        .struct_size = sizeof(hk_continuation_info_t),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = is_static(continuation) ? HK_CONTINUATION_KIND_STATIC
                                        : HK_CONTINUATION_KIND_DYNAMIC,
        .address = hk_pac_make_callable(continuation->original_entry),
        .jump_back_destination = continuation->target + continuation->span,
        .mapping_id = continuation->mapping.mapping_id,
        .mapping_kind = continuation->mapping.kind,
        .mapping_base = continuation->mapping.base,
        .mapping_size = continuation->mapping.size,
        .mapping_protection = 5u,  // VM_PROT_READ | VM_PROT_EXECUTE
        .executable_memory_allocated = !is_static(continuation),
        .relocated_instruction_count = (uint32_t)(continuation->span / 4u),
        .readable = true,
        .fully_inspected = true,
    };
}

void hk_reloc_record_continuation(hk_artifact_sink_t *sink,
                                  const hk_reloc_continuation_t *continuation,
                                  const char *mechanism_id) {
    hk_artifact_t artifact = hk_artifact_make(
        is_static(continuation) ? HK_ARTIFACT_STATIC_CONTINUATION
                                : HK_ARTIFACT_TRAMPOLINE,
        hk_reloc_continuation_effect(continuation), HK_MUTATION_COMPLETE, false);
    artifact.mechanism_id = hk_string_view(mechanism_id);
    artifact.address = continuation->page;
    artifact.size = HK_RELOC_PAGE_BYTES;
    artifact.continuation_address = hk_pac_make_callable(continuation->original_entry);
    artifact.jump_back_destination = continuation->target + continuation->span;
    artifact.mapping = continuation->mapping;
    artifact.current_protection = continuation->mapping.protection;
    artifact.fully_inspected = true;
    (void)hk_artifact_sink_record(sink, &artifact);
}

hk_reloc_status_t hk_reloc_prepare(uintptr_t target, void *replacement,
                                   const uint8_t *expected, size_t expected_size,
                                   const hk_reloc_pages_t *pages,
                                   hk_reloc_plan_t *out_plan) {
    const uintptr_t destination = hk_pac_strip_code((uintptr_t)replacement);
    if (destination == 0) {
        return HK_RELOC_INVALID_ARGUMENT;
    }
    hk_reloc_plan_t plan = { .replacement = replacement };
    const bool direct =
        hk_arm64_branch_size(target, destination) == sizeof(plan.patch);
    const hk_reloc_status_t status = hk_reloc_build_continuation(
        target, sizeof(plan.patch), expected, expected_size,
        direct ? 0 : destination, pages, &plan.continuation);
    if (status != HK_RELOC_OK) {
        return status;
    }
    const uintptr_t branch_to = direct ? destination : plan.continuation.page;
    if (hk_arm64_branch_size(target, branch_to) != sizeof(plan.patch)) {
        hk_reloc_free_continuation(&plan.continuation, pages);
        return HK_RELOC_NON_ATOMIC;
    }
    (void)hk_arm64_emit_branch(&plan.patch, target, branch_to);
    *out_plan = plan;
    return HK_RELOC_OK;
}

bool hk_reloc_revalidate(const hk_reloc_plan_t *plan) {
    return memcmp((const void *)plan->continuation.target,
                  plan->continuation.displaced, plan->continuation.span) == 0;
}

hk_mutation_state_t hk_reloc_commit(hk_reloc_plan_t *plan,
                                    hk_engine_write_fn write, void *write_ctx,
                                    hk_artifact_sink_t *sink) {
    const hk_reloc_continuation_t *continuation = &plan->continuation;
    void *original = (void *)hk_pac_make_callable(continuation->original_entry);
    if (!hk_reloc_revalidate(plan)) {
        return HK_MUTATION_NONE;
    }
    hk_artifact_sink_publish_original(sink, original);
    hk_mutation_state_t mutation = write(write_ctx, continuation->target,
                                         (const uint8_t *)&plan->patch,
                                         sizeof(plan->patch));
    if (mutation == HK_MUTATION_NONE) {
        return HK_MUTATION_NONE;
    }
    plan->activated = true;
    mutation = hk_mutation_normalize(mutation);
    hk_reloc_record_continuation(sink, continuation, NULL);
    hk_engine_record_entry_patch(sink, continuation->target, continuation->displaced,
                                 continuation->span, plan->replacement, original,
                                 mutation);
    return mutation;
}

static hk_prepare_result_t refuse(hk_reloc_status_t status, hk_prepare_diag_t *diag) {
    switch (status) {
    case HK_RELOC_MISALIGNED:
        return hk_engine_refuse(diag, status,
            "target is not 4-byte aligned, so it is not an A64 entry point");
    case HK_RELOC_TARGET_TOO_SHORT:
        return hk_engine_refuse(diag, status,
            "a displaced instruction ends the function; the relocated copy would never reach the jump back");
    case HK_RELOC_TRAP_STUB:
        return hk_engine_refuse(diag, status,
            "entry is a trap stub (BRK/HLT/UDF); there is no original to preserve");
    case HK_RELOC_PRECONDITION_FAILED:
        return hk_engine_refuse(diag, status,
            "prologue does not match the bytes the request pinned");
    case HK_RELOC_UNRELOCATABLE:
        return hk_engine_refuse(diag, status,
            "a displaced instruction cannot be rewritten to run from a new address");
    case HK_RELOC_NO_TRAMPOLINE:
        return hk_engine_refuse(diag, status,
            "could not obtain or seal an executable page for the trampoline");
    case HK_RELOC_NON_ATOMIC:
        return hk_engine_refuse_non_atomic(diag);
    case HK_RELOC_INVALID_ARGUMENT:
    case HK_RELOC_OK:
        break;
    }
    return hk_engine_refuse(diag, status, "invalid relocating-inline target");
}

static hk_prepare_result_t reloc_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                         void **out_prepared,
                                         hk_prepare_diag_t *out_diag) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    const hk_address_target_t *target = &spec->target.address;
    const uintptr_t entry = hk_address_target_entry(target);
    if (!hk_engine_check_address_target(ctx->catalog, target, entry, out_diag)) {
        return HK_PREPARE_FAILED;
    }
    hk_reloc_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    const hk_reloc_status_t status = hk_reloc_prepare(
        entry, spec->replacement, target->expected_initial_bytes,
        target->expected_initial_bytes_size, &ctx->pages, plan);
    if (status != HK_RELOC_OK) {
        free(plan);
        return refuse(status, out_diag);
    }
    out_diag->observed_effects = hk_reloc_continuation_effect(&plan->continuation);
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool reloc_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                             void *prepared, const hk_predecessor_t *expected) {
    (void)engine_ctx;
    (void)spec;
    (void)expected;
    return hk_reloc_revalidate(prepared);
}

static hk_mutation_state_t reloc_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                        void *prepared, hk_artifact_sink_t *sink) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    (void)spec;
    return hk_reloc_commit(prepared, ctx->write, ctx->write_ctx, sink);
}

static hk_verify_result_t reloc_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                       void *prepared, hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    const hk_reloc_plan_t *plan = prepared;
    if (memcmp((const void *)plan->continuation.target, &plan->patch,
               sizeof(plan->patch)) != 0) {
        out_diag->error_message =
            "relocating-inline readback does not match the emitted branch";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static bool reloc_inspect_continuation(void *engine_ctx, void *prepared,
                                       hk_continuation_info_t *out) {
    (void)engine_ctx;
    *out = hk_reloc_describe_continuation(&((hk_reloc_plan_t *)prepared)->continuation);
    return true;
}

static void reloc_release(void *engine_ctx, void *prepared) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    hk_reloc_plan_t *plan = prepared;
    if (!plan->activated) {
        hk_reloc_free_continuation(&plan->continuation, &ctx->pages);
    }
    free(plan);
}

#define RELOC_CAPABILITIES \
    HK_BUILTIN_BACKEND, \
    HK_CERTIFIED_64_BIT_IOS_15, \
    .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS), \
    .original_requirements = HK_ORIGINAL_REQ_ALL, \
    .achievable_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE

#define RELOC_FUNCTIONS \
    .prepare = reloc_prepare, \
    .revalidate = reloc_revalidate, \
    .commit = reloc_commit, \
    .verify = reloc_verify, \
    .release = reloc_release, \
    .inspect_continuation = reloc_inspect_continuation

const hk_engine_vtable_t hk_reloc_inline_engine = {
    .capabilities = {
        .engine_id = "inline-relocating",
        RELOC_CAPABILITIES,
        .prepare_effects = HK_RELOC_DYNAMIC_EFFECTS,
        .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION | HK_RELOC_DYNAMIC_EFFECTS,
    },
    RELOC_FUNCTIONS,
};

const hk_engine_vtable_t hk_static_inline_engine = {
    .capabilities = {
        .engine_id = "inline-static",
        RELOC_CAPABILITIES,
        .prepare_effects = HK_EFFECT_STATIC_CONTINUATION_USE,
        .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                          HK_EFFECT_STATIC_CONTINUATION_USE,
    },
    RELOC_FUNCTIONS,
};
