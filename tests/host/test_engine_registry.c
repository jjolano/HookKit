// Which engine analysis routes a hook to, and why it may find none.

#include <assert.h>
#include <stdio.h>

#include "../../src/core/HKRuntimeInternal.h"
#include "fake_engines.h"
#include "test_harness.h"

static hk_hook_spec_t symbol_spec(const char *id, hk_reachability_t required,
                                  hk_reachability_t preferred) {
    hk_hook_spec_t spec = test_symbol_spec(id, "getpid");
    spec.required_reach = required;
    spec.preferred_reach = preferred;
    return spec;
}

static const hk_engine_vtable_t certified_arm64_engine = {
    .capabilities = {
        .engine_id = "certified-arm64",
        .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_FUNCTION_SYMBOL),
        .achievable_reach = HK_REACH_EXISTING_IMPORTS,
        .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64,
        .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};

static void test_eligible_engine_upgrades_to_analyzed(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec(
        "hook.a", HK_REACH_EXISTING_IMPORTS,
        HK_REACH_EXISTING_IMPORTS | HK_REACH_FUTURE_IMPORTS));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    const hk_hook_result_t r = test_result(hook);
    assert(r.outcome == HK_OUTCOME_ANALYZED);
    assert(r.achieved_reach == HK_REACH_EXISTING_IMPORTS);
    assert(r.unmet_preferred_reach == HK_REACH_FUTURE_IMPORTS);
    assert(!r.retryable);
    assert(test_routed_to(hook, "fake-rebind"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  eligible-engine-upgrades-to-analyzed: PASS\n");
}

static void test_insufficient_reach_stays_no_route(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec(
        "hook.a", HK_REACH_EXISTING_IMPORTS | HK_REACH_PRIVATE_ADDRESS, 0));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  insufficient-reach-stays-no-route: PASS\n");
}

static void test_first_eligible_wins_skips_ineligible(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_objc_engine, NULL));
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec("hook.a", HK_REACH_EXISTING_IMPORTS, 0));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert(test_routed_to(hook, "fake-rebind"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  first-eligible-wins-skips-ineligible: PASS\n");
}

// Two engines with the same kind and reach differ only in the originals they
// can return; the narrower one is registered first.
static void test_routes_on_original_requirement(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_original_none_engine, NULL));
    assert(hk_runtime_register_engine(rt, &fake_original_any_engine, NULL));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t none_req = test_address_spec("h.none", (void *)0x1000);
    none_req.original_requirement = HK_ORIGINAL_NONE;
    hk_hook_spec_t cont_req = none_req;
    cont_req.stable_hook_id = "h.cont";
    cont_req.target.address.address = 0x2000;
    cont_req.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;

    hk_hook_t *hn = test_add(plan, none_req);
    hk_hook_t *hc = test_add(plan, cont_req);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hn, "fake-original-none"));
    assert(test_routed_to(hc, "fake-original-any"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  routes-on-original-requirement: PASS\n");
}

// Zero original requirements means any.
static void test_undeclared_requirements_mean_any(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = symbol_spec("h.any", HK_REACH_EXISTING_IMPORTS, 0);
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    hk_hook_t *hook = test_add(plan, spec);

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "fake-rebind"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  undeclared-requirements-mean-any: PASS\n");
}

static void test_routes_on_preferred_reach(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    assert(hk_runtime_register_engine(rt, &fake_preferred_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec(
        "h.preferred", HK_REACH_EXISTING_IMPORTS,
        HK_REACH_EXISTING_IMPORTS | HK_REACH_FUTURE_IMPORTS));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "fake-preferred-rebind"));
    assert(test_result(hook).unmet_preferred_reach == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  routes-on-preferred-reach: PASS\n");
}

static bool certified_route_available(hk_engine_architecture_mask_t architecture,
                                      uint32_t ios_version) {
    hk_runtime_t *rt = test_runtime();
    rt->platform_architecture = architecture;
    rt->platform_ios_version = ios_version;
    assert(hk_runtime_register_engine(rt, &certified_arm64_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec("h.platform", HK_REACH_EXISTING_IMPORTS, 0));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    bool available = test_result(hook).outcome == HK_OUTCOME_ANALYZED;
    hk_plan_release(plan);
    hk_runtime_release(rt);
    return available;
}

static void test_certification_gates_routes(void) {
    assert(!certified_route_available(HK_ENGINE_ARCHITECTURE_ARM64E,
                                      HK_ENGINE_IOS_VERSION(15, 0, 0)));
    assert(!certified_route_available(HK_ENGINE_ARCHITECTURE_ARM64,
                                      HK_ENGINE_IOS_VERSION(14, 0, 0)));
    assert(certified_route_available(HK_ENGINE_ARCHITECTURE_ARM64,
                                     HK_ENGINE_IOS_VERSION(15, 0, 0)));
    printf("  certification-gates-routes: PASS\n");
}

static void test_install_context_filters_engine(void) {
    hk_runtime_config_t config = {
        .struct_size = sizeof(config),
        .struct_version = HK_ABI_VERSION_3_0,
        .install_context = HK_INSTALL_CONTEXT_ARBITRARY_RUNTIME,
    };
    hk_runtime_t *rt = NULL;
    assert(hk_runtime_create(&config, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine(rt, &fake_early_only_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec("h.context", HK_REACH_EXISTING_IMPORTS, 0));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  install-context-filters-engine: PASS\n");
}

static hk_hook_spec_t exact_address_spec(const char *id) {
    hk_hook_spec_t spec = test_address_spec(id, (void *)0x1000);
    spec.required_reach = HK_REACH_ENTRYPOINT | HK_REACH_EXACT_IMAGE_SCOPE;
    spec.target.address.expected_image.struct_size = sizeof(spec.target.address.expected_image);
    spec.target.address.expected_image.struct_version = HK_ABI_VERSION_3_0;
    spec.target.address.expected_image.kind = HK_IMAGE_ANY_LOADED;
    return spec;
}

static void test_exact_image_scope_requires_catalog(void) {
    hk_runtime_t *rt = test_runtime();
    // Runtime creation can populate a catalog from dyld; force the empty case.
    hk_image_catalog_destroy(rt->catalog);
    rt->catalog = hk_image_catalog_create();
    assert(rt->catalog);
    assert(hk_runtime_register_engine(rt, &fake_exact_address_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, exact_address_spec("h.exact.empty"));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_result(hook).unmet_preferred_reach == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  exact-image-scope-requires-catalog: PASS\n");
}

static void test_exact_image_scope_routes_with_catalog(void) {
    hk_runtime_t *rt = test_runtime();
    assert(rt->catalog != NULL);
    hk_image_entry_t entry = {
        .path = "/synthetic/exact-image.dylib",
        .header = (const void *)0x1000,
    };
    test_catalog_add(rt->catalog, &entry);
    assert(hk_runtime_register_engine(rt, &fake_exact_address_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, exact_address_spec("h.exact.present"));

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert((test_result(hook).achieved_reach & HK_REACH_EXACT_IMAGE_SCOPE) != 0);
    assert(test_routed_to(hook, "fake-exact-address"));

    hk_plan_release(plan);
    hk_image_catalog_destroy(rt->catalog);
    rt->catalog = NULL;
    hk_runtime_release(rt);
    printf("  exact-image-scope-routes-with-catalog: PASS\n");
}

static void test_defining_image_scope_is_not_ignored(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = symbol_spec("h.defining-scope", HK_REACH_EXISTING_IMPORTS, 0);
    spec.target.symbol.defining_image.struct_size = sizeof(hk_image_selector_t);
    spec.target.symbol.defining_image.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.defining_image.kind = HK_IMAGE_EXACT_PATH;
    spec.target.symbol.defining_image.path = "/usr/lib/libowner.dylib";
    hk_hook_t *hook = test_add(plan, spec);

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  defining-image-scope-is-not-ignored: PASS\n");
}

static void test_declared_symbol_scope_remains_achievable(void) {
    hk_runtime_t *rt = test_runtime();
    assert(rt->catalog != NULL);
    hk_image_entry_t entry = {
        .path = "/usr/lib/libowner.dylib",
        .header = (const void *)0x2000,
    };
    test_catalog_add(rt->catalog, &entry);
    assert(hk_runtime_register_engine(rt, &fake_exact_symbol_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = symbol_spec(
        "h.defining-scope-supported", HK_REACH_EXISTING_IMPORTS | HK_REACH_EXACT_IMAGE_SCOPE, 0);
    spec.target.symbol.defining_image.struct_size = sizeof(hk_image_selector_t);
    spec.target.symbol.defining_image.struct_version = HK_ABI_VERSION_3_0;
    spec.target.symbol.defining_image.kind = HK_IMAGE_EXACT_PATH;
    spec.target.symbol.defining_image.path = "/usr/lib/libowner.dylib";
    hk_hook_t *hook = test_add(plan, spec);

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert((test_result(hook).achieved_reach & HK_REACH_EXACT_IMAGE_SCOPE) != 0);
    assert(test_routed_to(hook, "fake-exact-symbol"));

    hk_plan_release(plan);
    hk_image_catalog_destroy(rt->catalog);
    rt->catalog = NULL;
    hk_runtime_release(rt);
    printf("  declared-symbol-scope-remains-achievable: PASS\n");
}

static bool count_discovery(void *ctx) {
    ++*(unsigned *)ctx;
    return true;
}

static void test_discovery_skips_impossible_routes(void) {
    hk_engine_vtable_t address = fake_original_any_engine;
    hk_engine_vtable_t symbol = fake_rebind_engine;
    address.available = count_discovery;
    symbol.available = count_discovery;
    unsigned address_probes = 0, symbol_probes = 0;
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &address, &address_probes));
    assert(hk_runtime_register_engine(rt, &symbol, &symbol_probes));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, symbol_spec("discover", HK_REACH_EXISTING_IMPORTS, 0));
    hk_hook_spec_t spec = symbol_spec("forbidden", HK_REACH_EXISTING_IMPORTS, 0);
    spec.target.symbol.name = "getppid";
    spec.constraints = HK_FORBID_IMPORT_SLOT_PATCH;
    hk_hook_t *forbidden = test_add(plan, spec);

    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    assert(test_routed_to(hook, "fake-rebind"));
    assert(test_result(forbidden).outcome == HK_OUTCOME_NO_ROUTE);
    assert(address_probes == 0 && symbol_probes == 1);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  discovery-skips-impossible-routes: PASS\n");
}

static void test_memory_mutation_is_not_dynamic_executable_allocation(void) {
    const hk_engine_vtable_t memory = {
        .capabilities = {
            .engine_id = "memory",
            .target_kinds = HK_TARGET_KIND_BIT(HK_TARGET_MEMORY_PATCH),
            .achievable_reach = HK_REACH_EXACT_MEMORY,
            .commit_effects = HK_EFFECT_MEMORY_MUTATION,
        },
        .prepare = fake_prepare, .commit = fake_commit,
    };
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &memory, NULL));
    hk_plan_t *plan = test_plan(rt);
    uint8_t old = 0, replacement = 1;
    hk_hook_spec_t spec = test_memory_spec("memory", &old, &old, &replacement, 1);
    spec.constraints = HK_FORBID_DYNAMIC_EXECUTABLE_MEMORY;
    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ANALYZED);
    hk_plan_release(plan);
    hk_runtime_release(rt);
}

int main(void) {
    test_memory_mutation_is_not_dynamic_executable_allocation();
    test_routes_on_original_requirement();
    test_discovery_skips_impossible_routes();
    test_undeclared_requirements_mean_any();
    test_eligible_engine_upgrades_to_analyzed();
    test_insufficient_reach_stays_no_route();
    test_first_eligible_wins_skips_ineligible();
    test_routes_on_preferred_reach();
    test_certification_gates_routes();
    test_install_context_filters_engine();
    test_exact_image_scope_requires_catalog();
    test_exact_image_scope_routes_with_catalog();
    test_defining_image_scope_is_not_ignored();
    test_declared_symbol_scope_remains_achievable();
    printf("all engine registry tests passed\n");
    return 0;
}
