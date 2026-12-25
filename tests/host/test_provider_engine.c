#include "domain_recheck.h"
#include "test_code.h"
#include "test_harness.h"
#include "../../src/core/HKHook.h"
#include "../../src/engines/HKProviderEngine.h"

typedef struct {
    uint32_t *entry;
    _Alignas(16) uint8_t page[HK_RELOC_PAGE_BYTES];
    test_pages_t pages;
    bool available, valid, activate, fail, omit_original;
    unsigned activate_calls, hook_calls;
    const hk_original_slot_t *slot;
    void **legacy_cell;
    void *expected_published;
    bool published_during_hook, requested_original;
    void *installed;
} fake_t;

static void original(void) {}
static void replacement(void) {}

static bool available(void *p) { return ((fake_t *)p)->available; }
static bool validate(void *p, uintptr_t target, void *repl, hk_prepare_diag_t *diag) {
    (void)diag;
    fake_t *f = p;
    return f->valid && target == (uintptr_t)f->entry && repl == (void *)replacement;
}
static bool activate(void *p, hk_prepare_diag_t *diag) {
    fake_t *f = p;
    f->activate_calls++;
    if (!f->activate) return false;
    diag->observed_effects = HK_PROVIDER_ACTIVATION_EFFECTS;
    return true;
}
static int hook_call(void *p, void *target, void *repl, void **out) {
    fake_t *f = p;
    f->hook_calls++;
    assert(target == f->entry && repl == (void *)replacement);
    f->requested_original = out != NULL;
    f->published_during_hook = f->expected_published && f->slot &&
        hk_original_slot_load(f->slot) == f->expected_published;
    if (out && !f->omit_original) {
        *out = (void *)original;
        if (f->slot) assert(hk_original_slot_load(f->slot) == (void *)original);
        if (f->legacy_cell) assert(*f->legacy_cell == (void *)original);
    }
    if (f->fail) {
        f->entry[0] ^= 1u;
        return -1;
    }
    f->installed = repl;
    return 0;
}
static bool verify(void *p, void *target, void *repl) {
    fake_t *f = p;
    return target == f->entry && f->installed == repl;
}
static fake_t fake(void) {
    fake_t f = {0};
    const uint32_t insns[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP};
    f.entry = test_code(insns, 4);
    f.available = f.valid = f.activate = true;
    return f;
}
static hk_provider_engine_ctx_t context(const hk_provider_t *provider, fake_t *f) {
    f->pages.supplied_page = f->page;
    return (hk_provider_engine_ctx_t){
        .provider = provider,
        .calls = { .available = available, .validate = validate,
                   .activate = provider == &hk_provider_dobby ? NULL : activate,
                   .hook = hook_call, .verify = verify, .ctx = f },
        .pages = test_pages(&f->pages),
    };
}
static hk_hook_spec_t spec_for(fake_t *f) {
    hk_hook_spec_t spec = test_address_spec("provider.test", f->entry);
    spec.replacement = (void *)replacement;
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    spec.availability = HK_AVAILABILITY_REQUIRED_NOW;
    return spec;
}
static hk_runtime_t *runtime_for(hk_provider_engine_ctx_t *ctx) {
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &ctx->provider->engine, ctx));
    return rt;
}
static bool snapshot_has(hk_artifact_snapshot_t *snapshot, hk_artifact_kind_t kind,
                         hk_effects_t effects) {
    for (size_t i = 0; i < hk_artifact_snapshot_count(snapshot); i++) {
        hk_artifact_t a;
        assert(hk_artifact_snapshot_copy_at(snapshot, i, &a) == HK_STATUS_OK);
        if (a.kind == kind && a.effects == effects) return true;
    }
    return false;
}
static void cleanup(hk_plan_t *plan, hk_runtime_t *rt, fake_t *f) {
    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_ownership_reset_for_testing();
    free(f->entry);
}

static void test_early_providers(void) {
    const hk_provider_t *providers[] = {&hk_provider_dobby, &hk_provider_gum, &hk_provider_substitute};
    for (size_t i = 0; i < 3; i++) {
        fake_t f = fake();
        hk_provider_engine_ctx_t ctx = context(providers[i], &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_t *h = test_add(plan, spec_for(&f));
        f.slot = hk_hook_original_slot(h);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(test_routed_to(h, providers[i]->engine.capabilities.engine_id));
        assert(f.activate_calls == 0 && f.hook_calls == 0);
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        assert(test_result(h).outcome == HK_OUTCOME_PREPARED);
        assert(f.activate_calls == (i != 0) && f.hook_calls == 0);
        assert(!hk_original_slot_load(f.slot));
        hk_report_t *report = NULL;
        assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
        hk_hook_result_t r = test_result(h);
        assert(r.outcome == HK_OUTCOME_ACTIVE && r.mutation == HK_MUTATION_COMPLETE && r.verified);
        assert(r.original_available && hk_original_slot_load(f.slot) == (void *)original);
        assert(r.continuation.kind == HK_CONTINUATION_KIND_DYNAMIC &&
               r.continuation.address == (uintptr_t)original &&
               r.continuation.mapping_kind == HK_MAPPING_PROVIDER_OWNED && !r.continuation.fully_inspected);
        assert(f.hook_calls == 1 && f.requested_original);
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
        assert(snapshot_has(snapshot, HK_ARTIFACT_TARGET_TEXT_PATCH, HK_EFFECT_TARGET_TEXT_MUTATION));
        assert(snapshot_has(snapshot, HK_ARTIFACT_ORIGINAL_POINTER, HK_EFFECT_EXECUTABLE_ALLOCATION));
        if (!i) {
            assert(snapshot_has(snapshot, HK_ARTIFACT_PROVIDER_ACTIVATION, HK_EFFECT_PROVIDER_ACTIVATION));
            assert(snapshot_has(snapshot, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION, HK_EFFECT_UNKNOWN_PROCESS_MUTATION));
        }
        hk_artifact_snapshot_release(snapshot);
        hk_report_release(report);
        cleanup(plan, rt, &f);
    }
}

static void test_legacy_cell(void) {
    fake_t f = fake();
    hk_provider_engine_ctx_t ctx = context(&hk_provider_dobby, &f);
    hk_runtime_t *rt = runtime_for(&ctx);
    hk_plan_t *plan = test_plan(rt);
    hk_hook_t *h = test_add(plan, spec_for(&f));
    void *cell = NULL;
    h->original_cell = f.legacy_cell = &cell;
    test_analyze_and_prepare(plan);
    assert(!cell);
    assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
    assert(f.hook_calls == 1 && cell == (void *)original);
    assert(test_result(h).outcome == HK_OUTCOME_ACTIVE);
    assert(hk_original_slot_load(hk_hook_original_slot(h)) == cell);
    cleanup(plan, rt, &f);
}

static void test_ellekit(void) {
    for (unsigned is_static = 0; is_static < 2; is_static++) {
        fake_t f = fake();
        f.pages.kind = is_static ? HK_MAPPING_STATIC_HOOKKIT_SECTION : HK_MAPPING_ANONYMOUS;
        hk_provider_engine_ctx_t ctx = context(&hk_provider_ellekit, &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_t *h = test_add(plan, spec_for(&f));
        f.slot = hk_hook_original_slot(h);
        test_analyze_and_prepare(plan);
        hk_hook_result_t r = test_result(h);
        assert(r.outcome == HK_OUTCOME_PREPARED && f.activate_calls == 1 && !f.hook_calls);
        assert(r.continuation.kind == (is_static ? HK_CONTINUATION_KIND_STATIC : HK_CONTINUATION_KIND_DYNAMIC));
        assert(r.continuation.mapping_kind == f.pages.kind && r.continuation.fully_inspected);
        assert(r.continuation.relocated_instruction_count == 4 &&
               r.continuation.jump_back_destination == (uintptr_t)f.entry + 16);
        f.expected_published = (void *)r.continuation.address;
        assert(f.expected_published && !hk_original_slot_load(f.slot));
        hk_report_t *report = NULL;
        assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
        r = test_result(h);
        assert(r.outcome == HK_OUTCOME_ACTIVE && r.original_available);
        assert(f.hook_calls == 1 && !f.requested_original && f.published_during_hook);
        assert(hk_original_slot_load(f.slot) == f.expected_published);
        hk_effects_t effect = is_static ? HK_EFFECT_STATIC_CONTINUATION_USE : HK_EFFECT_EXECUTABLE_ALLOCATION;
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
        assert(snapshot_has(snapshot, is_static ? HK_ARTIFACT_STATIC_CONTINUATION : HK_ARTIFACT_TRAMPOLINE, effect));
        assert(snapshot_has(snapshot, HK_ARTIFACT_ORIGINAL_POINTER, effect));
        assert(snapshot_has(snapshot, HK_ARTIFACT_TARGET_TEXT_PATCH, HK_EFFECT_TARGET_TEXT_MUTATION));
        hk_artifact_snapshot_release(snapshot);
        hk_report_release(report);
        cleanup(plan, rt, &f);
        assert(f.pages.free_calls == 0);
    }
}

static void test_ellekit_failure_lifetime(void) {
    enum { ALLOC_FAIL, SEAL_FAIL, ACTIVATE_FAIL, ABANDON, STALE, PROVIDER_FAIL };
    for (int mode = ALLOC_FAIL; mode <= PROVIDER_FAIL; mode++) {
        fake_t f = fake();
        f.pages.refuse_alloc = mode == ALLOC_FAIL;
        f.pages.refuse_seal = mode == SEAL_FAIL;
        f.activate = mode != ACTIVATE_FAIL;
        f.fail = mode == PROVIDER_FAIL;
        hk_provider_engine_ctx_t ctx = context(&hk_provider_ellekit, &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_t *h = test_add(plan, spec_for(&f));
        f.slot = hk_hook_original_slot(h);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        hk_hook_result_t r = test_result(h);
        assert(!f.hook_calls);
        assert(f.activate_calls == (mode >= ACTIVATE_FAIL));
        if (mode <= ACTIVATE_FAIL) {
            assert(r.outcome == HK_OUTCOME_FAILED_SAFE && r.mutation == HK_MUTATION_NONE);
        } else {
            assert(r.outcome == HK_OUTCOME_PREPARED);
            f.expected_published = (void *)r.continuation.address;
        }
        if (mode == STALE || mode == PROVIDER_FAIL) {
            if (mode == STALE) f.entry[3] ^= 1;
            hk_report_t *report = NULL;
            assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
            r = test_result(h);
            assert(r.outcome == (mode == STALE ? HK_OUTCOME_FAILED_SAFE : HK_OUTCOME_FAILED_UNKNOWN));
            assert(r.mutation == (mode == STALE ? HK_MUTATION_NONE : HK_MUTATION_UNKNOWN));
            assert(f.hook_calls == (mode == PROVIDER_FAIL));
            hk_artifact_snapshot_t *snapshot = NULL;
            assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
            if (mode == PROVIDER_FAIL) {
                assert(f.published_during_hook && !f.requested_original);
                assert(snapshot_has(snapshot, HK_ARTIFACT_TRAMPOLINE, HK_EFFECT_EXECUTABLE_ALLOCATION));
                assert(snapshot_has(snapshot, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION, HK_EFFECT_UNKNOWN_PROCESS_MUTATION));
            } else {
                assert(hk_artifact_snapshot_count(snapshot) == 0);
            }
            hk_artifact_snapshot_release(snapshot);
            hk_report_release(report);
        }
        assert(hk_original_slot_load(f.slot) == (mode == PROVIDER_FAIL ? f.expected_published : NULL));
        cleanup(plan, rt, &f);
        assert(f.pages.free_calls == (mode != ALLOC_FAIL && mode != PROVIDER_FAIL));
    }
}

static void test_ellekit_without_original(void) {
    fake_t f = fake();
    hk_provider_engine_ctx_t ctx = context(&hk_provider_ellekit, &f);
    hk_runtime_t *rt = runtime_for(&ctx);
    hk_plan_t *plan = test_plan(rt);
    hk_hook_spec_t spec = spec_for(&f);
    spec.original_requirement = HK_ORIGINAL_NONE;
    hk_hook_t *h = test_add(plan, spec);
    test_analyze_and_prepare(plan);
    assert(f.activate_calls == 1 && !f.hook_calls);
    assert(hk_plan_commit(plan, NULL) == HK_STATUS_OK);
    hk_hook_result_t r = test_result(h);
    assert(r.outcome == HK_OUTCOME_ACTIVE && !r.original_available);
    assert(r.continuation.kind == HK_CONTINUATION_KIND_NONE);
    assert(f.hook_calls == 1 && !f.requested_original);
    cleanup(plan, rt, &f);
}

static void test_availability(void) {
    const hk_provider_t *providers[] = {&hk_provider_gum, &hk_provider_ellekit, &hk_provider_substitute};
    for (size_t i = 0; i < 3; i++) {
        fake_t f = fake();
        hk_provider_engine_ctx_t ctx = context(providers[i], &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        for (unsigned attempt = 0; attempt < 3; attempt++) {
            f.available = attempt == 1;
            hk_plan_t *plan = test_plan(rt);
            hk_hook_t *h = test_add(plan, spec_for(&f));
            assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
            assert(test_result(h).outcome == (f.available ? HK_OUTCOME_ANALYZED : HK_OUTCOME_NO_ROUTE));
            assert(!f.activate_calls && !f.hook_calls);
            hk_plan_release(plan);
        }
        hk_runtime_release(rt);
        hk_ownership_reset_for_testing();
        free(f.entry);
    }
}

static void test_failure_and_stale(void) {
    for (unsigned mode = 0; mode < 3; mode++) {
        fake_t f = fake();
        f.fail = mode == 1;
        f.omit_original = mode == 2;
        hk_provider_engine_ctx_t ctx = context(&hk_provider_dobby, &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_t *h = test_add(plan, spec_for(&f));
        test_analyze_and_prepare(plan);
        if (!mode) f.entry[3] ^= 1;
        hk_report_t *report = NULL;
        assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
        hk_hook_result_t r = test_result(h);
        assert(r.outcome == (mode ? HK_OUTCOME_FAILED_UNKNOWN : HK_OUTCOME_FAILED_SAFE));
        assert(r.mutation == (mode ? HK_MUTATION_UNKNOWN : HK_MUTATION_NONE));
        assert(f.hook_calls == (mode != 0));
        if (mode == 1) assert(f.entry[0] == (A64_NOP ^ 1u));
        hk_artifact_snapshot_t *snapshot = NULL;
        assert(hk_report_copy_artifacts(report, &snapshot) == HK_STATUS_OK);
        if (mode) assert(snapshot_has(snapshot, HK_ARTIFACT_UNKNOWN_PROCESS_MUTATION, HK_EFFECT_UNKNOWN_PROCESS_MUTATION));
        else assert(hk_artifact_snapshot_count(snapshot) == 0);
        (void)hk_plan_commit(plan, NULL);
        assert(f.hook_calls == (mode != 0));
        hk_artifact_snapshot_release(snapshot);
        hk_report_release(report);
        cleanup(plan, rt, &f);
    }
}

static void test_refusal(void) {
    for (unsigned mode = 0; mode < 3; mode++) {
        fake_t f = fake();
        f.valid = mode != 0;
        hk_provider_engine_ctx_t ctx = context(&hk_provider_gum, &f);
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_spec_t spec = spec_for(&f);
        if (mode == 1) spec.constraints = HK_FORBID_PROVIDER_IMAGE_LOAD;
        if (mode == 2) spec.continuation_policy = HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY;
        hk_hook_t *h = test_add(plan, spec);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(test_result(h).outcome == HK_OUTCOME_NO_ROUTE);
        assert(!f.activate_calls && !f.hook_calls);
        cleanup(plan, rt, &f);
    }
}

static bool read_unless_invalid(void *p, uintptr_t target, uint8_t *out, size_t size) {
    memcpy(out, (const void *)target, size);
    return ((fake_t *)p)->valid;
}
static bool accept_any(void *p, uintptr_t target, void *repl, hk_prepare_diag_t *diag) {
    (void)p; (void)target; (void)repl; (void)diag;
    return true;
}

// Both checks run again after analysis: the validator, and for a provider that
// cannot tell whether the entry is readable, the guarded read.
static void test_target_that_goes_away_is_refused(void) {
    for (unsigned guarded_read = 0; guarded_read < 2; guarded_read++) {
        fake_t f = fake();
        hk_provider_engine_ctx_t ctx = context(&hk_provider_substitute, &f);
        if (guarded_read) {
            ctx.calls.validate = accept_any;
            ctx.calls.read = read_unless_invalid;
        }
        hk_runtime_t *rt = runtime_for(&ctx);
        hk_plan_t *plan = test_plan(rt);
        hk_hook_t *h = test_add(plan, spec_for(&f));
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        assert(test_result(h).outcome == HK_OUTCOME_ANALYZED);
        f.valid = false;
        assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
        assert(test_result(h).outcome == HK_OUTCOME_FAILED_SAFE && !f.activate_calls);
        cleanup(plan, rt, &f);
    }
}

static void test_provider_domain(void) {
    fake_t f = fake();
    hk_provider_engine_ctx_t ctx = context(&hk_provider_dobby, &f);
    hk_runtime_t *rt = runtime_for(&ctx);
    check_domain_recheck(rt, spec_for(&f), f.entry);
    assert(f.hook_calls == 1);
    hk_runtime_release(rt);
    hk_ownership_reset_for_testing();
    free(f.entry);
}

int main(void) {
    RUN_TEST(test_early_providers);
    RUN_TEST(test_legacy_cell);
    RUN_TEST(test_ellekit);
    RUN_TEST(test_ellekit_failure_lifetime);
    RUN_TEST(test_ellekit_without_original);
    RUN_TEST(test_availability);
    RUN_TEST(test_failure_and_stale);
    RUN_TEST(test_refusal);
    RUN_TEST(test_target_that_goes_away_is_refused);
    RUN_TEST(test_provider_domain);
    puts("provider engine tests: PASS");
    return 0;
}
