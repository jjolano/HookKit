#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../src/core/HKReportInternal.h"
#include "test_harness.h"
#include "fake_engines.h"

static const hk_hook_spec_t *recorded_spec;

static hk_prepare_result_t record_prepare(void *ctx, const hk_hook_spec_t *spec,
                                          void **prepared, hk_prepare_diag_t *diag) {
    recorded_spec = spec;
    return fake_prepare(ctx, spec, prepared, diag);
}

static const hk_engine_vtable_t recording_engine = {
    .capabilities = {
        .engine_id = "recording",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL) |
                        HK_TARGET_KIND_BIT(HK_TARGET_OBJC_METHOD) |
                        HK_TARGET_KIND_BIT(HK_TARGET_MEMORY_PATCH),
        .achievable_reach = HK_REACH_EXISTING_IMPORTS | HK_REACH_OBJC_DISPATCH |
                             HK_REACH_EXACT_MEMORY | HK_REACH_EXACT_IMAGE_SCOPE,
    },
    .prepare = record_prepare,
    .commit = fake_commit,
};

static void record_spec(hk_runtime_t *rt, hk_plan_t *plan) {
    recorded_spec = NULL;
    assert(hk_runtime_register_engine(rt, &recording_engine, NULL));
    test_analyze_and_prepare(plan);
    assert(recorded_spec);
}

static void test_symbol_target_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    char name[] = "getpid";
    hk_hook_spec_t spec = test_symbol_spec("hook.symbol", name);
    spec.target.symbol.name_convention = HK_SYMBOL_NAME_C;
    spec.target.symbol.defining_image.struct_size = sizeof(hk_image_selector_t);
    spec.target.symbol.defining_image.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.defining_image.kind = HK_IMAGE_ANY_LOADED;
    spec.target.symbol.caller_image_scope.struct_size = sizeof(hk_image_selector_t);
    spec.target.symbol.caller_image_scope.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.caller_image_scope.kind = HK_IMAGE_MAIN_EXECUTABLE;
    test_add(plan, spec);

    memset(name, 'X', strlen(name));
    record_spec(rt, plan);
    assert(strcmp(recorded_spec->target.symbol.name, "getpid") == 0);
    assert(recorded_spec->target.symbol.caller_image_scope.kind == HK_IMAGE_MAIN_EXECUTABLE);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  symbol-target-deep-copied: PASS\n");
}

static void test_objc_target_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    char class_name[] = "NSFileManager";
    char sel_name[] = "fileExistsAtPath:";
    test_add(plan, test_objc_spec("hook.objc", class_name, sel_name));

    memset(class_name, 'X', strlen(class_name));
    memset(sel_name, 'X', strlen(sel_name));
    record_spec(rt, plan);
    assert(strcmp(recorded_spec->target.objc.class_name, "NSFileManager") == 0);
    assert(strcmp(recorded_spec->target.objc.selector_name, "fileExistsAtPath:") == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  objc-target-deep-copied: PASS\n");
}

static void test_memory_target_bytes_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    uint8_t replacement[] = {0xDE, 0xAD, 0xBE, 0xEF};
    uint8_t expected[] = {0x00, 0x00, 0x00, 0x00};
    uint8_t mask[] = {0xFF, 0xFF, 0xFF, 0xFF};
    hk_hook_spec_t spec =
        test_memory_spec("hook.memory", (void *)0x1000, expected, replacement, 4);
    spec.target.memory.expected_mask = (hk_bytes_view_t){ mask, sizeof(mask) };
    test_add(plan, spec);

    memset(replacement, 0, sizeof(replacement));
    memset(expected, 1, sizeof(expected));
    memset(mask, 0, sizeof(mask));
    record_spec(rt, plan);
    assert(memcmp(recorded_spec->target.memory.replacement_bytes.data, "\xDE\xAD\xBE\xEF", 4) == 0);
    assert(memcmp(recorded_spec->target.memory.expected_bytes.data, "\0\0\0\0", 4) == 0);
    assert(memcmp(recorded_spec->target.memory.expected_mask.data, "\xFF\xFF\xFF\xFF", 4) == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  memory-target-bytes-deep-copied: PASS\n");
}

static void test_memory_target_non_relative_base_image_zeroed(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    char stray_path[] = "/should/not/be/copied";
    static const uint8_t expected[] = {0xDE, 0xAD};
    hk_hook_spec_t spec =
        test_spec("hook.memory.norel", HK_TARGET_MEMORY_PATCH, HK_REACH_EXACT_MEMORY);
    spec.target.memory.struct_size = sizeof(spec.target.memory);
    spec.target.memory.struct_version = HK_ABI_VERSION_3_0;
    spec.target.memory.address = 0x2000;
    spec.target.memory.address_is_image_relative = false;
    spec.target.memory.base_image.kind = HK_IMAGE_EXACT_PATH;
    spec.target.memory.base_image.path = stray_path;
    spec.target.memory.kind = HK_MEMORY_KIND_DATA;
    spec.target.memory.expected_bytes = (hk_bytes_view_t){ expected, sizeof(expected) };
    test_add(plan, spec);

    memset(stray_path, 'X', strlen(stray_path));
    record_spec(rt, plan);
    assert(recorded_spec->target.memory.base_image.path == NULL);
    assert(recorded_spec->target.memory.base_image.kind == HK_IMAGE_ANY_LOADED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  memory-target-non-relative-base-image-zeroed: PASS\n");
}

static void test_swift_target_kind_rejected(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec =
        test_spec("hook.swift", HK_TARGET_SWIFT_VTABLE, HK_REACH_EXISTING_IMPORTS);
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_UNAVAILABLE);
    assert(hook == NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  swift-target-kind-rejected: PASS\n");
}

static void test_explicit_set_image_selector_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    char first_path[] = "/usr/lib/first.dylib";
    char second_path[] = "/usr/lib/second.dylib";
    hk_image_selector_t first = {
        .struct_size = sizeof(first), .struct_version = HK_ABI_VERSION_3_0,
        .kind = HK_IMAGE_EXACT_PATH, .path = first_path,
    };
    hk_image_selector_t second = {
        .struct_size = sizeof(second), .struct_version = HK_ABI_VERSION_3_0,
        .kind = HK_IMAGE_EXACT_PATH, .path = second_path,
    };
    const hk_image_selector_t *children[] = {&first, &second};
    hk_hook_spec_t spec = test_symbol_spec("hook.explicitset", "foo");
    spec.target.symbol.defining_image.struct_size = sizeof(hk_image_selector_t);
    spec.target.symbol.defining_image.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.defining_image.kind = HK_IMAGE_EXPLICIT_SET;
    spec.target.symbol.defining_image.explicit_set = children;
    spec.target.symbol.defining_image.explicit_set_count = 2;
    test_add(plan, spec);

    memset(first_path, 'X', strlen(first_path));
    memset(second_path, 'Y', strlen(second_path));
    children[0] = NULL;
    children[1] = NULL;
    record_spec(rt, plan);
    const hk_image_selector_t *const *copied =
        recorded_spec->target.symbol.defining_image.explicit_set;
    assert(recorded_spec->target.symbol.defining_image.explicit_set_count == 2);
    assert(strcmp(copied[0]->path, "/usr/lib/first.dylib") == 0);
    assert(strcmp(copied[1]->path, "/usr/lib/second.dylib") == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  explicit-set-image-selector-deep-copied: PASS\n");
}

static void test_duplicate_target_rejected(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t first = test_symbol_spec("target.first", "getpid");
    hk_hook_spec_t second = first;
    second.stable_hook_id = "target.second";
    test_add(plan, first);
    hk_hook_t *second_hook = NULL;
    assert(hk_plan_add_hook(plan, &second, &second_hook) == HK_STATUS_INVALID_ARGUMENT);
    assert(second_hook == NULL);

    hk_hook_spec_t underscored = first;
    underscored.stable_hook_id = "target.underscored";
    underscored.target.symbol.name = "_getpid";
    assert(hk_plan_add_hook(plan, &underscored, &second_hook) == HK_STATUS_OK);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  duplicate-target-rejected: PASS\n");
}

static void test_duplicate_target_uses_canonical_fields(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t symbol = test_symbol_spec("target.selector.first", "selector-target");
    symbol.target.symbol.defining_image.kind = HK_IMAGE_ANY_LOADED;
    symbol.target.symbol.defining_image.path = "/ignored/first";
    hk_hook_spec_t symbol_equivalent = symbol;
    symbol_equivalent.stable_hook_id = "target.selector.second";
    symbol_equivalent.target.symbol.defining_image.path = "/ignored/second";
    memset(symbol_equivalent.target.symbol.defining_image.uuid, 0xA5,
           sizeof(symbol_equivalent.target.symbol.defining_image.uuid));

    hk_hook_t *duplicate = NULL;
    test_add(plan, symbol);
    assert(hk_plan_add_hook(plan, &symbol_equivalent, &duplicate) ==
           HK_STATUS_INVALID_ARGUMENT);

    hk_hook_spec_t address = test_address_spec("target.address.first", (void *)0x1234);
    address.target.address.expected_uuid_present = true;
    address.target.address.expected_uuid[0] = 1;
    address.target.address.expected_image.kind = HK_IMAGE_EXACT_PATH;
    address.target.address.expected_image.path = "/first";
    hk_hook_spec_t address_equivalent = address;
    address_equivalent.stable_hook_id = "target.address.second";
    address_equivalent.target.address.expected_uuid[0] = 2;
    address_equivalent.target.address.expected_image.path = "/second";
    test_add(plan, address);
    assert(hk_plan_add_hook(plan, &address_equivalent, &duplicate) ==
           HK_STATUS_INVALID_ARGUMENT);

    hk_hook_spec_t objc = test_objc_spec("target.objc.first", "ignored-class", "ignoredSelector");
    objc.target.objc.cls = (void *)0x1234;
    objc.target.objc.sel = (void *)0x5678;
    hk_hook_spec_t objc_equivalent = objc;
    objc_equivalent.stable_hook_id = "target.objc.second";
    objc_equivalent.target.objc.class_name = "also-ignored";
    objc_equivalent.target.objc.selector_name = "alsoIgnored";
    test_add(plan, objc);
    assert(hk_plan_add_hook(plan, &objc_equivalent, &duplicate) ==
           HK_STATUS_INVALID_ARGUMENT);

    hk_image_selector_t first_path = { .kind = HK_IMAGE_EXACT_PATH, .path = "/a" };
    hk_image_selector_t second_path = { .kind = HK_IMAGE_EXACT_PATH, .path = "/b" };
    const hk_image_selector_t *first_set[] = {&first_path, &second_path};
    const hk_image_selector_t *nested_set[] = {&second_path, &second_path};
    hk_image_selector_t nested = {
        .kind = HK_IMAGE_EXPLICIT_SET,
        .explicit_set = nested_set,
        .explicit_set_count = 2,
    };
    const hk_image_selector_t *second_set[] = {&nested, &first_path};
    hk_hook_spec_t explicit_set = test_symbol_spec("target.set.first", "set-target");
    explicit_set.target.symbol.defining_image.kind = HK_IMAGE_EXPLICIT_SET;
    explicit_set.target.symbol.defining_image.explicit_set = first_set;
    explicit_set.target.symbol.defining_image.explicit_set_count = 2;
    hk_hook_spec_t explicit_set_equivalent = explicit_set;
    explicit_set_equivalent.stable_hook_id = "target.set.second";
    explicit_set_equivalent.target.symbol.defining_image.explicit_set = second_set;
    test_add(plan, explicit_set);
    assert(hk_plan_add_hook(plan, &explicit_set_equivalent, &duplicate) ==
           HK_STATUS_INVALID_ARGUMENT);

    hk_image_selector_t any_loaded = { .kind = HK_IMAGE_ANY_LOADED };
    const hk_image_selector_t *any_set[] = {&any_loaded};
    hk_hook_spec_t direct_any = test_symbol_spec("target.any.direct", "any-target");
    hk_hook_spec_t explicit_any = direct_any;
    explicit_any.stable_hook_id = "target.any.explicit";
    explicit_any.target.symbol.caller_image_scope.kind = HK_IMAGE_EXPLICIT_SET;
    explicit_any.target.symbol.caller_image_scope.explicit_set = any_set;
    explicit_any.target.symbol.caller_image_scope.explicit_set_count = 1;
    test_add(plan, direct_any);
    assert(hk_plan_add_hook(plan, &explicit_any, &duplicate) == HK_STATUS_OK);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  duplicate-target-canonical-fields: PASS\n");
}

static void test_contradictory_original_continuation_rejected(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = test_symbol_spec("hook.contradiction", "a");
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    spec.continuation_policy = HK_CONTINUATION_FORBIDDEN;
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_INVALID_ARGUMENT);
    assert(hook == NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  contradictory-original-continuation-rejected: PASS\n");
}

static void test_foreign_domain_rejected(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan_a = test_plan(rt);
    hk_plan_t *plan_b = test_plan(rt);
    hk_domain_t *domain_a = test_domain(plan_a, "domain.a", false);

    hk_hook_spec_t spec = test_symbol_spec("hook.foreign-domain", "a");
    spec.domain = domain_a;
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan_b, &spec, &hook) == HK_STATUS_INVALID_ARGUMENT);
    assert(hook == NULL);

    hk_plan_release(plan_a);
    hk_plan_release(plan_b);
    hk_runtime_release(rt);
    printf("  foreign-domain-rejected: PASS\n");
}

static void test_commit_after_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    assert(hk_runtime_register_engine(rt, &fake_scripted_engine, NULL));

    hk_hook_t *first = test_add(plan, test_symbol_spec("hook.commit-none", "a"));
    const hk_hook_t *deps[1] = {first};
    hk_hook_spec_t second_spec = test_symbol_spec("hook.second", "b");
    second_spec.commit_after = deps;
    second_spec.commit_after_count = 1;
    hk_hook_t *second = test_add(plan, second_spec);
    deps[0] = NULL;

    test_analyze_and_prepare(plan);
    assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
    assert(test_result(first).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(second).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(second).error_code == HK_STATUS_INVALID_STATE);
    assert(hk_plan_state(plan) == HK_PLAN_FAILED);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  commit-after-deep-copied: PASS\n");
}

static void test_memory_target_requires_a_precondition(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec =
        test_spec("hook.memory.blind", HK_TARGET_MEMORY_PATCH, HK_REACH_EXACT_MEMORY);
    spec.target.memory.struct_size = sizeof(spec.target.memory);
    spec.target.memory.struct_version = HK_ABI_VERSION_3_0;
    spec.target.memory.address = 0x3000;
    spec.target.memory.size = 4;
    hk_hook_t *hook = NULL;
    assert(hk_plan_add_hook(plan, &spec, &hook) == HK_STATUS_INVALID_ARGUMENT);
    assert(hook == NULL);

    static const uint8_t expected[] = {0x11, 0x22, 0x33, 0x44};
    hk_hook_spec_t ok = spec;
    ok.stable_hook_id = "hook.memory.stated";
    ok.target.memory.expected_bytes = (hk_bytes_view_t){ expected, sizeof(expected) };
    test_add(plan, ok);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  memory-target-requires-a-precondition: PASS\n");
}

static void test_lookups_survive_index_growth(void) {
    enum { count = 100 };
    hk_runtime_t *rt = test_runtime();
    hk_runtime_t *other_rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_plan_t *other = test_plan(other_rt);

    hk_hook_t *hooks[count];
    char id[32], symbol[32];
    for (int i = 0; i < count; i++) {
        snprintf(id, sizeof(id), "hook.%d", i);
        snprintf(symbol, sizeof(symbol), "symbol_%d", i);
        hk_hook_spec_t spec = test_symbol_spec(id, symbol);
        const hk_hook_t *after[] = { i ? hooks[i / 2] : NULL };
        spec.commit_after = after;
        spec.commit_after_count = i ? 1 : 0;
        hooks[i] = test_add(plan, spec);
    }

    hk_hook_t *rejected = NULL;
    for (int i = 0; i < count; i++) {
        snprintf(id, sizeof(id), "hook.%d", i);
        hk_hook_spec_t same_id = test_symbol_spec(id, "unused_symbol");
        assert(hk_plan_add_hook(plan, &same_id, &rejected) == HK_STATUS_INVALID_ARGUMENT);

        snprintf(symbol, sizeof(symbol), "symbol_%d", i);
        hk_hook_spec_t same_target = test_symbol_spec("hook.unused", symbol);
        assert(hk_plan_add_hook(plan, &same_target, &rejected) == HK_STATUS_INVALID_ARGUMENT);
    }
    hk_hook_t *foreign = test_add(other, test_symbol_spec("hook.foreign", "foreign_symbol"));
    const hk_hook_t *outsiders[] = { foreign, (const hk_hook_t *)(uintptr_t)0x10 };
    for (int i = 0; i < 2; i++) {
        hk_hook_spec_t spec = test_symbol_spec("hook.dependent", "dependent_symbol");
        spec.commit_after = &outsiders[i];
        spec.commit_after_count = 1;
        assert(hk_plan_add_hook(plan, &spec, &rejected) == HK_STATUS_INVALID_ARGUMENT);
    }
    hk_report_t *report = NULL;
    assert(hk_plan_analyze(plan, &report) == HK_STATUS_OK);
    assert(report->result_count == count);
    hk_report_release(report);

    hk_plan_release(other);
    hk_plan_release(plan);
    hk_runtime_release(other_rt);
    hk_runtime_release(rt);
    printf("  lookups-survive-index-growth: PASS\n");
}

int main(void) {
    test_lookups_survive_index_growth();
    test_memory_target_requires_a_precondition();
    test_symbol_target_deep_copied();
    test_objc_target_deep_copied();
    test_memory_target_bytes_deep_copied();
    test_memory_target_non_relative_base_image_zeroed();
    test_swift_target_kind_rejected();
    test_explicit_set_image_selector_deep_copied();
    test_duplicate_target_rejected();
    test_duplicate_target_uses_canonical_fields();
    test_contradictory_original_continuation_rejected();
    test_foreign_domain_rejected();
    test_commit_after_deep_copied();
    printf("all hook add tests passed\n");
    return 0;
}
