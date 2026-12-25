#include "../../src/core/HKReportInternal.h"
#include "fake_engines.h"
#include "test_harness.h"

static void test_analyzed_hook_prepares_successfully(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook = test_add(plan, test_symbol_spec("hook.a", "getpid"));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);

    hk_report_t *report = NULL;
    assert(hk_plan_prepare(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_PREPARED);
    assert(hk_plan_state(plan) == HK_PLAN_PREPARED);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  analyzed-hook-prepares-successfully: PASS\n");
}

static void test_prepare_failure_reports_failed_safe(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_always_fails_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook = test_add(plan, test_symbol_spec("hook.a", "getpid"));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);

    hk_report_t *report = NULL;
    assert(hk_plan_prepare(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);
    assert(hk_plan_commit(plan, NULL) == HK_STATUS_INVALID_STATE);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  prepare-failure-reports-failed-safe: PASS\n");
}

static void test_partial_when_some_hooks_fail(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_scripted_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *ok_hook = test_add(plan, test_symbol_spec("hook.ok", "getpid"));
    hk_hook_t *fail_hook = test_add(plan, test_symbol_spec("hook.prepare-fails", "getppid"));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(ok_hook).outcome == HK_OUTCOME_ANALYZED);
    assert(test_result(fail_hook).outcome == HK_OUTCOME_ANALYZED);

    hk_report_t *report = NULL;
    assert(hk_plan_prepare(plan, &report) == HK_STATUS_OK);
    assert(report->result_count == 2);
    assert(test_result(ok_hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(fail_hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_PARTIAL);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  partial-when-some-hooks-fail: PASS\n");
}

static void test_code_hook_needs_a_replacement(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    assert(hk_runtime_register_engine(rt, &fake_objc_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t method = test_objc_spec("hook.method", "NSObject", "init");
    hk_hook_spec_t import = test_symbol_spec("hook.import", "getpid");
    method.replacement = NULL;
    import.replacement = NULL;
    hk_hook_t *method_hook = test_add(plan, method);
    hk_hook_t *import_hook = test_add(plan, import);

    test_analyze_and_prepare(plan);
    assert(test_result(method_hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(import_hook).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  code-hook-needs-a-replacement: PASS\n");
}

int main(void) {
    test_analyzed_hook_prepares_successfully();
    test_prepare_failure_reports_failed_safe();
    test_partial_when_some_hooks_fail();
    test_code_hook_needs_a_replacement();
    printf("all plan prepare tests passed\n");
    return 0;
}
