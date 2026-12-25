// hk_plan_t lifecycle, domain registration, hook registration, and
// analysis and commit. See HKPlanInternal.h for why domains and hooks are
// individually heap-allocated rather than stored inline in a growable array.
//
// hk_plan_analyze consults the runtime's registered engine vtables and
// records an honest route (or NO_ROUTE) without mutating a target.
//
// hk_plan_add_hook only supports HK_TARGET_FUNCTION_SYMBOL/_ADDRESS/
// _OBJC_METHOD/_MEMORY_PATCH -- HK_TARGET_SWIFT_VTABLE is rejected with
// HK_STATUS_UNAVAILABLE, matching HookKitTargets.h's design note that
// Swift hooks go through the dedicated HookKitSwift.h entry point, never
// this union. Image selectors, including recursively-owned explicit sets,
// are copied at add time so their caller-owned trees do not outlive the call.

#include "HKIDs.h"
#include "HKArtifactLedger.h"
#include "HKInstalled.h"
#include "HKImageScope.h"
#include "HKOwnership.h"
#include "HKPlanInternal.h"
#include "HKReportInternal.h"
#include "HKRuntimeInternal.h"

#include <stdlib.h>
#include <string.h>

static bool hk_engine_ids_equal(const char *left, const char *right);
static void hk_plan_set_ownership_error(hk_hook_result_t *out,
                                        hk_outcome_t outcome,
                                        const char *message);

static hk_prepare_result_t hk_hook_apply_prepare_result(
    struct hk_hook *hook,
    hk_prepare_result_t result,
    hk_prepare_diag_t *diag,
    hk_hook_result_t *out,
    size_t *prepared,
    size_t *failed);

static void hk_result_set_error(hk_hook_result_t *out, const char *domain,
                                const char *message, int64_t code) {
    out->error_domain.data = domain;
    out->error_domain.length = domain ? strlen(domain) : 0;
    out->error_code = code;
    out->error_message.data = message;
    out->error_message.length = message ? strlen(message) : 0;
}

// Returns false only on real OOM. A NULL `s` is not an error -- *out is
// set to NULL and the function returns true -- so callers can tell "input
// was NULL" apart from "malloc failed" without a second check.
static bool hk_strdup_checked(const char *s, char **out) {
    if (!s) {
        *out = NULL;
        return true;
    }
    size_t len = strlen(s) + 1;
    *out = (char *)malloc(len);
    if (!*out) {
        return false;
    }
    memcpy(*out, s, len);
    return true;
}

static bool hk_bytes_dup_checked(hk_bytes_view_t src, hk_bytes_view_t *out) {
    if (!src.data || src.size == 0) {
        out->data = NULL;
        out->size = 0;
        return true;
    }
    uint8_t *copy = (uint8_t *)malloc(src.size);
    if (!copy) {
        return false;
    }
    memcpy(copy, src.data, src.size);
    out->data = copy;
    out->size = src.size;
    return true;
}

// Image selectors are the one recursive public value in a hook spec. Copy
// the tree once at add time so deferred hooks and released plans never retain
// caller-owned paths or child arrays. The depth cap turns a malicious
// self-referential selector into INVALID_ARGUMENT instead of recursion.

static void hk_image_selector_owned_destroy(hk_owned_image_selector_t *owned) {
    if (!owned) {
        return;
    }
    for (size_t i = 0; i < owned->child_count; i++) {
        hk_image_selector_owned_destroy(owned->children[i]);
    }
    free(owned->children);
    free((void *)owned->child_views);
    free(owned->path);
    free(owned);
}

static hk_status_t hk_image_selector_copy_owned(
    const hk_image_selector_t *src,
    hk_owned_image_selector_t **out_owned,
    unsigned depth)
{
    if (!src || !out_owned || depth > HK_MAX_IMAGE_SELECTOR_DEPTH) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_owned = NULL;

    hk_owned_image_selector_t *owned = calloc(1, sizeof(*owned));
    if (!owned) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    owned->value.struct_size = sizeof(owned->value);
    owned->value.struct_version = HK_ABI_VERSION_3_0;
    owned->value.kind = src->kind;
    owned->value.header = src->header;
    memcpy(owned->value.uuid, src->uuid, sizeof(owned->value.uuid));

    if (src->path) {
        if (!hk_strdup_checked(src->path, &owned->path)) {
            hk_image_selector_owned_destroy(owned);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        owned->value.path = owned->path;
    }

    if (src->kind == HK_IMAGE_EXPLICIT_SET) {
        if (src->explicit_set_count > 0 && !src->explicit_set) {
            hk_image_selector_owned_destroy(owned);
            return HK_STATUS_INVALID_ARGUMENT;
        }
        if (src->explicit_set_count > SIZE_MAX / sizeof(*owned->children) ||
            src->explicit_set_count > SIZE_MAX / sizeof(*owned->child_views)) {
            hk_image_selector_owned_destroy(owned);
            return HK_STATUS_INVALID_ARGUMENT;
        }
        owned->child_count = src->explicit_set_count;
        if (owned->child_count > 0) {
            owned->children = calloc(owned->child_count,
                                     sizeof(*owned->children));
            owned->child_views = calloc(owned->child_count,
                                        sizeof(*owned->child_views));
            if (!owned->children || !owned->child_views) {
                hk_image_selector_owned_destroy(owned);
                return HK_STATUS_OUT_OF_MEMORY;
            }
            for (size_t i = 0; i < owned->child_count; i++) {
                hk_status_t status = hk_image_selector_copy_owned(
                    src->explicit_set[i], &owned->children[i], depth + 1);
                if (status != HK_STATUS_OK) {
                    hk_image_selector_owned_destroy(owned);
                    return status;
                }
                owned->child_views[i] = &owned->children[i]->value;
            }
            owned->value.explicit_set = owned->child_views;
            owned->value.explicit_set_count = owned->child_count;
        }
    }

    *out_owned = owned;
    return HK_STATUS_OK;
}

static hk_status_t hk_image_selector_copy(
    const hk_image_selector_t *src,
    hk_image_selector_t *dst,
    hk_owned_image_selector_t **out_owned)
{
    hk_status_t status = hk_image_selector_copy_owned(src, out_owned, 0);
    if (status == HK_STATUS_OK) {
        *dst = (*out_owned)->value;
    }
    return status;
}

// Releases whatever preparation produced for this hook, if anything.
// Called both on re-preparation and at free, so every successful preparation
// is balanced by exactly one release even when commit never runs.
static void hk_hook_release_prepared(struct hk_hook *hook) {
    if (!hook || !hook->prepared_state) {
        return;
    }
    if (hook->matched_engine && hook->matched_engine->release_prepared) {
        hook->matched_engine->release_prepared(hook->matched_engine_ctx,
                                               hook->prepared_state);
    }
    hook->prepared_state = NULL;
    // Fresh results must not advertise released preparation storage. Historical
    // reports remain snapshots; potentially published continuations stay intact.
    if (hook->result.mutation == HK_MUTATION_NONE) {
        memset(&hook->result.continuation, 0, sizeof(hook->result.continuation));
        hook->result.continuation.struct_size = sizeof(hook->result.continuation);
        hook->result.continuation.struct_version = HK_ABI_VERSION_3_0;
        hook->result.original_available = false;
        hook->result.currently_valid = false;
    }
    hook->has_prepared_continuation = false;
    memset(&hook->prepared_continuation, 0,
           sizeof(hook->prepared_continuation));
}

// Frees every owned_* allocation plus the hook struct itself. Used by both
// hk_plan_release (every hook) and hk_plan_add_hook's error-unwind path.
static void hk_hook_free(struct hk_hook *hook) {
    if (!hook) {
        return;
    }
    hk_hook_release_prepared(hook);
    if (hook->installation && !hook->installation->retained) {
        free(hook->installation);
    }
    free(hook->target_key);
    free(hook->stable_hook_id_owned);
    free(hook->owned_symbol_name);
    hk_image_selector_owned_destroy(hook->owned_symbol_defining_image);
    hk_image_selector_owned_destroy(hook->owned_symbol_caller_image_scope);
    hk_image_selector_owned_destroy(hook->owned_address_expected_image);
    free(hook->owned_address_expected_initial_bytes);
    free(hook->owned_objc_class_name);
    free(hook->owned_objc_selector_name);
    hk_image_selector_owned_destroy(hook->owned_memory_base_image);
    free(hook->owned_memory_replacement_bytes);
    free(hook->owned_memory_expected_bytes);
    free(hook->owned_memory_expected_mask);
    free((void *)hook->owned_commit_after);
    free(hook);
}

static struct hk_hook *hk_plan_bucket(const hk_plan_t *plan, int index,
                                      uint32_t hash) {
    return plan->buckets
        ? plan->buckets[hash & (plan->hook_capacity - 1)][index] : NULL;
}

static bool hk_plan_has_id(const hk_plan_t *plan, const char *id, uint32_t hash) {
    const struct hk_hook *hook = hk_plan_bucket(plan, HK_PLAN_BY_ID, hash);
    while (hook && (hook->index_hash[HK_PLAN_BY_ID] != hash ||
                    strcmp(hook->stable_hook_id_owned, id) != 0)) {
        hook = hook->index_next[HK_PLAN_BY_ID];
    }
    return hook != NULL;
}

static bool hk_plan_has_target(const hk_plan_t *plan, const uint8_t *key,
                               size_t key_size, uint32_t hash) {
    const struct hk_hook *hook = hk_plan_bucket(plan, HK_PLAN_BY_TARGET, hash);
    while (hook && (hook->index_hash[HK_PLAN_BY_TARGET] != hash ||
                    hook->target_key_size != key_size ||
                    memcmp(hook->target_key, key, key_size) != 0)) {
        hook = hook->index_next[HK_PLAN_BY_TARGET];
    }
    return hook != NULL;
}

// Compares addresses only: `candidate` may be another plan's hook, or garbage.
static bool hk_plan_owns_hook(const hk_plan_t *plan, const hk_hook_t *candidate) {
    const struct hk_hook *hook = hk_plan_bucket(
        plan, HK_PLAN_BY_ADDRESS, hk_hash_bytes(&candidate, sizeof(candidate)));
    while (hook && hook != candidate) {
        hook = hook->index_next[HK_PLAN_BY_ADDRESS];
    }
    return hook != NULL;
}

static void hk_plan_index_hook(hk_plan_t *plan, struct hk_hook *hook) {
    for (int index = 0; index < HK_PLAN_INDEX_COUNT; index++) {
        struct hk_hook **head = &plan->buckets[
            hook->index_hash[index] & (plan->hook_capacity - 1)][index];
        hook->index_next[index] = *head;
        *head = hook;
    }
}

// Doubles the hook array and rebuilds the index. False leaves the plan as is.
static bool hk_plan_grow_hooks(hk_plan_t *plan) {
    const size_t capacity = plan->hook_capacity ? plan->hook_capacity * 2 : 4;
    struct hk_hook *(*buckets)[HK_PLAN_INDEX_COUNT] =
        calloc(capacity, sizeof(*buckets));
    if (!buckets) {
        return false;
    }
    struct hk_hook **hooks = realloc(plan->hooks, capacity * sizeof(*hooks));
    if (!hooks) {
        free(buckets);
        return false;
    }
    free(plan->buckets);
    plan->buckets = buckets;
    plan->hooks = hooks;
    plan->hook_capacity = capacity;
    for (size_t i = 0; i < plan->hook_count; i++) {
        hk_plan_index_hook(plan, hooks[i]);
    }
    return true;
}

hk_status_t hk_plan_create(
    hk_runtime_t *runtime,
    const hk_plan_config_t *config,
    hk_plan_t **out_plan)
{
    if (!runtime || !out_plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_plan = NULL;

    if (config && config->struct_size < sizeof(hk_plan_config_t)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }

    hk_plan_t *plan = (hk_plan_t *)calloc(1, sizeof(hk_plan_t));
    if (!plan) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    plan->plan_id = hk_id_generate();
    plan->runtime = runtime;
    plan->state = HK_PLAN_DRAFT;

    if (config) {
        memcpy(&plan->config, config, sizeof(plan->config));
        if (!hk_strdup_checked(config->debug_label, &plan->owned_debug_label)) {
            free(plan);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        plan->config.debug_label = plan->owned_debug_label;
    }
    plan->config.struct_size = sizeof(hk_plan_config_t);
    plan->config.struct_version = HK_ABI_VERSION_3_0;

    *out_plan = plan;
    return HK_STATUS_OK;
}

void hk_plan_release(hk_plan_t *plan) {
    if (!plan) {
        return;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        // A hook still waiting for its target outlives the plan: ownership
        // moves to the runtime, which retries it on drain. If the queue cannot
        // grow, free it rather than leak -- a dropped retry is a reported
        // absence, a leak is neither.
        if (hook->result.outcome == HK_OUTCOME_PENDING && plan->runtime &&
            hk_runtime_adopt_pending_hook(plan->runtime, hook)) {
            continue;
        }
        hk_hook_free(hook);
    }
    free(plan->hooks);
    free(plan->buckets);
    for (size_t i = 0; i < plan->domain_count; i++) {
        free(plan->domains[i]->stable_domain_id_owned);
        free(plan->domains[i]);
    }
    free(plan->domains);
    free(plan->owned_debug_label);
    free(plan);
}

hk_plan_state_t hk_plan_state(const hk_plan_t *plan) {
    if (!plan) {
        return HK_PLAN_DISCARDED;  // closest honest answer for a NULL handle
    }
    return plan->state;
}

hk_status_t hk_plan_define_domain(
    hk_plan_t *plan,
    const hk_domain_spec_t *spec,
    hk_domain_t **out_domain)
{
    if (out_domain) {
        *out_domain = NULL;
    }
    if (!plan || !spec || !out_domain) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_DRAFT) {
        // "Only HK_PLAN_DRAFT accepts new domains or hooks" -- spec section
        // 6.25, verbatim.
        return HK_STATUS_INVALID_STATE;
    }
    if (spec->struct_size < sizeof(hk_domain_spec_t)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (!spec->stable_domain_id) {
        return HK_STATUS_INVALID_ARGUMENT;
    }

    for (size_t i = 0; i < plan->domain_count; i++) {
        if (strcmp(plan->domains[i]->stable_domain_id_owned, spec->stable_domain_id) == 0) {
            // "Stable IDs are validated unique within the plan at add
            // time" -- spec section 6.24 (written for hooks, applies the
            // same way to domains' stable_domain_id).
            return HK_STATUS_INVALID_ARGUMENT;
        }
    }

    struct hk_domain *domain = (struct hk_domain *)calloc(1, sizeof(struct hk_domain));
    if (!domain) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    size_t id_len = strlen(spec->stable_domain_id);
    domain->stable_domain_id_owned = (char *)malloc(id_len + 1);
    if (!domain->stable_domain_id_owned) {
        free(domain);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    memcpy(domain->stable_domain_id_owned, spec->stable_domain_id, id_len + 1);

    memcpy(&domain->spec, spec, sizeof(domain->spec));
    domain->spec.struct_size = sizeof(hk_domain_spec_t);
    domain->spec.struct_version = HK_ABI_VERSION_3_0;
    domain->spec.stable_domain_id = domain->stable_domain_id_owned;
    domain->domain_id = hk_id_generate();

    if (plan->domain_count == plan->domain_capacity) {
        size_t new_capacity = plan->domain_capacity == 0 ? 4 : plan->domain_capacity * 2;
        struct hk_domain **grown = (struct hk_domain **)realloc(
            plan->domains, new_capacity * sizeof(struct hk_domain *));
        if (!grown) {
            free(domain->stable_domain_id_owned);
            free(domain);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        plan->domains = grown;
        plan->domain_capacity = new_capacity;
    }
    plan->domains[plan->domain_count++] = domain;

    *out_domain = domain;
    return HK_STATUS_OK;
}

// Deep-copies spec->target into hook->spec.target and hook's owned_*
// fields, dispatching on target_kind. Each branch repoints the copied
// target struct's pointer fields at the hook's own owned_* allocations,
// exactly like hk_plan_define_domain does for stable_domain_id -- the
// caller's spec is never referenced again after this returns.
static hk_status_t hk_hook_copy_target(struct hk_hook *hook, const hk_hook_spec_t *spec) {
    switch (spec->target_kind) {
    case HK_TARGET_FUNCTION_SYMBOL: {
        const hk_symbol_target_t *src = &spec->target.symbol;
        hk_symbol_target_t *dst = &hook->spec.target.symbol;
        *dst = *src;
        dst->struct_size = sizeof(*dst);
        dst->struct_version = HK_ABI_VERSION_3_0;
        if (!hk_strdup_checked(src->name, &hook->owned_symbol_name)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        dst->name = hook->owned_symbol_name;
        hk_status_t st = hk_image_selector_copy(&src->defining_image, &dst->defining_image,
                                                &hook->owned_symbol_defining_image);
        if (st != HK_STATUS_OK) {
            return st;
        }
        st = hk_image_selector_copy(&src->caller_image_scope, &dst->caller_image_scope,
                                    &hook->owned_symbol_caller_image_scope);
        if (st != HK_STATUS_OK) {
            return st;
        }
        return HK_STATUS_OK;
    }
    case HK_TARGET_FUNCTION_ADDRESS: {
        const hk_address_target_t *src = &spec->target.address;
        hk_address_target_t *dst = &hook->spec.target.address;
        *dst = *src;
        dst->struct_size = sizeof(*dst);
        dst->struct_version = HK_ABI_VERSION_3_0;
        hk_status_t st = hk_image_selector_copy(&src->expected_image, &dst->expected_image,
                                                &hook->owned_address_expected_image);
        if (st != HK_STATUS_OK) {
            return st;
        }
        hk_bytes_view_t copied;
        hk_bytes_view_t expected = {
            .data = src->expected_initial_bytes,
            .size = src->expected_initial_bytes_size,
        };
        if (!hk_bytes_dup_checked(expected, &copied)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        hook->owned_address_expected_initial_bytes = (uint8_t *)copied.data;
        dst->expected_initial_bytes = copied.data;
        dst->expected_initial_bytes_size = copied.size;
        return HK_STATUS_OK;
    }
    case HK_TARGET_OBJC_METHOD: {
        const hk_objc_target_t *src = &spec->target.objc;
        hk_objc_target_t *dst = &hook->spec.target.objc;
        *dst = *src;  // includes the non-owned cls/sel opaque pointers, copied as-is
        dst->struct_size = sizeof(*dst);
        dst->struct_version = HK_ABI_VERSION_3_0;
        if (!hk_strdup_checked(src->class_name, &hook->owned_objc_class_name)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        dst->class_name = hook->owned_objc_class_name;
        if (!hk_strdup_checked(src->selector_name, &hook->owned_objc_selector_name)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        dst->selector_name = hook->owned_objc_selector_name;
        return HK_STATUS_OK;
    }
    case HK_TARGET_MEMORY_PATCH: {
        const hk_memory_target_t *src = &spec->target.memory;
        hk_memory_target_t *dst = &hook->spec.target.memory;
        *dst = *src;
        dst->struct_size = sizeof(*dst);
        dst->struct_version = HK_ABI_VERSION_3_0;
        if (src->address_is_image_relative) {
            hk_status_t st = hk_image_selector_copy(&src->base_image, &dst->base_image,
                                                    &hook->owned_memory_base_image);
            if (st != HK_STATUS_OK) {
                return st;
            }
        } else {
            // base_image is documented as "meaningful only when
            // address_is_image_relative" (HookKitTargets.h), but the
            // initial `*dst = *src` above still copied whatever raw,
            // non-owned pointer the caller happened to leave in it. Left
            // alone, that's a dangling-pointer trap the moment the
            // caller's spec goes out of scope -- zero it instead of
            // trusting a field the contract says not to read.
            memset(&dst->base_image, 0, sizeof(dst->base_image));
        }
        hk_bytes_view_t copied;
        if (!hk_bytes_dup_checked(src->replacement_bytes, &copied)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        hook->owned_memory_replacement_bytes = (uint8_t *)copied.data;
        dst->replacement_bytes = copied;

        if (!hk_bytes_dup_checked(src->expected_bytes, &copied)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        hook->owned_memory_expected_bytes = (uint8_t *)copied.data;
        dst->expected_bytes = copied;

        if (!hk_bytes_dup_checked(src->expected_mask, &copied)) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        hook->owned_memory_expected_mask = (uint8_t *)copied.data;
        dst->expected_mask = copied;
        return HK_STATUS_OK;
    }
    case HK_TARGET_SWIFT_VTABLE:
    default:
        // Swift: HookKitSwift.h's own entry point, not this union -- see
        // this file's header comment. Anything else is a target_kind this
        // build doesn't know, which is exactly what HK_STATUS_UNAVAILABLE
        // means: a real request this implementation cannot serve, not a
        // malformed one.
        return HK_STATUS_UNAVAILABLE;
    }
}

// An engine may describe a prepared continuation before commit. The callback
// is optional: engines that publish the description only as part of commit
// keep the old path, while engines with a prepared continuation can expose it
// without resolving the target twice.
static hk_prepare_result_t hk_hook_inspect_prepared_continuation(
    struct hk_hook *hook,
    hk_prepare_diag_t *diag) {
    if (!hook || !hook->matched_engine ||
        !hook->matched_engine->inspect_continuation) {
        return HK_PREPARE_OK;
    }

    hk_continuation_info_t info;
    memset(&info, 0, sizeof(info));
    hk_verify_diag_t inspect_diag;
    memset(&inspect_diag, 0, sizeof(inspect_diag));
    hk_verify_result_t result = hook->matched_engine->inspect_continuation(
        hook->matched_engine_ctx, &hook->spec, hook->prepared_state, &info,
        &inspect_diag);
    if (result == HK_VERIFY_UNAVAILABLE) {
        return HK_PREPARE_OK;
    }
    if (result == HK_VERIFY_OK) {
        if (info.struct_size < sizeof(info)) {
            inspect_diag.error_code = HK_STATUS_INTERNAL_ERROR;
            inspect_diag.error_message =
                "engine returned a truncated continuation description";
            result = HK_VERIFY_FAILED;
        } else {
            hook->prepared_continuation = info;
            hook->has_prepared_continuation = true;
            return HK_PREPARE_OK;
        }
    }

    hk_hook_release_prepared(hook);
    diag->error_code = inspect_diag.error_code != 0
        ? inspect_diag.error_code
        : HK_STATUS_INTERNAL_ERROR;
    diag->error_message = inspect_diag.error_message
        ? inspect_diag.error_message
        : "engine could not inspect its prepared continuation";
    return HK_PREPARE_FAILED;
}

// The one prepare path used by hk_plan_prepare and hk_runtime_drain_pending.
// A deferred hook retried later must reach engines exactly as a first
// attempt does.
static hk_prepare_result_t hk_hook_dispatch_prepare(struct hk_hook *hook,
                                                    hk_prepare_diag_t *out_diag) {
    memset(out_diag, 0, sizeof(*out_diag));
    if (!hook->matched_engine || !hook->matched_engine->prepare_one_ctx_status) {
        out_diag->error_message = "engine has no preparation entry point";
        return HK_PREPARE_FAILED;
    }
    void *prepared = NULL;
    hk_prepare_result_t result =
        hook->matched_engine->prepare_one_ctx_status(hook->matched_engine_ctx,
                                                     &hook->spec, &prepared,
                                                     out_diag);
    hook->prepared_state = result == HK_PREPARE_OK ? prepared : NULL;
    return result == HK_PREPARE_OK
        ? hk_hook_inspect_prepared_continuation(hook, out_diag)
        : result;
}

// Preparation effects are an engine contract, not just a report field. A
// continuation allocator that does something outside its descriptor must not
// quietly turn a constrained request into a different request. On violation,
// discard any prepared state and make the operation fail safely.
static void hk_hook_validate_prepare_effects(struct hk_hook *hook,
                                              hk_prepare_result_t *result,
                                              hk_prepare_diag_t *diag) {
    if (!hook || !result || !diag || !hook->matched_engine ||
        diag->observed_effects == 0) {
        return;
    }
    hk_engine_capabilities_t caps = hook->matched_engine->describe();
    if ((diag->observed_effects & ~caps.prepare_effects) == 0) {
        return;
    }
    if (*result == HK_PREPARE_OK) {
        hk_hook_release_prepared(hook);
    }
    *result = HK_PREPARE_FAILED;
    diag->error_code = HK_STATUS_INTERNAL_ERROR;
    diag->error_message = "engine produced an undeclared preparation effect";
}

// Commit effects are checked at the same boundary as preparation effects.
// An engine that reports an effect outside its static declaration is no longer
// trustworthy enough for COMPLETE or NONE: the core must surface UNKNOWN and
// must not make a fallback decision from the lie.
static bool hk_hook_validate_commit_effects(const struct hk_hook *hook,
                                            const hk_artifact_sink_t *sink,
                                            hk_hook_result_t *out) {
    if (!hook || !sink || !out || !hook->matched_engine ||
        sink->observed_effects == 0) {
        return true;
    }
    hk_engine_capabilities_t caps = hook->matched_engine->describe();
    if ((sink->observed_effects & ~caps.commit_effects) == 0) {
        return true;
    }
    out->error_code = HK_STATUS_INTERNAL_ERROR;
    out->error_domain.data = "core";
    out->error_domain.length = 4;
    out->error_message.data = "engine produced an undeclared commit effect";
    out->error_message.length = strlen(out->error_message.data);
    return false;
}

static hk_mutation_state_t hk_hook_dispatch_commit(struct hk_hook *hook,
                                                   hk_artifact_sink_t *sink) {
    if (hook->matched_engine && hook->matched_engine->commit_one_ctx) {
        return hook->matched_engine->commit_one_ctx(hook->matched_engine_ctx,
                                                    &hook->spec,
                                                    hook->prepared_state, sink);
    }
    // An engine that cannot commit cannot be trusted to have done nothing.
    return HK_MUTATION_UNKNOWN;
}

static hk_verify_result_t hk_hook_dispatch_verify(struct hk_hook *hook,
                                                  hk_verify_diag_t *out_diag) {
    memset(out_diag, 0, sizeof(*out_diag));
    if (hook->matched_engine && hook->matched_engine->verify_one_ctx) {
        return hook->matched_engine->verify_one_ctx(hook->matched_engine_ctx,
                                                    &hook->spec,
                                                    hook->prepared_state,
                                                    out_diag);
    }
    return HK_VERIFY_UNAVAILABLE;
}

// A COMPLETE mutation is only VERIFIED after the selected engine performs a
// post-write readback. A failed readback makes the target state UNKNOWN; an
// omitted verifier leaves the mutation active but honestly unverified.
static void hk_hook_apply_verification(struct hk_hook *hook,
                                       hk_artifact_ledger_t *ledger,
                                       size_t artifact_start,
                                       hk_mutation_state_t *mutation,
                                       hk_hook_result_t *out) {
    out->verified = false;
    if (*mutation != HK_MUTATION_COMPLETE || !hook->matched_engine) {
        return;
    }

    hk_verify_diag_t diag;
    hk_verify_result_t result = hk_hook_dispatch_verify(hook, &diag);
    if (result == HK_VERIFY_UNAVAILABLE) {
        return;
    }
    if (result == HK_VERIFY_OK) {
        size_t artifact_count = hk_artifact_ledger_count(ledger) - artifact_start;
        if (hk_artifact_ledger_mark_verified(ledger, artifact_start,
                                             artifact_count)) {
            out->verified = true;
            return;
        }
        result = HK_VERIFY_FAILED;
        diag.error_code = HK_STATUS_INTERNAL_ERROR;
        diag.error_message = "could not mark verified artifacts";
    }

    *mutation = HK_MUTATION_UNKNOWN;
    out->error_code = diag.error_code != 0
        ? diag.error_code
        : HK_STATUS_INTERNAL_ERROR;
    out->error_domain.data = "engine";
    out->error_domain.length = 6;
    if (hook->matched_engine->describe) {
        hk_engine_capabilities_t caps = hook->matched_engine->describe();
        if (caps.engine_id) {
            out->error_domain.data = caps.engine_id;
            out->error_domain.length = strlen(caps.engine_id);
        }
    }
    out->error_message.data = diag.error_message
        ? diag.error_message
        : "post-commit verification failed";
    out->error_message.length = strlen(out->error_message.data);
}

static const char *const HK_OWNERSHIP_CONFLICT =
    "existing target ownership is not chainable by this engine";

// Whether this hook's engine may install on top of the target's current owner.
static bool hk_hook_ownership_allows(const struct hk_hook *hook,
                                     const hk_ownership_state_t *ownership) {
    if (!ownership->present) {
        return true;
    }
    hk_engine_capabilities_t caps = hook->matched_engine->describe();
    return (caps.chainable_target_kinds &
            HK_TARGET_KIND_BIT(hook->spec.target_kind)) != 0 &&
           hk_engine_ids_equal(caps.engine_id, ownership->engine_id);
}

static bool hk_hook_dispatch_revalidate(const struct hk_hook *hook,
                                        const hk_ownership_state_t *ownership) {
    if (!hook->matched_engine->revalidate_one_ctx) {
        return true;
    }
    const hk_artifact_sink_t expected = {
        .require_predecessor_match = ownership->present,
        .required_predecessor = ownership->head_replacement,
    };
    return hook->matched_engine->revalidate_one_ctx(
        hook->matched_engine_ctx, &hook->spec, hook->prepared_state, &expected);
}

// The single commit path used by hk_plan_commit and
// hk_runtime_drain_pending. The ownership lock spans gate, mutation,
// verification, and ownership publication so all three phases order the
// same way.
static void hk_commit_one(hk_runtime_t *runtime,
                          hk_id_t plan_id,
                          struct hk_hook *hook,
                          hk_hook_result_t *out,
                          hk_artifact_ledger_t *ledger,
                          size_t *active,
                          size_t *failed)
{
    if (!hook->matched_engine || !hook->matched_engine->describe) {
        hk_result_set_error(out, "core", "hook has no matched engine",
                            HK_STATUS_INTERNAL_ERROR);
        out->mutation = HK_MUTATION_UNKNOWN;
        out->outcome = HK_OUTCOME_FAILED_UNKNOWN;
        if (failed) (*failed)++;
        hook->result = *out;
        return;
    }

    hk_ownership_lock();
    hk_ownership_state_t ownership;
    hk_ownership_lookup_locked(hook->target_key, hook->target_key_size,
                               &ownership);
    hk_engine_capabilities_t caps = hook->matched_engine->describe();
    if (!hk_hook_ownership_allows(hook, &ownership)) {
        hk_plan_set_ownership_error(out, HK_OUTCOME_CONFLICT,
                                    HK_OWNERSHIP_CONFLICT);
        if (failed) (*failed)++;
        hook->result = *out;
        hk_ownership_unlock();
        return;
    }

    hk_artifact_sink_t sink;
    memset(&sink, 0, sizeof(sink));
    sink.ledger = ledger;
    sink.plan_id = plan_id;
    sink.runtime_owner_id = hk_runtime_owner_id(runtime);
    sink.request_id = hook->hook_id;
    sink.engine_id = caps.engine_id;
    sink.original_slot =
        hook->installation ? &hook->installation->slot.original : NULL;
    sink.legacy_original = hook->legacy_original;
    sink.has_continuation = hook->has_prepared_continuation;
    sink.continuation = hook->prepared_continuation;
    sink.require_predecessor_match = ownership.present;
    sink.required_predecessor = ownership.head_replacement;
    const size_t artifact_start = hk_artifact_ledger_count(ledger);

    hk_mutation_state_t mutation = hk_hook_dispatch_commit(hook, &sink);
    if (mutation == HK_MUTATION_NONE) {
        // Nothing can be calling through it, and its backing may be reclaimed.
        hk_artifact_sink_publish_original(&sink, NULL);
    }
    if (sink.record_failed && mutation == HK_MUTATION_COMPLETE) {
        mutation = HK_MUTATION_UNKNOWN;
    }
    if (mutation == HK_MUTATION_COMPLETE &&
        !hk_hook_validate_commit_effects(hook, &sink, out)) {
        mutation = HK_MUTATION_UNKNOWN;
    }
    if (mutation == HK_MUTATION_COMPLETE && ownership.present &&
        sink.published_original != ownership.head_replacement) {
        mutation = HK_MUTATION_UNKNOWN;
        hk_result_set_error(out, "core",
                            "engine did not publish the owned predecessor",
                            HK_STATUS_INVALID_STATE);
    }
    hk_hook_apply_verification(hook, ledger, artifact_start, &mutation, out);
    if (mutation == HK_MUTATION_COMPLETE &&
        !hk_ownership_record_locked(
            &ownership, hook->target_key, hook->target_key_size, caps.engine_id,
            hook->spec.replacement)) {
        mutation = HK_MUTATION_UNKNOWN;
        hk_result_set_error(out, "core",
                            "could not record target ownership",
                            HK_STATUS_OUT_OF_MEMORY);
    }
    hk_ownership_unlock();

    out->mutation = mutation;
    if (sink.has_continuation) {
        out->continuation = sink.continuation;
    }
    out->observed_commit_effects = sink.observed_effects;
    out->artifact_count = hk_artifact_ledger_count(ledger) - artifact_start;
    if (out->artifact_count > 0) {
        out->matched_locations = (uint32_t)out->artifact_count;
        out->modified_locations = mutation == HK_MUTATION_NONE
            ? 0u : (uint32_t)out->artifact_count;
    }
    out->installed_generation =
        hk_image_catalog_generation(runtime->catalog);

    switch (mutation) {
    case HK_MUTATION_COMPLETE:
        out->outcome = HK_OUTCOME_ACTIVE;
        if (active) (*active)++;
        if (sink.published_original) {
            // An HK_ORIGINAL_NONE request has no slot, but an engine that
            // produced an original anyway still gets an installed handle.
            if (!hook->installation) {
                hook->installation = hk_installed_record_alloc();
                if (hook->installation) {
                    hook->installation->slot.original = sink.published_original;
                }
            }
            if (hook->installation) {
                out->installed_id = hk_id_generate();
                out->original_available = true;
            }
        }
        break;
    case HK_MUTATION_NONE:
        out->outcome = HK_OUTCOME_FAILED_SAFE;
        if (failed) (*failed)++;
        break;
    case HK_MUTATION_PARTIAL:
        out->outcome = HK_OUTCOME_FAILED_PARTIAL;
        if (failed) (*failed)++;
        break;
    case HK_MUTATION_UNKNOWN:
    default:
        out->outcome = HK_OUTCOME_FAILED_UNKNOWN;
        if (failed) (*failed)++;
        break;
    }
    // PARTIAL and UNKNOWN retain it too: the replacement may be live.
    if (mutation != HK_MUTATION_NONE && hook->installation) {
        hk_installed_record_retain(hook->installation, out);
    }
    hook->result = *out;
}

hk_status_t hk_plan_add_hook(
    hk_plan_t *plan,
    const hk_hook_spec_t *spec,
    hk_hook_t **out_hook)
{
    if (out_hook) {
        *out_hook = NULL;
    }
    if (!plan || !spec || !out_hook) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_DRAFT) {
        return HK_STATUS_INVALID_STATE;
    }
    if (spec->struct_size < sizeof(hk_hook_spec_t)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (!spec->stable_hook_id) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    // Spec 6.19: a memory patch must say what it expects to find. Without it
    // the region cannot be revalidated, so committing means writing over
    // whatever is there -- a different build, an already-patched region, or
    // simply the wrong address. Rejected here rather than at prepare, because
    // it is a malformed REQUEST and not a runtime condition.
    if (spec->target_kind == HK_TARGET_MEMORY_PATCH &&
        spec->target.memory.expected_bytes.data == NULL) {
        return HK_STATUS_INVALID_ARGUMENT;
    }

    if (spec->original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION
        && spec->continuation_policy == HK_CONTINUATION_FORBIDDEN) {
        // "Reject ... as contradictory before route analysis" -- spec
        // section 6.7, verbatim. add_hook is the earliest point that can
        // catch it, so it does, rather than deferring to hk_plan_analyze.
        return HK_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t id_hash =
        hk_hash_bytes(spec->stable_hook_id, strlen(spec->stable_hook_id));
    if (hk_plan_has_id(plan, spec->stable_hook_id, id_hash)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (spec->domain) {
        bool found = false;
        for (size_t i = 0; i < plan->domain_count; i++) {
            if (plan->domains[i] == spec->domain) {
                found = true;
                break;
            }
        }
        if (!found) {
            // A domain pointer this plan never issued -- another plan's
            // domain, or garbage. Never silently accepted.
            return HK_STATUS_INVALID_ARGUMENT;
        }
    }
    if (spec->commit_after_count > 0 && !spec->commit_after) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < spec->commit_after_count; i++) {
        if (!hk_plan_owns_hook(plan, spec->commit_after[i])) {
            // Must already be a member of this plan: hk_hook_spec_t is
            // deep-copied once at add time with no update API, so a
            // forward reference to a not-yet-added hook could never
            // resolve to anything real later.
            return HK_STATUS_INVALID_ARGUMENT;
        }
    }

    struct hk_hook *hook = (struct hk_hook *)calloc(1, sizeof(struct hk_hook));
    if (!hook) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    if (!hk_strdup_checked(spec->stable_hook_id, &hook->stable_hook_id_owned)) {
        hk_hook_free(hook);
        return HK_STATUS_OUT_OF_MEMORY;
    }

    memcpy(&hook->spec, spec, sizeof(hook->spec));
    hook->spec.struct_size = sizeof(hk_hook_spec_t);
    hook->spec.struct_version = HK_ABI_VERSION_3_0;
    hook->spec.stable_hook_id = hook->stable_hook_id_owned;
    hook->spec.target_kind = spec->target_kind;

    hk_status_t target_status = hk_hook_copy_target(hook, spec);
    if (target_status != HK_STATUS_OK) {
        hk_hook_free(hook);
        return target_status;
    }

    if (!hk_ownership_target_key_copy(&hook->spec, &hook->target_key,
                                      &hook->target_key_size)) {
        hk_hook_free(hook);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    hook->index_hash[HK_PLAN_BY_ID] = id_hash;
    hook->index_hash[HK_PLAN_BY_TARGET] =
        hk_hash_bytes(hook->target_key, hook->target_key_size);
    hook->index_hash[HK_PLAN_BY_ADDRESS] = hk_hash_bytes(&hook, sizeof(hook));
    if (hk_plan_has_target(plan, hook->target_key, hook->target_key_size,
                           hook->index_hash[HK_PLAN_BY_TARGET])) {
        // Sibling hooks prepare against the same pre-commit state, so
        // they cannot form a reliable chain. Deliberate chaining uses
        // separate plans, where each successor sees a published head.
        hk_hook_free(hook);
        return HK_STATUS_INVALID_ARGUMENT;
    }

    if (spec->commit_after_count > 0) {
        hook->owned_commit_after = (const hk_hook_t **)malloc(
            spec->commit_after_count * sizeof(hk_hook_t *));
        if (!hook->owned_commit_after) {
            hk_hook_free(hook);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        memcpy((void *)hook->owned_commit_after, spec->commit_after,
               spec->commit_after_count * sizeof(hk_hook_t *));
    }
    hook->spec.commit_after = hook->owned_commit_after;

    if (spec->original_requirement != HK_ORIGINAL_NONE) {
        hook->installation = hk_installed_record_alloc();
        if (!hook->installation) {
            hk_hook_free(hook);
            return HK_STATUS_OUT_OF_MEMORY;
        }
    }
    hook->hook_id = hk_id_generate();

    memset(&hook->result, 0, sizeof(hook->result));
    hook->result.struct_size = sizeof(hook->result);
    hook->result.struct_version = HK_ABI_VERSION_3_0;
    hook->result.request_id = hook->hook_id;
    hook->result.outcome = HK_OUTCOME_UNANALYZED;
    hook->result.mutation = HK_MUTATION_NONE;

    if (plan->hook_count == plan->hook_capacity && !hk_plan_grow_hooks(plan)) {
        hk_hook_free(hook);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    hk_plan_index_hook(plan, hook);
    hook->plan_index = plan->hook_count;
    plan->hooks[plan->hook_count++] = hook;

    *out_hook = hook;
    return HK_STATUS_OK;
}

// Fills `out` with the NO_ROUTE defaults every hook starts from, then chooses
// the eligible engine with the most preferred reach, then the explicit
// request-specific route rank. Registration order remains the stable final
// tie-breaker for equal capability.
//
// Side-effect-free by construction: this touches no target, calls no
// provider, allocates only the ordinary heap memory the result/report
// need. describe() is required to be side-effect-free too (spec section
// 8.3) -- not mechanically enforced yet (that needs the interposition-
// based analysis side-effect tests in spec section 21.2, not written),
// but every fake engine this codebase defines honors it by construction.
// A static reachability bit is only an honest per-operation result when the
// engine's context can prove it. Exact image scope is the one capability that
// depends on runtime state: the adapters check against a live catalog, and an
// empty catalog intentionally means "not checked". Keep the general engine
// descriptor static, but remove this bit for analysis when that proof is not
// available. The same effective mask is used for required and preferred
// reach, so a preferred bit is never reported as achieved by accident.
static hk_reachability_t hk_engine_effective_reach(
    const hk_plan_t *plan,
    const struct hk_hook *hook,
    const hk_engine_capabilities_t *caps)
{
    hk_reachability_t reach = caps->achievable_reach;
    if (!(reach & HK_REACH_EXACT_IMAGE_SCOPE)) {
        return reach;
    }
    bool supported = (caps->exact_image_scope_targets &
                      HK_TARGET_KIND_BIT(hook->spec.target_kind)) != 0 &&
                     hk_engine_target_has_image_scope(&hook->spec);
    if (!plan->runtime->catalog ||
        hk_image_catalog_count(plan->runtime->catalog) == 0) {
        supported = false;
    }
    if (!supported) {
        reach &= ~HK_REACH_EXACT_IMAGE_SCOPE;
    }
    return reach;
}

// A defining-image selector is a promise about WHERE a symbol comes from, not
// merely which importer gets rewritten. The current rebind adapter can prove
// caller/importer scope, but it cannot resolve a bind back to one defining
// image, so do not route a restricted defining-image request to it and then
// silently ignore that field. A future engine that declares exact scope for
// symbols is allowed through this gate.
static bool hk_engine_honors_symbol_defining_scope(
    const struct hk_hook *hook,
    const hk_engine_capabilities_t *caps)
{
    if (!hook || hook->spec.target_kind != HK_TARGET_FUNCTION_SYMBOL ||
        hook->spec.target.symbol.defining_image.kind == HK_IMAGE_ANY_LOADED) {
        return true;
    }
    return (caps->exact_image_scope_targets &
            HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL)) != 0;
}

static void hk_hook_analyze_one(const hk_plan_t *plan, struct hk_hook *hook, hk_hook_result_t *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = sizeof(*out);
    out->struct_version = HK_ABI_VERSION_3_0;
    out->request_id = hook->hook_id;
    out->plan_id = plan->plan_id;
    out->runtime_owner_id = hk_runtime_owner_id(plan->runtime);
    out->mutation = HK_MUTATION_NONE;
    out->declared_prepare_effects = 0;
    out->observed_prepare_effects = 0;
    out->declared_commit_effects = 0;
    out->observed_commit_effects = 0;
    out->continuation.struct_size = sizeof(out->continuation);
    out->continuation.struct_version = HK_ABI_VERSION_3_0;
    out->continuation.kind = HK_CONTINUATION_KIND_NONE;
    out->original_available = false;
    out->verified = false;
    out->currently_valid = true;
    out->image_generation = hk_image_catalog_generation(plan->runtime->catalog);
    out->matched_locations = 0;
    out->modified_locations = 0;
    out->error_domain.data = NULL;
    out->error_domain.length = 0;
    out->error_code = 0;
    out->error_message.data = NULL;
    out->error_message.length = 0;
    out->artifact_count = 0;

    size_t best = plan->runtime->engine_count;
    unsigned best_preferred = 0;
    uint32_t best_route_rank = 0;
    hk_engine_capabilities_t best_caps;
    memset(&best_caps, 0, sizeof(best_caps));
    hk_reachability_t best_reach = 0;
    hk_constraints_t constraints =
        hk_effective_constraints(hook->spec.constraints, hook->spec.continuation_policy);

    for (size_t i = 0; i < plan->runtime->engine_count; i++) {
        const hk_engine_vtable_t *candidate = plan->runtime->engines[i];
        hk_engine_capabilities_t caps = candidate->describe();
        if (!hk_engine_eligible_minimal_full(&caps, hook->spec.target_kind,
                                             hook->spec.required_reach,
                                             hook->spec.original_requirement,
                                             constraints) ||
            !hk_engine_honors_symbol_defining_scope(hook, &caps) ||
            !hk_engine_supports_install_context(
                &caps, plan->runtime->config.install_context) ||
            !hk_engine_supports_platform(
                &caps, plan->runtime->platform_architecture,
                plan->runtime->platform_ios_version,
                plan->runtime->engine_testing[i])) {
            continue;
        }
        hk_reachability_t effective_reach =
            hk_engine_effective_reach(plan, hook, &caps);
        void *candidate_ctx = plan->runtime->engine_ctxs[i];
        uint32_t route_rank = 0;
        if ((hook->spec.required_reach & ~effective_reach) != 0 ||
            !hk_engine_discoverable(candidate, candidate_ctx)) {
            continue;
        }
        if (candidate->analyze_operation) {
            hk_engine_analysis_t analysis;
            memset(&analysis, 0, sizeof(analysis));
            if (!candidate->analyze_operation(candidate_ctx, &hook->spec,
                                               &analysis) ||
                !analysis.eligible) {
                continue;
            }
            if (analysis.achieved_reach != 0) {
                effective_reach &= analysis.achieved_reach;
            }
            route_rank = analysis.route_rank;
            if ((analysis.required_prepare_effects & ~caps.prepare_effects) != 0 ||
                (analysis.required_commit_effects & ~caps.commit_effects) != 0) {
                continue;
            }
        }
        if ((hook->spec.required_reach & ~effective_reach) != 0) {
            continue;
        }
        unsigned preferred = (unsigned)__builtin_popcountll(
            effective_reach & hook->spec.preferred_reach);
        if (best == plan->runtime->engine_count || preferred > best_preferred ||
            (preferred == best_preferred && route_rank > best_route_rank)) {
            best = i;
            best_preferred = preferred;
            best_route_rank = route_rank;
            best_caps = caps;
            best_reach = effective_reach;
        }
    }

    if (best != plan->runtime->engine_count) {
        out->outcome = HK_OUTCOME_ANALYZED;
        out->achieved_reach = best_reach;
        out->unmet_preferred_reach = hook->spec.preferred_reach &
                                     ~best_reach;
        out->retryable = false;
        out->diagnostic_engine_id.data = best_caps.engine_id;
        out->diagnostic_engine_id.length = best_caps.engine_id
            ? strlen(best_caps.engine_id) : 0;
        out->declared_prepare_effects = best_caps.prepare_effects;
        out->declared_commit_effects = best_caps.commit_effects;
        out->image_generation = hk_image_catalog_generation(plan->runtime->catalog);
        // Remembered so hk_plan_prepare calls the SAME engine analysis
        // found, rather than re-searching (and risking a different result
        // if the registry changed between analyze and prepare).
        hook->matched_engine = plan->runtime->engines[best];
        hook->matched_engine_ctx = plan->runtime->engine_ctxs[best];
        return;
    }

    // No engine was eligible (including the "zero engines registered"
    // case this always was before this iteration) -- same honest NO_ROUTE
    // as before, judgment calls on retryable/currently_valid unchanged.
    out->outcome = HK_OUTCOME_NO_ROUTE;
    out->achieved_reach = 0;
    out->unmet_preferred_reach = hook->spec.preferred_reach;
    // Judgment call, stated: NO_ROUTE is retryable because registering an
    // engine later (a runtime/process-lifetime event this plan's analysis
    // has no way to know about in advance) could change the outcome on a
    // fresh hk_plan_analyze call.
    out->retryable = true;
    out->diagnostic_engine_id.data = NULL;
    out->diagnostic_engine_id.length = 0;
    hook->matched_engine = NULL;
    hook->matched_engine_ctx = NULL;
}

// Milestone 12: hand a deferred hook to the runtime instead of freeing it.
// See HKRuntimeInternal.h for why this transfers rather than copies.
bool hk_runtime_adopt_pending_hook(hk_runtime_t *runtime, struct hk_hook *hook) {
    if (!runtime || !hook) {
        return false;
    }
    if (runtime->pending_count == runtime->pending_capacity) {
        size_t cap = runtime->pending_capacity ? runtime->pending_capacity * 2 : 4;
        struct hk_hook **grown =
            (struct hk_hook **)realloc(runtime->pending, cap * sizeof(*grown));
        if (!grown) {
            return false;  // caller keeps ownership and frees it
        }
        runtime->pending = grown;
        runtime->pending_capacity = cap;
    }
    // The owning plan is being released: domain and commit_after references
    // would dangle once its domain/hook arrays are freed.
    hook->spec.domain = NULL;
    free((void *)hook->owned_commit_after);
    hook->owned_commit_after = NULL;
    hook->spec.commit_after = NULL;
    hook->spec.commit_after_count = 0;
    runtime->pending[runtime->pending_count++] = hook;
    return true;
}

// Frees every queued hook. Called from hk_runtime_release, which is where the
// runtime's ownership of them ends.
void hk_runtime_free_pending_hooks(hk_runtime_t *runtime) {
    if (!runtime) {
        return;
    }
    for (size_t i = 0; i < runtime->pending_count; i++) {
        hk_hook_free(runtime->pending[i]);
    }
    free(runtime->pending);
    runtime->pending = NULL;
    runtime->pending_count = 0;
    runtime->pending_capacity = 0;
}

// Hands one finished phase's report to the caller, or releases it, and
// publishes its artifacts. Allocates nothing: the targets may already be
// written, so nothing here may fail.
static void hk_publish_report(hk_runtime_t *runtime, hk_report_t *report,
                              hk_report_t **out_report) {
    hk_artifact_ledger_publish(report->artifacts, &runtime->artifacts);
    if (out_report) {
        *out_report = report;
    } else {
        hk_report_release(report);
    }
}

// Retries every queued hook, in queue order.
//
// A retry goes through hk_hook_dispatch_prepare/commit -- the SAME path a
// first attempt takes -- so "retried later" means exactly "tried again", not
// something subtly different. A hook that now installs leaves the queue; one
// whose target is still absent stays PENDING and stays queued; one that fails
// for any other reason leaves the queue with its failure reported, because a
// target that is present and unhookable will not become hookable by waiting.
hk_status_t hk_runtime_drain_pending(hk_runtime_t *runtime, hk_report_t **out_report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!runtime) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (runtime->pending_count == 0) {
        return HK_STATUS_OK;  // nothing queued is a steady state, not a failure
    }

    const size_t n = runtime->pending_count;
    hk_report_t *report = hk_report_create_with_ledger(n);
    if (!report) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    size_t keep = 0;
    for (size_t i = 0; i < n; i++) {
        struct hk_hook *hook = runtime->pending[i];
        hk_hook_result_t *out = &report->results[i];
        *out = hook->result;

        hk_prepare_diag_t diag;
        hk_prepare_result_t pr = hk_hook_dispatch_prepare(hook, &diag);
        pr = hk_hook_apply_prepare_result(hook, pr, &diag, out, NULL, NULL);

        if (pr == HK_PREPARE_NOT_APPLICABLE) {
            runtime->pending[keep++] = hook;
            continue;
        }
        if (pr != HK_PREPARE_OK) {
            hk_hook_free(hook);
            continue;
        }

        out->image_generation =
            hk_image_catalog_generation(runtime->catalog);
        hk_commit_one(runtime, hook->result.plan_id, hook, out,
                      report->artifacts, NULL, NULL);
        // Installed or failed, it is no longer waiting on anything.
        hk_hook_free(hook);
    }
    runtime->pending_count = keep;

    hk_publish_report(runtime, report, out_report);
    return HK_STATUS_OK;
}

hk_status_t hk_plan_analyze(hk_plan_t *plan, hk_report_t **out_report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_DRAFT) {
        // Analysis is meant to snapshot a DRAFT plan's routability.
        // Re-analyzing an already-analyzed (or later-state) plan isn't
        // described anywhere in the spec's plan-state text -- rather than
        // guess at an unspecified re-entry flow, this requires DRAFT,
        // matching the state machine's linear DRAFT -> ANALYZED ->
        // PREPARING -> ... shape (section 6.25).
        return HK_STATUS_INVALID_STATE;
    }

    hk_report_t *report = hk_report_create(plan->hook_count);
    if (!report) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    for (size_t i = 0; i < plan->hook_count; i++) {
        hk_hook_analyze_one(plan, plan->hooks[i], &report->results[i]);
        plan->hooks[i]->result = report->results[i];  // hk_hook_copy_result reads this directly
    }

    hk_publish_report(plan->runtime, report, out_report);
    plan->state = HK_PLAN_ANALYZED;
    return HK_STATUS_OK;
}

hk_status_t hk_hook_copy_result(const hk_hook_t *hook, hk_hook_result_t *out_result) {
    if (!hook || !out_result) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_result = hook->result;  // flat copy: hk_hook_result_t owns no heap allocations today
    return HK_STATUS_OK;
}

// For a domain with require_all_mandatory_prepared set, every mandatory
// member must have found a route at analysis or the whole domain is blocked.
static bool hk_domain_mandatory_gate_satisfied(const hk_plan_t *plan, const struct hk_domain *domain) {
    if (!domain->spec.require_all_mandatory_prepared) {
        return true;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        const struct hk_hook *hook = plan->hooks[i];
        if (hook->spec.domain != domain) {
            continue;
        }
        if (hook->spec.role == HK_OPERATION_MANDATORY && hook->result.outcome != HK_OUTCOME_ANALYZED) {
            return false;
        }
    }
    return true;
}

static size_t hk_plan_domain_index(const hk_plan_t *plan,
                                   const struct hk_domain *domain) {
    if (!plan || !domain) {
        return SIZE_MAX;
    }
    for (size_t i = 0; i < plan->domain_count; i++) {
        if (plan->domains[i] == domain) {
            return i;
        }
    }
    return SIZE_MAX;
}

// Preparation of a mandatory member is a domain gate, not an isolated hook
// result. If an earlier member already prepared and a later mandatory member
// then fails, release the earlier prepared state and refuse it too. No target
// has been mutated yet, so release_prepared is the existing safe cleanup seam.
static size_t hk_release_prepared_domain_members(
    const hk_plan_t *plan,
    const struct hk_domain *domain,
    hk_hook_result_t *results) {
    size_t released = 0;
    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        if (hook->spec.domain != domain ||
            hook->result.outcome != HK_OUTCOME_PREPARED) {
            continue;
        }

        hk_hook_release_prepared(hook);
        hk_hook_result_t *out = &results[i];
        *out = hook->result;
        out->outcome = HK_OUTCOME_FAILED_SAFE;
        out->mutation = HK_MUTATION_NONE;
        out->retryable = false;
        out->currently_valid = false;
        out->error_domain.data = "core";
        out->error_domain.length = 4;
        out->error_code = HK_STATUS_INVALID_STATE;
        out->error_message.data = "mandatory domain preparation failed";
        out->error_message.length = strlen(out->error_message.data);
        hook->result = *out;
        released++;
    }
    return released;
}

// Carries one engine preparation result into the public per-hook state. The
// first prepare and the deferred retry path must share this rollup so the
// same engine diagnostic produces the same public result.
static hk_prepare_result_t hk_hook_apply_prepare_result(
    struct hk_hook *hook,
    hk_prepare_result_t result,
    hk_prepare_diag_t *diag,
    hk_hook_result_t *out,
    size_t *prepared,
    size_t *failed) {
    hk_hook_validate_prepare_effects(hook, &result, diag);
    out->observed_prepare_effects = diag->observed_effects;

    if (diag->error_message || diag->error_code != 0) {
        out->error_code = diag->error_code;
        if (diag->error_message) {
            out->error_message.data = diag->error_message;
            out->error_message.length = strlen(diag->error_message);
        }
        hk_engine_capabilities_t caps = hook->matched_engine->describe();
        if (caps.engine_id) {
            out->error_domain.data = caps.engine_id;
            out->error_domain.length = strlen(caps.engine_id);
        }
    }

    if (result == HK_PREPARE_OK) {
        out->outcome = HK_OUTCOME_PREPARED;
        out->retryable = false;
        out->currently_valid = true;
        if (hook->has_prepared_continuation) {
            out->continuation = hook->prepared_continuation;
        }
        if (prepared) (*prepared)++;
    } else if (result == HK_PREPARE_NOT_APPLICABLE &&
               (hook->spec.target_kind == HK_TARGET_OBJC_METHOD
                    ? hook->spec.target.objc.availability
                    : hook->spec.availability) == HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE) {
        out->outcome = HK_OUTCOME_PENDING;
        out->retryable = true;
        out->currently_valid = false;
    } else if (result == HK_PREPARE_NOT_APPLICABLE) {
        // Optional absence is a satisfied request.
        out->outcome = HK_OUTCOME_NO_ROUTE;
        out->retryable = true;
        out->currently_valid = false;
    } else {
        out->outcome = HK_OUTCOME_FAILED_SAFE;
        out->retryable = false;
        out->currently_valid = true;
        if (failed) (*failed)++;
    }
    hook->result = *out;
    return result;
}

// A mandatory member that fails (or goes stale) blocks its whole domain.
static void hk_plan_note_mandatory_domain_failure(
    const hk_plan_t *plan,
    const struct hk_hook *hook,
    const bool *domain_gate_ok,
    bool *domain_prepare_failed,
    hk_hook_result_t *results,
    size_t *prepared,
    size_t *failed) {
    if (!domain_gate_ok || !domain_prepare_failed || !hook->spec.domain ||
        hook->spec.role != HK_OPERATION_MANDATORY) {
        return;
    }
    size_t domain_index = hk_plan_domain_index(plan, hook->spec.domain);
    if (domain_index == SIZE_MAX || !domain_gate_ok[domain_index] ||
        !hook->spec.domain->spec.require_all_mandatory_prepared) {
        return;
    }
    domain_prepare_failed[domain_index] = true;
    size_t released = hk_release_prepared_domain_members(
        plan, hook->spec.domain, results);
    if (prepared) *prepared -= released;
    if (failed) *failed += released;
}

static void hk_plan_record_prepare_attempt(
    const hk_plan_t *plan,
    size_t hook_index,
    hk_prepare_result_t result,
    hk_prepare_diag_t *diag,
    hk_hook_result_t *results,
    const bool *domain_gate_ok,
    bool *domain_prepare_failed,
    size_t *prepared,
    size_t *failed)
{
    struct hk_hook *hook = plan->hooks[hook_index];
    hk_hook_result_t *out = &results[hook_index];

    result = hk_hook_apply_prepare_result(hook, result, diag, out, prepared,
                                          failed);

    if (result == HK_PREPARE_FAILED) {
        hk_plan_note_mandatory_domain_failure(
            plan, hook, domain_gate_ok, domain_prepare_failed, results,
            prepared, failed);
    }
}

// Attempts preparation for every hook that got a route at analyze time
// (HK_OUTCOME_ANALYZED) and whose domain's mandatory gate (above) is
// satisfied. Hooks that stayed NO_ROUTE, or whose domain gate is blocked,
// are left without a prepare_one attempt -- domain-gated hooks are marked
// HK_OUTCOME_FAILED_SAFE (nothing was touched; the gate refused before any
// attempt, not after a failed one) rather than silently carrying forward
// ANALYZED, since ANALYZED would misreport them as still having a live,
// attemptable route.
hk_status_t hk_plan_prepare(hk_plan_t *plan, hk_report_t **out_report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_ANALYZED) {
        return HK_STATUS_INVALID_STATE;
    }

    hk_report_t *report = hk_report_create(plan->hook_count);
    if (!report) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    hk_hook_result_t *results = report->results;

    bool *domain_gate_ok = NULL;
    bool *domain_prepare_failed = NULL;
    if (plan->domain_count > 0) {
        domain_gate_ok = (bool *)malloc(plan->domain_count * sizeof(bool));
        if (!domain_gate_ok) {
            hk_report_release(report);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        domain_prepare_failed = (bool *)calloc(plan->domain_count, sizeof(bool));
        if (!domain_prepare_failed) {
            free(domain_gate_ok);
            hk_report_release(report);
            return HK_STATUS_OUT_OF_MEMORY;
        }
        for (size_t d = 0; d < plan->domain_count; d++) {
            domain_gate_ok[d] = hk_domain_mandatory_gate_satisfied(plan, plan->domains[d]);
        }
    }

    size_t attempted = 0, prepared = 0, failed = 0;

    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        hk_hook_result_t *out = &results[i];
        *out = hook->result;

        if (hook->result.outcome != HK_OUTCOME_ANALYZED) {
            continue;
        }

        if (hook->result.image_generation !=
            hk_image_catalog_generation(plan->runtime->catalog)) {
            out->outcome = HK_OUTCOME_STALE_PLAN;
            out->retryable = true;
            out->currently_valid = false;
            attempted++;
            failed++;
            hook->result = *out;
            hk_plan_note_mandatory_domain_failure(
                plan, hook, domain_gate_ok, domain_prepare_failed, results,
                &prepared, &failed);
            continue;
        }

        // Counts as attempted whether or not the domain gate below ends up
        // refusing it: the plan DID process this hook, the gate is just an
        // earlier, cheaper failure point than calling prepare_one -- not
        // "never touched" the way an upstream NO_ROUTE hook is. Getting
        // this wrong (counting gate-blocked hooks as failed but not
        // attempted) breaks the failed<=attempted assumption the
        // PREPARED/PARTIAL/FAILED rollup below depends on -- caught for
        // real by test_domain_gate.c's test_gate_on_blocks_whole_domain,
        // not spotted by inspection.
        attempted++;

        size_t domain_index = hk_plan_domain_index(plan, hook->spec.domain);
        bool gate_blocked = domain_index != SIZE_MAX &&
            (!domain_gate_ok[domain_index] || domain_prepare_failed[domain_index]);
        if (gate_blocked) {
            out->outcome = HK_OUTCOME_FAILED_SAFE;
            failed++;
            hook->result = *out;
            continue;
        }

        // Keep the assignment safe if a retry path ever revisits this loop.
        hk_hook_release_prepared(hook);

        hk_prepare_diag_t diag;
        hk_prepare_result_t result = hk_hook_dispatch_prepare(hook, &diag);
        hk_plan_record_prepare_attempt(
            plan, i, result, &diag, results, domain_gate_ok,
            domain_prepare_failed, &prepared, &failed);
    }
    free(domain_gate_ok);
    free(domain_prepare_failed);

    hk_publish_report(plan->runtime, report, out_report);
    if (failed == 0) {
        plan->state = HK_PLAN_PREPARED;
    } else if (prepared == 0 && attempted > 0) {
        plan->state = HK_PLAN_FAILED;
    } else {
        plan->state = HK_PLAN_PARTIAL;
    }
    return HK_STATUS_OK;
}

// Judgment call, stated: accepts HK_PLAN_PREPARED *or* HK_PLAN_PARTIAL --
// the spec's DRAFT -> ANALYZED -> PREPARING -> PREPARED -> COMMITTING ->
// COMMITTED text (section 6.25) only describes the happy path, but a
// PARTIAL plan has real hooks that DID prepare successfully and are worth
// committing; refusing commit outright just because some other hook
// failed to prepare would be less useful than the spec's own domain-gate
// language (section 15.1) implies is intended once it's implemented.
//
// No fallback-after-partial-mutation logic exists here (invariant #4:
// "another route may be attempted only after HK_MUTATION_NONE") because
// there IS no fallback mechanism yet -- each hook has exactly one
// matched_engine, fixed at analyze time, and commit either succeeds or
// fails with that one engine. The invariant is vacuously satisfied (there
// is nothing to violate it), which is different from having correctly
// implemented multi-engine retry -- stated so this isn't mistaken for
// that once a second engine per hook becomes possible.
static bool hk_commit_dependencies_processed(const struct hk_hook *hook,
                                             const bool *processed) {
    for (size_t i = 0; i < hook->spec.commit_after_count; i++) {
        if (!processed[hook->spec.commit_after[i]->plan_index]) {
            return false;
        }
    }
    return true;
}

static uint32_t hk_hook_domain_order(const struct hk_hook *hook) {
    return hook->spec.domain ? hook->spec.domain->spec.domain_order : 0;
}

static bool hk_commit_order_before(const struct hk_hook *left,
                                   size_t left_index,
                                   const struct hk_hook *right,
                                   size_t right_index) {
    uint32_t left_domain = hk_hook_domain_order(left);
    uint32_t right_domain = hk_hook_domain_order(right);
    if (left_domain != right_domain) return left_domain < right_domain;
    if (left->spec.commit_order != right->spec.commit_order) {
        return left->spec.commit_order < right->spec.commit_order;
    }
    return left_index < right_index;
}

// Produces a stable topological order for hooks that prepared. Dependencies
// outrank numeric domain/hook order; equal keys retain add order. A cycle is
// impossible through the public add path, but returning false keeps internal
// misuse safe.
static bool hk_build_commit_order(const hk_plan_t *plan,
                                  size_t **out_order,
                                  size_t *out_count) {
    *out_order = NULL;
    *out_count = 0;
    if (plan->hook_count == 0) return true;

    size_t *order = (size_t *)malloc(plan->hook_count * sizeof(*order));
    if (!order) {
        return false;
    }

    size_t prepared_count = 0;
    bool simple_order = true;
    bool have_order_key = false;
    uint32_t simple_domain_order = 0;
    uint32_t simple_commit_order = 0;
    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        if (hook->result.outcome == HK_OUTCOME_PREPARED) {
            prepared_count++;
            if (hook->spec.commit_after_count != 0) {
                simple_order = false;
            }
            uint32_t domain_order = hk_hook_domain_order(hook);
            if (!have_order_key) {
                simple_domain_order = domain_order;
                simple_commit_order = hook->spec.commit_order;
                have_order_key = true;
            } else if (domain_order != simple_domain_order ||
                       hook->spec.commit_order != simple_commit_order) {
                simple_order = false;
            }
        }
    }

    // The common case has no dependency edges and one ordering key. Add order
    // is already the required stable order, so avoid the general O(n^2)
    // topological selection below.
    if (simple_order) {
        size_t output = 0;
        for (size_t i = 0; i < plan->hook_count; i++) {
            if (plan->hooks[i]->result.outcome == HK_OUTCOME_PREPARED) {
                order[output++] = i;
            }
        }
        *out_order = order;
        *out_count = prepared_count;
        return true;
    }

    bool *processed = (bool *)calloc(plan->hook_count, sizeof(*processed));
    if (!processed) {
        free(order);
        return false;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        if (plan->hooks[i]->result.outcome != HK_OUTCOME_PREPARED) {
            // A dependency that never prepared is settled; its dependent is
            // refused before dispatch rather than silently installed.
            processed[i] = true;
        }
    }

    for (size_t step = 0; step < prepared_count; step++) {
        size_t best = plan->hook_count;
        for (size_t i = 0; i < plan->hook_count; i++) {
            struct hk_hook *candidate = plan->hooks[i];
            if (processed[i] || candidate->result.outcome != HK_OUTCOME_PREPARED ||
                !hk_commit_dependencies_processed(candidate, processed)) {
                continue;
            }
            if (best == plan->hook_count ||
                hk_commit_order_before(candidate, i, plan->hooks[best], best)) {
                best = i;
            }
        }
        if (best == plan->hook_count) {
            free(order);
            free(processed);
            return false;
        }
        processed[best] = true;
        order[step] = best;
    }

    free(processed);
    *out_order = order;
    *out_count = prepared_count;
    return true;
}

// A mandatory domain is an atomic preparation/revalidation boundary: before
// its first mutating primitive, every mandatory member must still be
// prepared, current, and dependency-ready. This is intentionally a small
// O(n^2) scan over a plan rather than another persistent index -- plans are
// short-lived and the index would buy complexity without buying correctness.
static bool hk_commit_dependency_ready_for_domain(
    const struct hk_hook *hook,
    const struct hk_domain *domain)
{
    for (size_t i = 0; i < hook->spec.commit_after_count; i++) {
        const struct hk_hook *dependency =
            (const struct hk_hook *)hook->spec.commit_after[i];
        if (dependency->result.outcome == HK_OUTCOME_ACTIVE) {
            continue;
        }
        // A prepared dependency in this same domain is valid at the domain
        // boundary; the topological commit order guarantees it is dispatched
        // before this dependent. A prepared dependency in another domain
        // must already be ACTIVE by the time this domain begins.
        if (dependency->spec.domain == domain &&
            dependency->result.outcome == HK_OUTCOME_PREPARED) {
            continue;
        }
        return false;
    }
    return true;
}

static bool hk_engine_ids_equal(const char *left, const char *right) {
    if (!left || !right) {
        return left == right;
    }
    return strcmp(left, right) == 0;
}

static void hk_plan_set_ownership_error(hk_hook_result_t *out,
                                        hk_outcome_t outcome,
                                        const char *message) {
    out->outcome = outcome;
    out->mutation = HK_MUTATION_NONE;
    out->retryable = false;
    out->currently_valid = true;
    hk_result_set_error(out, "core", message, HK_STATUS_INVALID_STATE);
}

// Re-reads one mandatory member's owner and target. On a change, settles the
// member with the reason and returns false.
static bool hk_domain_member_is_current(struct hk_hook *hook,
                                        hk_hook_result_t *out) {
    hk_ownership_state_t ownership;
    hk_ownership_lock();
    hk_ownership_lookup_locked(hook->target_key, hook->target_key_size,
                               &ownership);
    const bool allowed = hk_hook_ownership_allows(hook, &ownership);
    const bool current = allowed && hk_hook_dispatch_revalidate(hook, &ownership);
    hk_ownership_unlock();
    if (current) {
        return true;
    }

    *out = hook->result;
    if (!allowed) {
        hk_plan_set_ownership_error(out, HK_OUTCOME_CONFLICT,
                                    HK_OWNERSHIP_CONFLICT);
    } else {
        hk_plan_set_ownership_error(out, HK_OUTCOME_STALE_PLAN,
                                    "target changed after preparation");
        out->retryable = true;
        out->currently_valid = false;
    }
    hook->result = *out;
    return false;
}

// Mark every prepared member of a domain before any member is dispatched.
// The mandatory member that caused the refusal keeps a specific stale result
// when possible; its prepared siblings receive a safe refusal instead of
// being allowed to mutate after the domain's invariant has failed.
static size_t hk_mark_domain_commit_preflight_failed(
    const hk_plan_t *plan,
    const struct hk_domain *domain,
    hk_hook_result_t *results)
{
    const uint64_t generation = hk_image_catalog_generation(
        plan->runtime->catalog);
    size_t marked = 0;
    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        if (hook->spec.domain != domain ||
            hook->result.outcome != HK_OUTCOME_PREPARED) {
            continue;
        }

        hk_hook_result_t *out = &results[i];
        *out = hook->result;
        out->mutation = HK_MUTATION_NONE;
        out->error_domain.data = "core";
        out->error_domain.length = 4;
        out->error_code = HK_STATUS_INVALID_STATE;
        if (hook->result.image_generation != generation) {
            out->outcome = HK_OUTCOME_STALE_PLAN;
            out->retryable = true;
            out->currently_valid = false;
            out->error_message.data = "mandatory domain member became stale";
        } else {
            out->outcome = HK_OUTCOME_FAILED_SAFE;
            out->retryable = false;
            out->currently_valid = true;
            out->error_message.data =
                "mandatory domain preflight did not pass";
        }
        out->error_message.length = strlen(out->error_message.data);
        hook->result = *out;
        marked++;
    }
    return marked;
}

// Runs before a domain's first write. Returns how many members it refused;
// zero means the domain may start. Another thread can still change a target
// after this returns, so hk_commit_one repeats the checks for each hook.
static size_t hk_domain_commit_preflight(const hk_plan_t *plan,
                                         const struct hk_domain *domain,
                                         hk_hook_result_t *results)
{
    const uint64_t generation = hk_image_catalog_generation(
        plan->runtime->catalog);
    for (size_t i = 0; i < plan->hook_count; i++) {
        struct hk_hook *hook = plan->hooks[i];
        if (hook->spec.domain != domain ||
            hook->spec.role != HK_OPERATION_MANDATORY) {
            continue;
        }
        if (hook->result.outcome != HK_OUTCOME_PREPARED ||
            hook->result.image_generation != generation ||
            !hk_commit_dependency_ready_for_domain(hook, domain)) {
            return hk_mark_domain_commit_preflight_failed(plan, domain, results);
        }
        if (!hk_domain_member_is_current(hook, &results[i])) {
            return 1 + hk_mark_domain_commit_preflight_failed(plan, domain,
                                                              results);
        }
    }
    return 0;
}

hk_status_t hk_plan_commit(hk_plan_t *plan, hk_report_t **out_report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_PREPARED && plan->state != HK_PLAN_PARTIAL) {
        return HK_STATUS_INVALID_STATE;
    }

    // Everything this commit needs to report is allocated here, before the
    // first write, so OUT_OF_MEMORY always means nothing was touched.
    hk_report_t *report = hk_report_create_with_ledger(plan->hook_count);
    if (!report) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    size_t *commit_order = NULL;
    size_t commit_count = 0;
    if (!hk_build_commit_order(plan, &commit_order, &commit_count)) {
        hk_report_release(report);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    // commit_order only visits hooks that reached PREPARED. Seed every slot so
    // the already-settled ones keep their pre-commit outcome.
    hk_hook_result_t *results = report->results;
    for (size_t i = 0; i < plan->hook_count; i++) {
        results[i] = plan->hooks[i]->result;
    }
    size_t attempted = 0, active = 0, failed = 0;

    for (size_t order_index = 0; order_index < commit_count; order_index++) {
        size_t i = commit_order[order_index];
        struct hk_hook *hook = plan->hooks[i];
        hk_hook_result_t *out = &results[i];
        *out = hook->result;

        if (hook->result.outcome != HK_OUTCOME_PREPARED) {
            continue;
        }

        if (hook->spec.domain) {
            bool domain_seen = false;
            for (size_t previous = 0; previous < order_index; previous++) {
                if (plan->hooks[commit_order[previous]]->spec.domain ==
                    hook->spec.domain) {
                    domain_seen = true;
                    break;
                }
            }
            const size_t refused = domain_seen ? 0 : hk_domain_commit_preflight(
                plan, hook->spec.domain, results);
            if (refused != 0) {
                attempted += refused;
                failed += refused;
                continue;
            }
        }

        if (hook->result.image_generation !=
            hk_image_catalog_generation(plan->runtime->catalog)) {
            out->outcome = HK_OUTCOME_STALE_PLAN;
            out->retryable = true;
            out->currently_valid = false;
            attempted++;
            failed++;
            hook->result = *out;
            continue;
        }
        attempted++;

        bool dependencies_active = true;
        for (size_t d = 0; d < hook->spec.commit_after_count; d++) {
            const struct hk_hook *dependency =
                (const struct hk_hook *)hook->spec.commit_after[d];
            if (dependency->result.outcome != HK_OUTCOME_ACTIVE) {
                dependencies_active = false;
                break;
            }
        }
        if (!dependencies_active) {
            out->outcome = HK_OUTCOME_FAILED_SAFE;
            out->mutation = HK_MUTATION_NONE;
            out->retryable = false;
            out->currently_valid = true;
            hk_result_set_error(out, "core",
                                "commit dependency did not become active",
                                HK_STATUS_INVALID_STATE);
            failed++;
            hook->result = *out;
            continue;
        }

        hk_commit_one(plan->runtime, plan->plan_id, hook, out,
                      report->artifacts, &active, &failed);
    }

    free(commit_order);
    hk_publish_report(plan->runtime, report, out_report);
    if (failed == 0) {
        plan->state = HK_PLAN_COMMITTED;
    } else if (active == 0 && attempted > 0) {
        plan->state = HK_PLAN_FAILED;
    } else {
        plan->state = HK_PLAN_PARTIAL;
    }
    return HK_STATUS_OK;
}

const hk_original_slot_t *hk_hook_original_slot(const hk_hook_t *hook) {
    return hook && hook->installation ? &hook->installation->slot : NULL;
}

const hk_installed_hook_t *hk_hook_installed_handle(const hk_hook_t *hook) {
    return hook && hook->result.original_available ? hook->installation : NULL;
}
