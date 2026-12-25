// One hook and its life against the engine analysis chose: prepare, revalidate,
// commit. Plans drive hooks in order; the runtime retries deferred ones the
// same way. Every operation leaves its verdict in `result`.

#ifndef HK_CORE_HOOK_H
#define HK_CORE_HOOK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "HKArtifactLedger.h"
#include "HKEngineInternal.h"
#include "HKHookSpec.h"
#include "HKImageCatalog.h"
#include "HKInstalled.h"

// How a plan finds earlier hooks: duplicate id, duplicate target, and
// commit_after membership.
enum {
    HK_PLAN_BY_ID,
    HK_PLAN_BY_TARGET,
    HK_PLAN_BY_ADDRESS,
    HK_PLAN_INDEX_COUNT,
};

// Never moves: callers hold hk_hook_t pointers for the plan's lifetime.
struct hk_hook {
    hk_owned_spec_t request;

    // The target's identity in the process-wide ownership ledger.
    uint8_t *target_key;
    size_t target_key_size;

    // Owned by the plan; meaningless once the runtime adopts the hook.
    size_t plan_index;
    uint32_t index_hash[HK_PLAN_INDEX_COUNT];
    struct hk_hook *index_next[HK_PLAN_INDEX_COUNT];
    bool commit_scheduled;

    // The route analysis chose. Borrowed; NULL without one.
    const hk_engine_vtable_t *engine;
    void *engine_ctx;
    void *prepared;

    // Holds the original slot. The process registry takes it over once a
    // commit may have activated the replacement.
    hk_installed_hook_t *installation;
    // Where the replacement reads its original; the installation's slot unless
    // the caller supplied a cell of its own.
    void **original_cell;

    hk_hook_result_t result;
};

hk_status_t hk_hook_create(const hk_hook_spec_t *spec, hk_hook_t **out_hook);
void hk_hook_destroy(hk_hook_t *hook);

// Records an outcome with the retry and validity flags it implies. A non-NULL
// `reason` (static) also becomes the result's core error.
void hk_hook_settle(hk_hook_t *hook, hk_outcome_t outcome, const char *reason);

void hk_hook_prepare(hk_hook_t *hook);
void hk_hook_release_prepared(hk_hook_t *hook);

// Re-reads the target and its owner without writing. When either changed since
// preparation, settles the hook and returns false.
bool hk_hook_revalidate(hk_hook_t *hook);

void hk_hook_commit(hk_hook_t *hook, const hk_image_catalog_t *catalog,
                    hk_artifact_ledger_t *ledger);

#endif // HK_CORE_HOOK_H
