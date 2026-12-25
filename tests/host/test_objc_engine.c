#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "fake_objc_runtime.h"
#include "../../src/core/HKArtifactLedger.h"

static hk_objc_target_t target_for(void *cls, const char *class_name,
                                   const char *sel_name,
                                   hk_objc_method_kind_t kind,
                                   hk_objc_inheritance_policy_t policy,
                                   hk_availability_t availability) {
    hk_objc_target_t t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t);
    t.struct_version = HK_ABI_VERSION_3_0;
    t.cls = cls;
    t.class_name = class_name;
    t.selector_name = sel_name;
    t.method_kind = kind;
    t.inheritance_policy = policy;
    t.availability = availability;
    return t;
}

static void test_local_method_replace_is_authoritative(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t rt = make_runtime(&w.rt);
    hk_objc_target_t t = target_for(&w.child, NULL, "bar", HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_LOCAL_METHOD_ONLY, HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_plan_t plan;
    assert(hk_objc_prepare(&rt, &t, &plan) == HK_OBJC_OK);
    assert(plan.is_local);
    assert(plan.original_imp == (void *)imp_child_bar);
    assert(strcmp(plan.types, "@:@") == 0);
    assert(w.rt.replace_calls == 0);
    assert(imp_on(&w.child, "bar") == (void *)imp_child_bar);

    hk_artifact_ledger_t *ledger = hk_artifact_ledger_create();
    hk_artifact_sink_t sink; memset(&sink, 0, sizeof(sink)); sink.ledger = ledger;

    void *original = NULL;
    sink.original_cell = &original;
    assert(hk_objc_commit(&rt, &plan, (void *)imp_replacement, &sink)
           == HK_MUTATION_COMPLETE);

    assert(imp_on(&w.child, "bar") == (void *)imp_replacement);
    assert(original == (void *)imp_child_bar);
    assert(imp_count_on(&w.child, "bar") == 1);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_artifact_snapshot_from_ledger(ledger, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);
    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.kind == HK_ARTIFACT_OBJC_METHOD_CHANGE);
    assert(a.effects == HK_EFFECT_OBJC_METADATA_MUTATION);
    assert(a.original_pointer == (void *)imp_child_bar);
    assert(a.replacement_pointer == (void *)imp_replacement);
    assert(a.mechanically_reversible);

    hk_artifact_snapshot_release(snap);
    hk_artifact_ledger_destroy(ledger);
    printf("  local-method-replace-is-authoritative: PASS\n");
}

static void test_revalidation_refuses_a_changed_imp(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t rt = make_runtime(&w.rt);

    hk_objc_target_t t = target_for(&w.child, NULL, "bar", HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_LOCAL_METHOD_ONLY,
                                    HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_plan_t plan;
    assert(hk_objc_prepare(&rt, &t, &plan) == HK_OBJC_OK);
    w.child.methods[0].imp = (void *)imp_someone_else;

    void *original = NULL;
    hk_artifact_sink_t sink = {.original_cell = &original};
    assert(hk_objc_commit(&rt, &plan, (void *)imp_replacement, &sink)
           == HK_MUTATION_NONE);
    assert(imp_on(&w.child, "bar") == (void *)imp_someone_else);
    assert(original == NULL);
    assert(w.rt.replace_calls == 0);
    printf("  revalidation-refuses-a-changed-imp: PASS\n");
}

static void test_availability_policies(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t rt = make_runtime(&w.rt);
    hk_objc_plan_t plan;
    hk_objc_target_t missing_req = target_for(NULL, "Nope", "foo", HK_OBJC_INSTANCE_METHOD,
                                              HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                              HK_AVAILABILITY_REQUIRED_NOW);
    assert(hk_objc_prepare(&rt, &missing_req, &plan) == HK_OBJC_CLASS_NOT_FOUND);

    hk_objc_target_t missing_opt = target_for(NULL, "Nope", "foo", HK_OBJC_INSTANCE_METHOD,
                                              HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                              HK_AVAILABILITY_OPTIONAL_IF_PRESENT);
    assert(hk_objc_prepare(&rt, &missing_opt, &plan) == HK_OBJC_NOT_APPLICABLE);
    hk_objc_target_t no_sel_req = target_for(&w.child, NULL, "nosuch", HK_OBJC_INSTANCE_METHOD,
                                             HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                             HK_AVAILABILITY_REQUIRED_NOW);
    assert(hk_objc_prepare(&rt, &no_sel_req, &plan) == HK_OBJC_METHOD_NOT_FOUND);

    hk_objc_target_t no_sel_opt = target_for(&w.child, NULL, "nosuch", HK_OBJC_INSTANCE_METHOD,
                                             HK_OBJC_ALLOW_INHERITED_OVERRIDE,
                                             HK_AVAILABILITY_OPTIONAL_IF_PRESENT);
    assert(hk_objc_prepare(&rt, &no_sel_opt, &plan) == HK_OBJC_NOT_APPLICABLE);
    hk_objc_target_t deferred = target_for(&w.child, NULL, "bar", HK_OBJC_INSTANCE_METHOD,
                                           HK_OBJC_LOCAL_METHOD_ONLY,
                                           HK_AVAILABILITY_DEFER_UNTIL_AVAILABLE);
    assert(hk_objc_prepare(&rt, &deferred, &plan) == HK_OBJC_OK);
    assert(plan.original_imp == (void *)imp_child_bar);

    assert(w.rt.replace_calls == 0);
    printf("  availability-policies: PASS\n");
}

static void test_resolution_by_name(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t rt = make_runtime(&w.rt);
    hk_objc_target_t by_name = target_for(NULL, "Child", "bar", HK_OBJC_INSTANCE_METHOD,
                                          HK_OBJC_LOCAL_METHOD_ONLY,
                                          HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_plan_t a;
    assert(hk_objc_prepare(&rt, &by_name, &a) == HK_OBJC_OK);
    assert(a.cls == &w.child && a.original_imp == (void *)imp_child_bar);
    hk_objc_target_t both = target_for(&w.child, "Base", "bar", HK_OBJC_INSTANCE_METHOD,
                                       HK_OBJC_LOCAL_METHOD_ONLY,
                                       HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_plan_t b;
    assert(hk_objc_prepare(&rt, &both, &b) == HK_OBJC_OK);
    assert(b.cls == &w.child);
    printf("  resolution-by-name: PASS\n");
}

static void test_method_with_no_implementation(void) {
    world_t w; world_init(&w);
    hk_objc_runtime_t rt = make_runtime(&w.rt);

    w.child.methods[0].imp = NULL;  // resolvable method, no implementation
    hk_objc_target_t t = target_for(&w.child, NULL, "bar", HK_OBJC_INSTANCE_METHOD,
                                    HK_OBJC_LOCAL_METHOD_ONLY,
                                    HK_AVAILABILITY_REQUIRED_NOW);
    hk_objc_plan_t plan;
    assert(hk_objc_prepare(&rt, &t, &plan) == HK_OBJC_NO_IMPLEMENTATION);
    assert(w.rt.replace_calls == 0);
    printf("  method-with-no-implementation: PASS\n");
}

int main(void) {
    test_local_method_replace_is_authoritative();
    test_revalidation_refuses_a_changed_imp();
    test_availability_policies();
    test_resolution_by_name();
    test_method_with_no_implementation();
    printf("all objc engine tests passed\n");
    return 0;
}
