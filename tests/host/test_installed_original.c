// Host test for the process-lifetime installed record: original slots and
// installed handles.

#include <assert.h>
#include "test_harness.h"
#include <stdio.h>

#include "fake_engines.h"

static hk_hook_spec_t symbol_spec(const char *id, hk_original_requirement_t orig) {
    hk_hook_spec_t spec = test_symbol_spec(id, "getpid");
    spec.original_requirement = orig;
    return spec;
}

static hk_hook_t *committed_hook(hk_runtime_t *rt, hk_plan_t *plan,
                                 const hk_engine_vtable_t *engine,
                                 hk_original_requirement_t orig) {
    assert(hk_runtime_register_engine(rt, engine, NULL));
    hk_hook_t *hook = test_add(plan, symbol_spec("hook.a", orig));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    hk_report_release(report);
    return hook;
}

static void test_active_hook_gets_handle_and_slot(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = committed_hook(rt, plan, &fake_rebind_original_engine,
                                     HK_ORIGINAL_CALLABLE_CONTINUATION);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);

    const hk_installed_hook_t *handle = hk_hook_installed_handle(hook);
    assert(handle != NULL);
    const hk_original_slot_t *slot = hk_hook_original_slot(hook);
    assert(slot != NULL);
    assert(hk_original_slot_load(slot) == FAKE_ORIGINAL_PTR);

    assert(test_result(hook).original_available);
    assert(test_result(hook).installed_id.high != 0 || test_result(hook).installed_id.low != 0);

    hk_hook_result_t r;
    assert(hk_installed_hook_copy_result(handle, &r) == HK_STATUS_OK);
    assert(r.outcome == HK_OUTCOME_ACTIVE);
    assert(r.installed_id.high == test_result(hook).installed_id.high);
    assert(r.installed_id.low == test_result(hook).installed_id.low);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  active-hook-gets-handle-and-slot: PASS\n");
}

static void test_original_slot_survives_plan_and_runtime_release(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = committed_hook(rt, plan, &fake_rebind_original_engine,
                                     HK_ORIGINAL_CALLABLE_CONTINUATION);

    // A live replacement holds the slot, not the hook.
    const hk_original_slot_t *slot = hk_hook_original_slot(hook);
    assert(slot != NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);

    assert(hk_original_slot_load(slot) == FAKE_ORIGINAL_PTR);

    printf("  original-slot-survives-plan-and-runtime-release: PASS\n");
}

static void test_engine_without_original_gives_no_slot(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = committed_hook(rt, plan, &fake_rebind_engine, HK_ORIGINAL_NONE);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);

    assert(hk_hook_installed_handle(hook) == NULL);
    assert(hk_hook_original_slot(hook) == NULL);
    assert(!test_result(hook).original_available);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  engine-without-original-gives-no-slot: PASS\n");
}

static void test_non_active_hook_gives_no_slot(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_hook_t *hook = test_add(plan, symbol_spec("hook.a", HK_ORIGINAL_CALLABLE_CONTINUATION));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    hk_report_release(report);
    assert(test_result(hook).outcome == HK_OUTCOME_NO_ROUTE);

    assert(hk_hook_installed_handle(hook) == NULL);
    assert(hk_original_slot_load(hk_hook_original_slot(hook)) == NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  non-active-hook-gives-no-slot: PASS\n");
}

static void test_null_tolerance(void) {
    assert(hk_hook_original_slot(NULL) == NULL);
    assert(hk_original_slot_load(NULL) == NULL);
    assert(hk_hook_installed_handle(NULL) == NULL);

    hk_hook_result_t r;
    assert(hk_installed_hook_copy_result(NULL, &r) == HK_STATUS_INVALID_ARGUMENT);
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = committed_hook(rt, plan, &fake_rebind_original_engine,
                                     HK_ORIGINAL_CALLABLE_CONTINUATION);
    const hk_installed_hook_t *handle = hk_hook_installed_handle(hook);
    assert(handle && hk_installed_hook_copy_result(handle, NULL) == HK_STATUS_INVALID_ARGUMENT);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  null-tolerance: PASS\n");
}

int main(void) {
    RUN_TEST(test_active_hook_gets_handle_and_slot);
    RUN_TEST(test_original_slot_survives_plan_and_runtime_release);
    RUN_TEST(test_engine_without_original_gives_no_slot);
    RUN_TEST(test_non_active_hook_gives_no_slot);
    RUN_TEST(test_null_tolerance);
    printf("all installed/original tests passed\n");
    return 0;
}
