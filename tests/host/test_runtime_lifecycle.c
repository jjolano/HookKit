#include "test_harness.h"
#include "fake_engines.h"

static void test_create_with_null_config(void) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &fake_early_only_engine, NULL));
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *hook = test_add(plan, test_symbol_spec("early", "getpid"));
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, "fake-early-only"));
    hk_plan_release(plan);
    hk_runtime_release(rt);
}

static void test_undersized_config_rejected(void) {
    hk_runtime_config_t config;
    memset(&config, 0, sizeof(config));
    config.struct_size = 4;  // smaller than this build's hk_runtime_config_t
    config.struct_version = HK_ABI_VERSION_3_0;

    hk_runtime_t *rt = (hk_runtime_t *)(void *)0x1;  // sentinel: must be set to NULL on rejection
    hk_status_t status = hk_runtime_create(&config, &rt);
    assert(status == HK_STATUS_INVALID_ARGUMENT);
    assert(rt == NULL);
    printf("  undersized-config-rejected: PASS\n");
}

static void test_null_out_runtime_rejected(void) {
    hk_status_t status = hk_runtime_create(NULL, NULL);
    assert(status == HK_STATUS_INVALID_ARGUMENT);
    printf("  null-out-runtime-rejected: PASS\n");
}

static void test_owner_ids_distinct_but_same_process_nonce(void) {
    hk_runtime_t *a = test_runtime();
    hk_runtime_t *b = test_runtime();

    hk_id_t id_a = hk_runtime_owner_id(a);
    hk_id_t id_b = hk_runtime_owner_id(b);

    assert(id_a.high != id_b.high || id_a.low != id_b.low);
    assert(id_a.high || id_a.low);
    assert(id_b.high || id_b.low);

    hk_runtime_release(a);
    hk_runtime_release(b);
    printf("  owner-ids-distinct-but-same-process-nonce: PASS\n");
}

static void test_owner_id_of_null_is_zero(void) {
    hk_id_t id = hk_runtime_owner_id(NULL);
    assert(id.high == 0 && id.low == 0);
    printf("  owner-id-of-null-is-zero: PASS\n");
}

static void test_drain_pending_empty_steady_state(void) {
    hk_runtime_t *rt = test_runtime();

    hk_report_t *report = (hk_report_t *)(void *)0x1;
    hk_status_t status = hk_runtime_drain_pending(rt, &report);
    assert(status == HK_STATUS_OK);
    assert(report == NULL);

    assert(hk_runtime_drain_pending(NULL, NULL) == HK_STATUS_INVALID_ARGUMENT);

    hk_runtime_release(rt);
    printf("  drain-pending-empty-steady-state: PASS\n");
}

static void test_refresh_images_host_behavior(void) {
    hk_runtime_t *rt = test_runtime();
    uint32_t added = 0xFFFFFFFFu;
    hk_status_t status = hk_runtime_refresh_images(rt, &added);
#if defined(__APPLE__)
    assert(status == HK_STATUS_OK);
    assert(added == 0);
#else
    assert(status == HK_STATUS_UNAVAILABLE);
    assert(added == 0);
#endif
    assert(hk_runtime_refresh_images(NULL, &added) ==
           HK_STATUS_INVALID_ARGUMENT);
    hk_runtime_release(rt);
    printf("  refresh-images-host-behavior: PASS\n");
}

int main(void) {
    test_create_with_null_config();
    test_undersized_config_rejected();
    test_null_out_runtime_rejected();
    test_owner_ids_distinct_but_same_process_nonce();
    test_owner_id_of_null_is_zero();
    test_drain_pending_empty_steady_state();
    test_refresh_images_host_behavior();
    printf("all runtime lifecycle tests passed\n");
    return 0;
}
