// Internal layout of hk_plan_t/hk_domain_t (public: opaque,
// HookKitPlan.h). Shared across src/core/*.c.

#ifndef HK_CORE_PLAN_INTERNAL_H
#define HK_CORE_PLAN_INTERNAL_H

#include <stddef.h>

#include "../../include/HookKit/HookKitPlan.h"
#include "../../include/HookKit/HookKitRuntime.h"
#include "HKEngineInternal.h"
#include "HKInstalled.h"

// Individually heap-allocated, never stored inline in a growable array.
// hk_plan_t hands out `const hk_domain_t *`/`hk_domain_t *` pointers to
// callers (e.g. via out_domain, then reused across many hk_plan_add_hook
// calls through hk_hook_spec_t.domain) that must stay valid for the rest
// of the plan's life. An inline array would invalidate every previously
// returned pointer the moment realloc moved it to add the next domain --
// a real dangling-pointer trap, not a hypothetical one. hk_plan_t instead
// keeps a realloc-able array of *pointers* to these separately-allocated
// structs: the pointer array can move freely, the structs it points to
// never do.
struct hk_domain {
    hk_id_t domain_id;
    char *stable_domain_id_owned;  // deep copy of spec.stable_domain_id's contents
    hk_domain_spec_t spec;          // .stable_domain_id repointed at stable_domain_id_owned
};

typedef struct hk_owned_image_selector {
    hk_image_selector_t value;
    char *path;
    struct hk_owned_image_selector **children;
    const hk_image_selector_t **child_views;
    size_t child_count;
} hk_owned_image_selector_t;

// The three ways hk_plan_add_hook looks up earlier hooks: duplicate id,
// duplicate target, and commit_after membership.
enum {
    HK_PLAN_BY_ID,
    HK_PLAN_BY_TARGET,
    HK_PLAN_BY_ADDRESS,
    HK_PLAN_INDEX_COUNT,
};

// Same individually-heap-allocated reasoning as hk_domain above:
// hk_hook_t* is returned from hk_plan_add_hook and reused later (e.g. as
// an element of another hook's commit_after array), so it must survive
// the hooks array reallocating as more hooks are added.
//
// Deep-copy ownership is tracked with explicit named fields rather than
// one packed buffer -- verbose, but each field's lifetime is obvious at
// the free site, and hk_hook_t is one heap object per hook, not something
// stored inline in a hot array where the extra fields would cost anything
// that matters. Which fields are populated depends on spec.target_kind;
// unused ones stay NULL/zero (calloc'd).
struct hk_hook {
    hk_id_t hook_id;
    char *stable_hook_id_owned;

    // Position in plan->hooks, and links for plan->buckets. Meaningless once
    // the plan is released, even if the runtime adopted the hook.
    size_t plan_index;
    uint32_t index_hash[HK_PLAN_INDEX_COUNT];
    struct hk_hook *index_next[HK_PLAN_INDEX_COUNT];

    hk_hook_spec_t spec;  // deep-copied; target's string/bytes pointers repointed at the owned_* fields below

    // Canonical target identity shared with the ownership ledger.
    uint8_t *target_key;
    size_t target_key_size;

    char *owned_symbol_name;
    hk_owned_image_selector_t *owned_symbol_defining_image;
    hk_owned_image_selector_t *owned_symbol_caller_image_scope;

    hk_owned_image_selector_t *owned_address_expected_image;
    uint8_t *owned_address_expected_initial_bytes;

    char *owned_objc_class_name;
    char *owned_objc_selector_name;

    hk_owned_image_selector_t *owned_memory_base_image;
    uint8_t *owned_memory_replacement_bytes;
    uint8_t *owned_memory_expected_bytes;
    uint8_t *owned_memory_expected_mask;

    // commit_after in the public spec is an array of hk_hook_t* the
    // caller's buffer need not outlive the call -- copied into an owned
    // array here. The hk_hook_t* elements themselves are references to
    // other hooks this plan already owns, not deep-copied targets.
    const hk_hook_t **owned_commit_after;

    // Set by hk_hook_analyze_one when a route is found (NULL otherwise).
    // Not owned: points at a caller/test-registered vtable that outlives
    // the hook, same non-ownership convention as hk_runtime_t.engines[].
    // hk_plan_prepare reads this to call the SAME engine that analysis
    // found eligible, rather than re-searching (and potentially finding a
    // different one if the registry changed between analyze and prepare).
    const hk_engine_vtable_t *matched_engine;

    // The context matched_engine was registered with, captured at the same
    // moment for the same reason: prepare and commit must reach the engine
    // analysis chose, with the context it was registered with, even if the
    // registry changed since. Not owned.
    void *matched_engine_ctx;

    // What the engine's prepare produced, handed back to commit. The core
    // guarantees exactly one release_prepared call -- on re-preparation and
    // again at hk_hook_free whether or not commit ever ran.
    void *prepared_state;

    // Optional continuation inspection runs after preparation and before
    // commit. Keeping the value on the hook seeds the artifact sink without
    // asking an engine to resolve a prepared target twice.
    bool has_prepared_continuation;
    hk_continuation_info_t prepared_continuation;

    // Stable from add_hook for an original-taking request. The hook owns it
    // until a possibly activating commit transfers it to the registry.
    hk_installed_hook_t *installation;
    void **legacy_original;  // optional facade output cell, borrowed through commit

    hk_hook_result_t result;
};

struct hk_plan {
    hk_id_t plan_id;
    hk_runtime_t *runtime;   // not owned; caller keeps the runtime alive
    hk_plan_config_t config;
    char *owned_debug_label;
    hk_plan_state_t state;

    struct hk_domain **domains;
    size_t domain_count;
    size_t domain_capacity;

    struct hk_hook **hooks;
    size_t hook_count;
    size_t hook_capacity;  // zero or a power of two
    // hook_capacity chains per index, linked through hk_hook.index_next.
    struct hk_hook *(*buckets)[HK_PLAN_INDEX_COUNT];
};

#endif // HK_CORE_PLAN_INTERNAL_H
