// Host coverage for the public runtime backend enumerator.

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../src/core/HKEngineInternal.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "test_harness.h"
#include "fake_engines.h"

static bool hidden_available(void *context) {
    (void)context;
    return false;
}

static const hk_engine_vtable_t alpha_engine = {
    .capabilities = {
        .engine_id = "alpha", .display_name = "Alpha Engine",
        .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64,
        .minimum_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};
static const hk_engine_vtable_t hidden_engine = {
    .capabilities = { .engine_id = "hidden" },
    .available = hidden_available, .prepare = fake_prepare, .commit = fake_commit,
};
static const hk_engine_vtable_t legacy_engine = {
    .capabilities = { .engine_id = "unversioned" },
    .prepare = fake_prepare, .commit = fake_commit,
};
static const hk_engine_vtable_t too_new_engine = {
    .capabilities = {
        .engine_id = "too-new",
        .certified_architectures = HK_ENGINE_ARCHITECTURE_ARM64,
        .minimum_ios_version = HK_ENGINE_IOS_VERSION(16, 0, 0),
    },
    .prepare = fake_prepare, .commit = fake_commit,
};
static const hk_engine_vtable_t group_first_engine = {
    .capabilities = { .engine_id = "grp-first", .backend_group = "grouped",
                      .display_name = "Grouped Backend" },
    .prepare = fake_prepare, .commit = fake_commit,
};
static const hk_engine_vtable_t group_second_engine = {
    .capabilities = { .engine_id = "grp-second", .backend_group = "grouped",
                      .display_name = "Grouped Backend" },
    .prepare = fake_prepare, .commit = fake_commit,
};

typedef struct {
    const char *ids[4];
    size_t count;
    bool stop_after_first;
} collected_ids_t;

static bool collect_id(void *opaque, hk_string_view_t backend_id,
                       hk_string_view_t display_name) {
    collected_ids_t *collected = opaque;
    assert(backend_id.data != NULL);
    assert(display_name.data != NULL);
    if (strcmp(backend_id.data, "alpha") == 0) {
        assert(strcmp(display_name.data, "Alpha Engine") == 0);
    } else if (strcmp(backend_id.data, "grouped") == 0) {
        assert(strcmp(display_name.data, "Grouped Backend") == 0);
    } else {
        assert(strcmp(display_name.data, backend_id.data) == 0);
    }
    assert(collected->count < sizeof(collected->ids) / sizeof(collected->ids[0]));
    collected->ids[collected->count++] = backend_id.data;
    return !collected->stop_after_first;
}

static hk_runtime_t *make_runtime(void) {
    hk_runtime_t *runtime = test_runtime();
    assert(hk_runtime_register_engine(runtime, &alpha_engine, NULL));
    assert(hk_runtime_register_engine(runtime, &hidden_engine, NULL));
    assert(hk_runtime_register_engine(runtime, &legacy_engine, NULL));
    return runtime;
}

static void test_skips_undiscoverable_engine(void) {
    hk_runtime_t *runtime = make_runtime();
    collected_ids_t collected = {0};
    assert(hk_runtime_enumerate_backends(runtime, collect_id, &collected) ==
           HK_STATUS_OK);
    assert(collected.count == 2);
    assert(strcmp(collected.ids[0], "alpha") == 0);
    assert(strcmp(collected.ids[1], "unversioned") == 0);
    hk_runtime_release(runtime);
    printf("  skips-undiscoverable-engine: PASS\n");
}

static void test_stopping_is_successful(void) {
    hk_runtime_t *runtime = make_runtime();
    collected_ids_t collected = { .stop_after_first = true };
    assert(hk_runtime_enumerate_backends(runtime, collect_id, &collected) ==
           HK_STATUS_OK);
    assert(collected.count == 1);
    assert(strcmp(collected.ids[0], "alpha") == 0);
    hk_runtime_release(runtime);
    printf("  stopping-is-successful: PASS\n");
}

static void test_invalid_arguments(void) {
    collected_ids_t collected = {0};
    assert(hk_runtime_enumerate_backends(NULL, collect_id, &collected) ==
           HK_STATUS_INVALID_ARGUMENT);
    hk_runtime_t *runtime = make_runtime();
    assert(hk_runtime_enumerate_backends(runtime, NULL, &collected) ==
           HK_STATUS_INVALID_ARGUMENT);
    hk_runtime_release(runtime);
    printf("  invalid-arguments: PASS\n");
}

static void test_skips_platform_ineligible_engine(void) {
    hk_runtime_t *runtime = test_runtime();
    assert(hk_runtime_register_engine(runtime, &alpha_engine, NULL));
    assert(hk_runtime_register_engine(runtime, &too_new_engine, NULL));
    runtime->platform_architecture = HK_ENGINE_ARCHITECTURE_ARM64;
    runtime->platform_ios_version = HK_ENGINE_IOS_VERSION(15, 0, 0);

    collected_ids_t collected = {0};
    assert(hk_runtime_enumerate_backends(runtime, collect_id, &collected) ==
           HK_STATUS_OK);
    assert(collected.count == 1);
    assert(strcmp(collected.ids[0], "alpha") == 0);
    hk_runtime_release(runtime);
    printf("  skips-platform-ineligible-engine: PASS\n");
}

static void test_collapses_shared_group(void) {
    hk_runtime_t *runtime = test_runtime();
    assert(hk_runtime_register_engine(runtime, &group_first_engine, NULL));
    assert(hk_runtime_register_engine(runtime, &group_second_engine, NULL));
    collected_ids_t collected = {0};
    assert(hk_runtime_enumerate_backends(runtime, collect_id, &collected) ==
           HK_STATUS_OK);
    assert(collected.count == 1);
    assert(strcmp(collected.ids[0], "grouped") == 0);
    hk_runtime_release(runtime);
    printf("  collapses-shared-group: PASS\n");
}

int main(void) {
    test_skips_undiscoverable_engine();
    test_stopping_is_successful();
    test_invalid_arguments();
    test_skips_platform_ineligible_engine();
    test_collapses_shared_group();
    puts("backend enumeration: PASS");
    return 0;
}
