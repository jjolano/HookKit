#include <assert.h>
#include "domain_recheck.h"
#include "test_harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/engines/HKInlineEngine.h"
#include "test_code.h"

static hk_hook_spec_t address_spec(const char *id, uintptr_t target, void *replacement,
                                   hk_original_requirement_t original,
                                   const uint8_t *expected, size_t expected_size) {
    hk_hook_spec_t spec = test_address_spec(id, (void *)target);
    spec.target.address.expected_initial_bytes = expected;
    spec.target.address.expected_initial_bytes_size = expected_size;
    spec.replacement = replacement;
    spec.original_requirement = original;
    spec.continuation_policy = HK_CONTINUATION_FORBIDDEN;
    return spec;
}

static hk_inline_engine_ctx_t engine_ctx(void) {
    return (hk_inline_engine_ctx_t){ .write = test_write };
}

static void test_full_lifecycle_patches_and_reports(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;
    void *replacement = (void *)(target + 0x1000);  // near: a 4-byte B reaches

    hk_inline_engine_ctx_t ectx = engine_ctx();
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook =
        test_add(plan, address_spec("hook.fn", target, replacement, HK_ORIGINAL_NONE, NULL, 0));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "inline-terminal"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(fn[0] == A64_NOP);  // prepare mutated nothing

    hk_artifact_snapshot_t *process_before = NULL;
    assert(hk_copy_process_artifacts(&process_before) == HK_STATUS_OK);
    size_t process_count_before = hk_artifact_snapshot_count(process_before);
    hk_artifact_snapshot_release(process_before);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert((fn[0] & 0xFC000000u) == 0x14000000u);
    int32_t imm26 = (int32_t)((fn[0] & 0x03FFFFFFu) << 6) >> 6;
    assert(target + (intptr_t)imm26 * 4 == (uintptr_t)replacement);
    assert(fn[1] == A64_NOP && fn[4] == A64_RET);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);
    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.kind == HK_ARTIFACT_TARGET_TEXT_PATCH);
    assert(a.effects == HK_EFFECT_TARGET_TEXT_MUTATION);
    assert(a.address == target && a.size == 4);
    assert(memcmp(a.original_bytes.inline_bytes.data, body, 4) == 0);
    assert(a.mechanically_reversible);
    assert(a.request_id.high == test_result(hook).request_id.high &&
           a.request_id.low == test_result(hook).request_id.low);

    hk_artifact_snapshot_t *runtime_snap = NULL;
    assert(hk_runtime_copy_artifacts(rt, &runtime_snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(runtime_snap) == 1);
    hk_artifact_t runtime_artifact;
    assert(hk_artifact_snapshot_copy_at(runtime_snap, 0, &runtime_artifact) == HK_STATUS_OK);
    assert(runtime_artifact.artifact_id.high == a.artifact_id.high);
    assert(runtime_artifact.artifact_id.low == a.artifact_id.low);
    hk_artifact_snapshot_release(runtime_snap);

    hk_artifact_snapshot_t *process_after = NULL;
    assert(hk_copy_process_artifacts(&process_after) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(process_after) == process_count_before + 1);
    hk_artifact_snapshot_release(process_after);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(fn);
    printf("  full-lifecycle-patches-and-reports: PASS\n");
}

static void test_continuation_request_has_no_route(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;

    hk_inline_engine_ctx_t ectx = engine_ctx();
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    // Terminal inline destroys the prologue and cannot return an original.
    hk_hook_spec_t spec = address_spec("hook.wants.original", target, (void *)(target + 0x1000),
                                       HK_ORIGINAL_CALLABLE_CONTINUATION, NULL, 0);
    spec.continuation_policy = HK_CONTINUATION_ANY;
    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(hook).retryable);   // registering a relocating engine changes this
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(fn[0] == A64_NOP);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(fn);
    printf("  continuation-request-has-no-route: PASS\n");
}

static void test_refusals_carry_distinct_diagnostics(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;
    void *near = (void *)(target + 0x1000);
    const uint32_t pinned_wrong = A64_RET;

    hk_inline_engine_ctx_t ectx = engine_ctx();
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t s_align = address_spec("h.align", target + 2, near, HK_ORIGINAL_NONE, NULL, 0);
    hk_hook_spec_t s_pin   = address_spec("h.pin", target, near, HK_ORIGINAL_NONE,
                                          (const uint8_t *)&pinned_wrong, 4);
    const uint32_t tiny[] = {A64_RET, A64_NOP, A64_NOP, A64_NOP};
    uint32_t *tinyfn = test_code(tiny, 4);
    hk_hook_spec_t s_short = address_spec("h.short", (uintptr_t)tinyfn,
                                          (void *)((uintptr_t)tinyfn + (1ull << 40)),
                                          HK_ORIGINAL_NONE, NULL, 0);

    hk_hook_t *ha = test_add(plan, s_align);
    hk_hook_t *hp = test_add(plan, s_pin);
    hk_hook_t *hs = test_add(plan, s_short);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);

    assert(test_result(ha).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hp).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hs).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    assert(test_result(ha).error_code == (int64_t)HK_INLINE_MISALIGNED);
    assert(test_result(hp).error_code == (int64_t)HK_INLINE_PRECONDITION_FAILED);
    assert(test_result(hs).error_code == HK_ENGINE_DIAG_NON_ATOMIC_PATCH);
    assert(test_result(ha).error_message.data && test_result(hp).error_message.data);
    assert(test_result(hs).error_message.data);
    assert(test_result(hs).error_domain.data &&
           strcmp(test_result(hs).error_domain.data, "inline-terminal") == 0);

    assert(fn[0] == A64_NOP && tinyfn[0] == A64_RET);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    free(fn); free(tinyfn);
    printf("  refusals-carry-distinct-diagnostics: PASS\n");
}

static void test_expected_image_is_enforced_when_a_catalog_is_supplied(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;

    uint8_t hdr[0x200];
    test_image(hdr, sizeof(hdr), target & ~(uintptr_t)0xFFF, 0x2000);

    const uint8_t uuid[16] = {0xAA, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path = "/usr/lib/libtarget.dylib";
    e.header = hdr;
    e.slide = 0;
    e.uuid_present = true;
    memcpy(e.uuid, uuid, 16);
    test_catalog_add(cat, &e);

    hk_inline_engine_ctx_t ectx = engine_ctx();
    ectx.catalog = cat;
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t good = address_spec("h.right.image", target, (void *)(target + 0x1000),
                                       HK_ORIGINAL_NONE, NULL, 0);
    good.target.address.expected_image.struct_size = sizeof(good.target.address.expected_image);
    good.target.address.expected_image.struct_version = HK_ABI_VERSION_3_0;
    good.target.address.expected_image.kind = HK_IMAGE_EXACT_PATH;
    good.target.address.expected_image.path = "/usr/lib/libtarget.dylib";
    good.target.address.expected_uuid_present = true;
    memcpy(good.target.address.expected_uuid, uuid, 16);

    hk_hook_spec_t wrong = good;
    wrong.stable_hook_id = "h.wrong.image";
    wrong.target.address.expected_image.path = "/usr/lib/libnotloaded.dylib";

    hk_hook_t *hg = test_add(plan, good);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hg).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(plan);
    plan = test_plan(rt);
    hk_hook_t *hw = test_add(plan, wrong);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hw).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hw).error_code ==
           HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)HK_IMAGE_SCOPE_NO_MATCH);
    assert(test_result(hw).error_message.data &&
           strcmp(test_result(hw).error_message.data,
                  hk_image_scope_describe(HK_IMAGE_SCOPE_NO_MATCH)) == 0);
    assert(fn[0] == A64_NOP);

    hk_plan_release(plan);
    hk_runtime_release(rt);

    hk_image_catalog_destroy(cat);
    free(fn);
    printf("  expected-image-is-enforced-when-a-catalog-is-supplied: PASS\n");
}

static void test_non_atomic_entry_patch_is_refused_by_default(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 6);
    uintptr_t target = (uintptr_t)fn;
    // Well past a B's +/-128MB reach, so the patch must be the 16-byte form.
    void *far = (void *)(target + (1ull << 40));

    hk_inline_engine_ctx_t ectx = engine_ctx();
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook =
        test_add(plan, address_spec("h.far", target, far, HK_ORIGINAL_NONE, NULL, 0));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);

    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hook).error_code == HK_ENGINE_DIAG_NON_ATOMIC_PATCH);
    assert(test_result(hook).error_message.data);
    assert(fn[0] == A64_NOP);
    hk_plan_release(plan);
    hk_runtime_release(rt);

    free(fn);
    printf("  non-atomic-entry-patch-is-refused-by-default: PASS\n");
}

static void test_changed_entry_stops_its_domain(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    hk_inline_engine_ctx_t ectx = engine_ctx();
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_inline_engine, &ectx));
    check_domain_recheck(rt, address_spec("hook.domain", (uintptr_t)fn,
                                          (void *)((uintptr_t)fn + 0x1000),
                                          HK_ORIGINAL_NONE, NULL, 0), fn);
    hk_runtime_release(rt);
    free(fn);
    printf("  changed-entry-stops-its-domain: PASS\n");
}

int main(void) {
    RUN_TEST(test_changed_entry_stops_its_domain);
    RUN_TEST(test_full_lifecycle_patches_and_reports);
    RUN_TEST(test_continuation_request_has_no_route);
    RUN_TEST(test_refusals_carry_distinct_diagnostics);
    RUN_TEST(test_expected_image_is_enforced_when_a_catalog_is_supplied);
    RUN_TEST(test_non_atomic_entry_patch_is_refused_by_default);
    printf("all inline wired tests passed\n");
    return 0;
}
