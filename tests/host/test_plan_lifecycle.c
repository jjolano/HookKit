#include "test_harness.h"

static hk_domain_spec_t make_domain_spec(const char *id) {
    hk_domain_spec_t spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = sizeof(spec);
    spec.struct_version = HK_ABI_VERSION_3_0;
    spec.stable_domain_id = id;
    spec.domain_order = 0;
    spec.require_all_mandatory_prepared = true;
    spec.prefer_reversible_before_irreversible = true;
    spec.compensation_policy = HK_COMPENSATION_NONE;
    return spec;
}

static void test_create_requires_runtime(void) {
    hk_plan_t *plan = NULL;
    assert(hk_plan_create(NULL, NULL, &plan) == HK_STATUS_INVALID_ARGUMENT);
    assert(plan == NULL);
    printf("  create-requires-runtime: PASS\n");
}

static void test_create_starts_draft(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);
    assert(plan != NULL);
    assert(hk_plan_state(plan) == HK_PLAN_DRAFT);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  create-starts-draft: PASS\n");
}

static void test_domain_id_deep_copied(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    char mutable_id[] = "identity.runtime";
    hk_domain_spec_t spec = make_domain_spec(mutable_id);

    hk_domain_t *domain = NULL;
    assert(hk_plan_define_domain(plan, &spec, &domain) == HK_STATUS_OK);
    assert(domain != NULL);
    memset(mutable_id, 'X', strlen(mutable_id));

    hk_domain_spec_t duplicate = make_domain_spec("identity.runtime");
    hk_domain_t *other = NULL;
    assert(hk_plan_define_domain(plan, &duplicate, &other) == HK_STATUS_INVALID_ARGUMENT);
    assert(other == NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  domain-id-deep-copied: PASS\n");
}

static void test_domain_pointers_stable_across_growth(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    enum { N = 37 };
    hk_domain_t *domains[N];
    char ids[N][16];

    for (int i = 0; i < N; i++) {
        snprintf(ids[i], sizeof(ids[i]), "domain.%d", i);
        hk_domain_spec_t spec = make_domain_spec(ids[i]);
        assert(hk_plan_define_domain(plan, &spec, &domains[i]) == HK_STATUS_OK);
    }

    for (int i = 0; i < N; i++) {
        hk_hook_spec_t spec = test_symbol_spec(ids[i], ids[i]);
        spec.domain = domains[i];
        (void)test_add(plan, spec);
    }

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  domain-pointers-stable-across-growth: PASS\n");
}

static void test_define_domain_rejects_null_id(void) {
    hk_runtime_t *rt = test_runtime();
    hk_plan_t *plan = test_plan(rt);

    hk_domain_spec_t spec = make_domain_spec(NULL);
    hk_domain_t *domain = NULL;
    assert(hk_plan_define_domain(plan, &spec, &domain) == HK_STATUS_INVALID_ARGUMENT);
    assert(domain == NULL);

    hk_plan_release(plan);
    hk_runtime_release(rt);
    printf("  define-domain-rejects-null-id: PASS\n");
}

static void test_plan_state_of_null_is_discarded(void) {
    assert(hk_plan_state(NULL) == HK_PLAN_DISCARDED);
    printf("  plan-state-of-null-is-discarded: PASS\n");
}

int main(void) {
    test_create_requires_runtime();
    test_create_starts_draft();
    test_domain_id_deep_copied();
    test_domain_pointers_stable_across_growth();
    test_define_domain_rejects_null_id();
    test_plan_state_of_null_is_discarded();
    printf("all plan lifecycle tests passed\n");
    return 0;
}
