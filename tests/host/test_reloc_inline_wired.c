#include "domain_recheck.h"
#include "test_harness.h"
#include "test_code.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "../../src/engines/HKInlineEngine.h"
#include "../../src/engines/HKRelocInlineEngine.h"

typedef struct {
    test_pages_t pages;
    unsigned write_calls;
    bool refuse_write;
    bool corrupt_write;
    hk_mutation_state_t write_failure;
    const hk_original_slot_t *slot;  // when set, must be filled before the store
} seam_t;

static hk_mutation_state_t seam_write(void *ctx, uintptr_t address, const uint8_t *data, size_t size) {
    seam_t *s = ctx; s->write_calls++;
    if (s->slot) {
        assert(hk_original_slot_load(s->slot) == s->pages.page + HK_RELOC_THUNK_BYTES);
    }
    if (s->refuse_write) return HK_MUTATION_NONE;
    memcpy((void *)address, data, size);
    if (s->corrupt_write) ((uint8_t *)address)[0] ^= 1;
    return s->write_failure != HK_MUTATION_NONE ? s->write_failure : HK_MUTATION_COMPLETE;
}

static hk_reloc_engine_ctx_t reloc_ctx(seam_t *s) {
    hk_reloc_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.pages = test_pages(&s->pages);
    c.write = seam_write; c.write_ctx = s;
    return c;
}
static hk_inline_engine_ctx_t terminal_ctx(seam_t *s) {
    hk_inline_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.write = seam_write; c.write_ctx = s;
    return c;
}

static hk_hook_spec_t address_spec(const char *id, uintptr_t target, void *replacement,
                                   hk_original_requirement_t original) {
    hk_hook_spec_t spec = test_address_spec(id, (void *)target);
    spec.replacement = replacement;
    spec.required_reach = HK_REACH_ENTRYPOINT;
    spec.original_requirement = original;
    spec.continuation_policy = HK_CONTINUATION_ANY;
    spec.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.role = HK_OPERATION_MANDATORY;
    return spec;
}

static void test_full_lifecycle_installs_and_reports(bool refuse_write) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;

    seam_t s; memset(&s, 0, sizeof(s));
    s.refuse_write = refuse_write;
    hk_reloc_engine_ctx_t ectx = reloc_ctx(&s);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = address_spec("h.cont", target, (void *)(target + 0x1000),
                                       HK_ORIGINAL_CALLABLE_CONTINUATION);
    hk_hook_t *hook = test_add(plan, spec);
    s.slot = hk_hook_original_slot(hook);
    assert(s.slot && hk_original_slot_load(s.slot) == NULL);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "inline-relocating"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hook).declared_prepare_effects ==
           (HK_EFFECT_EXECUTABLE_ALLOCATION | HK_EFFECT_STATIC_CONTINUATION_USE));
    assert(test_result(hook).observed_prepare_effects == HK_EFFECT_EXECUTABLE_ALLOCATION);
    hk_continuation_info_t prepared = test_result(hook).continuation;
    assert(prepared.kind == HK_CONTINUATION_KIND_DYNAMIC);
    assert(s.pages.alloc_calls == 1 && s.pages.seal_calls == 1);
    assert(fn[0] == A64_NOP);
    assert(s.write_calls == 0);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    if (refuse_write) {
        assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE && test_result(hook).mutation == HK_MUTATION_NONE);
        assert(s.pages.free_calls == 1 && !s.pages.page && fn[0] == A64_NOP);
        assert(hk_original_slot_load(s.slot) == NULL);
        assert(test_result(hook).continuation.kind == HK_CONTINUATION_KIND_NONE);
        assert(test_result(hook).continuation.address == 0 && test_result(hook).continuation.mapping_size == 0);
        assert(!test_result(hook).continuation.executable_memory_allocated);
        assert(test_result(hook).artifact_count == 0 && test_result(hook).observed_commit_effects == 0);
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(rt);
        free(fn);
        puts("  refused-write-clears-reclaimed-continuation: PASS");
        return;
    }
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(hook).continuation.kind == HK_CONTINUATION_KIND_DYNAMIC);
    assert(test_result(hook).continuation.address == prepared.address);
    assert(test_result(hook).continuation.mapping_id.high != 0 ||
           test_result(hook).continuation.mapping_id.low != 0);
    assert(test_result(hook).continuation.executable_memory_allocated);
    assert(fn[0] != A64_NOP);
    assert(fn[4] == A64_RET);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 2);
    hk_artifact_t t, a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &t) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_copy_at(snap, 1, &a) == HK_STATUS_OK);
    assert(t.kind == HK_ARTIFACT_TRAMPOLINE && !t.mechanically_reversible);
    assert(t.mapping.mapping_id.high == test_result(hook).continuation.mapping_id.high &&
           t.mapping.mapping_id.low == test_result(hook).continuation.mapping_id.low);
    assert(a.kind == HK_ARTIFACT_TARGET_TEXT_PATCH && a.mechanically_reversible);
    assert(a.replacement_pointer == spec.replacement);
    assert(a.request_id.high == test_result(hook).request_id.high &&
           a.request_id.low == test_result(hook).request_id.low);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    assert(s.pages.free_calls == 0 && s.pages.page);
    free(s.pages.page); free(fn);
    printf("  full-lifecycle-installs-and-reports: PASS\n");
}

static void test_both_inline_engines_coexist(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn_none = test_code(a, 5);
    uint32_t *fn_cont = test_code(a, 5);

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t rctx = reloc_ctx(&s);
    hk_inline_engine_ctx_t tctx = terminal_ctx(&s);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &tctx));
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &rctx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t s_none = address_spec("h.none", (uintptr_t)fn_none,
                                         (void *)((uintptr_t)fn_none + 0x1000),
                                         HK_ORIGINAL_NONE);
    hk_hook_spec_t s_cont = address_spec("h.cont", (uintptr_t)fn_cont,
                                         (void *)((uintptr_t)fn_cont + 0x1000),
                                         HK_ORIGINAL_CALLABLE_CONTINUATION);
    hk_hook_t *hn = test_add(plan, s_none);
    hk_hook_t *hc = test_add(plan, s_cont);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);

    assert(test_routed_to(hn, "inline-terminal"));
    assert(test_routed_to(hc, "inline-relocating"));

    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(s.pages.alloc_calls == 1);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hn).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(hc).outcome == HK_OUTCOME_ACTIVE);
    assert(fn_none[0] != A64_NOP && fn_cont[0] != A64_NOP);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 3);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(s.pages.page); free(fn_none); free(fn_cont);
    printf("  both-inline-engines-coexist: PASS\n");
}

static void test_registration_order_is_a_cost_decision(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(a, 5);

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t rctx = reloc_ctx(&s);
    hk_inline_engine_ctx_t tctx = terminal_ctx(&s);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &rctx));
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &tctx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = address_spec("h.none", (uintptr_t)fn,
                                       (void *)((uintptr_t)fn + 0x1000), HK_ORIGINAL_NONE);
    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "inline-relocating"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(s.pages.alloc_calls == 1);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(s.pages.page); free(fn);
    printf("  registration-order-is-a-cost-decision: PASS\n");
}

static void test_refusals_are_distinguishable(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(a, 5);
    const uint32_t tiny[] = {A64_RET, A64_NOP, A64_NOP, A64_NOP};
    uint32_t *tinyfn = test_code(tiny, 4);

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t ectx = reloc_ctx(&s);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t s_short = address_spec("h.short", (uintptr_t)tinyfn,
                                          (void *)((uintptr_t)tinyfn + 0x1000),
                                          HK_ORIGINAL_CALLABLE_CONTINUATION);
    hk_hook_spec_t s_align = address_spec("h.align", (uintptr_t)fn + 1,
                                          (void *)((uintptr_t)fn + 0x1000),
                                          HK_ORIGINAL_CALLABLE_CONTINUATION);
    hk_hook_t *hs = test_add(plan, s_short);
    hk_hook_t *ha = test_add(plan, s_align);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);

    assert(test_result(hs).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(ha).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hs).error_code == (int64_t)HK_RELOC_TARGET_TOO_SHORT);
    assert(test_result(ha).error_code == (int64_t)HK_RELOC_MISALIGNED);
    assert(test_result(ha).error_domain.data &&
           strcmp(test_result(ha).error_domain.data, "inline-relocating") == 0);
    assert(tinyfn[0] == A64_RET && fn[0] == A64_NOP);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(s.pages.page); free(fn); free(tinyfn);
    printf("  refusals-are-distinguishable: PASS\n");
}

static void test_image_scope_is_checked_before_allocating(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(a, 5);
    uintptr_t target = (uintptr_t)fn;

    uint8_t hdr[0x200];
    test_image(hdr, sizeof(hdr), target & ~(uintptr_t)0xFFF, 0x2000);

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path = "/usr/lib/libreal.dylib";
    e.header = hdr;
    test_catalog_add(cat, &e);

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t ectx = reloc_ctx(&s);
    ectx.catalog = cat;

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t wrong = address_spec("h.wrongimage", target,
                                        (void *)(target + 0x1000),
                                        HK_ORIGINAL_CALLABLE_CONTINUATION);
    wrong.target.address.expected_image.struct_size = sizeof(wrong.target.address.expected_image);
    wrong.target.address.expected_image.struct_version = HK_ABI_VERSION_3_0;
    wrong.target.address.expected_image.kind = HK_IMAGE_EXACT_PATH;
    wrong.target.address.expected_image.path = "/usr/lib/libnotloaded.dylib";

    hk_hook_t *hook = test_add(plan, wrong);
    test_analyze_and_prepare(plan);

    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hook).error_code ==
           HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)HK_IMAGE_SCOPE_NO_MATCH);
    assert(s.pages.alloc_calls == 0 && s.pages.seal_calls == 0);
    assert(fn[0] == A64_NOP);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_image_catalog_destroy(cat);
    free(fn);
    printf("  image-scope-is-checked-before-allocating: PASS\n");
}

static void test_pinned_prologue_reaches_the_engine(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(a, 5);
    uintptr_t target = (uintptr_t)fn;
    const uint32_t not_what_is_there = A64_RET;
    const uint32_t what_is_there = A64_NOP;

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t ectx = reloc_ctx(&s);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t bad = address_spec("h.pinned.bad", target, (void *)(target + 0x1000),
                                      HK_ORIGINAL_CALLABLE_CONTINUATION);
    bad.target.address.expected_initial_bytes = (const uint8_t *)&not_what_is_there;
    bad.target.address.expected_initial_bytes_size = 4;

    hk_hook_spec_t good = address_spec("h.pinned.good", target, (void *)(target + 0x1000),
                                       HK_ORIGINAL_CALLABLE_CONTINUATION);
    good.target.address.expected_initial_bytes = (const uint8_t *)&what_is_there;
    good.target.address.expected_initial_bytes_size = 4;

    hk_hook_t *hb = test_add(plan, bad);
    test_analyze_and_prepare(plan);
    assert(test_result(hb).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hb).error_code == (int64_t)HK_RELOC_PRECONDITION_FAILED);
    assert(fn[0] == A64_NOP);
    hk_plan_release(plan);

    hk_plan_t *p2 = test_plan(rt);
    hk_hook_t *hg = test_add(p2, good);
    test_analyze_and_prepare(p2);
    assert(test_result(hg).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(p2);
    hk_runtime_release(rt);
    free(s.pages.page); free(fn);
    printf("  pinned-prologue-reaches-the-engine: PASS\n");
}

static void test_forbidding_executable_allocation_routes_to_terminal(void) {
    const uint32_t a[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(a, 5);

    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t rctx = reloc_ctx(&s);
    hk_inline_engine_ctx_t tctx = terminal_ctx(&s);

    // Relocating first, so the constraint is what selects terminal.
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &rctx));
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &tctx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = address_spec("h.noexec", (uintptr_t)fn,
                                       (void *)((uintptr_t)fn + 0x1000),
                                       HK_ORIGINAL_NONE);
    spec.constraints = HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;

    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "inline-terminal"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(s.pages.alloc_calls == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(fn);
    printf("  forbidding-executable-allocation-routes-to-terminal: PASS\n");
}

static void test_prepared_storage_lifetime(void) {
    enum { ABANDONED, ENTRY_CHANGED, IMAGES_CHANGED, READBACK_FAILS, WRITE_UNKNOWN,
           WRITE_PARTIAL, CASES };
    for (unsigned mode = ABANDONED; mode < CASES; mode++) {
        const bool written = mode >= READBACK_FAILS;
        hk_ownership_reset_for_testing();
        const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
        uint32_t *fn = test_code(body, 5);
        seam_t s = {0};
        hk_reloc_engine_ctx_t ctx = reloc_ctx(&s);
        hk_runtime_t *rt = test_runtime();
        assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ctx));
        hk_plan_t *plan = test_plan(rt);
        hk_hook_spec_t spec = address_spec("lifetime", (uintptr_t)fn,
            (void *)((uintptr_t)fn + 0x1000), HK_ORIGINAL_CALLABLE_CONTINUATION);
        hk_hook_t *hook = test_add(plan, spec);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        assert(s.pages.alloc_calls == 1 && s.pages.seal_calls == 1 && s.pages.free_calls == 0);
        assert(hk_original_slot_load(hk_hook_original_slot(hook)) == NULL);
        if (mode == ENTRY_CHANGED) fn[0] = A64_RET;
        if (mode == IMAGES_CHANGED) {
            hk_image_entry_t entry = {.path = "/late-image"};
            test_catalog_add(rt->catalog, &entry);
        }
        s.corrupt_write = mode == READBACK_FAILS;
        s.write_failure = mode == WRITE_UNKNOWN ? HK_MUTATION_UNKNOWN :
            mode == WRITE_PARTIAL ? HK_MUTATION_PARTIAL : HK_MUTATION_NONE;
        if (mode != ABANDONED) {
            assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
            assert(test_result(hook).outcome == (mode == ENTRY_CHANGED ? HK_OUTCOME_FAILED_SAFE :
                mode == IMAGES_CHANGED ? HK_OUTCOME_STALE_PLAN :
                mode == WRITE_PARTIAL ? HK_OUTCOME_FAILED_PARTIAL : HK_OUTCOME_FAILED_UNKNOWN));
            if (mode >= WRITE_UNKNOWN) {
                assert(test_result(hook).mutation == s.write_failure && !test_result(hook).retryable);
                assert(test_result(hook).artifact_count == 2 && !test_result(hook).verified);
            }
            if (mode == ENTRY_CHANGED) {
                assert(s.pages.free_calls == 1 && !s.pages.page);
                assert(test_result(hook).continuation.kind == HK_CONTINUATION_KIND_NONE);
                assert(test_result(hook).continuation.address == 0);
            }
        }
        hk_plan_release(plan);
        hk_runtime_release(rt);
        assert(s.write_calls == (written ? 1u : 0u));
        assert(s.pages.free_calls == (written ? 0u : 1u));
        assert((s.pages.page != NULL) == written);
        free(s.pages.page);  // fixture teardown; unknown publication stays retained
        free(fn);
    }
    puts("  prepared-storage-lifetime: PASS");
}

static void test_changed_entry_stops_its_domain(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    seam_t s; memset(&s, 0, sizeof(s));
    hk_reloc_engine_ctx_t ectx = reloc_ctx(&s);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &ectx));
    check_domain_recheck(rt, address_spec("h.domain", (uintptr_t)fn,
                                          (void *)((uintptr_t)fn + 0x1000),
                                          HK_ORIGINAL_CALLABLE_CONTINUATION), fn);
    assert(s.pages.alloc_calls == 2 && s.pages.free_calls == 1 && s.write_calls == 1);
    hk_runtime_release(rt);
    free(s.pages.page);
    free(fn);
    printf("  changed-entry-stops-its-domain: PASS\n");
}

int main(void) {
    RUN_TEST(test_changed_entry_stops_its_domain);
    hk_ownership_reset_for_testing();
    test_full_lifecycle_installs_and_reports(false);
    hk_ownership_reset_for_testing();
    test_full_lifecycle_installs_and_reports(true);
    RUN_TEST(test_both_inline_engines_coexist);
    RUN_TEST(test_registration_order_is_a_cost_decision);
    RUN_TEST(test_refusals_are_distinguishable);
    RUN_TEST(test_image_scope_is_checked_before_allocating);
    RUN_TEST(test_pinned_prologue_reaches_the_engine);
    RUN_TEST(test_forbidding_executable_allocation_routes_to_terminal);
    RUN_TEST(test_prepared_storage_lifetime);
    printf("all relocating inline wired tests passed\n");
    return 0;
}
