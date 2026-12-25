// Relocating inline engine <-> runtime adapter. See HKRelocInlineVtable.h for
// why this and the terminal adapter coexist rather than conflict.

#include "HKRelocInlineVtable.h"

#include <stdlib.h>
#include <string.h>

#include "../internal/HKPointerAuth.h"
#include "HKEngineScope.h"

static hk_engine_capabilities_t reloc_capabilities(const char *engine_id,
                                                   bool dynamic_page) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = engine_id;
    caps.backend_group = "HookKit";
    caps.display_name = "HookKit";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                         HK_ENGINE_ARCHITECTURE_ARM64E;
    caps.certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                                   HK_ENGINE_ARCHITECTURE_ARM64E;
    caps.minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0);
    caps.achievable_reach = HK_REACH_ENTRYPOINT |
                            HK_REACH_EXACT_IMAGE_SCOPE;
    caps.exact_image_scope_targets =
        HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.original_requirements = HK_ORIGINAL_REQ_ALL;
    caps.prepare_effects = HK_EFFECT_STATIC_CONTINUATION_USE;
    caps.commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                          HK_EFFECT_STATIC_CONTINUATION_USE;
    if (dynamic_page) {
        caps.prepare_effects |= HK_EFFECT_EXECUTABLE_ALLOCATION;
        caps.commit_effects |= HK_EFFECT_EXECUTABLE_ALLOCATION;
    }
    return caps;
}

static hk_engine_capabilities_t reloc_describe(void) {
    return reloc_capabilities("inline-relocating", true);
}

// Each refusal is a distinct diagnosis. Messages are literals, per the diag
// contract.
static hk_prepare_result_t reloc_classify(hk_reloc_status_t st, hk_prepare_diag_t *diag) {
    if (st == HK_RELOC_OK) {
        return HK_PREPARE_OK;
    }
    diag->error_code = (int64_t)st;
    switch (st) {
        case HK_RELOC_MISALIGNED:
            diag->error_message = "target is not 4-byte aligned, so it is not an A64 entry point"; break;
        case HK_RELOC_TARGET_TOO_SHORT:
            diag->error_message = "a displaced instruction ends the function; the relocated copy would never reach the jump back"; break;
        case HK_RELOC_TRAP_STUB:
            diag->error_message = "entry is a trap stub (BRK/HLT/UDF); there is no original to preserve"; break;
        case HK_RELOC_PRECONDITION_FAILED:
            diag->error_message = "prologue does not match the bytes the request pinned"; break;
        case HK_RELOC_UNRELOCATABLE:
            diag->error_message = "a displaced instruction cannot be rewritten to run from a new address"; break;
        case HK_RELOC_NO_TRAMPOLINE:
            diag->error_message = "could not obtain or seal an executable page for the trampoline"; break;
        case HK_RELOC_INVALID_ARGUMENT:
        case HK_RELOC_OK:
            diag->error_message = "invalid relocating-inline target"; break;
    }
    return HK_PREPARE_FAILED;
}

static hk_prepare_result_t reloc_prepare_one_ctx_status(void *engine_ctx,
                                                        const hk_hook_spec_t *spec,
                                                        void **out_prepared,
                                                        hk_prepare_diag_t *out_diag) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    if (!ctx || !spec || !out_prepared || spec->target_kind != HK_TARGET_FUNCTION_ADDRESS) {
        out_diag->error_message = "relocating inline engine invoked without seams or with a non-address target";
        return HK_PREPARE_FAILED;
    }
    const hk_address_target_t *addr = &spec->target.address;
    uintptr_t target_address = addr->may_strip_pac_or_thumb_state
        ? hk_pac_strip_code(addr->address) : addr->address;

    // Image scope before anything else, and before a page is requested: if the
    // address is not in the image the request named, reading its prologue is
    // already reading the wrong memory, and allocating for it would leak a
    // page for a hook that was never going to happen.
    if (!hk_engine_check_address_scope(
            ctx->catalog, &addr->expected_image, addr->expected_uuid_present,
            addr->expected_uuid, target_address, out_diag)) {
        return HK_PREPARE_FAILED;
    }

    hk_reloc_plan_t *plan = malloc(sizeof(*plan));
    if (!plan) {
        out_diag->error_message = "out of memory";
        return HK_PREPARE_FAILED;
    }
    hk_reloc_status_t st = hk_reloc_prepare(target_address,
                                            hk_pac_strip_code((uintptr_t)spec->replacement),
                                            addr->expected_initial_bytes,
                                            addr->expected_initial_bytes_size,
                                            ctx->alloc, ctx->seal, ctx->free_page,
                                            ctx->seam_ctx, plan);
    hk_prepare_result_t result = reloc_classify(st, out_diag);
    if (result != HK_PREPARE_OK) {
        free(plan);
        return result;
    }

    // The thunk exists so this is normally a 4-byte B. When the page could not
    // be placed within reach it is not, and a thread can enter the function
    // part-patched -- refused unless the caller has said the target is not
    // concurrently executing. The page is reclaimed on the way out: refusing
    // must not leak what preparing allocated.
    if (!plan->atomic_entry_patch && !ctx->allow_non_atomic_entry_patch) {
        out_diag->error_code = HK_ENGINE_DIAG_NON_ATOMIC_PATCH;
        out_diag->error_message =
            "entry patch would not be a single aligned store; a thread could enter the function part-patched";
        if (ctx->free_page && plan->trampoline) {
            ctx->free_page(ctx->seam_ctx, plan->trampoline, plan->trampoline_size);
        }
        free(plan);
        return HK_PREPARE_FAILED;
    }

    // Keep the caller's callable pointer, including PAC, separate from the
    // stripped branch destination used to emit instructions.
    plan->replacement = (uintptr_t)spec->replacement;
    out_diag->observed_effects =
        hk_effect_for_mapping_kind(plan->mapping.kind);
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static hk_verify_result_t reloc_inspect_continuation(
    void *engine_ctx,
    const hk_hook_spec_t *spec,
    void *prepared,
    hk_continuation_info_t *out_info,
    hk_verify_diag_t *out_diag) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    if (!ctx || !spec || !prepared || !out_info ||
        spec->target_kind != HK_TARGET_FUNCTION_ADDRESS) {
        out_diag->error_code = HK_STATUS_INVALID_ARGUMENT;
        out_diag->error_message =
            "relocating-inline continuation inspection received invalid state";
        return HK_VERIFY_FAILED;
    }
    hk_reloc_describe_continuation((const hk_reloc_plan_t *)prepared, out_info);
    return HK_VERIFY_OK;
}

static bool reloc_revalidate_one_ctx(void *engine_ctx,
                                     const hk_hook_spec_t *spec,
                                     void *prepared,
                                     const hk_artifact_sink_t *expected) {
    (void)engine_ctx;
    (void)spec;
    (void)expected;
    return hk_reloc_revalidate(prepared);
}

static hk_mutation_state_t reloc_commit_one_ctx(void *engine_ctx,
                                                const hk_hook_spec_t *spec,
                                                void *prepared,
                                                hk_artifact_sink_t *sink) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    (void)spec;
    if (!ctx || !prepared) {
        return HK_MUTATION_NONE;
    }
    hk_reloc_plan_t *plan = prepared;
    hk_artifact_sink_publish_original(sink, (void *)hk_pac_make_callable(plan->original_entry));
    hk_mutation_state_t state =
        hk_reloc_commit(plan, ctx->write, ctx->write_ctx,
                        ctx->free_page, ctx->seam_ctx, sink);
    if (sink) {
        // Override the core's cached prepared description even after reclaim.
        hk_reloc_describe_continuation(plan, &sink->continuation);
        sink->has_continuation = true;
    }
    return state;
}

static hk_verify_result_t reloc_verify_one_ctx(void *engine_ctx,
                                               const hk_hook_spec_t *spec,
                                               void *prepared,
                                               hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    if (!prepared) {
        out_diag->error_message = "relocating-inline verification received no prepared plan";
        return HK_VERIFY_FAILED;
    }
    const hk_reloc_plan_t *plan = prepared;
    if (memcmp((const void *)plan->address, plan->patch, plan->patch_size) != 0) {
        out_diag->error_message = "relocating-inline readback does not match the emitted branch";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static void reloc_release_prepared(void *engine_ctx, void *prepared) {
    const hk_reloc_engine_ctx_t *ctx = engine_ctx;
    hk_reloc_plan_t *plan = prepared;
    // Sealing is not activation. An abandoned or core-refused preparation has
    // published no entry branch or original slot; only its metadata was read.
    if (ctx && plan && !plan->activated && ctx->free_page && plan->trampoline) {
        ctx->free_page(ctx->seam_ctx, plan->trampoline, plan->trampoline_size);
    }
    free(prepared);
}

// The static variant: same mechanism, different declaration.
static hk_engine_capabilities_t static_describe(void) {
    return reloc_capabilities("inline-static", false);
}

static const hk_engine_vtable_t g_static_vtable = {
    .describe = static_describe,
    // Deliberately the SAME functions as the dynamic vtable below. If these
    // ever diverge, the two have stopped being one mechanism and the header's
    // claim that only the declaration differs has become false.
    .prepare_one_ctx_status = reloc_prepare_one_ctx_status,
    .revalidate_one_ctx = reloc_revalidate_one_ctx,
    .commit_one_ctx = reloc_commit_one_ctx,
    .verify_one_ctx = reloc_verify_one_ctx,
    .release_prepared = reloc_release_prepared,
    .inspect_continuation = reloc_inspect_continuation,
};

const hk_engine_vtable_t *hk_static_inline_vtable(void) {
    return &g_static_vtable;
}

static const hk_engine_vtable_t g_reloc_vtable = {
    .describe = reloc_describe,
    .prepare_one_ctx_status = reloc_prepare_one_ctx_status,
    .revalidate_one_ctx = reloc_revalidate_one_ctx,
    .commit_one_ctx = reloc_commit_one_ctx,
    .verify_one_ctx = reloc_verify_one_ctx,
    .release_prepared = reloc_release_prepared,
    .inspect_continuation = reloc_inspect_continuation,
};

const hk_engine_vtable_t *hk_reloc_inline_vtable(void) {
    return &g_reloc_vtable;
}
