#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/core/HKOwnership.h"
#include "../../src/engines/HKRelocInlineEngine.h"
#include "../../src/engines/HKStaticPool.h"
#include "test_harness.h"
#include "test_code.h"
#define SLOTS   4u
#define SLOT_BYTES 16384u

// On device these unprotect and re-protect a slot; here they only record calls.
typedef struct {
    hk_static_pool_t pool;
    uint8_t *region;
    unsigned claims;
    unsigned seals;
    unsigned releases;
    bool sealed_before_any_release;
    bool fallback;
    bool refuse_alloc;
    bool refuse_seal;
    bool refuse_write;
    uint8_t *dynamic_page;
} pool_seam_t;

static uintptr_t pool_alloc(void *ctx, size_t size, uintptr_t near,
                             hk_artifact_mapping_t *mapping) {
    pool_seam_t *p = ctx;
    if (p->refuse_alloc) return 0;
    uintptr_t slot = hk_static_pool_claim(&p->pool, size, near);
    if (slot) {
        p->claims++;
        mapping->kind = HK_MAPPING_STATIC_HOOKKIT_SECTION;
        mapping->base = slot;
        mapping->size = p->pool.slot_size;
    } else if (p->fallback) {
        p->dynamic_page = aligned_alloc(SLOT_BYTES, SLOT_BYTES);
        if (!p->dynamic_page) return 0;
        slot = (uintptr_t)p->dynamic_page;
        mapping->kind = HK_MAPPING_ANONYMOUS;
        mapping->base = slot;
        mapping->size = SLOT_BYTES;
    }
    return slot;   // on device: make the slot writable
}
static bool pool_seal(void *ctx, uintptr_t slot, size_t size) {
    pool_seam_t *p = ctx; (void)slot; (void)size;
    p->seals++;
    return !p->refuse_seal;   // on device: restore executable protection
}
static void pool_free(void *ctx, uintptr_t slot, size_t size) {
    pool_seam_t *p = ctx; (void)size;
    p->releases++;
    if (hk_static_pool_contains(&p->pool, slot)) {
        hk_static_pool_release(&p->pool, slot);
    } else {
        assert(slot == (uintptr_t)p->dynamic_page);
        free(p->dynamic_page);
        p->dynamic_page = NULL;
    }
}
static hk_mutation_state_t pool_write(void *ctx, uintptr_t address, const uint8_t *data, size_t size) {
    pool_seam_t *p = ctx;
    if (p->refuse_write) return HK_MUTATION_NONE;
    memcpy((void *)address, data, size);
    return HK_MUTATION_COMPLETE;
}

static hk_static_pool_t make_pool(void *region, size_t slot_size, unsigned count) {
    return (hk_static_pool_t){
        .base = (uintptr_t)region, .slot_size = slot_size, .slot_count = count,
    };
}

static unsigned free_slots(const hk_static_pool_t *pool) {
    return pool->slot_count - (unsigned)__builtin_popcountll(pool->used);
}

static void pool_seam_init(pool_seam_t *p) {
    memset(p, 0, sizeof(*p));
    p->region = aligned_alloc(SLOT_BYTES, SLOT_BYTES * SLOTS);
    assert(p->region);
    memset(p->region, 0, SLOT_BYTES * SLOTS);
    p->pool = make_pool(p->region, SLOT_BYTES, SLOTS);
}
static void pool_seam_free(pool_seam_t *p) {
    free(p->region); p->region = NULL;
    free(p->dynamic_page); p->dynamic_page = NULL;
}

static hk_reloc_engine_ctx_t static_ctx(pool_seam_t *p) {
    hk_reloc_engine_ctx_t c;
    memset(&c, 0, sizeof(c));
    c.pages = (hk_reloc_pages_t){pool_alloc, pool_seal, pool_free, p};
    c.write = pool_write; c.write_ctx = p;
    return c;
}

static hk_hook_spec_t address_spec(const char *id, uintptr_t target, void *replacement) {
    hk_hook_spec_t spec = test_address_spec(id, (void *)target);
    spec.replacement = replacement;
    spec.required_reach = HK_REACH_ENTRYPOINT;
    spec.original_requirement = HK_ORIGINAL_CALLABLE_CONTINUATION;
    spec.continuation_policy = HK_CONTINUATION_ANY;
    spec.availability = HK_AVAILABILITY_REQUIRED_NOW;
    spec.role = HK_OPERATION_MANDATORY;
    return spec;
}

static void test_pool_claim_release_and_exhaustion(void) {
    uint8_t region[64 * 4];
    hk_static_pool_t pool = make_pool(region, 64, 4);
    assert(free_slots(&pool) == 4);

    uintptr_t a = hk_static_pool_claim(&pool, 64, (uintptr_t)region);
    uintptr_t b = hk_static_pool_claim(&pool, 64, (uintptr_t)region);
    assert(a && b && a != b);
    assert(free_slots(&pool) == 2);

    assert(hk_static_pool_claim(&pool, 64, 0));
    assert(hk_static_pool_claim(&pool, 64, 0));
    assert(hk_static_pool_claim(&pool, 64, 0) == 0);
    assert(free_slots(&pool) == 0);

    hk_static_pool_release(&pool, a);
    assert(free_slots(&pool) == 1);

    // Checked while a slot is free.
    assert(hk_static_pool_claim(&pool, 65, 0) == 0);
    assert(free_slots(&pool) == 1);
    assert(hk_static_pool_claim(&pool, 64, 0) == a);
    printf("  pool-claim-release-and-exhaustion: PASS\n");
}

static void test_backing_metadata(bool static_route, bool exhaust) {
    hk_ownership_reset_for_testing();
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;

    pool_seam_t p; pool_seam_init(&p);
    p.fallback = !static_route;
    if (exhaust) {
        for (unsigned i = 0; i < SLOTS; i++)
            assert(hk_static_pool_claim(&p.pool, HK_RELOC_PAGE_BYTES, target));
    }
    hk_reloc_engine_ctx_t ectx = static_ctx(&p);
    const hk_engine_vtable_t *vtable = static_route
        ? &hk_static_inline_engine : &hk_reloc_inline_engine;
    hk_effects_t effect = exhaust ? HK_EFFECT_EXECUTABLE_ALLOCATION : HK_EFFECT_STATIC_CONTINUATION_USE;
    hk_mapping_kind_t kind = exhaust ? HK_MAPPING_ANONYMOUS : HK_MAPPING_STATIC_HOOKKIT_SECTION;

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, vtable, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = address_spec("h.static", target, (void *)(target + 0x1000));
    spec.continuation_policy = static_route ? HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY : HK_CONTINUATION_ANY;

    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(test_routed_to(hook, vtable->capabilities.engine_id));
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_PREPARED);
    assert(test_result(hook).declared_prepare_effects == vtable->capabilities.prepare_effects);
    assert(test_result(hook).observed_prepare_effects == effect);
    assert(test_result(hook).continuation.mapping_kind == kind);
    assert(test_result(hook).continuation.mapping_size == SLOT_BYTES);
    hk_continuation_info_t prepared = test_result(hook).continuation;
    assert(p.claims == (exhaust ? 0u : 1u) && p.seals == 1);
    assert(free_slots(&p.pool) == (exhaust ? 0 : SLOTS - 1));

    hk_report_t *report = NULL;
    assert(hk_plan_commit(plan, &report) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_ACTIVE);
    assert(test_result(hook).continuation.kind == (exhaust ? HK_CONTINUATION_KIND_DYNAMIC : HK_CONTINUATION_KIND_STATIC));
    assert(test_result(hook).continuation.executable_memory_allocated == exhaust);
    assert(test_result(hook).observed_commit_effects == (effect | HK_EFFECT_TARGET_TEXT_MUTATION));
    hk_continuation_info_t committed = test_result(hook).continuation;
    assert(memcmp(&prepared, &committed, sizeof(prepared)) == 0);
    assert(fn[0] != A64_NOP);

    hk_artifact_snapshot_t *snap = NULL;
    assert(hk_report_copy_artifacts(report, &snap) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_count(snap) == 2);
    hk_artifact_t t, a;
    assert(hk_artifact_snapshot_copy_at(snap, 0, &t) == HK_STATUS_OK);
    assert(hk_artifact_snapshot_copy_at(snap, 1, &a) == HK_STATUS_OK);
    assert(t.kind == (exhaust ? HK_ARTIFACT_TRAMPOLINE : HK_ARTIFACT_STATIC_CONTINUATION));
    assert(t.effects == effect && t.size == HK_RELOC_PAGE_BYTES);
    assert(t.mapping.kind == kind && t.mapping.base == t.address && t.mapping.size == SLOT_BYTES);
    assert(t.mapping.base == prepared.mapping_base && t.mapping.size == prepared.mapping_size);
    assert(t.mapping.mapping_id.high == prepared.mapping_id.high && t.mapping.mapping_id.low == prepared.mapping_id.low);
    assert(t.mapping.protection.read && t.mapping.protection.execute && !t.mapping.protection.write);
    assert(a.kind == HK_ARTIFACT_TARGET_TEXT_PATCH && a.replacement_pointer == spec.replacement);

    hk_artifact_snapshot_release(snap);
    hk_report_release(report);
    hk_plan_release(plan);
    hk_runtime_release(rt);
    assert(p.releases == 0);
    assert(free_slots(&p.pool) == (exhaust ? 0 : SLOTS - 1));
    pool_seam_free(&p);
    free(fn);
    printf("  backing-metadata static-route=%d exhausted=%d: PASS\n", static_route, exhaust);
}

static void test_static_is_eligible_where_dynamic_is_not(void) {
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    uintptr_t target = (uintptr_t)fn;

    pool_seam_t p; pool_seam_init(&p);
    hk_reloc_engine_ctx_t sctx = static_ctx(&p);
    hk_reloc_engine_ctx_t dctx = static_ctx(&p);   // same seams; only the declaration differs

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_reloc_inline_engine, &dctx));
    assert(hk_runtime_register_engine(rt, &hk_static_inline_engine, &sctx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t any = address_spec("h.any", target, (void *)(target + 0x1000));
    hk_hook_spec_t noexec = address_spec("h.noexec", target + 4, (void *)(target + 0x1000));
    noexec.continuation_policy = HK_CONTINUATION_NO_DYNAMIC_EXECUTABLE_MEMORY;

    hk_hook_t *ha = test_add(plan, any);
    hk_hook_t *hn = test_add(plan, noexec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);

    assert(test_routed_to(ha, "inline-relocating"));
    assert(test_routed_to(hn, "inline-static"));

    hk_plan_release(plan);
    hk_runtime_release(rt);
    pool_seam_free(&p);
    free(fn);
    printf("  static-is-eligible-where-dynamic-is-not: PASS\n");
}

static void test_pool_exhaustion_fails_cleanly(void) {
    pool_seam_t p; pool_seam_init(&p);
    hk_reloc_engine_ctx_t ectx = static_ctx(&p);

    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fns[SLOTS + 1];
    for (unsigned i = 0; i < SLOTS + 1; i++) fns[i] = test_code(body, 5);

    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_static_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    char ids[SLOTS + 1][16];
    hk_hook_t *hooks[SLOTS + 1];
    for (unsigned i = 0; i < SLOTS + 1; i++) {
        snprintf(ids[i], sizeof(ids[i]), "h.%u", i);
        hooks[i] = test_add(plan, address_spec(ids[i], (uintptr_t)fns[i],
                                               (void *)((uintptr_t)fns[i] + 0x1000)));
    }
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);

    for (unsigned i = 0; i < SLOTS; i++) {
        assert(test_result(hooks[i]).outcome == HK_OUTCOME_PREPARED);
    }
    assert(test_result(hooks[SLOTS]).outcome == HK_OUTCOME_FAILED_SAFE);
    assert(test_result(hooks[SLOTS]).error_code == (int64_t)HK_RELOC_NO_TRAMPOLINE);
    assert(fns[SLOTS][0] == A64_NOP);
    assert(free_slots(&p.pool) == 0);
    assert(p.releases == 0);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    pool_seam_free(&p);
    for (unsigned i = 0; i < SLOTS + 1; i++) free(fns[i]);
    printf("  pool-exhaustion-fails-cleanly: PASS\n");
}

static void test_failed_preparation_returns_its_slot(void) {
    const uint32_t tiny[] = {A64_NOP, A64_RET};
    uint32_t *fn = test_code(tiny, 2);

    pool_seam_t p; pool_seam_init(&p);
    p.refuse_seal = true;
    hk_reloc_engine_ctx_t ectx = static_ctx(&p);
    hk_runtime_t *rt = test_runtime();
    assert(hk_runtime_register_engine(rt, &hk_static_inline_engine, &ectx));
    hk_plan_t *plan = test_plan(rt);

    hk_hook_spec_t spec = address_spec("h.short", (uintptr_t)fn,
                                       (void *)((uintptr_t)fn + 0x1000));
    hk_hook_t *hook = test_add(plan, spec);
    assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
    assert(hk_plan_prepare(plan, NULL) == HK_STATUS_OK);
    assert(test_result(hook).outcome == HK_OUTCOME_FAILED_SAFE);

    assert(p.claims == 1);
    assert(p.releases == 1);
    assert(free_slots(&p.pool) == SLOTS);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    pool_seam_free(&p);
    free(fn);
    printf("  failed-preparation-returns-its-slot: PASS\n");
}

static void test_pool_contains_bounds(void) {
    uint8_t region[64 * 4];
    hk_static_pool_t pool = make_pool(region, 64, 4);
    assert(hk_static_pool_contains(&pool, (uintptr_t)region));
    assert(hk_static_pool_contains(&pool, (uintptr_t)region + 64 * 4 - 1));
    assert(!hk_static_pool_contains(&pool, (uintptr_t)region - 1));
    assert(!hk_static_pool_contains(&pool, (uintptr_t)region + 64 * 4));
    printf("  pool-contains-bounds: PASS\n");
}

static void test_backing_failure_metadata(void) {
    for (unsigned dynamic = 0; dynamic < 2; dynamic++) {
        for (unsigned failure = 0; failure < 4; failure++) {
            uint32_t fn[] = {A64_NOP, A64_RET};
            pool_seam_t p; pool_seam_init(&p);
            p.fallback = dynamic;
            if (dynamic) {
                for (unsigned i = 0; i < SLOTS; i++)
                    assert(hk_static_pool_claim(&p.pool, HK_RELOC_PAGE_BYTES, 0));
            }
            p.refuse_alloc = failure == 0;
            p.refuse_seal = failure == 1;
            p.refuse_write = failure == 2;
            hk_reloc_pages_t pages = {pool_alloc, pool_seal, pool_free, &p};
            hk_reloc_plan_t plan;
            hk_reloc_status_t status = hk_reloc_prepare((uintptr_t)fn,
                (void *)((uintptr_t)fn + 0x1000), NULL, 0, &pages, &plan);
            if (failure < 2) {
                assert(status == HK_RELOC_NO_TRAMPOLINE);
                assert(p.releases == (failure == 1 ? 1u : 0u));
            } else {
                assert(status == HK_RELOC_OK);
                hk_artifact_sink_t sink = {0};
                hk_mutation_state_t result = hk_reloc_commit(&plan, pool_write, &p, &sink);
                if (failure == 2) {
                    assert(result == HK_MUTATION_NONE && fn[0] == A64_NOP);
                    hk_reloc_free_continuation(&plan.continuation, &pages);
                    assert(p.releases == 1);
                } else {
                    assert(result == HK_MUTATION_COMPLETE && fn[0] != A64_NOP);
                    assert(sink.record_failed);
                }
            }
            if (failure != 3) assert(!p.dynamic_page);
            pool_seam_free(&p);
        }
    }
}

static void test_abandoned_preparations_reuse_pool(void) {
    pool_seam_t p;
    pool_seam_init(&p);
    hk_reloc_engine_ctx_t ctx = static_ctx(&p);
    const hk_engine_vtable_t *vtable = &hk_static_inline_engine;
    const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
    uint32_t *fn = test_code(body, 5);
    hk_hook_spec_t spec = address_spec("pool.reuse", (uintptr_t)fn,
                                      (void *)((uintptr_t)fn + 0x1000));
    for (unsigned i = 0; i < 1000; i++) {
        void *prepared = NULL;
        hk_prepare_diag_t diag = {0};
        assert(vtable->prepare(&ctx, &spec, &prepared, &diag) == HK_PREPARE_OK);
        assert(free_slots(&p.pool) == SLOTS - 1);
        vtable->release(&ctx, prepared);
        assert(free_slots(&p.pool) == SLOTS);
    }
    assert(p.claims == 1000 && p.seals == 1000 && p.releases == 1000);
    assert(fn[0] == A64_NOP);
    free(fn);
    pool_seam_free(&p);
    puts("  abandoned-preparations-reuse-pool: PASS");
}

static void test_domain_rollback_clears_continuation(void) {
    for (unsigned dynamic = 0; dynamic < 2; dynamic++) {
        pool_seam_t p;
        pool_seam_init(&p);
        p.fallback = dynamic != 0;
        if (dynamic) {
            for (unsigned i = 0; i < SLOTS; i++)
                assert(hk_static_pool_claim(&p.pool, HK_RELOC_PAGE_BYTES, 0));
        }
        hk_reloc_engine_ctx_t ctx = static_ctx(&p);
        hk_runtime_t *rt = test_runtime();
        assert(hk_runtime_register_engine(rt,
            dynamic ? &hk_reloc_inline_engine : &hk_static_inline_engine, &ctx));
        hk_plan_t *plan = test_plan(rt);
        hk_domain_spec_t domain_spec = { .struct_size = sizeof(domain_spec),
            .struct_version = HK_ABI_VERSION_3_0, .stable_domain_id = "rollback",
            .require_all_mandatory_prepared = true };
        hk_domain_t *domain = NULL;
        assert(hk_plan_define_domain(plan, &domain_spec, &domain) == HK_STATUS_OK);
        const uint32_t body[] = {A64_NOP, A64_NOP, A64_NOP, A64_NOP, A64_RET};
        uint32_t *fn = test_code(body, 5);
        hk_hook_spec_t spec = address_spec("prepared", (uintptr_t)fn,
                                          (void *)((uintptr_t)fn + 0x1000));
        spec.domain = domain;
        hk_hook_t *hook = test_add(plan, spec);
        spec.stable_hook_id = "fails";
        spec.target.address.address++;
        (void)test_add(plan, spec);
        assert(hk_plan_analyze(plan, NULL) == HK_STATUS_OK);
        hk_report_t *report = NULL;
        assert(hk_plan_prepare(plan, &report) == HK_STATUS_OK);
        assert(p.seals == 1 && p.releases == 1 && !p.dynamic_page);
        assert(free_slots(&p.pool) == (dynamic ? 0 : SLOTS));
        hk_hook_result_t result;
        assert(hk_hook_copy_result(hook, &result) == HK_STATUS_OK);
        assert(result.outcome == HK_OUTCOME_FAILED_SAFE && !result.currently_valid);
        hk_continuation_info_t empty = {.struct_size = sizeof(empty),
                                      .struct_version = HK_ABI_VERSION_3_0};
        assert(memcmp(&result.continuation, &empty, sizeof(empty)) == 0);
        assert(fn[0] == A64_NOP &&
               hk_original_slot_load(hk_hook_original_slot(hook)) == NULL);
        hk_report_release(report);
        hk_plan_release(plan);
        hk_runtime_release(rt);
        assert(p.releases == 1);
        free(fn);
        pool_seam_free(&p);
    }
    puts("  domain-rollback-clears-continuation: PASS");
}

int main(void) {
    test_domain_rollback_clears_continuation();
    test_abandoned_preparations_reuse_pool();
    test_pool_claim_release_and_exhaustion();
    test_pool_contains_bounds();
    test_backing_metadata(true, false);
    test_backing_metadata(false, false);
    test_backing_metadata(false, true);
    test_backing_failure_metadata();
    test_static_is_eligible_where_dynamic_is_not();
    test_pool_exhaustion_fails_cleanly();
    test_failed_preparation_returns_its_slot();
    printf("all static continuation tests passed\n");
    return 0;
}
