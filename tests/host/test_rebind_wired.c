#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "domain_recheck.h"
#include "test_harness.h"
#include "rebind_fixture.h"
#include "../../src/engines/HKRebindEngine.h"

#define REPLACEMENT UINT64_C(0xBBBB2222)

static hk_mutation_state_t buffer_write(void *ctx, uintptr_t address, uint64_t value) {
    if (ctx) assert(hk_original_slot_load(ctx) == (void *)(uintptr_t)ORIGINAL);
    memcpy((void *)address, &value, sizeof(value));
    return HK_MUTATION_COMPLETE;
}

static uint64_t slot(const uint8_t *img, size_t off) {
    uint64_t value;
    memcpy(&value, img + off, sizeof(value));
    return value;
}

static hk_hook_spec_t symbol_spec(const char *id, const char *symbol) {
    hk_hook_spec_t spec = test_symbol_spec(id, symbol);
    spec.replacement = (void *)(uintptr_t)REPLACEMENT;
    return spec;
}

static void add_image(hk_image_catalog_t *catalog, uint8_t *image, const char *path) {
    hk_image_entry_t entry = { .header = image, .path = path,
                               .slide = (uintptr_t)image - V_BASE };
    test_catalog_add(catalog, &entry);
}

static void test_full_lifecycle(void) {
    uint8_t *img = aligned_alloc(64, IMG_SIZE);
    assert(img);
    hk_test_build_rebind_image(img);
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog);
    add_image(catalog, img, "/usr/lib/importer.dylib");
    hk_rebind_engine_ctx_t ctx = { .catalog = catalog, .write = buffer_write };
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_rebind_engine, &ctx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = symbol_spec("hook.malloc", "malloc");
    spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
    hk_hook_t *hook = test_add(plan, spec);
    ctx.write_ctx = (void *)hk_hook_original_slot(hook);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert(test_routed_to(hook, "fishhook"));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(slot(img, GOT_OFF) == ORIGINAL && slot(img, GOT_OFF + 8) == ORIGINAL);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    hk_hook_result_t result = test_result(hook);
    assert(result.outcome == HK_OUTCOME_ACTIVE && result.mutation == HK_MUTATION_COMPLETE);
    assert(slot(img, GOT_OFF) == REPLACEMENT && slot(img, GOT_OFF + 8) == REPLACEMENT);
    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 2);
    hk_artifact_t artifact;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &artifact) == HK_STATUS_OK);
    assert(artifact.kind == HK_ARTIFACT_IMPORT_SLOT && artifact.effects == HK_EFFECT_IMPORT_MUTATION);
    assert((uintptr_t)artifact.original_pointer == ORIGINAL && (uintptr_t)artifact.replacement_pointer == REPLACEMENT);
    assert(artifact.import_slot_address == (uintptr_t)img + GOT_OFF && artifact.mechanically_reversible);
    assert(artifact.request_id.high == result.request_id.high && artifact.request_id.low == result.request_id.low);
    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_image_catalog_destroy(catalog);
    free(img);
}

static void test_scope_and_missing_symbol(void) {
    uint8_t *img = aligned_alloc(64, IMG_SIZE);
    assert(img);
    hk_test_build_rebind_image(img);
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog);
    add_image(catalog, img, "/usr/lib/importer.dylib");
    hk_rebind_engine_ctx_t ctx = { .catalog = catalog, .write = buffer_write };
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_rebind_engine, &ctx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t right = symbol_spec("right", "malloc");
    right.target.symbol.caller_image_scope.struct_size = sizeof(right.target.symbol.caller_image_scope);
    right.target.symbol.caller_image_scope.struct_version = HK_ABI_VERSION_3_0;
    right.target.symbol.caller_image_scope.kind = HK_IMAGE_EXACT_PATH;
    right.target.symbol.caller_image_scope.path = "/usr/lib/importer.dylib";
    hk_hook_spec_t wrong = right;
    wrong.stable_hook_id = "wrong";
    wrong.target.symbol.caller_image_scope.path = "/usr/lib/other.dylib";
    hk_hook_t *hr = test_add(plan, right);
    hk_hook_t *hw = test_add(plan, wrong);
    hk_hook_t *ha = test_add(plan, symbol_spec("absent", "not_imported"));
    test_analyze_and_prepare(plan);
    assert(test_result(hr).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hw).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hw).error_code == HK_REBIND_NOT_FOUND);
    assert(test_result(ha).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(ha).error_code == HK_REBIND_NOT_FOUND);
    assert(test_view_is(test_result(ha).error_message, "the image imports no such symbol"));
    assert(test_view_is(test_result(ha).error_domain, "fishhook"));
    assert(slot(img, GOT_OFF) == ORIGINAL);
    hk_plan_release(plan);
    plan = test_plan(rt);
    ha = test_add(plan, symbol_spec("absent.only", "not_imported"));
    test_analyze_and_prepare(plan);
    assert(test_result(ha).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_image_catalog_destroy(catalog);
    free(img);
}

static void test_catalog_images_and_recapture(void) {
    uint8_t *first = aligned_alloc(64, IMG_SIZE), *second = aligned_alloc(64, IMG_SIZE);
    assert(first && second);
    hk_test_build_rebind_image(first);
    hk_test_build_rebind_image(second);
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog);
    add_image(catalog, first, "/first");
    add_image(catalog, second, "/second");
    hk_rebind_engine_ctx_t ctx = { .catalog = catalog, .write = buffer_write };
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_rebind_engine, &ctx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec("first", "malloc"));
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    hk_plan_release(plan);
    put_u64(first, GOT_OFF, ORIGINAL + 1);
    put_u64(first, GOT_OFF + 8, ORIGINAL + 1);
    put_u64(second, GOT_OFF, ORIGINAL + 1);
    put_u64(second, GOT_OFF + 8, ORIGINAL + 1);
    plan = test_plan(rt);
    hook = test_add(plan, symbol_spec("second", "malloc"));
    test_analyze_and_prepare(plan);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(slot(first, GOT_OFF) == REPLACEMENT && slot(first, GOT_OFF + 8) == REPLACEMENT);
    assert(slot(second, GOT_OFF) == REPLACEMENT && slot(second, GOT_OFF + 8) == REPLACEMENT);
    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 4);
    for (size_t i = 0; i < 4; i++) {
        hk_artifact_t artifact;
        assert(hk_artifact_snapshot_copy_at(snap, i, &artifact) == HK_STATUS_OK);
        assert((uintptr_t)artifact.original_pointer == ORIGINAL + 1);
    }
    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_image_catalog_destroy(catalog);
    free(first);
    free(second);
}

static void test_ambiguous_original_and_domain(void) {
    uint8_t *first = aligned_alloc(64, IMG_SIZE), *second = aligned_alloc(64, IMG_SIZE);
    assert(first && second);
    hk_test_build_rebind_image(first);
    hk_test_build_rebind_image(second);
    put_u64(second, GOT_OFF, ORIGINAL + 1);
    put_u64(second, GOT_OFF + 8, ORIGINAL + 1);
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog);
    add_image(catalog, first, "/first");
    add_image(catalog, second, "/second");
    hk_rebind_engine_ctx_t ctx = { .catalog = catalog, .write = buffer_write };
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_rebind_engine, &ctx));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = symbol_spec("ambiguous", "malloc");
    spec.original_requirement = HK_ORIGINAL_DIRECT_PREDECESSOR;
    hk_hook_t *hook = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(slot(first, GOT_OFF) == ORIGINAL && slot(second, GOT_OFF) == ORIGINAL + 1);
    hk_plan_release(plan);
    check_domain_recheck(rt, symbol_spec("domain", "malloc"), first + GOT_OFF + 8);
    hk_runtime_release(rt);
    hk_image_catalog_destroy(catalog);
    free(first);
    free(second);
}

int main(void) {
    RUN_TEST(test_full_lifecycle);
    RUN_TEST(test_scope_and_missing_symbol);
    RUN_TEST(test_catalog_images_and_recapture);
    RUN_TEST(test_ambiguous_original_and_domain);
    puts("all rebind wired tests passed");
    return 0;
}
