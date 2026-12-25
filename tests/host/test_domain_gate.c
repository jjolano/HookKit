#include <assert.h>
#include <stdio.h>

#include "fake_engines.h"
#include "test_harness.h"

static hk_hook_spec_t symbol_in_domain(const char *id, const char *symbol,
                                       hk_domain_t *domain, hk_operation_role_t role) {
    hk_hook_spec_t spec = test_symbol_spec(id, symbol);
    spec.role = role;
    spec.domain = domain;
    return spec;
}

static hk_hook_spec_t no_route_in_domain(hk_domain_t *domain, hk_operation_role_t role) {
    hk_hook_spec_t spec = test_objc_spec("hook.no-route", "NSObject", "description");
    spec.role = role;
    spec.domain = domain;
    return spec;
}

static void test_gate_off_ignores_failed_mandatory_sibling(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "domain.ungated", false);
    hk_hook_t *no_route = test_add(plan, no_route_in_domain(domain, HK_OPERATION_MANDATORY));
    hk_hook_t *ok = test_add(plan, symbol_in_domain("hook.ok", "getpid", domain,
                                                   HK_OPERATION_MANDATORY));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(no_route).outcome == HK_OUTCOME_NO_ROUTE);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(ok).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  gate-off-ignores-failed-mandatory-sibling: PASS\n");
}

static void test_gate_on_blocks_whole_domain(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "domain.gated", true);
    hk_hook_t *no_route = test_add(plan, no_route_in_domain(domain, HK_OPERATION_MANDATORY));
    hk_hook_t *would_succeed =
        test_add(plan, symbol_in_domain("hook.would-succeed", "getpid", domain,
                                        HK_OPERATION_MANDATORY));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(no_route).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(would_succeed).outcome == HK_OUTCOME_ANALYZED);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(would_succeed).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  gate-on-blocks-whole-domain: PASS\n");
}

static void test_gate_on_blocks_after_mandatory_prepare_failure(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_scripted_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "domain.prepare-failure", true);
    hk_hook_t *ok = test_add(plan, symbol_in_domain("hook.prepare-ok", "getpid", domain,
                                                    HK_OPERATION_MANDATORY));
    hk_hook_t *fail = test_add(plan, symbol_in_domain("hook.prepare-fails", "getppid", domain,
                                                      HK_OPERATION_MANDATORY));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(ok).outcome == HK_OUTCOME_ANALYZED);
    assert(test_result(fail).outcome == HK_OUTCOME_ANALYZED);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(ok).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(fail).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  gate-on-blocks-after-mandatory-prepare-failure: PASS\n");
}

static void test_optional_hook_does_not_trigger_gate(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "domain.optional-sibling", true);
    hk_hook_t *optional = test_add(plan, no_route_in_domain(domain, HK_OPERATION_OPTIONAL));
    hk_hook_t *mandatory = test_add(plan, symbol_in_domain("hook.mandatory-ok", "getpid", domain,
                                                           HK_OPERATION_MANDATORY));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(optional).outcome == HK_OUTCOME_NO_ROUTE);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(mandatory).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  optional-hook-does-not-trigger-gate: PASS\n");
}

int main(void) {
    test_gate_off_ignores_failed_mandatory_sibling();
    test_gate_on_blocks_whole_domain();
    test_gate_on_blocks_after_mandatory_prepare_failure();
    test_optional_hook_does_not_trigger_gate();
    printf("all domain gate tests passed\n");
    return 0;
}
