// End-to-end: the plan lifecycle driving the objc-entry wrapper. The method
// IMP is a synthetic A64 code page, so the test proves the wrapper resolves
// the method, delegates to the real relocating engine, and never calls
// class_replaceMethod.

#include <assert.h>
#include "test_harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "domain_recheck.h"
#include "fake_objc_runtime.h"
#include "../../src/core/HKPlanInternal.h"
#include "../../src/core/HKOwnership.h"
#include "../../src/core/HKReportInternal.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "../../src/engines/HKObjCEntryVtable.h"
#include "../../src/engines/HKObjCVtable.h"
#include "../../src/engines/HKRelocInlineVtable.h"

#define A64_NOP 0xD503201Fu
#define A64_RET 0xD65F03C0u

typedef struct {
    uint8_t *page;
    unsigned alloc_calls;
    unsigned seal_calls;
    unsigned write_calls;
    unsigned free_calls;
} seam_t;

static uintptr_t seam_alloc(void *ctx, size_t size, uintptr_t near,
                            hk_artifact_mapping_t *mapping) {
    seam_t *s = ctx;
    (void)near;
    s->alloc_calls++;
    s->page = aligned_alloc(16, (size + 15) & ~(size_t)15);
    assert(s->page);
    memset(s->page, 0, size);
    mapping->kind = HK_MAPPING_ANONYMOUS;
    mapping->base = (uintptr_t)s->page;
    mapping->size = (size + 15) & ~(size_t)15;
    return (uintptr_t)s->page;
}

static bool seam_seal(void *ctx, uintptr_t page, size_t size) {
    seam_t *s = ctx;
    (void)page;
    (void)size;
    s->seal_calls++;
    return true;
}

static hk_mutation_state_t seam_write(void *ctx, uintptr_t address,
                                      const uint8_t *data, size_t size) {
    seam_t *s = ctx;
    s->write_calls++;
    memcpy((void *)address, data, size);
    return HK_MUTATION_COMPLETE;
}

static void seam_free_page(void *ctx, uintptr_t page, size_t size) {
    seam_t *s = ctx;
    (void)size;
    s->free_calls++;
    free((void *)page);
    if ((uintptr_t)s->page == page) {
        s->page = NULL;
    }
}

static uint32_t *make_fn(const uint32_t *insns, size_t count) {
    uint32_t *p = aligned_alloc(16, ((count * 4) + 15) & ~(size_t)15);
    assert(p);
    memcpy(p, insns, count * 4);
    return p;
}

static hk_reloc_engine_ctx_t reloc_ctx(seam_t *s) {
    hk_reloc_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.alloc = seam_alloc;
    c.seal = seam_seal;
    c.free_page = seam_free_page;
    c.seam_ctx = s;
    c.write = seam_write;
    c.write_ctx = s;
    return c;
}

static hk_objc_entry_engine_ctx_t entry_ctx(fake_rt_t *rt, seam_t *s,
                                            const hk_engine_vtable_t *inner) {
    hk_objc_entry_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.runtime = make_runtime(rt);
    c.reloc = reloc_ctx(s);
    c.inner = inner;
    return c;
}

static hk_objc_engine_ctx_t metadata_ctx(fake_rt_t *rt) {
    hk_objc_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.runtime = make_runtime(rt);
    return c;
}

static hk_hook_spec_t objc_entry_spec(const char *id, void *cls,
                                      const char *selector,
                                      hk_objc_inheritance_policy_t policy,
                                      void *replacement) {
    hk_hook_spec_t spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.struct_version = HK_ABI_VERSION_3_0;
    spec.stable_hook_id = id;
    spec.target_kind = HK_TARGET_OBJC_METHOD;
    spec.target.objc.struct_size = sizeof(spec.target.objc);
    spec.target.objc.struct_version = HK_ABI_VERSION_3_0;
    spec.target.objc.cls = cls;
    spec.target.objc.selector_name = selector;
    spec.target.objc.method_kind = HK_OBJC_INSTANCE_METHOD;
    spec.target.objc.inheritance_policy = policy;
    spec.target.objc.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.replacement = replacement;
    spec.required_reach = HK_REACH_ENTRYPOINT;
    spec.preferred_reach = spec.required_reach;
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    spec.continuation_policy = HK_CONTINUATION_ANY;
    spec.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.role = HK_OPERATION_MANDATORY;
    return spec;
}

static void test_entry_lifecycle(void) {
    hk_ownership_reset_for_testing();
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *imp = make_fn(body, 5);
    uint32_t *replacement = make_fn(body, 5);

    world_t w;
    world_init(&w);
    w.child.methods[0].imp = (void *)imp;

    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_entry_engine_ctx_t ectx =
        entry_ctx(&w.rt, &s, hk_reloc_inline_vtable());
    hk_objc_engine_ctx_t mctx = metadata_ctx(&w.rt);

    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine_with_context(rt, hk_objc_vtable(),
                                                   &mctx));
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_vtable(), &ectx));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.entry", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)replacement);
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hook->matched_engine == hk_objc_entry_vtable());

    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(hook->result.outcome == HK_OUTCOME_PREPARED);
    assert(hook->result.continuation.kind == HK_CONTINUATION_KIND_DYNAMIC);
    assert(s.alloc_calls == 1 && s.write_calls == 0);
    assert(w.rt.replace_calls == 0);
    assert(imp_on(&w.child, "bar") == (void *)imp);
    assert(imp[0] == A64_NOP);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hook->result.outcome == HK_OUTCOME_ACTIVE);
    assert(hook->result.continuation.kind == HK_CONTINUATION_KIND_DYNAMIC);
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
    hk_ownership_reset_for_testing();
    world_t w;
    world_init(&w);
    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_entry_engine_ctx_t ectx =
        entry_ctx(&w.rt, &s, hk_reloc_inline_vtable());
    hk_objc_engine_ctx_t mctx = metadata_ctx(&w.rt);

    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine_with_context(rt, hk_objc_vtable(),
                                                   &mctx));
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_vtable(), &ectx));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.dispatch", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)imp_replacement);
    spec.required_reach = HK_REACH_OBJC_DISPATCH;
    spec.preferred_reach = HK_REACH_OBJC_DISPATCH;
    spec.original_requirement = HK_ORIGINAL_NONE;

    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hook->matched_engine == hk_objc_vtable());
    assert(s.alloc_calls == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  dispatch-request-prefers-metadata: PASS");
}

static void test_static_route_when_dynamic_forbidden(void) {
    hk_ownership_reset_for_testing();
    world_t w;
    world_init(&w);
    seam_t dynamic_seams;
    seam_t static_seams;
    memset(&dynamic_seams, 0, sizeof(dynamic_seams));
    memset(&static_seams, 0, sizeof(static_seams));
    hk_objc_entry_engine_ctx_t dynamic_ctx =
        entry_ctx(&w.rt, &dynamic_seams, hk_reloc_inline_vtable());
    hk_objc_entry_engine_ctx_t static_ctx =
        entry_ctx(&w.rt, &static_seams, hk_static_inline_vtable());
    hk_objc_engine_ctx_t mctx = metadata_ctx(&w.rt);

    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine_with_context(rt, hk_objc_vtable(),
                                                   &mctx));
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_vtable(), &dynamic_ctx));
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_static_vtable(), &static_ctx));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.static", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)imp_replacement);
    spec.constraints = HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hook->matched_engine == hk_objc_entry_static_vtable());

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  static-route-when-dynamic-forbidden: PASS");
}

static void test_inherited_entry_is_refused(void) {
    hk_ownership_reset_for_testing();
    world_t w;
    world_init(&w);
    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_entry_engine_ctx_t ectx =
        entry_ctx(&w.rt, &s, hk_reloc_inline_vtable());

    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_vtable(), &ectx));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    // -foo lives on Base; ALLOW_INHERITED_OVERRIDE is not a shared-IMP
    // opt-in, so entry mode must refuse before allocating a page.
    hk_hook_spec_t spec = objc_entry_spec(
        "hook.inherited", &w.child, "foo", HK_OBJC_ALLOW_INHERITED_OVERRIDE,
        (void *)imp_replacement);
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(hook->result.outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hook->result.error_message.data != NULL);
    assert(strstr(hook->result.error_message.data, "inherited") != NULL);
    assert(s.alloc_calls == 0);
    assert(w.rt.replace_calls == 0);
    assert(imp_count_on(&w.child, "foo") == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    puts("  inherited-entry-is-refused: PASS");
}

static void test_stale_imp_blocks_commit(void) {
    hk_ownership_reset_for_testing();
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *imp = make_fn(body, 5);
    uint32_t *replacement = make_fn(body, 5);

    world_t w;
    world_init(&w);
    w.child.methods[0].imp = (void *)imp;

    seam_t s;
    memset(&s, 0, sizeof(s));
    hk_objc_entry_engine_ctx_t ectx =
        entry_ctx(&w.rt, &s, hk_reloc_inline_vtable());

    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine_with_context(
               rt, hk_objc_entry_vtable(), &ectx));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    hk_hook_spec_t spec = objc_entry_spec(
        "hook.stale", &w.child, "bar", HK_OBJC_LOCAL_METHOD_ONLY,
        (void *)replacement);
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);

    w.child.methods[0].imp = (void *)imp_someone_else;
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hook->result.outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hook->result.mutation == HK_MUTATION_NONE);
    assert(s.write_calls == 0);
    assert(imp[0] == A64_NOP);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(imp);
    free(replacement);
    puts("  stale-imp-blocks-commit: PASS");
}

// Both halves go stale on their own: the method can resolve elsewhere, or the
// resolved implementation's entry can be patched by someone else.
static void test_changed_target_stops_its_domain(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    for (int entry_changes = 0; entry_changes < 2; entry_changes++) {
        hk_ownership_reset_for_testing();
        uint32_t *imp = make_fn(body, 5);
        uint32_t *replacement = make_fn(body, 5);
        world_t w;
        world_init(&w);
        w.child.methods[0].imp = (void *)imp;
        seam_t s;
        memset(&s, 0, sizeof(s));
        hk_objc_entry_engine_ctx_t ectx =
            entry_ctx(&w.rt, &s, hk_reloc_inline_vtable());
        hk_runtime_t *rt = NULL;
        assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
        assert(hk_runtime_register_engine_with_context(
                   rt, hk_objc_entry_vtable(), &ectx));
        check_domain_recheck(rt, objc_entry_spec("hook.domain", &w.child, "bar",
                                                 HK_OBJC_LOCAL_METHOD_ONLY,
                                                 (void *)replacement),
                             entry_changes ? (void *)imp
                                           : (void *)&w.child.methods[0].imp);
        assert(s.write_calls == 1);
        hk_runtime_release(rt);
        free(s.page);
        free(imp);
        free(replacement);
    }
    hk_ownership_reset_for_testing();
    puts("  changed-target-stops-its-domain: PASS");
}

int main(void) {
    setbuf(stdout, NULL);
    puts("objc-entry wired tests:");
    test_entry_lifecycle();
    test_dispatch_request_stays_on_metadata_engine();
    test_static_route_when_dynamic_forbidden();
    test_inherited_entry_is_refused();
    test_stale_imp_blocks_commit();
    test_changed_target_stops_its_domain();
    puts("objc-entry wired tests: PASS");
    return 0;
}
