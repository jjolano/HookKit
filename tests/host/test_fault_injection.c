// Fault-injection (OOM) sweep over the plan lifecycle. Every core allocation
// through malloc/calloc/realloc is failed in turn, one per full lifecycle,
// until a run has no allocation left to fail. If an operation returns
// HK_STATUS_OUT_OF_MEMORY, the plan state must not have advanced.

#include <assert.h>
#include <limits.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/core/HKOwnership.h"
#include "../../src/core/HKPlanInternal.h"
#include "../../src/core/HKReportInternal.h"
#include "../../src/core/HKRuntimeInternal.h"
#include "fake_engines.h"
#include "test_harness.h"

// ---- allocation interceptor (linked with -Wl,--wrap=malloc,calloc,realloc) --
// GNU ld only; other hosts run the lifecycle once, uninstrumented.

static int g_fi_fired;

#if defined(__linux__)
extern void *__real_malloc(size_t);
extern void *__real_calloc(size_t, size_t);
extern void *__real_realloc(void *, size_t);

static int g_fi_target;   // fail this (1-based) allocation while armed; 0 = disabled
static int g_fi_count;

static void fi_arm(int nth) { g_fi_target = nth; g_fi_count = 0; g_fi_fired = 0; }
static void fi_disarm(void) { g_fi_target = 0; }

static int fi_should_fail(void) {
    if (g_fi_target && ++g_fi_count == g_fi_target) {
        g_fi_fired = 1;
        return 1;
    }
    return 0;
}

void *__wrap_malloc(size_t n) {
    if (fi_should_fail()) return NULL;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t a, size_t b) {
    if (fi_should_fail()) return NULL;
    return __real_calloc(a, b);
}
void *__wrap_realloc(void *p, size_t n) {
    if (fi_should_fail()) return NULL;
    return __real_realloc(p, n);
}
#else
// ponytail: no interceptor, so g_fi_fired can never fire -- main()'s loop
// runs the lifecycle once and stops. Upgrade path is a real macOS allocator
// interposer (malloc zone or DYLD_INTERPOSE) if this coverage gap matters.
static void fi_arm(int nth) { (void)nth; g_fi_fired = 0; }
static void fi_disarm(void) { }
#endif

// ---- the lifecycle under test ----

static hk_hook_t *add_one(hk_plan_t *plan, const char *id, const char *target_name) {
    hk_hook_spec_t spec = test_symbol_spec(id, target_name);
    hk_hook_t *h = NULL;
    hk_status_t s = hk_plan_add_hook(plan, &spec, &h);
    assert(s == HK_STATUS_OK || s == HK_STATUS_OUT_OF_MEMORY);
    return h;
}

// Runs a state-advancing op and enforces the OOM-consistency invariant.
static void oom_step(hk_plan_t *plan,
                     hk_status_t (*fn)(hk_plan_t *, hk_report_t **)) {
    hk_plan_state_t before = hk_plan_state(plan);
    hk_status_t s = fn(plan, NULL);
    if (s == HK_STATUS_OUT_OF_MEMORY) {
        assert(hk_plan_state(plan) == before);  // a failed op must not advance state
    } else {
        assert(s == HK_STATUS_OK || s == HK_STATUS_INVALID_STATE);
    }
}

static void run_once(int inject_nth) {
    hk_ownership_reset_for_testing();
    fi_arm(inject_nth);

    hk_runtime_t *rt = NULL;
    hk_status_t s = hk_runtime_create(NULL, &rt);
    if (s != HK_STATUS_OK) {
        assert(s == HK_STATUS_OUT_OF_MEMORY && rt == NULL);
        fi_disarm();
        return;
    }
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));

    hk_plan_t *plan = NULL;
    s = hk_plan_create(rt, NULL, &plan);
    if (s != HK_STATUS_OK) {
        assert(s == HK_STATUS_OUT_OF_MEMORY && plan == NULL);
        hk_runtime_release(rt);
        fi_disarm();
        return;
    }

    add_one(plan, "fi.a", "getpid");
    add_one(plan, "fi.b", "getppid");

    oom_step(plan, hk_plan_analyze);
    oom_step(plan, hk_plan_prepare);
    oom_step(plan, hk_plan_commit);

    if (!g_fi_fired) {
        assert(hk_plan_state(plan) == HK_PLAN_COMMITTED);
    }

    hk_plan_release(plan);
    hk_runtime_release(rt);
    fi_disarm();
}

static void test_ownership_key_reuse(void) {
    hk_ownership_reset_for_testing();
    hk_hook_spec_t spec = test_symbol_spec("key.first", "getpid");
    uint8_t *key = NULL, *original = NULL;
    size_t key_size = 0, original_size = 0;
    assert(hk_ownership_target_key_copy(&spec, &key, &key_size));
    assert(hk_ownership_target_key_copy(&spec, &original, &original_size));
    assert(key_size == original_size);
    assert(memcmp(key, original, key_size) == 0);

    hk_ownership_state_t state;
    hk_ownership_lock();
    fi_arm(1);
    hk_ownership_lookup_locked(original, original_size, &state);
    assert(!state.present && !g_fi_fired);
    fi_disarm();
    assert(hk_ownership_record_locked(&state, original,
                                      original_size, "key-engine", (void *)1));
    memset(original, 0, original_size);
    free(original);

    fi_arm(1);
    hk_ownership_lookup_locked(key, key_size, &state);
    assert(state.present && state.head_replacement == (void *)1);
    assert(hk_ownership_record_locked(&state, key, key_size, "key-engine",
                                      (void *)3));
    hk_ownership_lookup_locked(key, key_size, &state);
    assert(state.present && state.head_replacement == (void *)3);
    assert(strcmp(state.engine_id, "key-engine") == 0 && !g_fi_fired);
    fi_disarm();
    hk_ownership_unlock();
    free(key);
    hk_ownership_reset_for_testing();
    printf("  ownership-key-copy-and-allocation-free-reuse: PASS\n");
}

static void test_catalog_reconcile_oom(void) {
    for (int n = 1;; n++) {
        hk_image_catalog_t *catalog = hk_image_catalog_create();
        hk_image_entry_t old = {.path = "/old", .header = (void *)0x1000};
        const hk_image_entry_t live[] = {
            {.path = "/new-a", .header = (void *)0x2000},
            {.path = "/new-b", .header = (void *)0x3000},
        };
        assert(catalog && hk_image_catalog_reconcile(catalog, &old, 1, NULL));
        size_t added = 0;
        fi_arm(n);
        bool ok = hk_image_catalog_reconcile(catalog, live, 2, &added);
        fi_disarm();
        assert(ok == !g_fi_fired);
        assert(hk_image_catalog_count(catalog) == (ok ? 2u : 1u));
        assert(hk_image_catalog_generation(catalog) == (ok ? 2u : 1u));
        assert(added == (ok ? 2u : 0u));
        hk_image_catalog_destroy(catalog);
        if (ok) {
            break;
        }
    }
    printf("  catalog-reconcile-oom-leaves-catalog-unchanged: PASS\n");
}

static void test_artifact_allocations(void) {
#if defined(__linux__)
    for (int shape = 0; shape < 4; shape++) {
        hk_artifact_t a = {0};
        uint8_t bytes[] = {1, 2, 3, 4};
        if (shape > 0) {
            a.engine_id = (hk_string_view_t){ .data = "objc", .length = 4 };
        }
        if (shape > 1) {
            a.mechanism_id = (hk_string_view_t){ .data = "class_replaceMethod", .length = 19 };
        }
        if (shape == 3) {
            a.image.path = "/temporary/image";
            a.original_bytes.representation = HK_BYTE_STORAGE_INLINE_AND_HASH;
            a.original_bytes.inline_bytes = (hk_bytes_view_t){ .data = bytes, .size = sizeof(bytes) };
            a.original_bytes.length = sizeof(bytes);
            a.expected_bytes = a.expected_mask = a.current_bytes = a.original_bytes;
        }
        fi_arm(INT_MAX);
        hk_artifact_ledger_t *source = hk_artifact_ledger_create();
        assert(source);
        for (int i = 0; i < 64; i++) assert(hk_artifact_ledger_append(source, &a));
        fi_arm(INT_MAX);
        hk_artifact_history_t history = {0};
        hk_artifact_ledger_publish(source, &history);
        assert(g_fi_count == 0);
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_artifact_history_snapshot(&history, &snapshot) == HK_STATUS_OK);
        fi_disarm();
        hk_artifact_ledger_destroy(source);
        hk_artifact_history_clear(&history);
        assert(hk_artifact_snapshot_count(snapshot) == 64);
        hk_artifact_snapshot_release(snapshot);
    }
#endif
}

static void test_artifact_copy_failures_and_lifetimes(void) {
    uint8_t bytes[] = {1, 2, 3, 4};
    hk_artifact_t a = {0};
    a.engine_id = (hk_string_view_t){ .data = "engine", .length = 6 };
    a.mechanism_id = (hk_string_view_t){ .data = "mechanism", .length = 9 };
    a.image.path = "/image";
    a.original_bytes.representation = HK_BYTE_STORAGE_INLINE;
    a.original_bytes.inline_bytes = (hk_bytes_view_t){ .data = bytes, .size = sizeof(bytes) };
    a.expected_bytes = a.expected_mask = a.current_bytes = a.original_bytes;
    hk_artifact_ledger_t *source = hk_artifact_ledger_create();
    assert(source && hk_artifact_ledger_append(source, &a));
    assert(hk_artifact_ledger_append(source, &a));
    for (int op = 0; op < 2; op++) {
        int n = 1;
        for (;; n++) {
            hk_artifact_ledger_t *dest = hk_artifact_ledger_create();
            assert(dest);
            for (int i = 0; i < 4; i++) assert(hk_artifact_ledger_append(dest, &a));
            hk_artifact_snapshot_t *snap = NULL;
            fi_arm(n);
            bool ok;
            if (op == 0) {
                ok = hk_artifact_ledger_append(dest, &a);
            } else {
                hk_status_t status = hk_artifact_snapshot_from_ledger(source, &snap);
                assert(status == HK_STATUS_OK || status == HK_STATUS_OUT_OF_MEMORY);
                ok = status == HK_STATUS_OK;
                if (!ok) assert(snap == NULL);
            }
            fi_disarm();
            assert(ok == !g_fi_fired);
            assert(hk_artifact_ledger_count(dest) ==
                   (size_t)(4 + (ok && op == 0)));
            if (op == 1) hk_artifact_snapshot_release(snap);
            assert(hk_artifact_snapshot_from_ledger(dest, &snap) == HK_STATUS_OK);
            hk_artifact_ledger_destroy(dest);
            hk_artifact_t out;
            assert(hk_artifact_snapshot_copy_at(snap, 3, &out) == HK_STATUS_OK);
            assert(memcmp(out.current_bytes.inline_bytes.data, bytes, sizeof(bytes)) == 0);
            hk_artifact_snapshot_release(snap);
            if (!g_fi_fired) break;
            assert(n < 32);
        }
        printf("  artifact-oom op=%d: %d allocation sites swept\n", op, n - 1);
    }

    hk_runtime_t *rt = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    hk_report_t *report = hk_report_create(0);
    assert(report);
    hk_artifact_ledger_destroy(report->artifacts);
    report->artifacts = source;
    hk_artifact_ledger_publish(source, &rt->artifacts);
    hk_artifact_snapshot_t *report_snap = NULL, *runtime_snap = NULL, *process_snap = NULL;
    assert(hk_report_copy_artifacts(report, &report_snap) == HK_STATUS_OK);
    hk_report_release(report);
    assert(hk_runtime_copy_artifacts(rt, &runtime_snap) == HK_STATUS_OK);
    hk_runtime_release(rt);
    assert(hk_copy_process_artifacts(&process_snap) == HK_STATUS_OK);
    hk_artifact_t report_a, runtime_a, process_a;
    assert(hk_artifact_snapshot_copy_at(report_snap, 0, &report_a) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_copy_at(runtime_snap, 0, &runtime_a) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_copy_at(process_snap,
        hk_artifact_snapshot_count(process_snap) - 1, &process_a) == HK_STATUS_OK);
    assert(strcmp(report_a.engine_id.data, "engine") == 0);
    assert(strcmp(runtime_a.engine_id.data, "engine") == 0);
    hk_artifact_snapshot_release(report_snap);
    hk_artifact_snapshot_release(runtime_snap);
    assert(strcmp(process_a.engine_id.data, "engine") == 0);
    assert(strcmp(process_a.mechanism_id.data, "mechanism") == 0);
    assert(strcmp(process_a.image.path, "/image") == 0);
    assert(memcmp(process_a.original_bytes.inline_bytes.data, bytes, sizeof(bytes)) == 0);
    assert(memcmp(process_a.expected_bytes.inline_bytes.data, bytes, sizeof(bytes)) == 0);
    assert(memcmp(process_a.expected_mask.inline_bytes.data, bytes, sizeof(bytes)) == 0);
    assert(memcmp(process_a.current_bytes.inline_bytes.data, bytes, sizeof(bytes)) == 0);
    hk_artifact_snapshot_release(process_snap);
    printf("  artifact-report-runtime-process-lifetimes: PASS\n");
}

static size_t runtime_record_count(const hk_runtime_t *rt) {
    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_runtime_copy_artifacts(rt, &snap) == HK_STATUS_OK);
    size_t count = hk_artifact_snapshot_count(snap);
    hk_artifact_snapshot_release(snap);
    return count;
}

static size_t process_record_count(void) {
    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_copy_process_artifacts(&snap) == HK_STATUS_OK);
    size_t count = hk_artifact_snapshot_count(snap);
    hk_artifact_snapshot_release(snap);
    return count;
}

static void test_commit_oom_never_drops_records(void) {
    int n = 1, refused = 0;
    for (;; n++) {
        hk_ownership_reset_for_testing();
        hk_runtime_t *rt = NULL;
        hk_plan_t *plan = NULL;
        assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
        assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
        assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);
        hk_hook_t *hooks[] = {
            add_one(plan, "oom.a", "getpid"),
            add_one(plan, "oom.b", "getppid"),
        };
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        const size_t process_before = process_record_count();

        hk_report_t *report = NULL;
        fi_arm(n);
        hk_status_t status = hk_plan_commit(plan, &report);
        fi_disarm();

        const size_t kept = runtime_record_count(rt);
        assert(process_record_count() - process_before == kept);
        if (status == HK_STATUS_OUT_OF_MEMORY) {
            refused++;
            assert(!report && kept == 0);
            assert(hk_plan_state(plan) == HK_PLAN_PREPARED);
            for (size_t i = 0; i < 2; i++) {
                assert(test_result(hooks[i]).outcome == HK_OUTCOME_PREPARED);
            }
        } else {
            assert(status == HK_STATUS_OK && report);
            assert(hk_artifact_ledger_count(report->artifacts) == kept);
            size_t active = 0;
            for (size_t i = 0; i < 2; i++) {
                active += test_result(hooks[i]).outcome == HK_OUTCOME_ACTIVE;
            }
            assert(kept >= active);
            assert(g_fi_fired || (active == 2 && kept == 2));
        }
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(rt);
        if (!g_fi_fired) break;
        assert(n < 64);
    }
#if defined(__linux__)
    assert(refused > 0 && n - 1 > refused);  // failures landed on both sides
#endif
    printf("  commit-oom-never-drops-records: PASS (%d sites, %d refused)\n",
           n - 1, refused);
}

int main(void) {
    test_commit_oom_never_drops_records();
    test_artifact_allocations();
    test_artifact_copy_failures_and_lifetimes();
    test_ownership_key_reuse();
    test_catalog_reconcile_oom();
    int n = 1;
    for (;;) {
        run_once(n);
        if (!g_fi_fired) break;
        n++;
        assert(n < 1000);
    }

#if defined(__linux__)
    assert(n > 1);  // fail closed if --wrap did nothing
    printf("all fault-injection tests passed (%d allocation sites swept, "
           "each failed once)\n", n - 1);
#else
    printf("fault-injection sweep skipped (no malloc interceptor on this "
           "platform; lifecycle ran once, uninstrumented)\n");
#endif
    return 0;
}
