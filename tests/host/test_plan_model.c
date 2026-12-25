#include "fake_engines.h"
#include "test_harness.h"

typedef enum { M_DRAFT, M_ANALYZED, M_PREPARED, M_COMMITTED, M_STATE_COUNT } model_state_t;
typedef enum { OP_ADD_HOOK, OP_DEFINE_DOMAIN, OP_ANALYZE, OP_PREPARE, OP_COMMIT, OP_STATE, OP_COUNT } op_t;

// Reference state machine: advances *s on accepted state-changing ops.
static bool model_apply(model_state_t *s, op_t op) {
    switch (op) {
    case OP_ADD_HOOK:
    case OP_DEFINE_DOMAIN:
        return *s == M_DRAFT;  // accepted, no state change
    case OP_ANALYZE:
        if (*s == M_DRAFT) { *s = M_ANALYZED; return true; }
        return false;
    case OP_PREPARE:
        if (*s == M_ANALYZED) { *s = M_PREPARED; return true; }
        return false;
    case OP_COMMIT:
        if (*s == M_PREPARED) { *s = M_COMMITTED; return true; }
        return false;
    case OP_STATE:
        return true;  // read-only, always accepted, no change
    default:
        assert(0 && "unknown op");
        return false;
    }
}

static hk_plan_state_t model_to_impl_state(model_state_t s) {
    switch (s) {
    case M_DRAFT:     return HK_PLAN_DRAFT;
    case M_ANALYZED:  return HK_PLAN_ANALYZED;
    case M_PREPARED:  return HK_PLAN_PREPARED;
    case M_COMMITTED: return HK_PLAN_COMMITTED;
    default:          assert(0); return HK_PLAN_DRAFT;
    }
}

// Unique ids keep plan state the only reason an op can be rejected.
static hk_status_t impl_apply(hk_plan_t *plan, op_t op, int *counter) {
    char id[32];
    switch (op) {
    case OP_ADD_HOOK: {
        snprintf(id, sizeof(id), "hook.%d", (*counter)++);
        hk_hook_spec_t spec = test_symbol_spec(id, id);
        hk_hook_t *h = (hk_hook_t *)(uintptr_t)1;
        hk_status_t status = hk_plan_add_hook(plan, &spec, &h);
        if (status != HK_STATUS_OK) assert(h == NULL);
        return status;
    }
    case OP_DEFINE_DOMAIN: {
        snprintf(id, sizeof(id), "dom.%d", (*counter)++);
        hk_domain_spec_t spec;
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = sizeof(spec);
        spec.struct_version = HK_ABI_VERSION_3_0;
        spec.stable_domain_id = id;
        hk_domain_t *d = (hk_domain_t *)(uintptr_t)1;
        hk_status_t status = hk_plan_define_domain(plan, &spec, &d);
        if (status != HK_STATUS_OK) assert(d == NULL);
        return status;
    }
    case OP_ANALYZE:
    case OP_PREPARE:
    case OP_COMMIT: {
        hk_report_t *report = (hk_report_t *)(uintptr_t)1;
        hk_status_t status = op == OP_ANALYZE ? hk_plan_analyze(plan, &report)
                           : op == OP_PREPARE ? hk_plan_prepare(plan, &report)
                                              : hk_plan_commit(plan, &report);
        if (status != HK_STATUS_OK) assert(report == NULL);
        hk_report_release(report);
        return status;
    }
    case OP_STATE:   (void)hk_plan_state(plan); return HK_STATUS_OK;
    default:         assert(0); return HK_STATUS_INTERNAL_ERROR;
    }
}

// Deterministic generator so a failing seed replays.
static unsigned lcg_next(unsigned *state) {
    *state = *state * 1103515245u + 12345u;
    return (*state >> 16) & 0x7fff;
}

static bool g_covered[M_STATE_COUNT][OP_COUNT];

static void run_seed(unsigned seed, int steps) {
    hk_ownership_reset_for_testing();
    hk_runtime_t *rt = NULL;
    hk_plan_t *plan = NULL;
    assert(hk_runtime_create(NULL, &rt) == HK_STATUS_OK);
    assert(hk_runtime_register_engine(rt, &fake_rebind_engine, NULL));
    assert(hk_plan_create(rt, NULL, &plan) == HK_STATUS_OK);

    model_state_t model = M_DRAFT;
    int counter = 0;
    unsigned rng = seed;

    for (int step = 0; step < steps; step++) {
        op_t op = (op_t)(lcg_next(&rng) % OP_COUNT);
        model_state_t pre = model;

        bool expect_accepted = model_apply(&model, op);
        hk_status_t status = impl_apply(plan, op, &counter);

        assert((status == HK_STATUS_OK) == expect_accepted);
        if (!expect_accepted) {
            assert(status == HK_STATUS_INVALID_STATE);
        }

        assert(hk_plan_state(plan) == model_to_impl_state(model));

        g_covered[pre][op] = true;
    }

    hk_plan_release(plan);
    hk_runtime_release(rt);
    hk_ownership_reset_for_testing();
}

int main(void) {
    const unsigned seeds[] = {1u, 7u, 42u, 99u, 1337u, 2026u, 55555u, 8u};
    for (size_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); i++) {
        run_seed(seeds[i], 40);
    }

    int missing = 0;
    for (int s = 0; s < M_STATE_COUNT; s++) {
        for (int op = 0; op < OP_COUNT; op++) {
            if (!g_covered[s][op]) {
                printf("  UNCOVERED: state=%d op=%d\n", s, op);
                missing++;
            }
        }
    }
    assert(missing == 0);

    printf("all plan model tests passed (%d state x op cells covered)\n",
           M_STATE_COUNT * OP_COUNT);
    return 0;
}
