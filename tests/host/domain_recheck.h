// Shared check for ARCHITECTURE.md invariant 3: when a mandatory member's
// target changes after preparation, its domain is refused before any member
// writes. Each engine's wired test runs it against the real engine.

#ifndef HK_TEST_DOMAIN_RECHECK_H
#define HK_TEST_DOMAIN_RECHECK_H

#include <assert.h>
#include <stdint.h>
#include <string.h>

#include "../../src/core/HKEngineInternal.h"
#include "../../src/core/HKPlanInternal.h"

static unsigned g_first_commits;

static hk_engine_capabilities_t first_member_describe(void) {
    hk_engine_capabilities_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.engine_id = "domain-first-member";
    caps.target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_MEMORY_PATCH);
    caps.achievable_reach = HK_REACH_EXACT_MEMORY;
    return caps;
}

static hk_prepare_result_t first_member_prepare(void *ctx,
                                                const hk_hook_spec_t *spec,
                                                void **out_prepared,
                                                hk_prepare_diag_t *diag) {
    (void)ctx; (void)spec; (void)diag;
    *out_prepared = NULL;
    return HK_PREPARE_OK;
}

static hk_mutation_state_t first_member_commit(void *ctx,
                                               const hk_hook_spec_t *spec,
                                               void *prepared,
                                               hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared; (void)sink;
    g_first_commits++;
    return HK_MUTATION_COMPLETE;
}

static const hk_engine_vtable_t g_first_member_engine = {
    .describe = first_member_describe,
    .prepare_one_ctx_status = first_member_prepare,
    .commit_one_ctx = first_member_commit,
};

// Commits `spec` as the second member of a mandatory domain, first with one
// byte at `captured` changed after preparation, then unchanged. `spec` must
// not be a memory patch. Its engine must already be registered on `rt`.
static void check_domain_recheck(hk_runtime_t *rt, hk_hook_spec_t spec,
                                 void *captured) {
    static const uint8_t byte = 0;
    assert(hk_runtime_register_engine_for_testing(rt, &g_first_member_engine));

    for (int changed = 1; changed >= 0; changed--) {
        hk_plan_t *plan = NULL;
        assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

        hk_domain_spec_t domain_spec;
        memset(&domain_spec, 0, sizeof(domain_spec));
        domain_spec.struct_size = sizeof(domain_spec);
        domain_spec.struct_version = HK_ABI_VERSION_3_0;
        domain_spec.stable_domain_id = "domain.recheck";
        domain_spec.require_all_mandatory_prepared = true;
        hk_domain_t *domain = NULL;
        assert(hk_plan_define_domain(plan, &domain_spec, &domain) == HK_STATUS_OK);

        hk_hook_spec_t first_spec;
        memset(&first_spec, 0, sizeof(first_spec));
        first_spec.struct_size = sizeof(first_spec);
        first_spec.struct_version = HK_ABI_VERSION_3_0;
        first_spec.stable_hook_id = "domain.first";
        first_spec.target_kind = HK_TARGET_MEMORY_PATCH;
        first_spec.target.memory.struct_size = sizeof(first_spec.target.memory);
        first_spec.target.memory.struct_version = HK_ABI_VERSION_3_0;
        first_spec.target.memory.address = (uintptr_t)&byte;
        first_spec.target.memory.size = 1;
        first_spec.target.memory.expected_bytes = (hk_bytes_view_t){ .data = &byte, .size = 1 };
        first_spec.target.memory.replacement_bytes = (hk_bytes_view_t){ .data = &byte, .size = 1 };
        first_spec.required_reach = HK_REACH_EXACT_MEMORY;
        first_spec.role = HK_OPERATION_MANDATORY;
        first_spec.domain = domain;
        spec.role = HK_OPERATION_MANDATORY;
        spec.domain = domain;

        hk_hook_t *first = NULL, *second = NULL;
        assert(hk_plan_add_hook(plan, &first_spec, &first) == HK_STATUS_OK);
        assert(hk_plan_add_hook(plan, &spec, &second) == HK_STATUS_OK);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        assert(first->result.outcome == HK_OUTCOME_PREPARED);
        assert(second->result.outcome == HK_OUTCOME_PREPARED);

        g_first_commits = 0;
        *(uint8_t *)captured ^= (uint8_t)changed;
        assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
        if (changed) {
            *(uint8_t *)captured ^= 1u;
            assert(g_first_commits == 0);
            assert(first->result.outcome == HK_OUTCOME_FAILED_SAFE);
            assert(second->result.outcome == HK_OUTCOME_STALE_PLAN);
            assert(second->result.mutation == HK_MUTATION_NONE);
            assert(second->result.retryable);
            assert(hk_plan_state(plan) == HK_PLAN_FAILED);
        } else {
            assert(g_first_commits == 1);
            assert(second->result.outcome == HK_OUTCOME_ACTIVE);
            assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
        }
        hk_plan_release(plan);
    }
}

#endif // HK_TEST_DOMAIN_RECHECK_H
