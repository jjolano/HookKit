#include "domain_recheck.h"
#include "fake_objc_runtime.h"
#include "test_code.h"
#include "test_harness.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "../../src/engines/HKObjCEntryEngine.h"

typedef struct {
    test_pages_t pages;
    unsigned write_calls;
} seam_t;

static hk_mutation_state_t seam_write(void *ctx, uintptr_t address,
                                      const uint8_t *data, size_t size) {
    seam_t *s = ctx;
    s->write_calls++;
    memcpy((void *)address, data, size);
    return HK_MUTATION_COMPLETE;
}

static hk_reloc_engine_ctx_t reloc_ctx(seam_t *s) {
    hk_reloc_engine_ctx_t c = {0};
    c.pages = test_pages(&s->pages);
    c.write = seam_write;
    c.write_ctx = s;
    return c;
}

static hk_hook_spec_t objc_entry_spec(const char *id, void *cls,
                                      const char *selector,
                                      hk_objc_inheritance_policy_t policy,
                                      void *replacement) {
    hk_hook_spec_t spec = test_objc_spec(id, NULL, selector);
    spec.target.objc.cls = cls;
    spec.target.objc.method_kind = HK_OBJC_INSTANCE_METHOD;
    spec.target.objc.inheritance_policy = policy;
    spec.target.objc.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.replacement = replacement;
    spec.required_reach = HK_REACH_ENTRYPOINT;
    spec.preferred_reach = spec.required_reach;
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    return spec;
}

static void test_entry_lifecycle(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *imp = test_code(body, 5);
    uint32_t *replacement = test_code(body, 5);

    world_t w;
    world_init(&w);
    w.child.methods[0].imp = (void *)imp;

    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_runtime_t objc = make_runtime(&w.rt);
    hk_reloc_engine_ctx_t reloc = reloc_ctx(&s);
    hk_objc_entry_engine_ctx_t ectx = {&objc, &reloc};
    hk_objc_runtime_t mctx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &mctx));
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.entry", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(test_routed_to(hook, "objc-entry"));
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hook).continuation.kind == HK_CONTINUATION_KIND_DYNAMIC);
    assert(s.pages.alloc_calls == 1 && s.write_calls == 0);
    assert(w.rt.replace_calls == 0);
    assert(imp_on(&w.child, "bar") == (void *)imp);
    assert(imp[0] == A64_NOP);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(hook).continuation.kind == HK_CONTINUATION_KIND_DYNAMIC);
    assert(w.rt.replace_calls == 0);
    assert(imp_on(&w.child, "bar") == (void *)imp);
    assert(imp[0] != A64_NOP);
    assert(s.write_calls == 1);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 2);
    hk_artifact_t first;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &first) == HK_STATUS_OK);
    assert(first.kind == HK_ARTIFACT_TRAMPOLINE);
    hk_artifact_snapshot_release(snap);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(imp);
    free(replacement);
    puts("  entry-lifecycle: PASS");
}

static void test_dispatch_request_stays_on_metadata_engine(void) {
    world_t w;
    world_init(&w);
    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_runtime_t objc = make_runtime(&w.rt);
    hk_reloc_engine_ctx_t reloc = reloc_ctx(&s);
    hk_objc_entry_engine_ctx_t ectx = {&objc, &reloc};
    hk_objc_runtime_t mctx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &mctx));
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.dispatch", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)imp_replacement);
    spec.required_reach = HK_REACH_OBJC_DISPATCH;
    spec.preferred_reach = HK_REACH_OBJC_DISPATCH;
    spec.original_requirement = HK_ORIGINAL_NONE;

    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "objc"));
    assert(s.pages.alloc_calls == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  dispatch-request-prefers-metadata: PASS");
}

static void test_static_route_when_dynamic_forbidden(void) {
    world_t w;
    world_init(&w);
    seam_t dynamic_seams;
    seam_t static_seams;
    memset(&dynamic_seams, 0, sizeof(dynamic_seams));
    memset(&static_seams, 0, sizeof(static_seams));
    hk_objc_runtime_t objc = make_runtime(&w.rt);
    hk_reloc_engine_ctx_t dynamic_reloc = reloc_ctx(&dynamic_seams);
    hk_reloc_engine_ctx_t static_reloc = reloc_ctx(&static_seams);
    hk_objc_entry_engine_ctx_t dynamic_ctx = {&objc, &dynamic_reloc};
    hk_objc_entry_engine_ctx_t static_ctx = {&objc, &static_reloc};
    hk_objc_runtime_t mctx = make_runtime(&w.rt);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_engine, &mctx));
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &dynamic_ctx));
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_static_engine, &static_ctx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.static", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)imp_replacement);
    spec.constraints = HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "objc-entry-static"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  static-route-when-dynamic-forbidden: PASS");
}

static void test_inherited_entry_is_refused(void) {
    world_t w;
    world_init(&w);
    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_runtime_t objc = make_runtime(&w.rt);
    hk_reloc_engine_ctx_t reloc = reloc_ctx(&s);
    hk_objc_entry_engine_ctx_t ectx = {&objc, &reloc};

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = objc_entry_spec(
        "hook.inherited", &w.child, "foo", HK_OBJC_ALLOW_INHERITED_OVERRIDE,
        (void *)imp_replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hook).error_message.data != NULL);
    assert(strstr(test_result(hook).error_message.data, "inherited") != NULL);
    assert(s.pages.alloc_calls == 0);
    assert(w.rt.replace_calls == 0);
    assert(imp_count_on(&w.child, "foo") == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  inherited-entry-is-refused: PASS");
}

static void test_stale_imp_blocks_commit(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *imp = test_code(body, 5);
    uint32_t *replacement = test_code(body, 5);

    world_t w;
    world_init(&w);
    w.child.methods[0].imp = (void *)imp;

    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_runtime_t objc = make_runtime(&w.rt);
    hk_reloc_engine_ctx_t reloc = reloc_ctx(&s);
    hk_objc_entry_engine_ctx_t ectx = {&objc, &reloc};

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = objc_entry_spec(
        "hook.stale", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)replacement);
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);

    w.child.methods[0].imp = (void *)imp_someone_else;
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hook).mutation == HK_MUTATION_NONE);
    assert(s.write_calls == 0);
    assert(imp[0] == A64_NOP);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(imp);
    free(replacement);
    puts("  stale-imp-blocks-commit: PASS");
}
static void test_changed_target_stops_its_domain(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    for (int entry_changes = 0; entry_changes < 2; entry_changes++) {
        hk_ownership_reset_for_testing();
        uint32_t *imp = test_code(body, 5);
        uint32_t *replacement = test_code(body, 5);
        world_t w;
        world_init(&w);
        w.child.methods[0].imp = (void *)imp;
        seam_t s;
        memset(&s, 0, sizeof(s));
        hk_objc_runtime_t objc = make_runtime(&w.rt);
        hk_reloc_engine_ctx_t reloc = reloc_ctx(&s);
        hk_objc_entry_engine_ctx_t ectx = {&objc, &reloc};
        hk_runtime_t *rt = test_runtime();
        assert(hk_runtime_register_engine(rt, &hk_objc_entry_engine, &ectx));
        check_domain_recheck(rt, objc_entry_spec("hook.domain", &w.child, "bar",
                                                 HK_OBJC_LOCAL_METHOD_ONLY,
                                                 (void *)replacement),
                             entry_changes ? (void *)imp
                                           : (void *)&w.child.methods[0].imp);
        assert(s.write_calls == 1);
        hk_runtime_release(rt);
        free(s.pages.page);
        free(imp);
        free(replacement);
    }
    puts("  changed-target-stops-its-domain: PASS");
}

int main(void) {
    RUN_TEST(test_entry_lifecycle);
    RUN_TEST(test_dispatch_request_stays_on_metadata_engine);
    RUN_TEST(test_static_route_when_dynamic_forbidden);
    RUN_TEST(test_inherited_entry_is_refused);
    RUN_TEST(test_stale_imp_blocks_commit);
    RUN_TEST(test_changed_target_stops_its_domain);
    puts("objc-entry wired tests: PASS");
    return 0;
}
