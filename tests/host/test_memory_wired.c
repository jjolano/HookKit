#include "test_harness.h"
#include "test_code.h"
#include "../../src/engines/HKMemoryEngine.h"

#define REGION 4u
static const uint8_t ORIGINAL[REGION]    = {0x11, 0x22, 0x33, 0x44};
static const uint8_t REPLACEMENT[REGION] = {0xAA, 0xBB, 0xCC, 0xDD};
static const uint8_t SECOND_REPLACEMENT[REGION] = {0xEE, 0xFF, 0x00, 0x11};

static hk_hook_spec_t memory_spec(const char *id, uintptr_t address, bool relative,
                                  const uint8_t *expected, const uint8_t *replacement) {
    hk_hook_spec_t spec = test_memory_spec(id, (void *)address, expected, replacement, REGION);
    spec.target.memory.address_is_image_relative = relative;
    spec.target.memory.kind = HK_MEMORY_KIND_CODE;
    return spec;
}

static hk_memory_engine_ctx_t engine_ctx_for(uintptr_t image_base) {
    hk_memory_engine_ctx_t c = {.image_base = image_base, .write = test_write};
    return c;
}

static void test_absolute_patch_full_lifecycle(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);

    hk_memory_engine_ctx_t ectx = engine_ctx_for(0);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, memory_spec("patch.abs", (uintptr_t)region, false,
                                                 ORIGINAL, REPLACEMENT));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "memory"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(memcmp(region, ORIGINAL, REGION) == 0);

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(memcmp(region, REPLACEMENT, REGION) == 0);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 1);
    hk_artifact_t a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &a) == HK_STATUS_OK);
    assert(a.kind == HK_ARTIFACT_MEMORY_PATCH);
    assert(a.effects == HK_EFFECT_MEMORY_MUTATION);
    assert(a.address == (uintptr_t)region && a.size == REGION);
    assert(a.original_bytes.representation == HK_BYTE_STORAGE_INLINE);
    assert(a.original_bytes.inline_bytes.size == REGION);
    assert(memcmp(a.original_bytes.inline_bytes.data, ORIGINAL, REGION) == 0);
    assert(a.mechanically_reversible);
    assert(a.request_id.high == test_result(hook).request_id.high &&
           a.request_id.low == test_result(hook).request_id.low);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  absolute-patch-full-lifecycle: PASS\n");
}

static void test_image_relative_patch(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    const uintptr_t offset = 0x40;

    hk_memory_engine_ctx_t ectx = engine_ctx_for((uintptr_t)region - offset);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, memory_spec("patch.rel", offset, true,
                                                 ORIGINAL, REPLACEMENT));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(memcmp(region, REPLACEMENT, REGION) == 0);

    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  image-relative-patch: PASS\n");
}

static void test_precondition_failure_surfaces_at_prepare(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    uint8_t wrong_expected[REGION] = {0x11, 0x22, 0x33, 0x99};

    hk_memory_engine_ctx_t ectx = engine_ctx_for(0);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, memory_spec("patch.bad", (uintptr_t)region, false,
                                                 wrong_expected, REPLACEMENT));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "memory"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);
    assert(memcmp(region, ORIGINAL, REGION) == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  precondition-failure-surfaces-at-prepare: PASS\n");
}

static void test_same_memory_target_fails_closed_across_plans(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);

    hk_memory_engine_ctx_t ectx = engine_ctx_for(0);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));

    hk_plan_t *first_plan = test_plan(rt);
    hk_hook_t *first = test_add(first_plan, memory_spec("patch.first", (uintptr_t)region, false,
                                                        ORIGINAL, REPLACEMENT));
    test_analyze_and_prepare(first_plan);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(first_plan, &report) == HK_STATUS_OK);
    assert(test_result(first).outcome == HK_OUTCOME_ACTIVE);
    hk_report_release(report);
    hk_plan_release(first_plan);

    hk_plan_t *second_plan = test_plan(rt);
    hk_hook_spec_t second_spec = memory_spec("patch.second", (uintptr_t)region, false,
                                             REPLACEMENT, SECOND_REPLACEMENT);
    second_spec.target.memory.kind = HK_MEMORY_KIND_DATA;
    hk_hook_t *second = test_add(second_plan, second_spec);
    test_analyze_and_prepare(second_plan);
    report = NULL;
    assert(hk_plan_commit(second_plan, &report) == HK_STATUS_OK);
    assert(test_result(second).outcome == HK_OUTCOME_CONFLICT);
    assert(test_result(second).mutation == HK_MUTATION_NONE);
    assert(memcmp(region, REPLACEMENT, REGION) == 0);

    hk_report_release(report);
    hk_plan_release(second_plan);
    hk_runtime_release(rt);
    printf("  same-memory-target-fails-closed-across-plans: PASS\n");
}

// The adapter receives image_base directly, so the base_image selector must
// agree with the catalog image.
static void test_base_image_is_enforced_for_relative_targets(void) {
    uint8_t region[REGION];
    memcpy(region, ORIGINAL, REGION);
    const uintptr_t offset = 0x40;
    const uintptr_t image_base = (uintptr_t)region - offset;

    // A synthetic image whose __TEXT span covers the region.
    uint8_t hdr[0x200];
    test_image(hdr, sizeof(hdr), image_base & ~(uintptr_t)0xFFF, 0x2000);

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path = "/usr/lib/libtarget.dylib";
    e.header = hdr;
    test_catalog_add(cat, &e);

    hk_memory_engine_ctx_t ectx = engine_ctx_for(image_base);
    ectx.catalog = cat;

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t right = memory_spec("p.right", offset, true, ORIGINAL, REPLACEMENT);
    right.target.memory.base_image.struct_size = sizeof(right.target.memory.base_image);
    right.target.memory.base_image.struct_version = HK_ABI_VERSION_3_0;
    right.target.memory.base_image.kind = HK_IMAGE_EXACT_PATH;
    right.target.memory.base_image.path = "/usr/lib/libtarget.dylib";

    hk_hook_spec_t wrong = right;
    wrong.stable_hook_id = "p.wrong";
    wrong.target.memory.base_image.path = "/usr/lib/libnotloaded.dylib";

    hk_hook_t *hr = test_add(plan, right);
    hk_hook_t *hw = test_add(plan, wrong);
    test_analyze_and_prepare(plan);

    assert(test_result(hr).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hw).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hw).error_code ==
           HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)HK_IMAGE_SCOPE_NO_MATCH);
    assert(memcmp(region, ORIGINAL, REGION) == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);

    // An absolute target has no image scope, so base_image is ignored.
    hk_runtime_t *rt2 = test_runtime();
    assert(hk_runtime_register_engine(rt2, &hk_memory_engine, &ectx));
    hk_plan_t *p2 = test_plan(rt2);
    hk_hook_spec_t absolute = memory_spec("p.abs", (uintptr_t)region, false, ORIGINAL, REPLACEMENT);
    absolute.target.memory.base_image = wrong.target.memory.base_image;
    hk_hook_t *habs = test_add(p2, absolute);
    test_analyze_and_prepare(p2);
    assert(test_result(habs).outcome == HK_OUTCOME_PREPARED);

    hk_plan_release(p2);
    hk_runtime_release(rt2);
    hk_image_catalog_destroy(cat);
    printf("  base-image-is-enforced-for-relative-targets: PASS\n");
}

// The last mandatory member goes stale or is owned elsewhere after preparation.
static void test_domain_is_refused_before_its_first_write(void) {
    for (int owned = 0; owned < 2; owned++) {
        hk_ownership_reset_for_testing();
        uint8_t regions[3][REGION];
        for (int i = 0; i < 3; i++) memcpy(regions[i], ORIGINAL, REGION);

        hk_memory_engine_ctx_t ectx = engine_ctx_for(0);
        hk_runtime_t *rt = test_runtime();
        assert(hk_runtime_register_engine(rt, &hk_memory_engine, &ectx));
        hk_plan_t *plan = test_plan(rt);
        hk_domain_t *domain = test_domain(plan, "domain.patches", true);

        const char *ids[] = {"patch.0", "patch.1", "patch.2"};
        hk_hook_t *hooks[3];
        for (int i = 0; i < 3; i++) {
            hk_hook_spec_t spec = memory_spec(ids[i], (uintptr_t)regions[i], false,
                                              ORIGINAL, REPLACEMENT);
            spec.domain = domain;
            assert(hk_plan_add_hook(plan, &spec, &hooks[i]) == HK_STATUS_OK);
        }
        test_analyze_and_prepare(plan);

        if (owned) {
            hk_plan_t *other = test_plan(rt);
            hk_hook_t *winner = test_add(other, memory_spec("patch.other", (uintptr_t)regions[2],
                                                            false, ORIGINAL, SECOND_REPLACEMENT));
            test_analyze_and_prepare(other);
            assert(hk_plan_commit(other, NULL) == HK_STATUS_OK);
            assert(test_result(winner).outcome == HK_OUTCOME_ACTIVE);
            hk_plan_release(other);
            // Same bytes again, so only the ownership check can object.
            memcpy(regions[2], ORIGINAL, REGION);
        } else {
            regions[2][REGION - 1] ^= 1;
        }

        hk_report_t *report = NULL;
        assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
        assert(hk_plan_state(plan) == HK_PLAN_FAILED);
        assert(memcmp(regions[0], ORIGINAL, REGION) == 0);
        assert(memcmp(regions[1], ORIGINAL, REGION) == 0);
        assert(test_result(hooks[0]).outcome == HK_OUTCOME_FAILED_SAFE);
        assert(test_result(hooks[1]).outcome == HK_OUTCOME_FAILED_SAFE);
        assert(test_result(hooks[2]).outcome ==
               (owned ? HK_OUTCOME_CONFLICT : HK_OUTCOME_STALE_PLAN));
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
        assert(hk_artifact_snapshot_count(snapshot) == 0);
        hk_artifact_snapshot_release(snapshot);
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(rt);
    }
    printf("  domain-is-refused-before-its-first-write: PASS\n");
}

int main(void) {
    RUN_TEST(test_domain_is_refused_before_its_first_write);
    RUN_TEST(test_absolute_patch_full_lifecycle);
    RUN_TEST(test_image_relative_patch);
    RUN_TEST(test_precondition_failure_surfaces_at_prepare);
    RUN_TEST(test_same_memory_target_fails_closed_across_plans);
    RUN_TEST(test_base_image_is_enforced_for_relative_targets);
    printf("all memory wired tests passed\n");
    return 0;
}
