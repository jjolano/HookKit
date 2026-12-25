// Plans: collecting domains and hooks, then driving every hook through
// analyze, prepare and commit with domain gates and commit ordering.

#include "HKPlanInternal.h"

#include <stdlib.h>
#include <string.h>

#include "HKIDs.h"
#include "HKOwnership.h"
#include "HKReportInternal.h"
#include "HKRoute.h"

// ---- hook lookup ----

static hk_hook_t *bucket(const hk_plan_t *plan, int index, uint32_t hash) {
    return plan->buckets
        ? plan->buckets[hash & (plan->hook_capacity - 1)][index] : NULL;
}

static bool has_id(const hk_plan_t *plan, const char *id) {
    const uint32_t hash = hk_hash_bytes(id, strlen(id));
    const hk_hook_t *hook = bucket(plan, HK_PLAN_BY_ID, hash);
    while (hook && (hook->index_hash[HK_PLAN_BY_ID] != hash ||
                    strcmp(hook->request.spec.stable_hook_id, id) != 0)) {
        hook = hook->index_next[HK_PLAN_BY_ID];
    }
    return hook != NULL;
}

static bool has_target(const hk_plan_t *plan, const hk_hook_t *candidate) {
    const uint32_t hash = candidate->index_hash[HK_PLAN_BY_TARGET];
    const hk_hook_t *hook = bucket(plan, HK_PLAN_BY_TARGET, hash);
    while (hook && (hook->index_hash[HK_PLAN_BY_TARGET] != hash ||
                    hook->target_key_size != candidate->target_key_size ||
                    memcmp(hook->target_key, candidate->target_key,
                           candidate->target_key_size) != 0)) {
        hook = hook->index_next[HK_PLAN_BY_TARGET];
    }
    return hook != NULL;
}

// Compares addresses only: `candidate` may be another plan's hook, or garbage.
static bool owns_hook(const hk_plan_t *plan, const hk_hook_t *candidate) {
    const hk_hook_t *hook = bucket(plan, HK_PLAN_BY_ADDRESS,
                                   hk_hash_bytes(&candidate, sizeof(candidate)));
    while (hook && hook != candidate) {
        hook = hook->index_next[HK_PLAN_BY_ADDRESS];
    }
    return hook != NULL;
}

static bool owns_domain(const hk_plan_t *plan, const hk_domain_t *candidate) {
    for (size_t i = 0; i < plan->domain_count; i++) {
        if (plan->domains[i] == candidate) {
            return true;
        }
    }
    return false;
}

static void index_hook(hk_plan_t *plan, hk_hook_t *hook) {
    for (int index = 0; index < HK_PLAN_INDEX_COUNT; index++) {
        hk_hook_t **head = &plan->buckets[
            hook->index_hash[index] & (plan->hook_capacity - 1)][index];
        hook->index_next[index] = *head;
        *head = hook;
    }
}

// Doubles the hook array and rebuilds the index. False leaves the plan as is.
static bool grow_hooks(hk_plan_t *plan) {
    const size_t capacity = plan->hook_capacity ? plan->hook_capacity * 2 : 4;
    hk_hook_t *(*buckets)[HK_PLAN_INDEX_COUNT] = calloc(capacity, sizeof(*buckets));
    if (!buckets) {
        return false;
    }
    hk_hook_t **hooks = realloc(plan->hooks, capacity * sizeof(*hooks));
    if (!hooks) {
        free(buckets);
        return false;
    }
    free(plan->buckets);
    plan->buckets = buckets;
    plan->hooks = hooks;
    plan->hook_capacity = capacity;
    for (size_t i = 0; i < plan->hook_count; i++) {
        index_hook(plan, hooks[i]);
    }
    return true;
}

// ---- draft ----

hk_status_t hk_plan_create(hk_runtime_t *runtime, const hk_plan_config_t *config,
                           hk_plan_t **out_plan) {
    if (!runtime || !out_plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_plan = NULL;
    if (config && config->struct_size < sizeof(*config)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    hk_plan_t *plan = calloc(1, sizeof(*plan));
    if (!plan) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    plan->plan_id = hk_id_generate();
    plan->runtime = runtime;
    plan->state = HK_PLAN_DRAFT;
    *out_plan = plan;
    return HK_STATUS_OK;
}

void hk_plan_release(hk_plan_t *plan) {
    if (!plan) {
        return;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        hk_hook_t *hook = plan->hooks[i];
        if (hook->result.outcome != HK_OUTCOME_PENDING ||
            !hk_runtime_adopt_pending_hook(plan->runtime, hook)) {
            hk_hook_destroy(hook);
        }
    }
    for (size_t i = 0; i < plan->domain_count; i++) {
        free(plan->domains[i]);
    }
    free(plan->hooks);
    free(plan->buckets);
    free(plan->domains);
    free(plan);
}

hk_plan_state_t hk_plan_state(const hk_plan_t *plan) {
    return plan ? plan->state : HK_PLAN_DISCARDED;
}

hk_status_t hk_plan_define_domain(hk_plan_t *plan, const hk_domain_spec_t *spec,
                                  hk_domain_t **out_domain) {
    if (out_domain) {
        *out_domain = NULL;
    }
    if (!plan || !spec || !out_domain) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_DRAFT) {
        return HK_STATUS_INVALID_STATE;
    }
    if (spec->struct_size < sizeof(*spec) || !spec->stable_domain_id) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < plan->domain_count; i++) {
        if (strcmp(plan->domains[i]->stable_id, spec->stable_domain_id) == 0) {
            return HK_STATUS_INVALID_ARGUMENT;
        }
    }

    if (plan->domain_count == plan->domain_capacity) {
        const size_t capacity = plan->domain_capacity ? plan->domain_capacity * 2 : 4;
        struct hk_domain **grown =
            realloc(plan->domains, capacity * sizeof(*grown));
        if (!grown) {
            return HK_STATUS_OUT_OF_MEMORY;
        }
        plan->domains = grown;
        plan->domain_capacity = capacity;
    }
    const size_t id_size = strlen(spec->stable_domain_id) + 1;
    struct hk_domain *domain = calloc(1, sizeof(*domain) + id_size);
    if (!domain) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    memcpy(domain->stable_id, spec->stable_domain_id, id_size);
    domain->spec = *spec;
    domain->spec.stable_domain_id = domain->stable_id;
    plan->domains[plan->domain_count++] = domain;
    *out_domain = domain;
    return HK_STATUS_OK;
}

static bool spec_is_valid(const hk_plan_t *plan, const hk_hook_spec_t *spec) {
    if (spec->struct_size < sizeof(*spec) || !spec->stable_hook_id ||
        has_id(plan, spec->stable_hook_id)) {
        return false;
    }
    // A patch that does not say what it expects to find cannot be revalidated.
    if (spec->target_kind == HK_TARGET_MEMORY_PATCH &&
        !spec->target.memory.expected_bytes.data) {
        return false;
    }
    if (spec->original_requirement == HK_ORIGINAL_CALLABLE_CONTINUATION &&
        spec->continuation_policy == HK_CONTINUATION_FORBIDDEN) {
        return false;
    }
    if (spec->domain && !owns_domain(plan, spec->domain)) {
        return false;
    }
    if (spec->commit_after_count > 0 && !spec->commit_after) {
        return false;
    }
    // Dependencies can only name earlier hooks, so they never form a cycle.
    for (size_t i = 0; i < spec->commit_after_count; i++) {
        if (!owns_hook(plan, spec->commit_after[i])) {
            return false;
        }
    }
    return true;
}

hk_status_t hk_plan_add_hook(hk_plan_t *plan, const hk_hook_spec_t *spec,
                             hk_hook_t **out_hook) {
    if (out_hook) {
        *out_hook = NULL;
    }
    if (!plan || !spec || !out_hook) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != HK_PLAN_DRAFT) {
        return HK_STATUS_INVALID_STATE;
    }
    if (!spec_is_valid(plan, spec)) {
        return HK_STATUS_INVALID_ARGUMENT;
    }

    hk_hook_t *hook = NULL;
    hk_status_t status = hk_hook_create(spec, &hook);
    if (status != HK_STATUS_OK) {
        return status;
    }
    hook->index_hash[HK_PLAN_BY_ID] =
        hk_hash_bytes(spec->stable_hook_id, strlen(spec->stable_hook_id));
    hook->index_hash[HK_PLAN_BY_TARGET] =
        hk_hash_bytes(hook->target_key, hook->target_key_size);
    hook->index_hash[HK_PLAN_BY_ADDRESS] = hk_hash_bytes(&hook, sizeof(hook));
    // Hooks of one plan prepare against the same state, so they cannot chain.
    if (has_target(plan, hook)) {
        hk_hook_destroy(hook);
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->hook_count == plan->hook_capacity && !grow_hooks(plan)) {
        hk_hook_destroy(hook);
        return HK_STATUS_OUT_OF_MEMORY;
    }
    index_hook(plan, hook);
    hook->plan_index = plan->hook_count;
    plan->hooks[plan->hook_count++] = hook;
    *out_hook = hook;
    return HK_STATUS_OK;
}

// ---- phases ----

// Checks that the plan is in one of the two states a phase accepts and, if it
// needs one, creates its report.
static hk_status_t begin_phase(const hk_plan_t *plan, hk_plan_state_t accepted,
                               hk_plan_state_t also_accepted, bool needs_report,
                               hk_report_t **out_report, hk_report_t **report) {
    if (out_report) {
        *out_report = NULL;
    }
    if (!plan) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (plan->state != accepted && plan->state != also_accepted) {
        return HK_STATUS_INVALID_STATE;
    }
    if (!needs_report) {
        return HK_STATUS_OK;
    }
    *report = hk_report_create(plan->hook_count);
    return *report ? HK_STATUS_OK : HK_STATUS_OUT_OF_MEMORY;
}

static void finish_phase(hk_plan_t *plan, hk_report_t *report,
                         hk_report_t **out_report) {
    if (!report) {
        return;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        report->results[i] = plan->hooks[i]->result;
    }
    hk_report_publish(report, &plan->runtime->artifacts, out_report);
}

static hk_plan_state_t rollup(size_t succeeded, size_t failed,
                              hk_plan_state_t all_succeeded) {
    if (failed == 0) {
        return all_succeeded;
    }
    return succeeded == 0 ? HK_PLAN_FAILED : HK_PLAN_PARTIAL;
}

static bool is_stale(const hk_plan_t *plan, const hk_hook_t *hook) {
    return hook->result.image_generation !=
           hk_image_catalog_generation(plan->runtime->catalog);
}

static void analyze_hook(const hk_plan_t *plan, hk_hook_t *hook) {
    const hk_runtime_t *runtime = plan->runtime;
    const hk_hook_spec_t *spec = &hook->request.spec;
    hk_hook_result_t *result = &hook->result;
    result->plan_id = plan->plan_id;
    result->runtime_owner_id = runtime->owner_id;
    result->image_generation = hk_image_catalog_generation(runtime->catalog);

    hk_reachability_t reach = 0;
    const hk_registered_engine_t *route = hk_route_select(runtime, spec, &reach);
    result->achieved_reach = reach;
    result->unmet_preferred_reach = spec->preferred_reach & ~reach;
    if (!route) {
        hk_hook_settle(hook, HK_OUTCOME_NO_ROUTE, NULL);
        // Nothing was looked for yet, so nothing is known to be missing.
        result->currently_valid = true;
        return;
    }
    hook->engine = route->engine;
    hook->engine_ctx = route->ctx;
    const hk_engine_capabilities_t *caps = &route->engine->capabilities;
    result->diagnostic_engine_id = hk_string_view(caps->engine_id);
    result->declared_prepare_effects = caps->prepare_effects;
    result->declared_commit_effects = caps->commit_effects;
    hk_hook_settle(hook, HK_OUTCOME_ANALYZED, NULL);
}

hk_status_t hk_plan_analyze(hk_plan_t *plan, hk_report_t **out_report) {
    hk_report_t *report = NULL;
    hk_status_t status = begin_phase(plan, HK_PLAN_DRAFT, HK_PLAN_DRAFT,
                                     out_report != NULL, out_report, &report);
    if (status != HK_STATUS_OK) {
        return status;
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        analyze_hook(plan, plan->hooks[i]);
    }
    plan->state = HK_PLAN_ANALYZED;
    finish_phase(plan, report, out_report);
    return HK_STATUS_OK;
}

static bool is_mandatory(const hk_hook_t *hook) {
    return hook->request.spec.domain &&
           hook->request.spec.role == HK_OPERATION_MANDATORY;
}

// Refuses a domain whose mandatory member failed: nothing in it was written
// yet, so members that did prepare give their resources back.
static void block_domain(const hk_plan_t *plan, struct hk_domain *domain) {
    domain->blocked = true;
    for (size_t i = 0; i < plan->hook_count; i++) {
        hk_hook_t *hook = plan->hooks[i];
        if (hook->request.spec.domain == domain &&
            hook->result.outcome == HK_OUTCOME_PREPARED) {
            hk_hook_release_prepared(hook);
            hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE,
                           "mandatory domain preparation failed");
            hook->result.currently_valid = false;
        }
    }
}

static bool failed_to_prepare(const hk_hook_t *hook) {
    return hook->result.outcome == HK_OUTCOME_FAILED_SAFE ||
           hook->result.outcome == HK_OUTCOME_STALE_PLAN;
}

hk_status_t hk_plan_prepare(hk_plan_t *plan, hk_report_t **out_report) {
    hk_report_t *report = NULL;
    hk_status_t status = begin_phase(plan, HK_PLAN_ANALYZED, HK_PLAN_ANALYZED,
                                     out_report != NULL, out_report, &report);
    if (status != HK_STATUS_OK) {
        return status;
    }

    for (size_t i = 0; i < plan->hook_count; i++) {
        const hk_hook_t *hook = plan->hooks[i];
        if (is_mandatory(hook) && hook->result.outcome != HK_OUTCOME_ANALYZED &&
            hook->request.spec.domain->spec.require_all_mandatory_prepared) {
            hook->request.spec.domain->blocked = true;
        }
    }
    for (size_t i = 0; i < plan->hook_count; i++) {
        hk_hook_t *hook = plan->hooks[i];
        struct hk_domain *domain = hook->request.spec.domain;
        if (hook->result.outcome != HK_OUTCOME_ANALYZED) {
            continue;
        }
        if (is_stale(plan, hook)) {
            hk_hook_settle(hook, HK_OUTCOME_STALE_PLAN, NULL);
        } else if (domain && domain->blocked) {
            hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE, NULL);
        } else {
            hk_hook_prepare(hook);
        }
        if (is_mandatory(hook) && failed_to_prepare(hook) &&
            domain->spec.require_all_mandatory_prepared) {
            block_domain(plan, domain);
        }
    }

    size_t prepared = 0, failed = 0;
    for (size_t i = 0; i < plan->hook_count; i++) {
        prepared += plan->hooks[i]->result.outcome == HK_OUTCOME_PREPARED;
        failed += failed_to_prepare(plan->hooks[i]);
    }
    plan->state = rollup(prepared, failed, HK_PLAN_PREPARED);
    finish_phase(plan, report, out_report);
    return HK_STATUS_OK;
}

// ---- commit ----

static uint32_t domain_order(const hk_hook_t *hook) {
    return hook->request.spec.domain
        ? hook->request.spec.domain->spec.domain_order : 0;
}

static int compare_commit_order(const void *left, const void *right) {
    const hk_hook_t *a = *(hk_hook_t *const *)left;
    const hk_hook_t *b = *(hk_hook_t *const *)right;
    if (domain_order(a) != domain_order(b)) {
        return domain_order(a) < domain_order(b) ? -1 : 1;
    }
    if (a->request.spec.commit_order != b->request.spec.commit_order) {
        return a->request.spec.commit_order < b->request.spec.commit_order ? -1 : 1;
    }
    return (a->plan_index > b->plan_index) - (a->plan_index < b->plan_index);
}

// A dependency that never prepared has nothing to wait for; its dependent is
// refused when its turn comes.
static bool dependencies_scheduled(const hk_hook_t *hook) {
    for (size_t i = 0; i < hook->request.spec.commit_after_count; i++) {
        const hk_hook_t *dependency = hook->request.spec.commit_after[i];
        if (dependency->result.outcome == HK_OUTCOME_PREPARED &&
            !dependency->commit_scheduled) {
            return false;
        }
    }
    return true;
}

// Orders the prepared hooks by domain, commit order and age, except that a hook
// always follows its dependencies. NULL when out of memory.
static hk_hook_t **schedule_commit(const hk_plan_t *plan, size_t *out_count) {
    hk_hook_t **order = malloc((plan->hook_count + 1) * sizeof(*order));
    if (!order) {
        return NULL;
    }
    size_t count = 0;
    for (size_t i = 0; i < plan->hook_count; i++) {
        if (plan->hooks[i]->result.outcome == HK_OUTCOME_PREPARED) {
            order[count++] = plan->hooks[i];
        }
    }
    qsort(order, count, sizeof(*order), compare_commit_order);
    for (size_t i = 0; i < count; i++) {
        size_t next = i;
        while (!dependencies_scheduled(order[next])) {
            next++;
        }
        hk_hook_t *hook = order[next];
        memmove(&order[i + 1], &order[i], (next - i) * sizeof(*order));
        order[i] = hook;
        hook->commit_scheduled = true;
    }
    *out_count = count;
    return order;
}

// Dependencies must be active by now; ones in `same_domain` may also still be
// prepared, since the schedule puts them first.
static bool dependencies_ready(const hk_hook_t *hook,
                               const struct hk_domain *same_domain) {
    for (size_t i = 0; i < hook->request.spec.commit_after_count; i++) {
        const hk_hook_t *dependency = hook->request.spec.commit_after[i];
        const bool upcoming = same_domain &&
            dependency->request.spec.domain == same_domain &&
            dependency->result.outcome == HK_OUTCOME_PREPARED;
        if (dependency->result.outcome != HK_OUTCOME_ACTIVE && !upcoming) {
            return false;
        }
    }
    return true;
}

// Runs before a domain's first write: every mandatory member must still be
// installable, or none of the domain is. Another thread can still change a
// target afterwards, so each hook's commit checks again.
static bool domain_may_commit(const hk_plan_t *plan, const struct hk_domain *domain) {
    bool may_commit = true;
    for (size_t i = 0; may_commit && i < plan->hook_count; i++) {
        hk_hook_t *hook = plan->hooks[i];
        if (hook->request.spec.domain == domain && is_mandatory(hook)) {
            may_commit = hook->result.outcome == HK_OUTCOME_PREPARED &&
                         !is_stale(plan, hook) &&
                         dependencies_ready(hook, domain) &&
                         hk_hook_revalidate(hook);
        }
    }
    for (size_t i = 0; !may_commit && i < plan->hook_count; i++) {
        hk_hook_t *hook = plan->hooks[i];
        if (hook->request.spec.domain != domain ||
            hook->result.outcome != HK_OUTCOME_PREPARED) {
            continue;
        }
        if (is_stale(plan, hook)) {
            hk_hook_settle(hook, HK_OUTCOME_STALE_PLAN,
                           "mandatory domain member became stale");
        } else {
            hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE,
                           "mandatory domain preflight did not pass");
        }
    }
    return may_commit;
}

hk_status_t hk_plan_commit(hk_plan_t *plan, hk_report_t **out_report) {
    // A partly prepared plan still commits the hooks that did prepare. The report
    // is where they record their artifacts.
    hk_report_t *report = NULL;
    hk_status_t status = begin_phase(plan, HK_PLAN_PREPARED, HK_PLAN_PARTIAL,
                                     true, out_report, &report);
    if (status != HK_STATUS_OK) {
        return status;
    }
    size_t count = 0;
    hk_hook_t **order = schedule_commit(plan, &count);
    if (!order) {
        hk_report_release(report);
        return HK_STATUS_OUT_OF_MEMORY;
    }

    size_t active = 0;
    for (size_t i = 0; i < count; i++) {
        hk_hook_t *hook = order[i];
        struct hk_domain *domain = hook->request.spec.domain;
        if (domain && !domain->commit_started) {
            domain->commit_started = true;
            (void)domain_may_commit(plan, domain);
        }
        if (hook->result.outcome != HK_OUTCOME_PREPARED) {
            continue;
        }
        if (is_stale(plan, hook)) {
            hk_hook_settle(hook, HK_OUTCOME_STALE_PLAN, NULL);
        } else if (!dependencies_ready(hook, NULL)) {
            hk_hook_settle(hook, HK_OUTCOME_FAILED_SAFE,
                           "commit dependency did not become active");
        } else {
            hk_hook_commit(hook, plan->runtime->catalog, report->artifacts);
        }
        active += hook->result.outcome == HK_OUTCOME_ACTIVE;
    }
    free(order);
    plan->state = rollup(active, count - active, HK_PLAN_COMMITTED);
    finish_phase(plan, report, out_report);
    return HK_STATUS_OK;
}

// ---- hook accessors ----

hk_status_t hk_hook_copy_result(const hk_hook_t *hook, hk_hook_result_t *out_result) {
    if (!hook || !out_result) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_result = hook->result;
    return HK_STATUS_OK;
}

const hk_original_slot_t *hk_hook_original_slot(const hk_hook_t *hook) {
    return hook && hook->installation ? &hook->installation->slot : NULL;
}

const hk_installed_hook_t *hk_hook_installed_handle(const hk_hook_t *hook) {
    return hook && hook->result.original_available ? hook->installation : NULL;
}
