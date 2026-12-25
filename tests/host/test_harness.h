// What nearly every suite needs: a clean process-wide state per case, specs,
// and results read the way a caller reads them.

#ifndef HK_TEST_HARNESS_H
#define HK_TEST_HARNESS_H

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/HookKit/HookKit.h"
#include "../../src/core/HKImageCatalog.h"
#include "../../src/core/HKOwnership.h"

#define RUN_TEST(test) do { hk_ownership_reset_for_testing(); test(); } while (0)

#define TEST_REPLACEMENT ((void *)0xDEAD0001)

__attribute__((unused))
static hk_hook_spec_t test_spec(const char *id, hk_target_kind_t kind,
                                hk_reachability_t reach) {
    return (hk_hook_spec_t){
        .struct_size = sizeof(hk_hook_spec_t),
        .struct_version = HK_ABI_VERSION_3_0,
        .stable_hook_id = id,
        .target_kind = kind,
        .replacement = TEST_REPLACEMENT,
        .required_reach = reach,
        .role = HK_OPERATION_MANDATORY,
    };
}

__attribute__((unused))
static hk_hook_spec_t test_symbol_spec(const char *id, const char *symbol) {
    hk_hook_spec_t spec =
        test_spec(id, HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS);
    spec.target.symbol.struct_size = sizeof(spec.target.symbol);
    spec.target.symbol.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.name = symbol;
    return spec;
}

__attribute__((unused))
static hk_hook_spec_t test_address_spec(const char *id, const void *function) {
    hk_hook_spec_t spec =
        test_spec(id, HK_TARGET_FUNCTION_ADDRESS, HK_REACH_ENTRYPOINT);
    spec.target.address.struct_size = sizeof(spec.target.address);
    spec.target.address.struct_version = HK_ABI_VERSION_3_0;
    spec.target.address.address = (uintptr_t)function;
    return spec;
}

__attribute__((unused))
static hk_hook_spec_t test_objc_spec(const char *id, const char *class_name,
                                     const char *selector) {
    hk_hook_spec_t spec =
        test_spec(id, HK_TARGET_OBJC_METHOD, HK_REACH_OBJC_DISPATCH);
    spec.target.objc.struct_size = sizeof(spec.target.objc);
    spec.target.objc.struct_version = HK_ABI_VERSION_3_0;
    spec.target.objc.class_name = class_name;
    spec.target.objc.selector_name = selector;
    return spec;
}

// Replaces `size` bytes that must equal `expected`.
__attribute__((unused))
static hk_hook_spec_t test_memory_spec(const char *id, void *address,
                                       const void *expected,
                                       const void *replacement, size_t size) {
    hk_hook_spec_t spec =
        test_spec(id, HK_TARGET_MEMORY_PATCH, HK_REACH_EXACT_MEMORY);
    spec.replacement = NULL;
    spec.target.memory.struct_size = sizeof(spec.target.memory);
    spec.target.memory.struct_version = HK_ABI_VERSION_3_0;
    spec.target.memory.address = (uintptr_t)address;
    spec.target.memory.size = size;
    spec.target.memory.expected_bytes = (hk_bytes_view_t){ expected, size };
    spec.target.memory.replacement_bytes = (hk_bytes_view_t){ replacement, size };
    return spec;
}

__attribute__((unused))
static hk_domain_t *test_domain(hk_plan_t *plan, const char *id,
                                bool require_all_mandatory_prepared) {
    const hk_domain_spec_t spec = {
        .struct_size = sizeof(spec),
        .struct_version = HK_ABI_VERSION_3_0,
        .stable_domain_id = id,
        .require_all_mandatory_prepared = require_all_mandatory_prepared,
    };
    hk_domain_t *domain = NULL;
    assert(hk_plan_define_domain(plan, &spec, &domain) == HK_STATUS_OK);
    return domain;
}

__attribute__((unused))
static hk_plan_t *test_plan(hk_runtime_t *runtime) {
    hk_plan_t *plan = NULL;
    assert(hk_plan_create(runtime, NULL, &plan) == HK_STATUS_OK);
    return plan;
}

__attribute__((unused))
static hk_runtime_t *test_runtime(void) {
    hk_runtime_t *runtime = NULL;
    assert(hk_runtime_create(NULL, &runtime) == HK_STATUS_OK);
    return runtime;
}

__attribute__((unused))
static hk_hook_t *test_add(hk_plan_t *plan, hk_hook_spec_t spec) {
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_OK);
    return hook;
}

// Runs the phases that lead up to a commit.
__attribute__((unused))
static void test_analyze_and_prepare(hk_plan_t *plan) {
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
}

__attribute__((unused))
static void test_run(hk_plan_t *plan) {
    test_analyze_and_prepare(plan);
    assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
}

__attribute__((unused))
static hk_hook_result_t test_result(const hk_hook_t *hook) {
    hk_hook_result_t result;
    assert(hk_hook_copy_result(hook, &result) == HK_STATUS_OK);
    return result;
}

__attribute__((unused))
static bool test_view_is(hk_string_view_t view, const char *text) {
    return view.length == strlen(text) && memcmp(view.data, text, view.length) == 0;
}

// Whether analysis routed the hook to this engine.
__attribute__((unused))
static bool test_routed_to(const hk_hook_t *hook, const char *engine_id) {
    return test_view_is(test_result(hook).diagnostic_engine_id, engine_id);
}

static inline bool test_append_image(void *ctx, const hk_image_entry_t *entry) {
    hk_image_entry_t **end = ctx;
    *(*end)++ = *entry;
    return true;
}

// Loads one more image.
__attribute__((unused))
static void test_catalog_add(hk_image_catalog_t *catalog, const hk_image_entry_t *entry) {
    const hk_image_selector_t any = { .kind = HK_IMAGE_ANY_LOADED };
    hk_image_entry_t *live =
        malloc((hk_image_catalog_count(catalog) + 1) * sizeof(*live));
    assert(live);
    hk_image_entry_t *end = live;
    hk_image_catalog_match(catalog, &any, test_append_image, &end);
    *end++ = *entry;
    assert(hk_image_catalog_reconcile(catalog, live, (size_t)(end - live), NULL));
    free(live);
}

#endif // HK_TEST_HARNESS_H
