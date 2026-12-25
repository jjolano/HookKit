#ifndef HK_CORE_PLAN_INTERNAL_H
#define HK_CORE_PLAN_INTERNAL_H

#include <stddef.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "HKHook.h"
#include "HKRuntimeInternal.h"

// Never moves: callers hold hk_domain_t pointers for the plan's lifetime.
struct hk_domain {
    hk_domain_spec_t spec;
    // A mandatory member has no route or failed to prepare.
    bool blocked;
    bool commit_started;
    char stable_id[];
};

struct hk_plan {
    hk_id_t plan_id;
    hk_runtime_t *runtime;  // borrowed
    hk_plan_state_t state;

    struct hk_domain **domains;
    size_t domain_count;
    size_t domain_capacity;

    hk_hook_t **hooks;
    size_t hook_count;
    size_t hook_capacity;  // zero or a power of two
    // hook_capacity chains per index, linked through hk_hook.index_next.
    hk_hook_t *(*buckets)[HK_PLAN_INDEX_COUNT];
};

#endif // HK_CORE_PLAN_INTERNAL_H
