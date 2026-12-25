#include "HKHook.h"

#include <stdlib.h>
#include <string.h>

#include "HKCompat.h"
#include "HKIDs.h"
#include "HKOwnership.h"

static void set_error(hk_hook_t *hook, const char *domain, int64_t code,
                      const char *message) {
    hook->result.error_domain = hk_string_view(domain);
    hook->result.error_code = code;
    hook->result.error_message = hk_string_view(message);
}

static void clear_continuation(hk_hook_result_t *result) {
    result->continuation = (hk_continuation_info_t){
        .struct_size = sizeof(result->continuation),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = HK_CONTINUATION_KIND_NONE,
    };
}

hk_status_t hk_hook_create(const hk_hook_spec_t *spec, hk_hook_t **out_hook) {
    hk_hook_t *hook = calloc(1, sizeof(*hook));
    if (!hook) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    hk_status_t status = hk_owned_spec_copy(spec, &hook->request);
    if (status == HK_STATUS_OK &&
        !hk_ownership_target_key_copy(&hook->request.spec, &hook->target_key,
                                      &hook->target_key_size)) {
        status = HK_STATUS_OUT_OF_MEMORY;
    }
    if (status == HK_STATUS_OK && spec->original_requirement != HK_ORIGINAL_NONE) {
        hook->installation = hk_installed_record_alloc();
        if (hook->installation) {
            hook->original_cell = &hook->installation->slot.original;
        } else {
            status = HK_STATUS_OUT_OF_MEMORY;
        }
    }
    if (status != HK_STATUS_OK) {
        hk_hook_destroy(hook);
        return status;
    }
    hook->result.struct_size = sizeof(hook->result);
    hook->result.struct_version = HK_ABI_VERSION_3_0;
    hook->result.request_id = hk_id_generate();
    hook->result.outcome = HK_OUTCOME_UNANALYZED;
    clear_continuation(&hook->result);
    *out_hook = hook;
    return HK_STATUS_OK;
}

void hk_hook_destroy(hk_hook_t *hook) {
    hk_hook_release_prepared(hook);
    if (hook->installation && !hook->installation->retained) {
        free(hook->installation);
    }
    free(hook->target_key);
    hk_owned_spec_free(&hook->request);
    free(hook);
}

void hk_hook_publish_original_to(hk_hook_t *hook, void **cell) {
    if (cell) {
        hook->original_cell = cell;
    }
}

void hk_hook_settle(hk_hook_t *hook, hk_outcome_t outcome, const char *reason) {
    const bool target_missing_or_changed = outcome == HK_OUTCOME_STALE_PLAN ||
                                           outcome == HK_OUTCOME_PENDING ||
                                           outcome == HK_OUTCOME_NO_ROUTE;
    hook->result.outcome = outcome;
    hook->result.retryable = target_missing_or_changed;
    hook->result.currently_valid = !target_missing_or_changed;
    if (reason) {
        set_error(hook, "core", HK_STATUS_INVALID_STATE, reason);
    }
}

void hk_hook_release_prepared(hk_hook_t *hook) {
    if (!hook->prepared) {
        return;
    }
    if (hook->engine->release) {
        hook->engine->release(hook->engine_ctx, hook->prepared);
    }
    hook->prepared = NULL;
    // The result must not advertise storage that is gone. Once the target may
    // have changed the continuation is live and stays described.
    if (hook->result.mutation == HK_MUTATION_NONE) {
        clear_continuation(&hook->result);
    }
}

void hk_hook_prepare(hk_hook_t *hook) {
    const hk_target_kind_t kind = hook->request.spec.target_kind;
    // An import can be bound to NULL, but a function cannot jump there.
    if (!hook->request.spec.replacement &&
        (kind == HK_TARGET_FUNCTION_ADDRESS || kind == HK_TARGET_OBJC_METHOD)) {
        hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE, "the request has no replacement");
        return;
    }
    const hk_engine_vtable_t *engine = hook->engine;
    void *prepared = NULL;
    hk_prepare_diag_t diag = {0};
    hk_prepare_result_t prepare = engine->prepare(
        hook->engine_ctx, &hook->request.spec, &prepared, &diag);
    if ((diag.observed_effects & ~engine->capabilities.prepare_effects) != 0) {
        if (prepare == HK_PREPARE_OK && prepared && engine->release) {
            engine->release(hook->engine_ctx, prepared);
        }
        prepare = HK_PREPARE_FAILED;
        diag.error_code = HK_STATUS_INTERNAL_ERROR;
        diag.error_message = "engine produced an undeclared preparation effect";
    }

    hook->result.observed_prepare_effects = diag.observed_effects;
    if (diag.error_code != 0 || diag.error_message) {
        set_error(hook, engine->capabilities.engine_id, diag.error_code,
                  diag.error_message);
    }
    if (prepare == HK_PREPARE_OK) {
        hook->prepared = prepared;
        if (engine->inspect_continuation) {
            (void)engine->inspect_continuation(hook->engine_ctx, prepared,
                                               &hook->result.continuation);
        }
        hk_hook_settle(hook, HK_OUTCOME_PREPARED, NULL);
    } else if (prepare == HK_PREPARE_FAILED) {
        hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE, NULL);
    } else {
        // An absent optional target satisfies the request.
        hk_hook_settle(hook,
                       hk_spec_availability(&hook->request.spec) ==
                               HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE
                           ? HK_OUTCOME_PENDING : HK_OUTCOME_NO_ROUTE,
                       NULL);
    }
}

static hk_predecessor_t predecessor_of(const hk_ownership_state_t *owner) {
    return (hk_predecessor_t){ owner->present, owner->head_replacement };
}

// Settles the hook as a conflict when its engine cannot install over the
// target's current owner.
static bool may_install_over(hk_hook_t *hook, const hk_ownership_state_t *owner) {
    const hk_engine_capabilities_t *caps = &hook->engine->capabilities;
    if (!owner->present ||
        (caps->chainable && strcmp(caps->engine_id, owner->engine_id) == 0)) {
        return true;
    }
    hk_hook_settle(hook, HK_OUTCOME_CONFLICT,
                   "existing target ownership is not chainable by this engine");
    return false;
}

bool hk_hook_revalidate(hk_hook_t *hook) {
    hk_ownership_state_t owner;
    hk_ownership_lock();
    hk_ownership_lookup_locked(hook->target_key, hook->target_key_size, &owner);
    bool current = may_install_over(hook, &owner);
    if (current && hook->engine->revalidate) {
        const hk_predecessor_t expected = predecessor_of(&owner);
        current = hook->engine->revalidate(hook->engine_ctx, &hook->request.spec,
                                           hook->prepared, &expected);
        if (!current) {
            hk_hook_settle(hook, HK_OUTCOME_STALE_PLAN,
                           "target changed after preparation");
        }
    }
    hk_ownership_unlock();
    return current;
}

static bool verify_commit(hk_hook_t *hook, hk_artifact_ledger_t *ledger,
                          size_t first_artifact) {
    if (!hook->engine->verify) {
        return true;
    }
    hk_verify_diag_t diag = {0};
    hk_verify_result_t verify = hook->engine->verify(
        hook->engine_ctx, &hook->request.spec, hook->prepared, &diag);
    if (verify == HK_VERIFY_FAILED) {
        set_error(hook, hook->engine->capabilities.engine_id,
                  diag.error_code ? diag.error_code : HK_STATUS_INTERNAL_ERROR,
                  diag.error_message ? diag.error_message
                                     : "post-commit verification failed");
        return false;
    }
    if (verify == HK_VERIFY_OK) {
        hk_artifact_ledger_mark_verified(ledger, first_artifact);
        hook->result.verified = true;
    }
    return true;
}

// Whether the core can stand behind an engine's COMPLETE.
static bool confirm_commit(hk_hook_t *hook, const hk_artifact_sink_t *sink,
                           const hk_ownership_state_t *owner,
                           size_t first_artifact) {
    const hk_engine_capabilities_t *caps = &hook->engine->capabilities;
    if (sink->record_failed) {
        return false;
    }
    if ((sink->observed_effects & ~caps->commit_effects) != 0) {
        set_error(hook, "core", HK_STATUS_INTERNAL_ERROR,
                  "engine produced an undeclared commit effect");
        return false;
    }
    if (owner->present && sink->published_original != owner->head_replacement) {
        set_error(hook, "core", HK_STATUS_INVALID_STATE,
                  "engine did not publish the owned predecessor");
        return false;
    }
    if (!verify_commit(hook, sink->ledger, first_artifact)) {
        return false;
    }
    if (!hk_ownership_record_locked(owner, hook->target_key, hook->target_key_size,
                                    caps->engine_id, hook->request.spec.replacement)) {
        set_error(hook, "core", HK_STATUS_OUT_OF_MEMORY,
                  "could not record target ownership");
        return false;
    }
    return true;
}

static hk_outcome_t outcome_of(hk_mutation_state_t mutation) {
    switch (mutation) {
    case HK_MUTATION_COMPLETE: return HK_OUTCOME_ACTIVE;
    case HK_MUTATION_NONE:     return HK_OUTCOME_FAILED_SAFE;
    case HK_MUTATION_PARTIAL:  return HK_OUTCOME_FAILED_PARTIAL;
    case HK_MUTATION_UNKNOWN:
    default:                   return HK_OUTCOME_FAILED_UNKNOWN;
    }
}

void hk_hook_commit(hk_hook_t *hook, const hk_image_catalog_t *catalog,
                    hk_artifact_ledger_t *ledger) {
    hk_hook_result_t *result = &hook->result;
    hk_ownership_state_t owner;

    // Held across the owner check, the mutation, and the owner update, so all
    // three see the same order of same-target commits.
    hk_ownership_lock();
    hk_ownership_lookup_locked(hook->target_key, hook->target_key_size, &owner);
    if (!may_install_over(hook, &owner)) {
        hk_ownership_unlock();
        return;
    }
    hk_artifact_sink_t sink = {
        .ledger = ledger,
        .plan_id = result->plan_id,
        .runtime_owner_id = result->runtime_owner_id,
        .request_id = result->request_id,
        .engine_id = hook->engine->capabilities.engine_id,
        .predecessor = predecessor_of(&owner),
        .original_cell = hook->original_cell,
        .continuation = result->continuation,
    };
    const size_t first_artifact = hk_artifact_ledger_count(ledger);
    hk_mutation_state_t mutation = hook->engine->commit(
        hook->engine_ctx, &hook->request.spec, hook->prepared, &sink);
    if (mutation == HK_MUTATION_NONE) {
        // Nothing can be calling through it, and its backing is about to go.
        hk_artifact_sink_publish_original(&sink, NULL);
    } else if (mutation == HK_MUTATION_COMPLETE &&
               !confirm_commit(hook, &sink, &owner, first_artifact)) {
        mutation = HK_MUTATION_UNKNOWN;
    }
    hk_ownership_unlock();

    result->mutation = mutation;
    result->outcome = outcome_of(mutation);
    result->continuation = sink.continuation;
    result->observed_commit_effects = sink.observed_effects;
    result->artifact_count = hk_artifact_ledger_count(ledger) - first_artifact;
    result->matched_locations = (uint32_t)result->artifact_count;
    result->modified_locations =
        mutation == HK_MUTATION_NONE ? 0 : (uint32_t)result->artifact_count;
    result->installed_generation = hk_image_catalog_generation(catalog);
    if (mutation == HK_MUTATION_NONE) {
        hk_hook_release_prepared(hook);
        return;
    }

    if (mutation == HK_MUTATION_COMPLETE && sink.published_original) {
        // An engine may publish an original nobody asked for; it still gets an
        // installed handle when memory allows.
        if (!hook->installation) {
            hook->installation = hk_installed_record_alloc();
        }
        if (hook->installation) {
            // The replacement may already be loading it.
            __atomic_store_n(&hook->installation->slot.original,
                             sink.published_original, __ATOMIC_RELEASE);
            result->installed_id = hk_id_generate();
            result->original_available = true;
        }
    }
    // PARTIAL and UNKNOWN retain it too: the replacement may be live.
    if (hook->installation) {
        hk_installed_record_retain(hook->installation, result);
    }
}
