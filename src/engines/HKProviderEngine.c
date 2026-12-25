#include "HKProviderEngine.h"

#include <stdlib.h>
#include <string.h>

#include "../core/HKHookSpec.h"
#include "../internal/HKPointerAuth.h"

typedef struct {
    uintptr_t target;
    uint8_t inspected[HK_RELOC_MAX_PATCH];
    size_t inspected_size;
    hk_reloc_continuation_t continuation;  // page 0 unless HookKit built one
    bool called;  // the library may have made the continuation reachable
} provider_plan_t;

static bool wants_original(const hk_hook_spec_t *spec) {
    return spec->original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION;
}

static bool builds_continuation(const hk_provider_t *provider,
                                const hk_hook_spec_t *spec) {
    return provider->late_original_window != 0 && wants_original(spec);
}

static size_t inspected_window(const hk_provider_t *provider,
                               const hk_hook_spec_t *spec) {
    return builds_continuation(provider, spec) ? provider->late_original_window
                                               : provider->inspected_window;
}

// The catalog lists images as of the last refresh, so an unscoped request must
// not be refused for naming an address in a newer one.
static bool in_image_scope(const hk_provider_engine_ctx_t *ctx,
                           const hk_address_target_t *target, uintptr_t entry,
                           hk_prepare_diag_t *diag) {
    return (target->expected_image.kind == HK_IMAGE_ANY_LOADED &&
            !target->expected_uuid_present) ||
           hk_engine_check_address_target(ctx->catalog, target, entry, diag);
}

static bool can_patch(const hk_provider_engine_ctx_t *ctx, const hk_hook_spec_t *spec,
                      uintptr_t entry, hk_prepare_diag_t *diag) {
    if (!in_image_scope(ctx, &spec->target.address, entry, diag)) {
        return false;
    }
    if (ctx->calls.validate &&
        !ctx->calls.validate(ctx->calls.ctx, entry, spec->replacement, diag)) {
        if (!diag->error_message) {
            diag->error_message = "provider preflight refused the target";
        }
        return false;
    }
    return true;
}

static bool read_entry(const hk_provider_calls_t *calls, uintptr_t target,
                       uint8_t *out, size_t size) {
    if (calls->read) {
        return calls->read(calls->ctx, target, out, size);
    }
    memcpy(out, (const void *)target, size);
    return true;
}

static bool provider_available(void *engine_ctx) {
    const hk_provider_calls_t *calls = &((hk_provider_engine_ctx_t *)engine_ctx)->calls;
    return !calls->available || calls->available(calls->ctx);
}

// Refusing here rather than at preparation lets another engine take the target.
static bool provider_accepts(void *engine_ctx, const hk_hook_spec_t *spec) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    hk_prepare_diag_t diag = {0};
    return spec->continuation_policy == HK_CONTINUATION_ANY &&
           spec->target.address.expected_initial_bytes_size <=
               inspected_window(ctx->provider, spec) &&
           can_patch(ctx, spec, hk_address_target_entry(&spec->target.address), &diag);
}

static bool prepare_plan(const hk_provider_engine_ctx_t *ctx, const hk_hook_spec_t *spec,
                         provider_plan_t *plan, hk_prepare_diag_t *diag) {
    const hk_address_target_t *target = &spec->target.address;
    plan->target = hk_address_target_entry(target);
    plan->inspected_size = inspected_window(ctx->provider, spec);
    // Validated again: the target may have changed since analysis.
    if (!can_patch(ctx, spec, plan->target, diag)) {
        return false;
    }
    if (!read_entry(&ctx->calls, plan->target, plan->inspected, plan->inspected_size)) {
        diag->error_message = "provider entry bytes are unreadable";
        return false;
    }
    if (target->expected_initial_bytes &&
        memcmp(plan->inspected, target->expected_initial_bytes,
               target->expected_initial_bytes_size) != 0) {
        diag->error_message = "target does not match the request's expected entry bytes";
        return false;
    }
    if (builds_continuation(ctx->provider, spec)) {
        const hk_reloc_status_t status = hk_reloc_build_continuation(
            plan->target, plan->inspected_size, NULL, 0, 0, &ctx->pages,
            &plan->continuation);
        if (status != HK_RELOC_OK) {
            (void)hk_engine_refuse(diag, status,
                "HookKit cannot relocate the provider's overwrite window");
            return false;
        }
    }
    if (ctx->calls.activate && !ctx->calls.activate(ctx->calls.ctx, diag)) {
        if (!diag->error_message) {
            diag->error_message = "provider activation failed";
        }
        return false;
    }
    if (plan->continuation.page) {
        diag->observed_effects |= hk_reloc_continuation_effect(&plan->continuation);
    }
    return true;
}

static void provider_release(void *engine_ctx, void *prepared) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    provider_plan_t *plan = prepared;
    if (plan->continuation.page && !plan->called) {
        hk_reloc_free_continuation(&plan->continuation, &ctx->pages);
    }
    free(plan);
}

static hk_prepare_result_t provider_prepare(void *engine_ctx, const hk_hook_spec_t *spec,
                                            void **out_prepared,
                                            hk_prepare_diag_t *out_diag) {
    provider_plan_t *plan = calloc(1, sizeof(*plan));
    if (!plan) {
        return hk_engine_refuse(out_diag, 0, "out of memory");
    }
    if (!prepare_plan(engine_ctx, spec, plan, out_diag)) {
        provider_release(engine_ctx, plan);
        return HK_PREPARE_FAILED;
    }
    *out_prepared = plan;
    return HK_PREPARE_OK;
}

static bool provider_revalidate(void *engine_ctx, const hk_hook_spec_t *spec,
                                void *prepared, const hk_predecessor_t *expected) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_plan_t *plan = prepared;
    uint8_t current[HK_RELOC_MAX_PATCH];
    (void)spec;
    (void)expected;
    return read_entry(&ctx->calls, plan->target, current, plan->inspected_size) &&
           memcmp(current, plan->inspected, plan->inspected_size) == 0;
}

static void record(hk_artifact_sink_t *sink, const hk_provider_t *provider,
                   const provider_plan_t *plan, const hk_hook_spec_t *spec,
                   hk_artifact_kind_t kind, hk_effects_t effects, void *original) {
    hk_artifact_t artifact =
        hk_artifact_make(kind, effects, HK_MUTATION_COMPLETE, false);
    artifact.mechanism_id = hk_string_view(provider->mechanism_id);
    artifact.address = plan->target;
    artifact.replacement_pointer = spec->replacement;
    artifact.original_pointer = original;
    if (kind == HK_ARTIFACT_TARGET_TEXT_PATCH && plan->continuation.page) {
        hk_artifact_set_original_bytes(&artifact, plan->continuation.displaced,
                                       plan->continuation.span);
    } else if (kind == HK_ARTIFACT_ORIGINAL_POINTER) {
        artifact.continuation_address = (uintptr_t)original;
        artifact.fully_inspected = plan->continuation.page != 0;
        // A library returns a callable pointer and nothing about its mapping.
        artifact.mapping = plan->continuation.page
            ? plan->continuation.mapping
            : (hk_artifact_mapping_t){
                  .struct_size = sizeof(artifact.mapping),
                  .struct_version = HK_ABI_VERSION_3_0,
                  .kind = HK_MAPPING_PROVIDER_OWNED,
              };
    }
    (void)hk_artifact_sink_record(sink, &artifact);
}

static hk_mutation_state_t provider_commit(void *engine_ctx, const hk_hook_spec_t *spec,
                                           void *prepared, hk_artifact_sink_t *sink) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const hk_provider_t *provider = ctx->provider;
    provider_plan_t *plan = prepared;
    if (!provider_revalidate(engine_ctx, spec, plan, &sink->predecessor)) {
        return HK_MUTATION_NONE;
    }

    const bool own_continuation = plan->continuation.page != 0;
    void *original = NULL;
    void **out_original = NULL;
    if (own_continuation) {
        original = (void *)hk_pac_make_callable(plan->continuation.original_entry);
        hk_artifact_sink_publish_original(sink, original);
    } else if (provider->late_original_window == 0) {
        // The library activates before returning, so it must fill the cell the
        // replacement reads.
        out_original = sink->original_cell ? sink->original_cell : &original;
    }

    plan->called = true;
    const bool succeeded =
        ctx->calls.hook(ctx->calls.ctx, (void *)plan->target, spec->replacement,
                        out_original) == 0 &&
        (!out_original || *out_original);
    if (own_continuation) {
        hk_reloc_record_continuation(sink, &plan->continuation,
                                     "hookkit-provider-hybrid");
    }
    if (!succeeded) {
        // The library may have written part of its patch.
        record(sink, provider, plan, spec, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION,
               HK_EFFECT_UNKNOWN_PROCESS_MUTATION, NULL);
        return HK_MUTATION_UNKNOWN;
    }
    if (out_original) {
        original = (void *)hk_pac_make_callable((uintptr_t)*out_original);
        if (wants_original(spec)) {
            hk_artifact_sink_publish_original(sink, original);
        }
        sink->continuation = (hk_continuation_info_t){
            .struct_size = sizeof(sink->continuation),
            .struct_version = HK_ABI_VERSION_3_0,
            .kind = HK_CONTINUATION_KIND_DYNAMIC,
            .address = (uintptr_t)original,
            .mapping_kind = HK_MAPPING_PROVIDER_OWNED,
            .executable_memory_allocated = true,
        };
    }

    if ((provider->engine.capabilities.commit_effects &
         HK_EFFECT_PROVIDER_ACTIVATION) != 0) {
        record(sink, provider, plan, spec, HK_ARTIFACT_PROVIDER_ACTIVATION,
               HK_EFFECT_PROVIDER_ACTIVATION, NULL);
        record(sink, provider, plan, spec, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION,
               HK_EFFECT_UNKNOWN_PROCESS_MUTATION, NULL);
    }
    record(sink, provider, plan, spec, HK_ARTIFACT_TARGET_TEXT_PATCH,
           HK_EFFECT_TARGET_TEXT_MUTATION, original);
    if (original) {
        record(sink, provider, plan, spec, HK_ARTIFACT_ORIGINAL_POINTER,
               own_continuation ? hk_reloc_continuation_effect(&plan->continuation)
                                : HK_EFFECT_EXECUTABLE_ALLOCATION,
               original);
    }
    return HK_MUTATION_COMPLETE;
}

static hk_verify_result_t provider_verify(void *engine_ctx, const hk_hook_spec_t *spec,
                                          void *prepared, hk_verify_diag_t *out_diag) {
    const hk_provider_calls_t *calls = &((hk_provider_engine_ctx_t *)engine_ctx)->calls;
    const provider_plan_t *plan = prepared;
    if (!calls->verify) {
        return HK_VERIFY_UNAVAILABLE;
    }
    if (!calls->verify(calls->ctx, (void *)plan->target, spec->replacement)) {
        out_diag->error_message = "provider readback does not match replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static bool provider_inspect_continuation(void *engine_ctx, void *prepared,
                                          hk_continuation_info_t *out) {
    (void)engine_ctx;
    const provider_plan_t *plan = prepared;
    if (!plan->continuation.page) {
        return false;
    }
    *out = hk_reloc_describe_continuation(&plan->continuation);
    return true;
}

// ENTRYPOINT is all a library promises, and the original it returns is a
// trampoline, never the untouched predecessor.
#define PROVIDER_CAPABILITIES \
    .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS), \
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) | \
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION), \
    .achievable_reach = HK_REACH_ENTRYPOINT

#define PROVIDER_FUNCTIONS \
    .available = provider_available, \
    .accepts = provider_accepts, \
    .prepare = provider_prepare, \
    .revalidate = provider_revalidate, \
    .commit = provider_commit, \
    .verify = provider_verify, \
    .release = provider_release, \
    .inspect_continuation = provider_inspect_continuation

#define EARLY_OR_MAIN_THREAD \
    (HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) | \
     HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED))

const hk_provider_t hk_provider_dobby = {
    .engine = {
        .capabilities = {
            .engine_id = "provider-dobby",
            .backend_group = "dobby",
            .display_name = "Dobby",
            PROVIDER_CAPABILITIES,
            HK_CERTIFIED_64_BIT_IOS_15,
            .install_contexts = EARLY_OR_MAIN_THREAD,
            // Compiled in, so preparation loads nothing; the first hook
            // initializes Dobby's own process state.
            .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                              HK_EFFECT_EXECUTABLE_ALLOCATION |
                              HK_EFFECT_PROVIDER_ACTIVATION |
                              HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
        },
        PROVIDER_FUNCTIONS,
    },
    .mechanism_id = "DobbyHook",
    // The whole window its relocator reads.
    .inspected_window = 16,
};

const hk_provider_t hk_provider_gum = {
    .engine = {
        .capabilities = {
            .engine_id = "provider-gum",
            .backend_group = "gum",
            .display_name = "Frida Gum",
            PROVIDER_CAPABILITIES,
            HK_CERTIFIED_64_BIT_IOS_15,
            .install_contexts = HK_INSTALL_CONTEXT_ALL,
            .prepare_effects = HK_PROVIDER_ACTIVATION_EFFECTS,
            .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                              HK_EFFECT_EXECUTABLE_ALLOCATION |
                              HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
        },
        PROVIDER_FUNCTIONS,
    },
    .mechanism_id = "hkgum_hook_function",
    .inspected_window = 4,
};

const hk_provider_t hk_provider_ellekit = {
    .engine = {
        .capabilities = {
            .engine_id = "provider-ellekit",
            .backend_group = "ellekit",
            .display_name = "ElleKit",
            PROVIDER_CAPABILITIES,
            HK_CERTIFIED_64_BIT_IOS_15,
            .install_contexts = EARLY_OR_MAIN_THREAD,
            .prepare_effects = HK_PROVIDER_ACTIVATION_EFFECTS | HK_RELOC_DYNAMIC_EFFECTS,
            .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                              HK_RELOC_DYNAMIC_EFFECTS |
                              HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
        },
        PROVIDER_FUNCTIONS,
    },
    .mechanism_id = "LHHookFunctions",
    .inspected_window = 4,
    // It patches with a 4-byte B or BRK, a 12-byte ADRP/MOVK/BR, or a 16-byte
    // literal branch, and only then writes oldptr.
    .late_original_window = 16,
};

const hk_provider_t hk_provider_substitute = {
    .engine = {
        .capabilities = {
            .engine_id = "provider-substitute",
            .backend_group = "substitute",
            .display_name = "Substitute",
            PROVIDER_CAPABILITIES,
            .certified_architectures = HK_ENGINE_ARCHITECTURE_ALL,
            .minimum_ios_version = HK_ENGINE_IOS_VERSION(9, 0, 0),
            .install_contexts = EARLY_OR_MAIN_THREAD,
            .prepare_effects = HK_PROVIDER_ACTIVATION_EFFECTS,
            .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                              HK_EFFECT_EXECUTABLE_ALLOCATION |
                              HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
        },
        PROVIDER_FUNCTIONS,
    },
    .mechanism_id = "substitute_hook_functions/MSHookFunction",
    .inspected_window = 4,
};
