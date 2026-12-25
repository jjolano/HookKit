// Engines that do nothing to memory. Most rebind an imaginary import slot;
// each variant differs from fake_rebind_engine in the one way its name says.

#ifndef HK_TEST_FAKE_ENGINES_H
#define HK_TEST_FAKE_ENGINES_H

#include <string.h>

#include "../../src/core/HKEngineInternal.h"

#define FAKE_ENGINE __attribute__((unused)) static const hk_engine_vtable_t

#define FAKE_REBIND_CAPS \
    .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL), \
    .achievable_reach = HK_REACH_EXISTING_IMPORTS, \
    .commit_effects = HK_EFFECT_IMPORT_MUTATION
#define FAKE_ADDRESS_CAPS \
    .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS), \
    .achievable_reach = HK_REACH_ENTRYPOINT

static inline hk_prepare_result_t fake_prepare(void *ctx, const hk_hook_spec_t *spec,
                                               void **out_prepared,
                                               hk_prepare_diag_t *out_diag) {
    (void)ctx; (void)spec; (void)out_diag;
    *out_prepared = NULL;
    return HK_PREPARE_OK;
}

static inline hk_prepare_result_t fake_prepare_failure(void *ctx,
                                                       const hk_hook_spec_t *spec,
                                                       void **out_prepared,
                                                       hk_prepare_diag_t *out_diag) {
    (void)ctx; (void)spec; (void)out_prepared; (void)out_diag;
    return HK_PREPARE_FAILED;
}

static inline void fake_record_import(hk_artifact_sink_t *sink, void *original) {
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_IMPORT_SLOT, HK_EFFECT_IMPORT_MUTATION, HK_MUTATION_COMPLETE, true);
    artifact.import_slot_address = 0xF00D1000;
    artifact.original_pointer = original;
    (void)hk_artifact_sink_record(sink, &artifact);
}

static inline hk_mutation_state_t fake_commit(void *ctx, const hk_hook_spec_t *spec,
                                              void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared;
    fake_record_import(sink, NULL);
    return HK_MUTATION_COMPLETE;
}

static inline hk_verify_result_t fake_verify(void *ctx, const hk_hook_spec_t *spec,
                                             void *prepared, hk_verify_diag_t *out_diag) {
    (void)ctx; (void)spec; (void)prepared; (void)out_diag;
    return HK_VERIFY_OK;
}

FAKE_ENGINE fake_rebind_engine = {
    .capabilities = { .engine_id = "fake-rebind", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit, .verify = fake_verify,
};

FAKE_ENGINE fake_always_fails_engine = {
    .capabilities = { .engine_id = "fake-always-fails", FAKE_REBIND_CAPS },
    .prepare = fake_prepare_failure, .commit = fake_commit,
};

// Reaches imports of images loaded later too.
FAKE_ENGINE fake_preferred_rebind_engine = {
    .capabilities = {
        .engine_id = "fake-preferred-rebind",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL),
        .achievable_reach = HK_REACH_EXISTING_IMPORTS | HK_REACH_FUTURE_IMPORTS,
        .commit_effects = HK_EFFECT_IMPORT_MUTATION,
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_early_only_engine = {
    .capabilities = {
        .engine_id = "fake-early-only", FAKE_REBIND_CAPS,
        .install_contexts = HK_INSTALL_CONTEXT_BIT(HK_INSTALL_CONTEXT_EARLY_PROCESS),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_objc_engine = {
    .capabilities = {
        .engine_id = "fake-objc",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD),
        .achievable_reach = HK_REACH_OBJC_DISPATCH,
        .commit_effects = HK_EFFECT_IMPORT_MUTATION,
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_exact_address_engine = {
    .capabilities = {
        .engine_id = "fake-exact-address",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_ADDRESS),
        .achievable_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE,
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_exact_symbol_engine = {
    .capabilities = {
        .engine_id = "fake-exact-symbol",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL),
        .achievable_reach = HK_REACH_EXISTING_IMPORTS | HK_REACH_EXACT_IMAGE_SCOPE,
        .commit_effects = HK_EFFECT_IMPORT_MUTATION,
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_original_none_engine = {
    .capabilities = {
        .engine_id = "fake-original-none", FAKE_ADDRESS_CAPS,
        .original_requirements = HK_ORIGINAL_REQ_BIT(HK_ORIGINAL_NONE),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

FAKE_ENGINE fake_original_any_engine = {
    .capabilities = {
        .engine_id = "fake-original-any", FAKE_ADDRESS_CAPS,
        .original_requirements = HK_ORIGINAL_REQ_ALL,
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

// ---- Commits that go wrong ----

// Fills the record with a string the ledger cannot copy.
static inline hk_mutation_state_t fake_commit_unrecordable(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared;
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_IMPORT_SLOT, HK_EFFECT_IMPORT_MUTATION, HK_MUTATION_COMPLETE, true);
    artifact.mechanism_id.data = (const char *)SIZE_MAX;
    artifact.mechanism_id.length = SIZE_MAX;
    (void)hk_artifact_sink_record(sink, &artifact);
    return HK_MUTATION_COMPLETE;
}

FAKE_ENGINE fake_failed_artifact_record_engine = {
    .capabilities = { .engine_id = "fake-failed-artifact-record", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit_unrecordable,
};

static inline hk_verify_result_t fake_verify_failure(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_verify_diag_t *out_diag) {
    (void)ctx; (void)spec; (void)prepared;
    out_diag->error_message = "fake readback mismatch";
    return HK_VERIFY_FAILED;
}

FAKE_ENGINE fake_verification_failure_engine = {
    .capabilities = { .engine_id = "fake-verification-failure", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit, .verify = fake_verify_failure,
};

static inline hk_mutation_state_t fake_commit_undeclared_effect(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared;
    const hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_MEMORY_PATCH, HK_EFFECT_MEMORY_MUTATION, HK_MUTATION_COMPLETE, true);
    (void)hk_artifact_sink_record(sink, &artifact);
    return HK_MUTATION_COMPLETE;
}

FAKE_ENGINE fake_undeclared_effect_engine = {
    .capabilities = { .engine_id = "fake-undeclared-effect", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit_undeclared_effect,
};

// The spec's stable id decides: "...prepare-fails", "...commit-none",
// "...commit-partial", "...commit-unknown", or success.
static inline bool fake_id_ends(const hk_hook_spec_t *spec, const char *suffix) {
    const size_t length = strlen(spec->stable_hook_id), tail = strlen(suffix);
    return length >= tail && strcmp(spec->stable_hook_id + length - tail, suffix) == 0;
}

static inline hk_prepare_result_t fake_scripted_prepare(void *ctx,
                                                        const hk_hook_spec_t *spec,
                                                        void **out_prepared,
                                                        hk_prepare_diag_t *out_diag) {
    return fake_id_ends(spec, "prepare-fails")
        ? HK_PREPARE_FAILED : fake_prepare(ctx, spec, out_prepared, out_diag);
}

static inline hk_mutation_state_t fake_scripted_commit(void *ctx,
                                                       const hk_hook_spec_t *spec,
                                                       void *prepared,
                                                       hk_artifact_sink_t *sink) {
    return fake_id_ends(spec, "commit-none")      ? HK_MUTATION_NONE
         : fake_id_ends(spec, "commit-partial") ? HK_MUTATION_PARTIAL
         : fake_id_ends(spec, "commit-unknown") ? HK_MUTATION_UNKNOWN
                                                : fake_commit(ctx, spec, prepared, sink);
}

FAKE_ENGINE fake_scripted_engine = {
    .capabilities = { .engine_id = "fake-scripted", FAKE_REBIND_CAPS },
    .prepare = fake_scripted_prepare, .commit = fake_scripted_commit,
};

// ---- Commits that are observed ----

#define FAKE_COMMIT_ORDER_LOG_CAP 32u
static const char *fake_commit_order_log[FAKE_COMMIT_ORDER_LOG_CAP];
static size_t fake_commit_order_log_count;

static inline void fake_commit_order_log_reset(void) {
    fake_commit_order_log_count = 0;
}

static inline hk_mutation_state_t fake_commit_logged(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_artifact_sink_t *sink) {
    if (fake_commit_order_log_count < FAKE_COMMIT_ORDER_LOG_CAP) {
        fake_commit_order_log[fake_commit_order_log_count++] = spec->stable_hook_id;
    }
    return fake_commit(ctx, spec, prepared, sink);
}

FAKE_ENGINE fake_order_engine = {
    .capabilities = { .engine_id = "fake-order", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit_logged,
};

#define FAKE_ORIGINAL_PTR ((void *)0xC0DE4444)
static inline hk_mutation_state_t fake_commit_with_original(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared;
    hk_artifact_sink_publish_original(sink, FAKE_ORIGINAL_PTR);
    fake_record_import(sink, FAKE_ORIGINAL_PTR);
    return HK_MUTATION_COMPLETE;
}

FAKE_ENGINE fake_rebind_original_engine = {
    .capabilities = { .engine_id = "fake-rebind-original", FAKE_REBIND_CAPS },
    .prepare = fake_prepare, .commit = fake_commit_with_original,
};

// One slot that hooks chain on, with the head visible to the test.
#define FAKE_CHAIN_BASE ((void *)0xC0DE5000)
static void *fake_chain_head = FAKE_CHAIN_BASE;

static inline void fake_chain_reset(void) {
    fake_chain_head = FAKE_CHAIN_BASE;
}

static inline hk_prepare_result_t fake_chain_prepare(
    void *ctx, const hk_hook_spec_t *spec, void **out_prepared,
    hk_prepare_diag_t *out_diag) {
    (void)ctx; (void)spec; (void)out_diag;
    *out_prepared = fake_chain_head;
    return HK_PREPARE_OK;
}

static inline hk_mutation_state_t fake_chain_commit(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx;
    if (prepared != fake_chain_head ||
        (sink->predecessor.required && prepared != sink->predecessor.head)) {
        return HK_MUTATION_NONE;
    }
    hk_artifact_sink_publish_original(sink, prepared);
    fake_record_import(sink, prepared);
    fake_chain_head = spec->replacement;
    return HK_MUTATION_COMPLETE;
}

static inline hk_verify_result_t fake_chain_verify(
    void *ctx, const hk_hook_spec_t *spec, void *prepared, hk_verify_diag_t *out_diag) {
    (void)ctx; (void)prepared; (void)out_diag;
    return fake_chain_head == spec->replacement ? HK_VERIFY_OK : HK_VERIFY_FAILED;
}

FAKE_ENGINE fake_chain_engine = {
    .capabilities = { .engine_id = "fake-chain", FAKE_REBIND_CAPS, .chainable = true },
    .prepare = fake_chain_prepare, .commit = fake_chain_commit,
    .verify = fake_chain_verify,
};

#endif // HK_TEST_FAKE_ENGINES_H
