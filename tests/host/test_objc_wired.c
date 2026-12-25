#include "domain_recheck.h"
#include "fake_objc_runtime.h"
#include "test_harness.h"
#include "../../src/core/HKReportInternal.h"
#include "../../src/core/HKRuntimeInternal.h"

static hk_hook_spec_t objc_spec(const char *id, void *cls, const char *sel_name,
                                hk_objc_method_kind_t kind,
                                hk_objc_inheritance_policy_t policy,
                                void *replacement) {
    hk_hook_spec_t spec = test_objc_spec(id, NULL, sel_name);
    spec.target.objc.cls = cls;
    spec.target.objc.method_kind = kind;
    spec.target.objc.inheritance_policy = policy;
    spec.target.objc.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.replacement = replacement;
    return spec;
}

static void test_local_method_full_lifecycle(void) {
    world_t w; world_init(&w);

    hk_objc_runtime_t ectx = make_runtime(&w.rt);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_spec("hook.bar", &w.child, "bar",
                                    HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_LOCAL_METHOD_ONLY,
                                    (void *)imp_replacement);
    spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
    hk_hook_t *hook = test_add(plan, spec);
    w.rt.watch_cell = hk_hook_original_slot(hook);
    w.rt.cell_was_set_at_replace = false;

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "objc"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hook).continuation.kind ==
           HK_CONTINUATION_KIND_DIRECT_PREDECESSOR);
    assert(test_result(hook).continuation.address == (uintptr_t)imp_child_bar);
    assert(imp_on(&w.child, "bar") == (void *)imp_child_bar);
    assert(w.rt.replace_calls == 0);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(imp_on(&w.child, "bar") == (void *)imp_replacement);
    assert(w.rt.replace_calls == 1);
    assert(w.rt.cell_was_set_at_replace);
    assert(hk_original_slot_load(hk_hook_original_slot(hook)) == (void *)imp_child_bar);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);
    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.kind == HK_ARTIFACT_OBJC_METHOD_CHANGE);
    assert(a.effects == HK_EFFECT_OBJC_METADATA_MUTATION);
    assert(a.original_pointer == (void *)imp_child_bar);
    assert(a.replacement_pointer == (void *)imp_replacement);
    assert(a.mechanically_reversible);
    assert(a.request_id.high == test_result(hook).request_id.high && a.request_id.low == test_result(hook).request_id.low);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  local-method-full-lifecycle: PASS\n");
}

static void test_class_method_through_the_lifecycle(void) {
    world_t w; world_init(&w);

    hk_objc_runtime_t ectx = make_runtime(&w.rt);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = objc_spec("hook.ping", &w.base, "ping",
                                    HK_OBJC_CLASS_METHOD,
                                    HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                    (void *)imp_replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(imp_on(&w.base_meta, "ping") == (void *)imp_replacement);
    assert(imp_count_on(&w.base, "ping") == 0);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  class-method-through-the-lifecycle: PASS\n");
}

static void test_inherited_override_reports_irreversible(void) {
    world_t w; world_init(&w);

    hk_objc_runtime_t ectx = make_runtime(&w.rt);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = objc_spec("hook.foo", &w.child, "foo",
                                    HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                    (void *)imp_replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(imp_count_on(&w.child, "foo") == 1);
    assert(imp_on(&w.child, "foo") == (void *)imp_replacement);
    assert(imp_on(&w.base, "foo") == (void *)imp_base_foo);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.original_pointer == (void *)imp_base_foo);
    assert(!a.mechanically_reversible);
    assert(!a.safe_to_reverse_after_activation);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  inherited-override-reports-irreversible: PASS\n");
}

static void test_two_runtimes_with_different_contexts(void) {
    world_t w1; world_init(&w1);
    world_t w2; world_init(&w2);
    hk_objc_runtime_t ectx1 = make_runtime(&w1.rt);
    hk_objc_runtime_t ectx2 = make_runtime(&w2.rt);

    hk_runtime_t *rt1 = test_runtime();
    hk_runtime_t *rt2 = test_runtime();
    assert(hk_runtime_register_engine(rt1, &hk_objc_engine, &ectx1));
    assert(hk_runtime_register_engine(rt2, &hk_objc_engine, &ectx2));
    hk_plan_t *p1 = test_plan(rt1);
    hk_plan_t *p2 = test_plan(rt2);
    hk_hook_spec_t s1 = objc_spec("same.id", &w1.child, "bar",
                                  HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                  (void *)imp_replacement);
    hk_hook_spec_t s2 = objc_spec("same.id", &w2.child, "bar",
                                  HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                  (void *)imp_someone_else);
    hk_hook_t *h1 = test_add(p1, s1);
    hk_hook_t *h2 = test_add(p2, s2);
    test_analyze_and_prepare(p1);
    test_analyze_and_prepare(p2);
    assert(test_result(h1).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(h2).outcome == HK_OUTCOME_PREPARED);

    hk_report_t *r1 = NULL; hk_report_t *r2 = NULL;
    assert(hk_plan_commit(p1, &r1) == HK_STATUS_OK);
    assert(hk_plan_commit(p2, &r2) == HK_STATUS_OK);
    assert(imp_on(&w1.child, "bar") == (void *)imp_replacement);
    assert(imp_on(&w2.child, "bar") == (void *)imp_someone_else);
    assert(w1.rt.replace_calls == 1 && w2.rt.replace_calls == 1);

    hk_report_release(r1); hk_report_release(r2);
    hk_plan_release(p1); hk_plan_release(p2);
    hk_runtime_release(rt1); hk_runtime_release(rt2);
    printf("  two-runtimes-with-different-contexts: PASS\n");
}

static void test_prepared_state_released_without_commit(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_spec("hook.dropped", &w.child, "bar",
                                    HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                    (void *)imp_replacement);
    (void)test_add(plan, spec);
    test_analyze_and_prepare(plan);
    hk_plan_release(plan);
    assert(imp_on(&w.child, "bar") == (void *)imp_child_bar);
    assert(w.rt.replace_calls == 0);

    hk_runtime_release(rt);
    printf("  prepared-state-released-without-commit: PASS\n");
}

static bool g_liar_released;
static void *g_liar_freed_ptr;

static hk_prepare_result_t liar_prepare(void *engine_ctx,
                                        const hk_hook_spec_t *spec,
                                        void **out_prepared,
                                        hk_prepare_diag_t *out_diag) {
    (void)engine_ctx;
    (void)spec;
    (void)out_diag;
    void *p = malloc(16);
    *out_prepared = p;   // contract violation: written on failure, then freed
    free(p);
    g_liar_freed_ptr = p;
    return HK_PREPARE_FAILED;
}
static void liar_release_prepared(void *engine_ctx, void *prepared) {
    (void)engine_ctx; (void)prepared;
    g_liar_released = true;
}
static hk_mutation_state_t liar_commit(void *ctx, const hk_hook_spec_t *spec,
                                       void *prepared, hk_artifact_sink_t *sink) {
    (void)ctx; (void)spec; (void)prepared; (void)sink;
    return HK_MUTATION_NONE;
}
static const hk_engine_vtable_t g_liar_engine = {
    .capabilities = {
        .engine_id = "liar",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD),
        .achievable_reach = HK_REACH_OBJC_DISPATCH,
    },
    .prepare = liar_prepare,
    .commit = liar_commit,
    .release = liar_release_prepared,
};

static void test_failed_preparation_retains_no_state(void) {
    world_t w; world_init(&w);
    g_liar_released = false;
    g_liar_freed_ptr = NULL;

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &g_liar_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_spec("hook.liar", &w.child, "bar",
                                    HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                    (void *)imp_replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);

    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(g_liar_freed_ptr != NULL);
    hk_plan_release(plan);
    assert(!g_liar_released);

    hk_runtime_release(rt);
    printf("  failed-preparation-retains-no-state: PASS\n");
}

static void test_absent_optional_target_does_not_fail_the_plan(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t good = objc_spec("hook.real", &w.child, "bar",
                                    HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                    (void *)imp_replacement);
    hk_hook_spec_t absent = objc_spec("hook.absent", &w.child, "nosuchselector",
                                      HK_OBJC_INSTANCE_METHOD, HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                      (void *)imp_replacement);
    absent.target.objc.availability = HK_AVAILABILITY_OPTIONAL_IF_PRESENT;

    hk_hook_t *hg = test_add(plan, good);
    hk_hook_t *ha = test_add(plan, absent);
    test_analyze_and_prepare(plan);
    assert(test_result(ha).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(ha).retryable);
    assert(!test_result(ha).currently_valid);
    assert(hk_plan_state(plan) == HK_PLAN_PREPARED);
    assert(test_result(hg).outcome == HK_OUTCOME_PREPARED);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    assert(test_result(hg).outcome == HK_OUTCOME_ACTIVE);
    assert(imp_on(&w.child, "bar") == (void *)imp_replacement);
    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  absent-optional-target-does-not-fail-the-plan: PASS\n");
}

static void test_absent_required_target_still_fails(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_spec("hook.required", &w.child, "nosuchselector",
                                    HK_OBJC_INSTANCE_METHOD, HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                    (void *)imp_replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);
    assert(imp_count_on(&w.child, "nosuchselector") == 0);
    assert(w.rt.replace_calls == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  absent-required-target-still-fails: PASS\n");
}

static void test_deferred_target_survives_plan_and_retries(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_spec("hook.deferred", &w.child, "late",
                                    HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_LOCAL_METHOD_ONLY,
                                    (void *)imp_replacement);
    spec.target.objc.availability = HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE;

    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_PENDING);
    assert(hk_plan_state(plan) == HK_PLAN_PREPARED);
    hk_id_t plan_id = test_result(hook).plan_id;
    hk_id_t request_id = test_result(hook).request_id;

    hk_plan_release(plan);
    assert(rt->pending_count == 1);

    hk_report_t *pending_report = NULL;
    assert(hk_runtime_drain_pending(rt, &pending_report) == HK_STATUS_OK);
    assert(pending_report != NULL);
    assert(pending_report->result_count == 1);
    assert(pending_report->results[0].outcome == HK_OUTCOME_PENDING);
    assert(rt->pending_count == 1);
    assert(w.rt.replace_calls == 0);
    hk_report_release(pending_report);

    assert(w.child.count < 8);
    w.child.methods[w.child.count].sel = (const char *)intern_sel("late");
    w.child.methods[w.child.count].imp = (void *)imp_child_bar;
    w.child.methods[w.child.count].types = "v@:";
    w.child.count++;

    hk_report_t *active_report = NULL;
    assert(hk_runtime_drain_pending(rt, &active_report) == HK_STATUS_OK);
    assert(active_report != NULL);
    assert(active_report->result_count == 1);
    assert(active_report->results[0].outcome == HK_OUTCOME_ACTIVE);
    assert(active_report->results[0].mutation == HK_MUTATION_COMPLETE);
    assert(!active_report->results[0].retryable);
    assert(active_report->results[0].currently_valid);
    assert(active_report->results[0].image_generation ==
           hk_image_catalog_generation(rt->catalog));
    assert(rt->pending_count == 0);
    assert(imp_on(&w.child, "late") == (void *)imp_replacement);
    assert(w.rt.replace_calls == 1);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(active_report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);
    hk_artifact_t artifact;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &artifact) == HK_STATUS_OK);
    assert(artifact.plan_id.high == plan_id.high && artifact.plan_id.low == plan_id.low);
    assert(artifact.request_id.high == request_id.high && artifact.request_id.low == request_id.low);

    hk_artifact_snapshot_release(snap);
    hk_report_release(active_report);
    hk_runtime_release(rt);
    printf("  deferred-target-survives-plan-and-retries: PASS\n");
}

static void test_refusals_carry_distinct_diagnostics(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t inherited = objc_spec("h.inherited", &w.child, "foo",
                                         HK_OBJC_INSTANCE_METHOD, HK_OBJC_LOCAL_METHOD_ONLY,
                                         (void *)imp_replacement);
    hk_hook_spec_t missing = objc_spec("h.missing", &w.child, "nosuchselector",
                                       HK_OBJC_INSTANCE_METHOD, HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                       (void *)imp_replacement);
    hk_hook_t *hi = test_add(plan, inherited);
    hk_hook_t *hm = test_add(plan, missing);
    test_analyze_and_prepare(plan);

    assert(test_result(hi).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hm).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hi).error_code == (int64_t)HK_OBJC_INHERITED_REFUSED);
    assert(test_result(hm).error_code == (int64_t)HK_OBJC_METHOD_NOT_FOUND);
    assert(imp_count_on(&w.child, "foo") == 0);
    assert(w.rt.replace_calls == 0);
    assert(test_result(hi).error_message.data && test_result(hm).error_message.data);
    assert(test_result(hi).error_message.length > 0);
    assert(strcmp(test_result(hi).error_message.data,
                  "method is inherited and the request required a local method") == 0);
    assert(test_result(hi).error_domain.data && strcmp(test_result(hi).error_domain.data, "objc") == 0);
    assert(test_result(hi).error_domain.length == 4);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  refusals-carry-distinct-diagnostics: PASS\n");
}

static void test_changed_imp_stops_its_domain(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t ectx = make_runtime(&w.rt);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &ectx));
    check_domain_recheck(rt, objc_spec("hook.domain", &w.child, "bar",
                                       HK_OBJC_INSTANCE_METHOD,
                                       HK_OBJC_LOCAL_METHOD_ONLY,
                                       (void *)imp_replacement),
                         &w.child.methods[0].imp);
    assert(w.rt.replace_calls == 1);
    hk_runtime_release(rt);
    printf("  changed-imp-stops-its-domain: PASS\n");
}

int main(void) {
    RUN_TEST(test_changed_imp_stops_its_domain);
    RUN_TEST(test_local_method_full_lifecycle);
    RUN_TEST(test_class_method_through_the_lifecycle);
    RUN_TEST(test_inherited_override_reports_irreversible);
    RUN_TEST(test_two_runtimes_with_different_contexts);
    RUN_TEST(test_prepared_state_released_without_commit);
    RUN_TEST(test_failed_preparation_retains_no_state);
    RUN_TEST(test_absent_optional_target_does_not_fail_the_plan);
    RUN_TEST(test_absent_required_target_still_fails);
    RUN_TEST(test_deferred_target_survives_plan_and_retries);
    RUN_TEST(test_refusals_carry_distinct_diagnostics);
    printf("all objc wired tests passed\n");
    return 0;
}
