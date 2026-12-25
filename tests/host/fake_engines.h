// Shared fake engines for src/core host tests (HKEngineInternal.h's
// contract). Every fake uses the context-carrying, status-returning entry
// points, the only shape production engines implement.

#ifndef HK_TEST_FAKE_ENGINES_H
#define HK_TEST_FAKE_ENGINES_H

#include <stdlib.h>
#include <string.h>

#include "../../src/core/HKEngineInternal.h"

static inline hk_prepare_result_t fake_prepare_success(void *engine_ctx,
                                                       const hk_hook_spec_t *spec,
                                                       void **out_prepared,
                                                       hk_prepare_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)out_diag;
    *out_prepared = NULL;
    return HK_PREPARE_OK;
}

static inline hk_prepare_result_t fake_prepare_failure(void *engine_ctx,
                                                       const hk_hook_spec_t *spec,
                                                       void **out_prepared,
                                                       hk_prepare_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)out_prepared;
    (void)out_diag;
    return HK_PREPARE_FAILED;
}

static inline hk_engine_capabilities_t fake_rebind_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "fake-rebind";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL);
    caps.achievable_reach = HK_REACH_EXISTING_IMPORTS;
    caps.commit_effects = HK_EFFECT_IMPORT_MUTATION;
    return caps;
}

// One import-slot rewrite. The sink stamps every identity field, so a fake
// only supplies mechanism facts.
static inline hk_mutation_state_t fake_rebind_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    hk_artifact_t a;
    memset(&a, 0, sizeof(a));
    a.struct_size = sizeof(a);
    a.struct_version = HK_ABI_VERSION_3_0;
    a.kind = HK_ARTIFACT_IMPORT_SLOT;
    a.state = HK_ARTIFACT_COMMITTED;
    a.effects = HK_EFFECT_IMPORT_MUTATION;
    a.import_slot_address = 0xF00D1000;
    a.mechanically_reversible = true;
    (void)hk_artifact_sink_record(sink, &a);
    return HK_MUTATION_COMPLETE;
}

static inline hk_verify_result_t fake_rebind_verify(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    (void)out_diag;
    return HK_VERIFY_OK;
}

static const hk_engine_vtable_t fake_rebind_engine = {
    .describe = fake_rebind_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_rebind_commit,
    .verify_one_ctx = fake_rebind_verify,
};

// Reports a real import mutation whose artifact cannot be copied.
static inline hk_engine_capabilities_t fake_failed_artifact_record_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-failed-artifact-record";
    return caps;
}

static inline hk_mutation_state_t fake_failed_artifact_record_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    hk_artifact_t artifact;
    memset(&artifact, 0, sizeof(artifact));
    artifact.struct_size = sizeof(artifact);
    artifact.struct_version = HK_ABI_VERSION_3_0;
    artifact.kind = HK_ARTIFACT_IMPORT_SLOT;
    artifact.state = HK_ARTIFACT_COMMITTED;
    artifact.effects = HK_EFFECT_IMPORT_MUTATION;
    artifact.mechanism_id.data = (const char *)SIZE_MAX;
    artifact.mechanism_id.length = SIZE_MAX;
    (void)hk_artifact_sink_record(sink, &artifact);
    return HK_MUTATION_COMPLETE;
}

static const hk_engine_vtable_t fake_failed_artifact_record_engine = {
    .describe = fake_failed_artifact_record_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_failed_artifact_record_commit,
};

static inline hk_verify_result_t fake_verification_fails(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    out_diag->error_message = "fake readback mismatch";
    return HK_VERIFY_FAILED;
}

static const hk_engine_vtable_t fake_verification_failure_engine = {
    .describe = fake_rebind_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_rebind_commit,
    .verify_one_ctx = fake_verification_fails,
};

// Declares an import mutation but records a different commit effect.
static inline hk_engine_capabilities_t fake_undeclared_effect_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-undeclared-effect";
    return caps;
}

static inline hk_mutation_state_t fake_undeclared_effect_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    hk_artifact_t a;
    memset(&a, 0, sizeof(a));
    a.struct_size = sizeof(a);
    a.struct_version = HK_ABI_VERSION_3_0;
    a.kind = HK_ARTIFACT_MEMORY_PATCH;
    a.state = HK_ARTIFACT_COMMITTED;
    a.effects = HK_EFFECT_MEMORY_MUTATION;
    a.mechanically_reversible = true;
    (void)hk_artifact_sink_record(sink, &a);
    return HK_MUTATION_COMPLETE;
}

static const hk_engine_vtable_t fake_undeclared_effect_engine = {
    .describe = fake_undeclared_effect_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_undeclared_effect_commit,
};

// Commit-order probe: records the stable id before the ordinary commit.
#define FAKE_COMMIT_ORDER_LOG_CAP 32u
static const char *fake_commit_order_log[FAKE_COMMIT_ORDER_LOG_CAP];
static size_t fake_commit_order_log_count;

static inline void fake_commit_order_log_reset(void) {
    fake_commit_order_log_count = 0;
    memset(fake_commit_order_log, 0, sizeof(fake_commit_order_log));
}

static inline hk_mutation_state_t fake_order_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    if (fake_commit_order_log_count < FAKE_COMMIT_ORDER_LOG_CAP) {
        fake_commit_order_log[fake_commit_order_log_count++] =
            spec->stable_hook_id;
    }
    return fake_rebind_commit(engine_ctx, spec, prepared, sink);
}

static const hk_engine_vtable_t fake_order_engine = {
    .describe = fake_rebind_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_order_commit,
};

static inline hk_engine_capabilities_t fake_preferred_rebind_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-preferred-rebind";
    caps.achievable_reach |= HK_REACH_FUTURE_IMPORTS;
    return caps;
}

static const hk_engine_vtable_t fake_preferred_rebind_engine = {
    .describe = fake_preferred_rebind_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_rebind_commit,
};

static inline hk_engine_capabilities_t fake_early_only_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-early-only";
    caps.install_contexts = HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS);
    return caps;
}

static const hk_engine_vtable_t fake_early_only_engine = {
    .describe = fake_early_only_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_rebind_commit,
};

static inline hk_engine_capabilities_t fake_exact_address_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "fake-exact-address";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.exact_image_scope_targets =
        HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.achievable_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE;
    return caps;
}

static const hk_engine_vtable_t fake_exact_address_engine = {
    .describe = fake_exact_address_describe,
    .prepare_one_ctx_status = fake_prepare_success,
};

static inline hk_engine_capabilities_t fake_exact_symbol_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-exact-symbol";
    caps.exact_image_scope_targets =
        HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL);
    caps.achievable_reach |= HK_REACH_EXACT_IMAGE_SCOPE;
    return caps;
}

static const hk_engine_vtable_t fake_exact_symbol_engine = {
    .describe = fake_exact_symbol_describe,
    .prepare_one_ctx_status = fake_prepare_success,
};

// Publishes an original pointer, like a real rebind.
#define FAKE_ORIGINAL_PTR ((void *)0xC0DE4444)
static inline hk_mutation_state_t fake_rebind_original_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)prepared;
    hk_artifact_t a;
    memset(&a, 0, sizeof(a));
    a.struct_size = sizeof(a);
    a.struct_version = HK_ABI_VERSION_3_0;
    a.kind = HK_ARTIFACT_IMPORT_SLOT;
    a.state = HK_ARTIFACT_COMMITTED;
    a.effects = HK_EFFECT_IMPORT_MUTATION;
    a.import_slot_address = 0xF00D2000;
    a.original_pointer = FAKE_ORIGINAL_PTR;
    a.mechanically_reversible = true;
    (void)hk_artifact_sink_record(sink, &a);
    hk_artifact_sink_publish_original(sink, FAKE_ORIGINAL_PTR);
    (void)spec;
    return HK_MUTATION_COMPLETE;
}

static const hk_engine_vtable_t fake_rebind_original_engine = {
    .describe = fake_rebind_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_rebind_original_commit,
};

// Stateful chain engine for ownership tests.
#define FAKE_CHAIN_BASE ((void *)0xC0DE5000)
static void *fake_chain_head = FAKE_CHAIN_BASE;
static size_t fake_chain_commit_calls;

typedef struct {
    void *original;
} fake_chain_prepared_t;

static inline void fake_chain_reset(void) {
    fake_chain_head = FAKE_CHAIN_BASE;
    fake_chain_commit_calls = 0;
}

static inline hk_engine_capabilities_t fake_chain_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-chain";
    caps.chainable_target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL);
    return caps;
}

static inline hk_prepare_result_t fake_chain_prepare(
    void *engine_ctx, const hk_hook_spec_t *spec, void **out_prepared,
    hk_prepare_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)out_diag;
    fake_chain_prepared_t *prepared = calloc(1, sizeof(*prepared));
    if (!prepared) {
        return HK_PREPARE_FAILED;
    }
    prepared->original = fake_chain_head;
    *out_prepared = prepared;
    return HK_PREPARE_OK;
}

static inline hk_mutation_state_t fake_chain_commit(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared_value,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    fake_chain_prepared_t *prepared = (fake_chain_prepared_t *)prepared_value;
    fake_chain_commit_calls++;
    if (!spec || !prepared || prepared->original != fake_chain_head ||
        (sink && sink->require_predecessor_match &&
         prepared->original != sink->required_predecessor)) {
        return HK_MUTATION_NONE;
    }
    if (sink) {
        hk_artifact_t artifact;
        memset(&artifact, 0, sizeof(artifact));
        artifact.struct_size = sizeof(artifact);
        artifact.struct_version = HK_ABI_VERSION_3_0;
        artifact.kind = HK_ARTIFACT_IMPORT_SLOT;
        artifact.state = HK_ARTIFACT_COMMITTED;
        artifact.effects = HK_EFFECT_IMPORT_MUTATION;
        artifact.import_slot_address = 0xF00D5000;
        artifact.original_pointer = prepared->original;
        artifact.replacement_pointer = spec->replacement;
        artifact.mechanically_reversible = true;
        (void)hk_artifact_sink_record(sink, &artifact);
        hk_artifact_sink_publish_original(sink, prepared->original);
    }
    fake_chain_head = spec->replacement;
    return HK_MUTATION_COMPLETE;
}

static inline hk_verify_result_t fake_chain_verify(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_verify_diag_t *out_diag) {
    (void)engine_ctx;
    (void)prepared;
    if (!spec || fake_chain_head != spec->replacement) {
        out_diag->error_message = "fake chain head does not match replacement";
        return HK_VERIFY_FAILED;
    }
    return HK_VERIFY_OK;
}

static inline void fake_chain_release(void *engine_ctx, void *prepared) {
    (void)engine_ctx;
    free(prepared);
}

static const hk_engine_vtable_t fake_chain_engine = {
    .describe = fake_chain_describe,
    .prepare_one_ctx_status = fake_chain_prepare,
    .commit_one_ctx = fake_chain_commit,
    .verify_one_ctx = fake_chain_verify,
    .release_prepared = fake_chain_release,
};

static inline hk_engine_capabilities_t fake_always_fails_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "fake-always-fails";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL);
    caps.achievable_reach = HK_REACH_EXISTING_IMPORTS;
    return caps;
}

static const hk_engine_vtable_t fake_always_fails_engine = {
    .describe = fake_always_fails_describe,
    .prepare_one_ctx_status = fake_prepare_failure,
};

// Eligible by descriptor but with no preparation entry point.
static inline hk_engine_capabilities_t fake_objc_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "fake-objc";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD);
    caps.achievable_reach = HK_REACH_OBJC_DISPATCH;
    return caps;
}

static const hk_engine_vtable_t fake_objc_engine = {
    .describe = fake_objc_describe,
};

static inline hk_engine_capabilities_t fake_commit_none_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-commit-none";
    return caps;
}

static inline hk_mutation_state_t fake_commit_none(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    (void)sink;
    return HK_MUTATION_NONE;
}

static const hk_engine_vtable_t fake_commit_none_engine = {
    .describe = fake_commit_none_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_commit_none,
};

static inline hk_engine_capabilities_t fake_commit_partial_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-commit-partial";
    return caps;
}

static inline hk_mutation_state_t fake_commit_partial(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    (void)sink;
    return HK_MUTATION_PARTIAL;
}

static const hk_engine_vtable_t fake_commit_partial_engine = {
    .describe = fake_commit_partial_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_commit_partial,
};

static inline hk_engine_capabilities_t fake_commit_unknown_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-commit-unknown";
    return caps;
}

static inline hk_mutation_state_t fake_commit_unknown(
    void *engine_ctx, const hk_hook_spec_t *spec, void *prepared,
    hk_artifact_sink_t *sink) {
    (void)engine_ctx;
    (void)spec;
    (void)prepared;
    (void)sink;
    return HK_MUTATION_UNKNOWN;
}

static const hk_engine_vtable_t fake_commit_unknown_engine = {
    .describe = fake_commit_unknown_describe,
    .prepare_one_ctx_status = fake_prepare_success,
    .commit_one_ctx = fake_commit_unknown,
};

static inline hk_engine_capabilities_t fake_no_commit_one_describe(void) {
    hk_engine_capabilities_t caps = fake_rebind_describe();
    caps.engine_id = "fake-no-commit-one";
    return caps;
}

static const hk_engine_vtable_t fake_no_commit_one_engine = {
    .describe = fake_no_commit_one_describe,
    .prepare_one_ctx_status = fake_prepare_success,
};

static inline hk_engine_capabilities_t fake_original_none_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "orig-none-only";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.achievable_reach = HK_REACH_ENTRYPOINT;
    caps.original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE);
    return caps;
}

static const hk_engine_vtable_t fake_original_none_engine = {
    .describe = fake_original_none_describe,
    .prepare_one_ctx_status = fake_prepare_success,
};

static inline hk_engine_capabilities_t fake_original_any_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "orig-any";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS);
    caps.achievable_reach = HK_REACH_ENTRYPOINT;
    caps.original_requirements = HK_ORIGINAL_REQ_ALL;
    return caps;
}

static const hk_engine_vtable_t fake_original_any_engine = {
    .describe = fake_original_any_describe,
    .prepare_one_ctx_status = fake_prepare_success,
};

#endif // HK_TEST_FAKE_ENGINES_H
