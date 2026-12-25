#include "fake_engines.h"
#include "test_harness.h"

static hk_hook_spec_t chain_spec(const char *id, void *replacement) {
    hk_hook_spec_t spec = test_symbol_spec(id, "chain_target");
    spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
    spec.replacement = replacement;
    return spec;
}

static hk_hook_t *commit_one(hk_runtime_t *runtime,
                             const hk_engine_vtable_t *engine,
                             const hk_hook_spec_t *spec,
                             hk_plan_t **out_plan,
                             hk_report_t **out_report) {
    assert(hk_runtime_register_engine(runtime, engine, NULL));
    hk_plan_t *plan = test_plan(runtime);
    hk_hook_t *hook = test_add(plan, *spec);
    test_analyze_and_prepare(plan);
    assert(hk_plan_commit(plan, out_report) == HK_STATUS_OK);
    *out_plan = plan;
    return hook;
}

static void test_same_target_chains_after_runtime_release(void) {
    fake_chain_reset();

    hk_runtime_t *first_runtime = test_runtime();
    hk_hook_spec_t first_spec = chain_spec(
        "ownership.first", (void *)0xC0DE5100);
    hk_image_selector_t path_a = { .kind = HK_IMAGE_EXACT_PATH, .path = "/a" };
    hk_image_selector_t path_b = { .kind = HK_IMAGE_EXACT_PATH, .path = "/b" };
    const hk_image_selector_t *images[] = {&path_a, &path_b};
    first_spec.target.symbol.caller_image_scope = (hk_image_selector_t){
        .kind = HK_IMAGE_EXPLICIT_SET,
        .explicit_set = images,
        .explicit_set_count = 2,
    };
    hk_plan_t *first_plan = NULL;
    hk_report_t *first_report = NULL;
    hk_hook_t *first = commit_one(first_runtime, &fake_chain_engine,
                                  &first_spec, &first_plan, &first_report);
    assert(test_result(first).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(first).original_available);
    assert(hk_original_slot_load(hk_hook_original_slot(first)) ==
           FAKE_CHAIN_BASE);
    hk_report_release(first_report);
    hk_plan_release(first_plan);
    hk_runtime_release(first_runtime);

    hk_runtime_t *second_runtime = test_runtime();
    hk_hook_spec_t second_spec = chain_spec(
        "ownership.second", (void *)0xC0DE5200);
    // Reordering, nesting and repeated selectors retain the same identity.
    const hk_image_selector_t *equivalent_images[] = {
        &path_b, &first_spec.target.symbol.caller_image_scope,
    };
    second_spec.target.symbol.caller_image_scope = (hk_image_selector_t){
        .kind = HK_IMAGE_EXPLICIT_SET,
        .explicit_set = equivalent_images,
        .explicit_set_count = 2,
    };
    hk_plan_t *second_plan = NULL;
    hk_report_t *second_report = NULL;
    hk_hook_t *second = commit_one(second_runtime, &fake_chain_engine,
                                   &second_spec, &second_plan, &second_report);
    assert(test_result(second).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(second).original_available);
    assert(hk_original_slot_load(hk_hook_original_slot(second)) ==
           (void *)0xC0DE5100);
    assert(fake_chain_head == (void *)0xC0DE5200);

    hk_report_release(second_report);
    hk_plan_release(second_plan);
    hk_runtime_release(second_runtime);
    printf("  same-target-chains-after-runtime-release: PASS\n");
}

static void test_non_chainable_engine_reports_conflict(void) {
    fake_chain_reset();

    hk_runtime_t *first_runtime = test_runtime();
    hk_hook_spec_t first_spec = chain_spec(
        "ownership.nonchain.first", (void *)0xC0DE5300);
    hk_plan_t *first_plan = NULL;
    hk_report_t *first_report = NULL;
    (void)commit_one(first_runtime, &fake_chain_engine,
                     &first_spec, &first_plan, &first_report);
    hk_report_release(first_report);
    hk_plan_release(first_plan);
    hk_runtime_release(first_runtime);

    hk_runtime_t *second_runtime = test_runtime();
    hk_hook_spec_t second_spec = chain_spec(
        "ownership.nonchain.second", (void *)0xC0DE5400);
    hk_plan_t *second_plan = NULL;
    hk_report_t *second_report = NULL;
    hk_hook_t *second = commit_one(second_runtime, &fake_rebind_engine,
                                   &second_spec, &second_plan, &second_report);
    assert(test_result(second).outcome == HK_OUTCOME_CONFLICT);
    assert(test_result(second).mutation == HK_MUTATION_NONE);
    assert(fake_chain_head == (void *)0xC0DE5300);

    hk_report_release(second_report);
    hk_plan_release(second_plan);
    hk_runtime_release(second_runtime);
    printf("  non-chainable-engine-reports-conflict: PASS\n");
}

static void test_stale_predecessor_writes_nothing(void) {
    fake_chain_reset();

    hk_runtime_t *first_runtime = test_runtime();
    hk_hook_spec_t first_spec = chain_spec(
        "ownership.stale.first", (void *)0xC0DE5500);
    hk_plan_t *first_plan = NULL;
    hk_report_t *first_report = NULL;
    (void)commit_one(first_runtime, &fake_chain_engine,
                     &first_spec, &first_plan, &first_report);
    hk_report_release(first_report);
    hk_plan_release(first_plan);
    hk_runtime_release(first_runtime);

    hk_runtime_t *second_runtime = test_runtime();
    assert(hk_runtime_register_engine(second_runtime, &fake_chain_engine, NULL));
    hk_plan_t *plan = test_plan(second_runtime);
    hk_hook_spec_t second_spec = chain_spec(
        "ownership.stale.second", (void *)0xC0DE5600);
    hk_hook_t *second = test_add(plan, second_spec);
    test_analyze_and_prepare(plan);

    // An external writer changed the slot after prepare.
    fake_chain_head = (void *)0xC0DE5BAD;
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(second).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(second).mutation == HK_MUTATION_NONE);
    assert(fake_chain_head == (void *)0xC0DE5BAD);
    hk_artifact_snapshot_t *snapshot = NULL;
    assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snapshot) == 0);

    hk_artifact_snapshot_release(snapshot);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(second_runtime);
    printf("  stale-predecessor-writes-nothing: PASS\n");
}

static void test_prepared_competing_plans_fail_closed(void) {
    fake_chain_reset();

    hk_runtime_t *first_runtime = test_runtime();
    hk_runtime_t *second_runtime = test_runtime();
    assert(hk_runtime_register_engine(first_runtime, &fake_chain_engine, NULL));
    assert(hk_runtime_register_engine(second_runtime, &fake_chain_engine, NULL));

    hk_plan_t *first_plan = test_plan(first_runtime);
    hk_plan_t *second_plan = test_plan(second_runtime);
    hk_hook_spec_t first_spec = chain_spec(
        "ownership.concurrent.first", (void *)0xC0DE5700);
    hk_hook_spec_t second_spec = chain_spec(
        "ownership.concurrent.second", (void *)0xC0DE5800);
    hk_hook_t *first = test_add(first_plan, first_spec);
    hk_hook_t *second = test_add(second_plan, second_spec);
    test_analyze_and_prepare(first_plan);
    test_analyze_and_prepare(second_plan);

    hk_report_t *first_report = NULL;
    hk_report_t *second_report = NULL;
    assert(hk_plan_commit(first_plan, &first_report) == HK_STATUS_OK);
    assert(test_result(first).outcome == HK_OUTCOME_ACTIVE);
    assert(hk_plan_commit(second_plan, &second_report) == HK_STATUS_OK);
    assert(test_result(second).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(second).mutation == HK_MUTATION_NONE);
    assert(fake_chain_head == (void *)0xC0DE5700);

    hk_report_release(first_report);
    hk_report_release(second_report);
    hk_plan_release(first_plan);
    hk_plan_release(second_plan);
    hk_runtime_release(first_runtime);
    hk_runtime_release(second_runtime);
    printf("  prepared-competing-plans-fail-closed: PASS\n");
}

static void test_ownership_growth_preserves_heads(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned i = 0; i < 100; i++) {
            char id[32], symbol[32];
            snprintf(id, sizeof(id), "growth-%u-%u", pass, i);
            snprintf(symbol, sizeof(symbol), "target-%u", i);
            hk_plan_t *plan = test_plan(rt);
            hk_hook_t *hook = test_add(plan, test_symbol_spec(id, symbol));
            test_run(plan);
            assert(test_result(hook).outcome == (pass ? HK_OUTCOME_CONFLICT : HK_OUTCOME_ACTIVE));
            hk_plan_release(plan);
        }
    }
    hk_runtime_release(rt);
}

int main(void) {
    RUN_TEST(test_same_target_chains_after_runtime_release);
    RUN_TEST(test_ownership_growth_preserves_heads);
    RUN_TEST(test_non_chainable_engine_reports_conflict);
    RUN_TEST(test_stale_predecessor_writes_nothing);
    RUN_TEST(test_prepared_competing_plans_fail_closed);
    printf("all ownership tests passed\n");
    return 0;
}
