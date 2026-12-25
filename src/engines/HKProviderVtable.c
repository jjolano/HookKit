// Provider inline adapter. See HKProviderVtable.h for the intentionally small
// seam between the common HookKit lifecycle and audited vendor call shapes.

#include "HKProviderVtable.h"

#include <stdlib.h>
#include <string.h>

#include "../internal/HKPointerAuth.h"
#include "HKEngineScope.h"

typedef struct {
    const char *engine_id;
    const char *mechanism_id;
    const char *backend_group;
    const char *display_name;
    size_t inspection_size;
    hk_engine_architecture_mask_t architectures;
    hk_engine_architecture_mask_t certified_architectures;
    uint32_t minimum_ios_version;
    hk_install_context_mask_t install_contexts;
    hk_original_requirement_mask_t original_requirements;
    hk_effects_t prepare_effects;
    hk_effects_t commit_effects;
    bool publishes_original_before_activation;
} provider_profile_t;

static const provider_profile_t g_dobby_profile = {
    .engine_id = "provider-dobby",
    .mechanism_id = "DobbyHook",
    .backend_group = "dobby",
    .display_name = "Dobby",
    .inspection_size = HK_PROVIDER_DOBBY_INSPECTION_BYTES,
    .architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                     HK_ENGINE_ARCHITECTURE_ARM64E,
    .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                                 HK_ENGINE_ARCHITECTURE_ARM64E,
    .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    .install_contexts = HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) |
                        HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED),
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION),
    // Dobby is compiled in, so no image is loaded during preparation. Its
    // first hook can initialize provider-global state, and its audited
    // constructor behavior is intentionally reported as unknown.
    .prepare_effects = 0,
    .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                      HK_EFFECT_EXECUTABLE_ALLOCATION |
                      HK_EFFECT_PROVIDER_ACTIVATION |
                      HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
    .publishes_original_before_activation = true,
};

static const provider_profile_t g_gum_profile = {
    .engine_id = "provider-gum",
    .mechanism_id = "hkgum_hook_function",
    .backend_group = "gum",
    .display_name = "Frida Gum",
    .inspection_size = 4,
    .architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                     HK_ENGINE_ARCHITECTURE_ARM64E,
    .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                                 HK_ENGINE_ARCHITECTURE_ARM64E,
    .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    .install_contexts = HK_INSTALL_CONTEXT_ALL,
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION),
    // dlopen may run Gum's provider initialization. The hook itself then
    // changes target text and obtains the provider's dynamic continuation.
    .prepare_effects = HK_PROVIDER_ACTIVATION_EFFECTS,
    .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                      HK_EFFECT_EXECUTABLE_ALLOCATION |
                      HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
    .publishes_original_before_activation = true,
};

static const provider_profile_t g_ellekit_profile = {
    .engine_id = "provider-ellekit",
    .mechanism_id = "LHHookFunctions",
    .backend_group = "ellekit",
    .display_name = "ElleKit",
    .inspection_size = 4,
    .architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                     HK_ENGINE_ARCHITECTURE_ARM64E,
    .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64 |
                                 HK_ENGINE_ARCHITECTURE_ARM64E,
    .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    .install_contexts = HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) |
                        HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED),
    // ElleKit writes oldptr after making the replacement reachable. For a
    // requested original, HookKit therefore builds its own continuation and
    // invokes ElleKit's documented no-oldptr mode for the target patch.
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION),
    .prepare_effects = HK_EFFECT_PROVIDER_IMAGE_LOAD |
                       HK_EFFECT_PROVIDER_ACTIVATION |
                       HK_EFFECT_EXECUTABLE_ALLOCATION |
                       HK_EFFECT_STATIC_CONTINUATION_USE |
                       HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
    .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                      HK_EFFECT_EXECUTABLE_ALLOCATION |
                      HK_EFFECT_STATIC_CONTINUATION_USE |
                      HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
    .publishes_original_before_activation = false,
};

static const provider_profile_t g_substitute_profile = {
    .engine_id = "provider-substitute",
    .mechanism_id = "substitute_hook_functions/MSHookFunction",
    .backend_group = "substitute",
    .display_name = "Substitute",
    .inspection_size = 4,
    .architectures = HK_ENGINE_ARCHITECTURE_ARMV7 |
                     HK_ENGINE_ARCHITECTURE_ARMV7S |
                     HK_ENGINE_ARCHITECTURE_ARM64 |
                     HK_ENGINE_ARCHITECTURE_ARM64E,
    .certified_architectures = HK_ENGINE_ARCHITECTURE_ARMV7 |
                                 HK_ENGINE_ARCHITECTURE_ARMV7S |
                                 HK_ENGINE_ARCHITECTURE_ARM64 |
                                 HK_ENGINE_ARCHITECTURE_ARM64E,
    .minimum_ios_version = HK_ENGINE_IOS_VERSION(9, 0, 0),
    .install_contexts = HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS) |
                        HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_MAIN_THREAD_SERIALIZED),
    .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE) |
                             HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_CALLABLE_CONTINUATION),
    .prepare_effects = HK_PROVIDER_ACTIVATION_EFFECTS,
    .commit_effects = HK_EFFECT_TARGET_TEXT_MUTATION |
                      HK_EFFECT_EXECUTABLE_ALLOCATION |
                      HK_EFFECT_UNKNOWN_PROCESS_MUTATION,
    .publishes_original_before_activation = true,
};

typedef struct {
    uintptr_t target;
    void *replacement;
    size_t inspection_size;
    uint8_t inspected[HK_RELOC_MAX_PATCH];
    bool hybrid;
    bool provider_called;
    hk_reloc_plan_t continuation;
} provider_prepared_t;

static const provider_profile_t *provider_profile_for_kind(
    hk_provider_kind_t kind) {
    switch (kind) {
    case HK_PROVIDER_DOBBY:      return &g_dobby_profile;
    case HK_PROVIDER_GUM:        return &g_gum_profile;
    case HK_PROVIDER_ELLEKIT:    return &g_ellekit_profile;
    case HK_PROVIDER_SUBSTITUTE: return &g_substitute_profile;
    default:                     return NULL;
    }
}

static const provider_profile_t *provider_profile_from_ctx(void *engine_ctx) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    return ctx ? provider_profile_for_kind(ctx->kind) : NULL;
}

static bool provider_hybrid_available(const hk_provider_engine_ctx_t *ctx) {
    return ctx && ctx->max_overwrite_size != 0 &&
           ctx->max_overwrite_size <= HK_RELOC_MAX_PATCH &&
           (ctx->max_overwrite_size & 3u) == 0 && ctx->alloc && ctx->seal;
}

static bool provider_needs_hybrid(const provider_profile_t *profile,
                                  const hk_hook_spec_t *spec) {
    return profile && spec && !profile->publishes_original_before_activation &&
           spec->original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION;
}

static uintptr_t provider_target_address(const hk_hook_spec_t *spec) {
    return spec->target.address.may_strip_pac_or_thumb_state
        ? hk_pac_strip_code(spec->target.address.address)
        : spec->target.address.address;
}

// The catalog is a runtime-creation snapshot. Only an image the request
// actually names can be enforced against it; ANY_LOADED would reject images
// that loaded after the runtime was created.
static bool provider_has_explicit_image_scope(const hk_hook_spec_t *spec) {
    return spec->target.address.expected_image.kind != HK_IMAGE_ANY_LOADED ||
           spec->target.address.expected_uuid_present;
}

static bool provider_read_entry(const hk_provider_engine_ctx_t *ctx,
                                uintptr_t target, uint8_t *out, size_t size) {
    if (!ctx || !out || size == 0) {
        return false;
    }
    if (ctx->read) {
        return ctx->read(ctx->provider_ctx, (const void *)target, out, size);
    }
    memcpy(out, (const void *)target, size);
    return true;
}

static hk_engine_capabilities_t provider_describe(const provider_profile_t *profile) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = profile->engine_id;
    caps.backend_group = profile->backend_group;
    caps.display_name = profile->display_name;
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    // The provider ABIs are identical across the two AArch64 slices; the
    // late-publishing ElleKit mode is safe only when analysis selects the
    // bounded HookKit continuation path below.
    caps.architectures = profile->architectures;
    caps.certified_architectures = profile->certified_architectures;
    caps.minimum_ios_version = profile->minimum_ios_version;
    caps.install_contexts = profile->install_contexts;
    caps.achievable_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE;
    caps.exact_image_scope_targets =
        HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    // Vendor out_original values are callable trampolines, never an untouched
    // predecessor. A caller needing a direct predecessor must use another
    // mechanism rather than receive a plausible-but-wrong pointer.
    caps.original_requirements = profile->original_requirements;
    caps.prepare_effects = profile->prepare_effects;
    caps.commit_effects = profile->commit_effects;
    return caps;
}

static hk_engine_capabilities_t dobby_describe(void) {
    return provider_describe(&g_dobby_profile);
}

static hk_engine_capabilities_t gum_describe(void) {
    return provider_describe(&g_gum_profile);
}

static hk_engine_capabilities_t ellekit_describe(void) {
    return provider_describe(&g_ellekit_profile);
}

static hk_engine_capabilities_t substitute_describe(void) {
    return provider_describe(&g_substitute_profile);
}

static bool provider_discover(void *engine_ctx, hk_engine_discovery_t *out) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    if (out) {
        memset(out, 0, sizeof(*out));
    }
    if (!ctx || !out || !provider_profile_for_kind(ctx->kind)) {
        return false;
    }
    out->available = !ctx->discover || ctx->discover(ctx->provider_ctx);
    return true;
}

static bool provider_analyze(void *engine_ctx, const hk_hook_spec_t *spec,
                             hk_engine_analysis_t *out) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_profile_t *profile = provider_profile_from_ctx(engine_ctx);
    if (!ctx || !profile || !spec || !out ||
        spec->target_kind != HK_TARGET_FUNCTION_ADDRESS ||
        !spec->replacement || provider_target_address(spec) == 0 || !ctx->hook) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    const bool hybrid = provider_needs_hybrid(profile, spec);
    const size_t inspection_size = hybrid
        ? ctx->max_overwrite_size : profile->inspection_size;
    if (!(profile->original_requirements &
          HK_ORIGINAL_REQ_BIT(spec->original_requirement)) ||
        spec->continuation_policy != HK_CONTINUATION_ANY ||
        (hybrid && !provider_hybrid_available(ctx)) ||
        spec->target.address.expected_initial_bytes_size > inspection_size) {
        return true;
    }

    const uintptr_t target_address = provider_target_address(spec);
    if (ctx->catalog && provider_has_explicit_image_scope(spec)) {
        hk_prepare_diag_t scope_diag;
        memset(&scope_diag, 0, sizeof(scope_diag));
        if (!hk_engine_check_address_scope(
                ctx->catalog, &spec->target.address.expected_image,
                spec->target.address.expected_uuid_present,
                spec->target.address.expected_uuid, target_address,
                &scope_diag)) {
            return true;
        }
    }

    // A provider-specific preflight is safe during analysis: it only reads
    // the requested addresses. Running it here lets Gum remain a candidate if
    // Dobby's fixed-window relocator honestly refuses a target.
    if (ctx->validate) {
        hk_prepare_diag_t diag;
        hk_hook_spec_t canonical = *spec;
        canonical.target.address.address = provider_target_address(spec);
        memset(&diag, 0, sizeof(diag));
        if (!ctx->validate(ctx->provider_ctx, &canonical, &diag)) {
            return true;
        }
    }

    out->eligible = true;
    out->achieved_reach = HK_REACH_ENTRYPOINT;
    out->required_prepare_effects = profile->prepare_effects;
    out->required_commit_effects = profile->commit_effects;
    return true;
}









static hk_prepare_result_t provider_prepare(void *engine_ctx,
                                             const hk_hook_spec_t *spec,
                                             void **out_prepared,
                                             hk_prepare_diag_t *out_diag) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_profile_t *profile = provider_profile_from_ctx(engine_ctx);
    if (!ctx || !profile || !spec || !out_prepared || !out_diag ||
        spec->target_kind != HK_TARGET_FUNCTION_ADDRESS ||
        !spec->replacement || provider_target_address(spec) == 0 || !ctx->hook) {
        out_diag->error_message = "provider adapter received invalid hook state";
        return HK_PREPARE_FAILED;
    }
    if (!(profile->original_requirements &
          HK_ORIGINAL_REQ_BIT(spec->original_requirement))) {
        out_diag->error_message = "provider cannot publish the requested original";
        return HK_PREPARE_FAILED;
    }
    const bool hybrid = provider_needs_hybrid(profile, spec);
    if (hybrid && !provider_hybrid_available(ctx)) {
        out_diag->error_message =
            "provider has no audited overwrite bound for a HookKit continuation";
        return HK_PREPARE_FAILED;
    }
    const size_t inspection_size = hybrid
        ? ctx->max_overwrite_size : profile->inspection_size;
    if (inspection_size > HK_RELOC_MAX_PATCH ||
        spec->target.address.expected_initial_bytes_size > inspection_size) {
        out_diag->error_message =
            "provider cannot revalidate a precondition larger than its inspected entry window";
        return HK_PREPARE_FAILED;
    }
    hk_hook_spec_t canonical = *spec;
    canonical.target.address.address = provider_target_address(spec);
    if (provider_has_explicit_image_scope(spec) &&
        !hk_engine_check_address_scope(
            ctx->catalog, &canonical.target.address.expected_image,
            canonical.target.address.expected_uuid_present,
            canonical.target.address.expected_uuid,
            canonical.target.address.address, out_diag)) {
        return HK_PREPARE_FAILED;
    }
    if (ctx->validate && !ctx->validate(ctx->provider_ctx, &canonical, out_diag)) {
        if (!out_diag->error_message) {
            out_diag->error_message = "provider preflight refused the target";
        }
        return HK_PREPARE_FAILED;
    }
    provider_prepared_t *prepared = calloc(1, sizeof(*prepared));
    if (!prepared) {
        out_diag->error_message = "out of memory";
        return HK_PREPARE_FAILED;
    }
    prepared->target = canonical.target.address.address;
    prepared->replacement = spec->replacement;
    prepared->inspection_size = inspection_size;
    prepared->hybrid = hybrid;
    // Capture before activation and compare immediately before the vendor
    // call, through the same read path commit uses.
    if (prepared->inspection_size != 0 &&
        !provider_read_entry(ctx, prepared->target, prepared->inspected,
                             prepared->inspection_size)) {
        out_diag->error_message = "provider entry bytes are unreadable";
        free(prepared);
        return HK_PREPARE_FAILED;
    }
    if (spec->target.address.expected_initial_bytes_size != 0 &&
        (!spec->target.address.expected_initial_bytes ||
         memcmp(prepared->inspected,
                spec->target.address.expected_initial_bytes,
                spec->target.address.expected_initial_bytes_size) != 0)) {
        out_diag->error_message =
            "target does not match the request's expected entry bytes";
        free(prepared);
        return HK_PREPARE_FAILED;
    }

    if (hybrid) {
        hk_reloc_status_t reloc = hk_reloc_prepare_continuation(
            prepared->target, ctx->max_overwrite_size,
            spec->target.address.expected_initial_bytes,
            spec->target.address.expected_initial_bytes_size,
            ctx->alloc, ctx->seal, ctx->free_page, ctx->seam_ctx,
            &prepared->continuation);
        if (reloc != HK_RELOC_OK) {
            out_diag->error_code = reloc;
            out_diag->error_message =
                "HookKit cannot relocate the provider's overwrite window";
            free(prepared);
            return HK_PREPARE_FAILED;
        }
    }

    if (ctx->prepare && !ctx->prepare(ctx->provider_ctx, out_diag)) {
        if (!out_diag->error_message) {
            out_diag->error_message = "provider activation failed";
        }
        if (hybrid && ctx->free_page) {
            ctx->free_page(ctx->seam_ctx, prepared->continuation.trampoline,
                           prepared->continuation.trampoline_size);
        }
        free(prepared);
        return HK_PREPARE_FAILED;
    }
    if (hybrid) {
        out_diag->observed_effects |=
            hk_effect_for_mapping_kind(prepared->continuation.mapping.kind);
    }
    *out_prepared = prepared;
    return HK_PREPARE_OK;
}









static void provider_record(hk_artifact_sink_t *sink,
                            const provider_profile_t *profile,
                            hk_artifact_kind_t kind,
                            hk_effects_t effects,
                            const provider_prepared_t *prepared,
                            const hk_hook_spec_t *spec,
                            void *original) {
    if (!sink) {
        return;
    }
    hk_artifact_t artifact;
    memset(&artifact, 0, sizeof(artifact));
    artifact.struct_size = sizeof(artifact);
    artifact.struct_version = HK_ABI_VERSION_3_0;
    artifact.kind = kind;
    artifact.state = HK_ARTIFACT_COMMITTED;
    artifact.effects = effects;
    artifact.mechanism_id.data = profile->mechanism_id;
    artifact.mechanism_id.length = strlen(profile->mechanism_id);
    if (prepared) {
        artifact.address = prepared->target;
    }
    if (spec) {
        artifact.replacement_pointer = spec->replacement;
    }
    artifact.original_pointer = original;
    if (kind == HK_ARTIFACT_TARGET_TEXT_PATCH && prepared && prepared->hybrid) {
        artifact.size = prepared->continuation.patch_size;
        artifact.original_bytes.representation = HK_BYTE_STORAGE_INLINE;
        artifact.original_bytes.inline_bytes.data = prepared->continuation.original;
        artifact.original_bytes.inline_bytes.size = prepared->continuation.patch_size;
        artifact.original_bytes.length = prepared->continuation.patch_size;
    }
    if (kind == HK_ARTIFACT_ORIGINAL_POINTER) {
        artifact.continuation_address = (uintptr_t)original;
        artifact.mapping.struct_size = sizeof(artifact.mapping);
        artifact.mapping.struct_version = HK_ABI_VERSION_3_0;
        if (prepared && prepared->hybrid) {
            artifact.mapping = prepared->continuation.mapping;
            artifact.fully_inspected = true;
        } else {
            artifact.mapping.kind = HK_MAPPING_PROVIDER_OWNED;
            // The provider returned a callable pointer but not its allocation
            // metadata. Preserve that boundary rather than guessing a mapping.
            artifact.fully_inspected = false;
        }
    }
    (void)hk_artifact_sink_record(sink, &artifact);
}

static void provider_fill_continuation(hk_artifact_sink_t *sink,
                                       void *original) {
    if (!sink) {
        return;
    }
    memset(&sink->continuation, 0, sizeof(sink->continuation));
    sink->continuation.struct_size = sizeof(sink->continuation);
    sink->continuation.struct_version = HK_ABI_VERSION_3_0;
    sink->continuation.kind = HK_CONTINUATION_KIND_DYNAMIC;
    sink->continuation.address = (uintptr_t)original;
    sink->continuation.mapping_kind = HK_MAPPING_PROVIDER_OWNED;
    sink->continuation.executable_memory_allocated = true;
    // No provider metadata makes the mapping safely reversible or fully
    // inspectable through this interface.
    sink->continuation.mechanically_reversible = false;
    sink->continuation.safe_to_reverse_after_activation = false;
    sink->continuation.fully_inspected = false;
    sink->has_continuation = true;
}

static void provider_fill_hybrid_continuation(
    hk_artifact_sink_t *sink, const provider_prepared_t *prepared) {
    if (!sink || !prepared || !prepared->hybrid) {
        return;
    }
    hk_reloc_describe_continuation(&prepared->continuation,
                                   &sink->continuation);
    sink->has_continuation = true;
}

static void provider_record_unknown(hk_artifact_sink_t *sink,
                                    const provider_profile_t *profile,
                                    const provider_prepared_t *prepared,
                                    const hk_hook_spec_t *spec) {
    provider_record(sink, profile, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION,
                    HK_EFFECT_UNKNOWN_PROCESS_MUTATION, prepared, spec, NULL);
}

static bool provider_revalidate(void *engine_ctx,
                                const hk_hook_spec_t *spec,
                                void *prepared_state,
                                const hk_artifact_sink_t *expected) {
    (void)spec;
    const provider_prepared_t *prepared = prepared_state;
    // Provider hooks never chain onto an owned target.
    if (!prepared || (expected && expected->require_predecessor_match)) {
        return false;
    }
    if (prepared->inspection_size == 0) {
        return true;
    }
    uint8_t current[HK_RELOC_MAX_PATCH];
    return provider_read_entry(engine_ctx, prepared->target, current,
                               prepared->inspection_size) &&
           memcmp(current, prepared->inspected,
                  prepared->inspection_size) == 0;
}

static hk_mutation_state_t provider_commit(void *engine_ctx,
                                            const hk_hook_spec_t *spec,
                                            void *prepared_state,
                                            hk_artifact_sink_t *sink) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_profile_t *profile = provider_profile_from_ctx(engine_ctx);
    provider_prepared_t *prepared = prepared_state;
    if (!ctx || !profile || !spec || !prepared || !ctx->hook ||
        spec->target_kind != HK_TARGET_FUNCTION_ADDRESS ||
        prepared->target != provider_target_address(spec) ||
        prepared->replacement != spec->replacement ||
        !(profile->original_requirements &
          HK_ORIGINAL_REQ_BIT(spec->original_requirement)) ||
        !provider_revalidate(engine_ctx, spec, prepared, sink)) {
        return HK_MUTATION_NONE;
    }

    // A hybrid original is complete before this call. Publish it to the
    // lifecycle sink first, then ask the provider to perform only its patch.
    // Providers with audited early publication keep their native output cell.
    const bool hybrid = prepared->hybrid;
    bool publish_original =
        spec->original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION &&
        (profile->publishes_original_before_activation || hybrid);
    void *local_original = NULL;
    if (hybrid && sink) {
        hk_artifact_sink_publish_original(
            sink, (void *)hk_pac_make_callable(prepared->continuation.original_entry));
        provider_fill_hybrid_continuation(sink, prepared);
    }
    void **out_original = NULL;
    if (!hybrid && profile->publishes_original_before_activation) {
        out_original = &local_original;
        if (publish_original && sink) {
            // Hand the vendor the cell the replacement reads: it takes one
            // output pointer and activates before returning.
            if (sink->legacy_original) {
                out_original = sink->legacy_original;
            } else if (sink->original_slot) {
                out_original = sink->original_slot;
            }
        }
    }
    prepared->provider_called = true;
    if (ctx->hook(ctx->provider_ctx, (void *)prepared->target,
                  spec->replacement, out_original) != 0 ||
        (out_original && !*out_original)) {
        // The provider's documented failure semantics permit a partial patch.
        // UNKNOWN prevents fallback and records the one fact we can prove.
        if (hybrid) {
            hk_reloc_record_continuation(
                sink, &prepared->continuation, "hookkit-provider-hybrid", true);
        }
        provider_record_unknown(sink, profile, prepared, spec);
        return HK_MUTATION_UNKNOWN;
    }
    void *original = hybrid
        ? (void *)hk_pac_make_callable(prepared->continuation.original_entry)
        : (out_original ? *out_original : NULL);
    if (original) {
        original = (void *)hk_pac_make_callable((uintptr_t)original);
    }

    if ((profile->commit_effects & HK_EFFECT_PROVIDER_ACTIVATION) != 0) {
        provider_record(sink, profile, HK_ARTIFACT_PROVIDER_ACTIVATION,
                        HK_EFFECT_PROVIDER_ACTIVATION, prepared, spec, NULL);
        provider_record_unknown(sink, profile, prepared, spec);
    }
    if (hybrid) {
        hk_reloc_record_continuation(
                sink, &prepared->continuation, "hookkit-provider-hybrid", true);
    }
    provider_record(sink, profile, HK_ARTIFACT_TARGET_TEXT_PATCH,
                    HK_EFFECT_TARGET_TEXT_MUTATION, prepared, spec, original);
    if (original) {
        provider_record(sink, profile, HK_ARTIFACT_ORIGINAL_POINTER,
                        hybrid ? hk_effect_for_mapping_kind(
                                     prepared->continuation.mapping.kind)
                               : HK_EFFECT_EXECUTABLE_ALLOCATION,
                        prepared, spec, original);
    }
    if (sink && !hybrid && original) {
        if (publish_original) {
            hk_artifact_sink_publish_original(sink, original);
        }
        provider_fill_continuation(sink, original);
    }
    return HK_MUTATION_COMPLETE;
}









static hk_verify_result_t provider_verify(void *engine_ctx,
                                          const hk_hook_spec_t *spec,
                                          void *prepared_state,
                                          hk_verify_diag_t *out_diag) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_prepared_t *prepared = prepared_state;
    if (!ctx || !provider_profile_from_ctx(engine_ctx) || !spec || !prepared ||
        prepared->target != provider_target_address(spec) ||
        prepared->replacement != spec->replacement) {
        out_diag->error_message = "provider verification received invalid prepared state";
        return HK_VERIFY_FAILED;
    }
    if (!ctx->verify) {
        // Provider callbacks may report success, but without this optional
        // readback the lifecycle has no independent target verification.
        return HK_VERIFY_UNAVAILABLE;
    }
    if (!ctx->verify(ctx->provider_ctx, (void *)prepared->target,
                     spec->replacement)) {
        out_diag->error_message = "provider readback does not match replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static hk_verify_result_t provider_inspect_continuation(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared_state,
    hk_continuation_info_t *out_info, hk_verify_diag_t *out_diag) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    const provider_prepared_t *prepared = prepared_state;
    if (!ctx || !provider_profile_from_ctx(engine_ctx) || !spec || !prepared ||
        !out_info ||
        prepared->target != provider_target_address(spec)) {
        out_diag->error_message =
            "provider continuation inspection received invalid prepared state";
        return HK_VERIFY_FAILED;
    }
    if (!prepared->hybrid) {
        return HK_VERIFY_UNAVAILABLE;
    }
    hk_reloc_describe_continuation(&prepared->continuation, out_info);
    return HK_VERIFY_OK;
}

static void provider_release(void *engine_ctx, void *prepared_state) {
    const hk_provider_engine_ctx_t *ctx = engine_ctx;
    provider_prepared_t *prepared = prepared_state;
    if (ctx && provider_profile_from_ctx(engine_ctx) && prepared &&
        prepared->hybrid && !prepared->provider_called &&
        ctx->free_page && prepared->continuation.trampoline) {
        ctx->free_page(ctx->seam_ctx, prepared->continuation.trampoline,
                       prepared->continuation.trampoline_size);
    }
    free(prepared);
}

static const hk_engine_vtable_t g_dobby_vtable = {
    .describe = dobby_describe,
    .discover = provider_discover,
    .analyze_operation = provider_analyze,
    .prepare_one_ctx_status = provider_prepare,
    .revalidate_one_ctx = provider_revalidate,
    .commit_one_ctx = provider_commit,
    .verify_one_ctx = provider_verify,
    .release_prepared = provider_release,
    .inspect_continuation = provider_inspect_continuation,
};

static const hk_engine_vtable_t g_gum_vtable = {
    .describe = gum_describe,
    .discover = provider_discover,
    .analyze_operation = provider_analyze,
    .prepare_one_ctx_status = provider_prepare,
    .revalidate_one_ctx = provider_revalidate,
    .commit_one_ctx = provider_commit,
    .verify_one_ctx = provider_verify,
    .release_prepared = provider_release,
    .inspect_continuation = provider_inspect_continuation,
};

static const hk_engine_vtable_t g_ellekit_vtable = {
    .describe = ellekit_describe,
    .discover = provider_discover,
    .analyze_operation = provider_analyze,
    .prepare_one_ctx_status = provider_prepare,
    .revalidate_one_ctx = provider_revalidate,
    .commit_one_ctx = provider_commit,
    .verify_one_ctx = provider_verify,
    .release_prepared = provider_release,
    .inspect_continuation = provider_inspect_continuation,
};

static const hk_engine_vtable_t g_substitute_vtable = {
    .describe = substitute_describe,
    .discover = provider_discover,
    .analyze_operation = provider_analyze,
    .prepare_one_ctx_status = provider_prepare,
    .revalidate_one_ctx = provider_revalidate,
    .commit_one_ctx = provider_commit,
    .verify_one_ctx = provider_verify,
    .release_prepared = provider_release,
    .inspect_continuation = provider_inspect_continuation,
};

const hk_engine_vtable_t *hk_dobby_provider_vtable(void) {
    return &g_dobby_vtable;
}

const hk_engine_vtable_t *hk_gum_provider_vtable(void) {
    return &g_gum_vtable;
}

const hk_engine_vtable_t *hk_ellekit_provider_vtable(void) {
    return &g_ellekit_vtable;
}

const hk_engine_vtable_t *hk_substitute_provider_vtable(void) {
    return &g_substitute_vtable;
}
