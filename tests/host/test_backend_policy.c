#include "test_harness.h"
#include "fake_engines.h"
#include "../../src/core/HKRuntimeInternal.h"

#define ENGINE(name, id, group, kind, reach, always) \
    static const hk_engine_vtable_t name = { \
        .capabilities = { .engine_id = id, .backend_group = group, \
            .target_kinds = HK_TARGET_KIND_BIT(kind), .achievable_reach = reach, \
            .always_eligible = always }, \
        .prepare = fake_prepare, .commit = fake_commit \
    }
ENGINE(alpha, "alpha", NULL, HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS, false);
ENGINE(beta, "beta", NULL, HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS, false);
ENGINE(gamma, "gamma", NULL, HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS, false);
ENGINE(ellekit, "provider-ellekit", "ellekit", HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS, false);
ENGINE(objc, "objc", NULL, HK_TARGET_OBJC_METHOD, HK_REACH_OBJC_DISPATCH, true);
ENGINE(native_a, "inline-x", "HookKit", HK_TARGET_FUNCTION_SYMBOL, HK_REACH_EXISTING_IMPORTS, false);
ENGINE(native_b, "inline-y", "HookKit", HK_TARGET_FUNCTION_ADDRESS, HK_REACH_ENTRYPOINT, false);

typedef struct { const char *ids[4]; size_t count; } ids_t;
static bool collect(void *ctx, hk_string_view_t id, hk_string_view_t label) {
    (void)label;
    ids_t *ids = ctx;
    assert(ids->count < 4);
    ids->ids[ids->count++] = id.data;
    return true;
}
static void expect(hk_runtime_t *rt, size_t count, const char *const *expected) {
    ids_t ids = {0};
    assert(hk_runtime_enumerate_backends(rt, collect, &ids) == HK_STATUS_OK);
    assert(ids.count == count);
    for (size_t i = 0; i < count; i++) assert(strcmp(ids.ids[i], expected[i]) == 0);
}
static hk_runtime_t *runtime(const hk_engine_vtable_t *const *engines, size_t count) {
    hk_runtime_t *rt = test_runtime();
    for (size_t i = 0; i < count; i++)
        assert(hk_runtime_register_engine(rt, engines[i], NULL));
    return rt;
}
static void group_routes_both(hk_runtime_t *rt) {
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *a = test_add(plan, test_symbol_spec("symbol", "getpid"));
    hk_hook_t *b = test_add(plan, test_address_spec("address", (void *)0x1000));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(a, "inline-x"));
    assert(test_routed_to(b, "inline-y"));
    hk_plan_release(plan);
}
int main(void) {
    const hk_engine_vtable_t *all[] = {&objc, &alpha, &beta, &gamma};
    hk_runtime_t *rt = runtime(all, 4);
    hk_runtime_apply_backend_override(rt, "gamma,alpha");
    expect(rt, 3, (const char *[]){"gamma", "alpha", "objc"});
    hk_runtime_release(rt);

    const hk_engine_vtable_t *providers[] = {&alpha, &ellekit, &beta};
    rt = runtime(providers, 3);
    hk_runtime_apply_backend_override(rt, "ellekit");
    expect(rt, 1, (const char *[]){"ellekit"});
    hk_runtime_release(rt);
    rt = runtime(providers, 3);
    hk_runtime_apply_backend_override(rt, "provider-ellekit");
    expect(rt, 1, (const char *[]){"ellekit"});
    hk_runtime_release(rt);
    rt = runtime(providers, 3);
    hk_runtime_apply_backend_override(rt, "");
    expect(rt, 0, NULL);
    hk_runtime_release(rt);
    rt = runtime(providers, 3);
    hk_runtime_apply_backend_override(rt, "missing");
    expect(rt, 0, NULL);
    hk_runtime_release(rt);

    const hk_engine_vtable_t *mixed[] = {&native_a, &ellekit, &native_b};
    rt = runtime(mixed, 3);
    hk_runtime_apply_backend_override(rt, "HookKit");
    expect(rt, 1, (const char *[]){"HookKit"});
    group_routes_both(rt);
    hk_runtime_release(rt);
    rt = runtime(mixed, 3);
    hk_runtime_apply_backend_override(rt, "inline-y");
    expect(rt, 1, (const char *[]){"HookKit"});
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *symbol = test_add(plan, test_symbol_spec("symbol", "getpid"));
    hk_hook_t *address = test_add(plan, test_address_spec("address", (void *)0x1000));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_result(symbol).outcome == HK_OUTCOME_NO_ROUTE);
    assert(test_routed_to(address, "inline-y"));
    hk_plan_release(plan);
    hk_runtime_release(rt);
    rt = runtime(mixed, 3);
    hk_runtime_apply_backend_override(rt, "native");
    expect(rt, 1, (const char *[]){"HookKit"});
    group_routes_both(rt);
    hk_runtime_release(rt);
    puts("backend policy: PASS");
    return 0;
}
