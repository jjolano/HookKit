// Shared check that a mandatory member whose target changes after preparation
// stops its domain before any member writes. Each engine's suite runs it
// against the real engine.

#ifndef HK_TEST_DOMAIN_RECHECK_H
#define HK_TEST_DOMAIN_RECHECK_H

#include "../../src/core/HKEngineInternal.h"
#include "test_harness.h"

static unsigned g_first_commits;

static hk_prepare_result_t first_member_prepare(void *ctx, const hk_hook_spec_t *spec,
                                                void **out_prepared,
                                                hk_prepare_diag_t *diag) {
    (void)ctx; (void)spec; (void)diag;
    *out_prepared = NULL;
    return HK_PREPARE_OK;
}

static hk_mutation_state_t first_member_commit(void *ctx, const hk_hook_spec_t *spec,
                                               void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared; (void)sink;
    g_first_commits++;
    return HK_MUTATION_COMPLETE;
}

static const hk_engine_vtable_t g_first_member_engine = {
    .capabilities = {
        .engine_id = "domain-first-member",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_MEMORY_PATCH),
        .achievable_reach = HK_REACH_EXACT_MEMORY,
    },
    .prepare = first_member_prepare,
    .commit = first_member_commit,
};

// Commits `spec` as the second member of a mandatory domain, first with one
// byte at `captured` changed after preparation, then unchanged. `spec` must
// not be a memory patch. Its engine must already be registered on `rt`.
static void check_domain_recheck(hk_runtime_t *rt, hk_hook_spec_t spec, void *captured) {
    static uint8_t byte;
    assert(hk_runtime_register_engine(rt, &g_first_member_engine, NULL));

    for (int changed = 1; changed >= 0; changed--) {
        hk_plan_t *plan = test_plan(rt);
        hk_hook_spec_t first_spec =
            test_memory_spec("domain.first", &byte, &byte, &byte, 1);
        first_spec.domain = spec.domain = test_domain(plan, "domain.recheck", true);
        spec.role = HK_OPERATION_MANDATORY;
        hk_hook_t *first = test_add(plan, first_spec);
        hk_hook_t *second = test_add(plan, spec);
        test_analyze_and_prepare(plan);
        assert(hk_plan_state(plan) == HK_PLAN_PREPARED);

        g_first_commits = 0;
        *(uint8_t *)captured ^= (uint8_t)changed;
        assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
        if (changed) {
            *(uint8_t *)captured ^= 1u;
            assert(g_first_commits == 0);
            assert(test_result(first).outcome == HK_OUTCOME_FAILED_SAFE);
            const hk_hook_result_t result = test_result(second);
            assert(result.outcome == HK_OUTCOME_STALE_PLAN);
            assert(result.mutation == HK_MUTATION_NONE);
            assert(result.retryable);
            assert(hk_plan_state(plan) == HK_PLAN_FAILED);
        } else {
            assert(g_first_commits == 1);
            assert(test_result(second).outcome == HK_OUTCOME_ACTIVE);
            assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
        }
        hk_plan_release(plan);
    }
}

#endif // HK_TEST_DOMAIN_RECHECK_H
