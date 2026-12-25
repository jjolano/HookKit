#include "../../src/core/HKReportInternal.h"
#include "test_harness.h"

static hk_hook_t *add_symbol_hook(hk_plan_t *plan, const char *id, const char *symbol,
                                   hk_reachability_t preferred_reach) {
    hk_hook_spec_t spec = test_symbol_spec(id, symbol);
    spec.preferred_reach = preferred_reach;
    return test_add(plan, spec);
}

static void test_analyze_empty_plan(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_report_t *report = NULL;
    assert(hk_plan_analyze(plan, &report) == HK_STATUS_OK);
    assert(report != NULL);
    assert(report->result_count == 0);
    assert(hk_plan_state(plan) == HK_PLAN_ANALYZED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  analyze-empty-plan: PASS\n");
}

static void test_analyze_reports_no_route_honestly(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *h1 = add_symbol_hook(plan, "hook.a", "getpid", HK_REACH_FUTURE_IMPORTS);
    hk_hook_t *h2 = add_symbol_hook(plan, "hook.b", "getppid", 0);

    hk_report_t *report = NULL;
    assert(hk_plan_analyze(plan, &report) == HK_STATUS_OK);
    assert(report->result_count == 2);

    for (size_t i = 0; i < report->result_count; i++) {
        assert(report->results[i].outcome == HK_OUTCOME_NO_ROUTE);
        assert(report->results[i].mutation == HK_MUTATION_NONE);
        assert(report->results[i].achieved_reach == 0);
        assert(report->results[i].verified == false);
        assert(report->results[i].artifact_count == 0);
    }
    hk_hook_result_t result1 = test_result(h1);
    hk_hook_result_t result2 = test_result(h2);
    assert(memcmp(&report->results[0].request_id, &result1.request_id, sizeof(hk_id_t)) == 0);
    assert(report->results[0].unmet_preferred_reach == HK_REACH_FUTURE_IMPORTS);
    assert(memcmp(&report->results[1].request_id, &result2.request_id, sizeof(hk_id_t)) == 0);
    assert(report->results[1].unmet_preferred_reach == 0);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  analyze-reports-no-route-honestly: PASS\n");
}

static void test_hook_result_transitions_unanalyzed_to_no_route(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook = add_symbol_hook(plan, "hook.a", "getpid", 0);
    assert(test_result(hook).outcome == HK_OUTCOME_UNANALYZED);

    hk_report_t *report = NULL;
    assert(hk_plan_analyze(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  hook-result-transitions-unanalyzed-to-no-route: PASS\n");
}

static void test_analyze_null_plan_rejected(void) {
    hk_report_t *report = NULL;
    assert(hk_plan_analyze(NULL, &report) == HK_STATUS_INVALID_ARGUMENT);
    assert(report == NULL);
    printf("  analyze-null-plan-rejected: PASS\n");
}

static void test_analyze_with_null_out_report_still_transitions_state(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = add_symbol_hook(plan, "hook.a", "getpid", 0);

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_ANALYZED);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  analyze-with-null-out-report-still-transitions-state: PASS\n");
}

int main(void) {
    test_analyze_empty_plan();
    test_analyze_reports_no_route_honestly();
    test_hook_result_transitions_unanalyzed_to_no_route();
    test_analyze_null_plan_rejected();
    test_analyze_with_null_out_report_still_transitions_state();
    printf("all plan analyze tests passed\n");
    return 0;
}
