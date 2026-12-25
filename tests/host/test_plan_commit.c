#include "test_harness.h"
#include "../../src/core/HKReportInternal.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "fake_engines.h"

static bool ids_equal(hk_id_t a, hk_id_t b) {
    return a.high == b.high && a.low == b.low;
}
static hk_hook_t *prepared_hook(hk_runtime_t *rt, hk_plan_t *plan,
                                 const hk_engine_vtable_t *engine, const char *id) {
    assert(hk_runtime_register_engine(rt, engine, NULL));
    hk_hook_t *hook = test_add(plan, test_symbol_spec(id, "getpid"));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    return hook;
}

static void test_complete_mutation_becomes_active(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = prepared_hook(rt, plan, &fake_rebind_engine, "hook.a");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_ACTIVE);
    assert(report->results[0].mutation == HK_MUTATION_COMPLETE);
    assert(report->results[0].verified);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  complete-mutation-becomes-active: PASS\n");
}

static void test_undeclared_commit_effect_becomes_unknown(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_undeclared_effect_engine, "hook.a");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_UNKNOWN);
    assert(report->results[0].mutation == HK_MUTATION_UNKNOWN);
    assert(report->results[0].observed_commit_effects == HK_EFFECT_MEMORY_MUTATION);
    assert(report->results[0].error_code == HK_STATUS_INTERNAL_ERROR);
    assert(strcmp(report->results[0].error_message.data,
                  "engine produced an undeclared commit effect") == 0);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  undeclared-commit-effect-becomes-unknown: PASS\n");
}

static void test_failed_verification_becomes_unknown(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_verification_failure_engine, "hook.verify");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_UNKNOWN);
    assert(report->results[0].mutation == HK_MUTATION_UNKNOWN);
    assert(!report->results[0].verified);
    assert(strcmp(report->results[0].error_message.data,
                  "fake readback mismatch") == 0);

    hk_artifact_snapshot_t *snapshot = NULL;
    assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
    hk_artifact_t artifact;
    assert(hk_artifact_snapshot_count(snapshot) == 1);
    assert(hk_artifact_snapshot_copy_at(snapshot, 0, &artifact) == HK_STATUS_OK);
    assert(artifact.state == HK_ARTIFACT_COMMITTED);
    assert(!artifact.verified);
    hk_artifact_snapshot_release(snapshot);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  failed-verification-becomes-unknown: PASS\n");
}

static void test_none_mutation_becomes_failed_safe(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_scripted_engine, "hook.commit-none");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_SAFE);
    assert(report->results[0].mutation == HK_MUTATION_NONE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  none-mutation-becomes-failed-safe: PASS\n");
}

static void test_partial_mutation_becomes_failed_partial(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_scripted_engine, "hook.commit-partial");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_PARTIAL);
    assert(report->results[0].mutation == HK_MUTATION_PARTIAL);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  partial-mutation-becomes-failed-partial: PASS\n");
}

static void test_unknown_mutation_becomes_failed_unknown(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_scripted_engine, "hook.commit-unknown");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_UNKNOWN);
    assert(report->results[0].mutation == HK_MUTATION_UNKNOWN);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  unknown-mutation-becomes-failed-unknown: PASS\n");
}

static void test_not_prepared_hook_left_untouched(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook = test_add(plan, test_symbol_spec("hook.a", "getpid"));
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);
    assert(hk_plan_state(plan) == HK_PLAN_PREPARED);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_NO_ROUTE);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  not-prepared-hook-left-untouched: PASS\n");
}

static void test_partial_when_some_hooks_fail_commit(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_scripted_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *ok_hook = test_add(plan, test_symbol_spec("hook.ok", "getpid"));
    hk_hook_t *fail_hook = test_add(plan, test_symbol_spec("hook.commit-none", "getppid"));

    test_analyze_and_prepare(plan);
    assert(test_result(ok_hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(fail_hook).outcome == HK_OUTCOME_PREPARED);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->result_count == 2);
    assert(test_result(ok_hook).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(fail_hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_PARTIAL);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  partial-when-some-hooks-fail-commit: PASS\n");
}

static void test_commit_records_artifact_with_stamped_ids(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = prepared_hook(rt, plan, &fake_rebind_engine, "hook.a");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);

    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.state == HK_ARTIFACT_VERIFIED);
    assert(a.verified);
    assert(a.effects == HK_EFFECT_IMPORT_MUTATION);
    assert(a.artifact_id.high != 0 || a.artifact_id.low != 0);
    assert(ids_equal(a.plan_id, test_result(hook).plan_id));
    assert(ids_equal(a.request_id, test_result(hook).request_id));
    assert(ids_equal(a.runtime_owner_id, hk_runtime_owner_id(rt)));

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  commit-records-artifact-with-stamped-ids: PASS\n");
}

static void test_failed_artifact_record_becomes_unknown(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    prepared_hook(rt, plan, &fake_failed_artifact_record_engine, "hook.a");

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(report->results[0].outcome == HK_OUTCOME_FAILED_UNKNOWN);
    assert(report->results[0].mutation == HK_MUTATION_UNKNOWN);
    assert(report->results[0].observed_commit_effects == HK_EFFECT_IMPORT_MUTATION);
    assert(report->results[0].artifact_count == 0);

    hk_artifact_snapshot_t *snapshot = NULL;
    assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snapshot) == 0);
    hk_artifact_snapshot_release(snapshot);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  failed-artifact-record-becomes-unknown: PASS\n");
}

static void test_each_hook_stamps_its_own_request_id(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook0 = test_add(plan, test_symbol_spec("hook.0", "getpid"));
    hk_hook_t *hook1 = test_add(plan, test_symbol_spec("hook.1", "getppid"));

    test_analyze_and_prepare(plan);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 2);
    hk_artifact_t a0, a1;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a0) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_copy_at(snap, 1, &a1) == HK_STATUS_OK);
    assert(ids_equal(a0.request_id, test_result(hook0).request_id));
    assert(ids_equal(a1.request_id, test_result(hook1).request_id));
    assert(!ids_equal(a0.request_id, a1.request_id));
    assert(!ids_equal(a0.artifact_id, a1.artifact_id));

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  each-hook-stamps-its-own-request-id: PASS\n");
}

static void test_commit_honors_order_and_dependencies(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_order_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_domain_spec_t low_domain_spec;
    memset(&low_domain_spec, 0, sizeof(low_domain_spec));
    low_domain_spec.struct_size = sizeof(low_domain_spec);
    low_domain_spec.struct_version = HK_ABI_VERSION_3_0;
    low_domain_spec.stable_domain_id = "order.low";
    low_domain_spec.domain_order = 0;
    hk_domain_t *low_domain = NULL;
    assert(hk_plan_define_domain(plan, &low_domain_spec, &low_domain) == HK_STATUS_OK);

    hk_domain_spec_t high_domain_spec = low_domain_spec;
    high_domain_spec.stable_domain_id = "order.high";
    high_domain_spec.domain_order = 1;
    hk_domain_t *high_domain = NULL;
    assert(hk_plan_define_domain(plan, &high_domain_spec, &high_domain) == HK_STATUS_OK);

    hk_hook_spec_t first_spec = test_symbol_spec("order.first", "getpid");
    first_spec.commit_order = 30;
    first_spec.domain = high_domain;
    hk_hook_t *first = test_add(plan, first_spec);

    hk_hook_spec_t dependent_spec = test_symbol_spec("order.dependent", "getppid");
    dependent_spec.commit_order = 10;
    dependent_spec.domain = high_domain;
    const hk_hook_t *dependencies[] = {first};
    dependent_spec.commit_after = dependencies;
    dependent_spec.commit_after_count = 1;
    hk_hook_t *dependent = test_add(plan, dependent_spec);

    hk_hook_spec_t middle_spec = test_symbol_spec("order.middle", "getuid");
    middle_spec.commit_order = 100;
    middle_spec.domain = low_domain;
    hk_hook_t *middle = test_add(plan, middle_spec);

    test_analyze_and_prepare(plan);
    fake_commit_order_log_reset();
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(fake_commit_order_log_count == 3);
    assert(strcmp(fake_commit_order_log[0], "order.middle") == 0);
    assert(strcmp(fake_commit_order_log[1], "order.first") == 0);
    assert(strcmp(fake_commit_order_log[2], "order.dependent") == 0);
    assert(test_result(first).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(middle).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(dependent).outcome == HK_OUTCOME_ACTIVE);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  commit-honors-order-and-dependencies: PASS\n");
}

static void test_domain_preflight_blocks_stale_mandatory(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_order_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "commit.stale", true);

    hk_hook_spec_t mandatory_spec = test_symbol_spec("commit.stale.mandatory", "getpid");
    mandatory_spec.domain = domain;
    hk_hook_t *mandatory = test_add(plan, mandatory_spec);

    hk_hook_spec_t sibling_spec = test_symbol_spec("commit.stale.sibling", "getppid");
    sibling_spec.domain = domain;
    hk_hook_t *sibling = test_add(plan, sibling_spec);

    test_analyze_and_prepare(plan);
    hk_image_entry_t image = {.header = (void *)0x1000, .path = "/new-image"};
    test_catalog_add(rt->catalog, &image);

    fake_commit_order_log_reset();
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(fake_commit_order_log_count == 0);
    assert(test_result(mandatory).outcome == HK_OUTCOME_STALE_PLAN);
    assert(test_result(sibling).outcome == HK_OUTCOME_STALE_PLAN);
    assert(report->results[0].outcome == HK_OUTCOME_STALE_PLAN);
    assert(report->results[1].outcome == HK_OUTCOME_STALE_PLAN);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  domain-preflight-blocks-stale-mandatory: PASS\n");
}

static void test_domain_preflight_blocks_unprepared_mandatory(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_order_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_domain_t *domain = test_domain(plan, "commit.unprepared", false);

    hk_hook_spec_t no_route_spec = test_objc_spec("commit.unprepared.mandatory",
                                                  "NSObject", "description");
    no_route_spec.domain = domain;
    hk_hook_t *no_route = test_add(plan, no_route_spec);

    hk_hook_spec_t sibling_spec = test_symbol_spec("commit.unprepared.sibling", "getpid");
    sibling_spec.domain = domain;
    hk_hook_t *sibling = test_add(plan, sibling_spec);

    test_analyze_and_prepare(plan);
    assert(test_result(no_route).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(sibling).outcome == HK_OUTCOME_PREPARED);

    fake_commit_order_log_reset();
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(fake_commit_order_log_count == 0);
    assert(test_result(no_route).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(sibling).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  domain-preflight-blocks-unprepared-mandatory: PASS\n");
}

int main(void) {
    RUN_TEST(test_complete_mutation_becomes_active);
    RUN_TEST(test_undeclared_commit_effect_becomes_unknown);
    RUN_TEST(test_failed_verification_becomes_unknown);
    RUN_TEST(test_none_mutation_becomes_failed_safe);
    RUN_TEST(test_partial_mutation_becomes_failed_partial);
    RUN_TEST(test_unknown_mutation_becomes_failed_unknown);
    RUN_TEST(test_not_prepared_hook_left_untouched);
    RUN_TEST(test_partial_when_some_hooks_fail_commit);
    RUN_TEST(test_commit_records_artifact_with_stamped_ids);
    RUN_TEST(test_failed_artifact_record_becomes_unknown);
    RUN_TEST(test_each_hook_stamps_its_own_request_id);
    RUN_TEST(test_commit_honors_order_and_dependencies);
    RUN_TEST(test_domain_preflight_blocks_stale_mandatory);
    RUN_TEST(test_domain_preflight_blocks_unprepared_mandatory);
    printf("all plan commit tests passed\n");
    return 0;
}
