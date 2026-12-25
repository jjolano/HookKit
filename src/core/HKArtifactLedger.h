// Internal artifact ledger -- Milestone 4's "Artifact ledger" task.
//
// The ledger is the mutable, append-only internal collection an owner (a
// report, runtime, or process) accumulates hk_artifact_t records
// into as engines commit mutations. The public read path never sees the
// ledger directly: callers get an immutable hk_artifact_snapshot_t (spec
// section 7.5 -- a deep, independent copy taken at a point in time, so the
// ledger growing afterwards cannot mutate a snapshot already handed out).
//
// This header is the WRITE side plus the snapshot bridge. The public READ
// side (hk_artifact_snapshot_count/copy_at/release) is declared in
// HookKitArtifacts.h and implemented in HKArtifactLedger.c against the
// snapshot type defined there.
//
// Not public API: no caller outside src/core/*.c touches the ledger.
//
// Append and snapshot copy hk_artifact_t values plus owned copies of every
// pointer-bearing view (image.path, string views, and inline byte views).
// Returned views remain valid until their snapshot is released.

#ifndef HK_CORE_ARTIFACT_LEDGER_H
#define HK_CORE_ARTIFACT_LEDGER_H

#include <stdbool.h>
#include <stddef.h>

#include "../../include/HookKit/HookKitArtifacts.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct hk_artifact_ledger hk_artifact_ledger_t;

static inline hk_mutation_state_t hk_mutation_normalize(
    hk_mutation_state_t mutation) {
    return mutation == HK_MUTATION_COMPLETE || mutation == HK_MUTATION_PARTIAL
        ? mutation : HK_MUTATION_UNKNOWN;
}

static inline hk_artifact_state_t hk_artifact_state_for_mutation(
    hk_mutation_state_t mutation) {
    return mutation == HK_MUTATION_COMPLETE
        ? HK_ARTIFACT_COMMITTED : HK_ARTIFACT_PARTIALLY_APPLIED;
}

static inline bool hk_mapping_is_static(hk_mapping_kind_t kind) {
    return kind == HK_MAPPING_STATIC_HOOKKIT_SECTION;
}

static inline hk_artifact_kind_t hk_artifact_kind_for_mapping(
    hk_mapping_kind_t kind) {
    return hk_mapping_is_static(kind)
        ? HK_ARTIFACT_STATIC_CONTINUATION : HK_ARTIFACT_TRAMPOLINE;
}

static inline hk_effects_t hk_effect_for_mapping_kind(hk_mapping_kind_t kind) {
    return hk_mapping_is_static(kind)
        ? HK_EFFECT_STATIC_CONTINUATION_USE : HK_EFFECT_EXECUTABLE_ALLOCATION;
}

// The recorder an engine's commit_one writes artifacts into. The engine
// fills only the MECHANISM facts it actually knows -- kind, effects,
// engine_id/mechanism_id, address/size/bytes, the mechanism-specific
// pointers, protection, reversibility. It has no access to the CONTEXTUAL
// identity of the operation (it only receives an hk_hook_spec_t, not the
// plan/hook/runtime), so hk_artifact_sink_record stamps those centrally: a
// fresh artifact_id plus the plan_id/request_id/runtime_owner_id the commit
// path holds. This split is exactly why the sink exists rather than handing
// the engine the raw ledger -- an engine must not (and cannot) forge those
// IDs itself. plan_id/runtime_owner_id are fixed for a commit; request_id
// is updated by the commit loop before each engine call.
typedef struct {
    hk_artifact_ledger_t *ledger;
    hk_id_t plan_id;
    hk_id_t runtime_owner_id;
    hk_id_t request_id;
    // Engine identity comes from the matched descriptor, so an engine that
    // shares a mechanism across two vtables cannot record the wrong one.
    const char *engine_id;

    // Original publication is distinct from the artifact channel. Engines
    // publish to the replacement's cell before activation, not just to the
    // commit result. Only the legacy facade supplies a caller-owned cell.
    void *published_original;
    void **original_slot;
    void **legacy_original;

    // Optional continuation description produced by engines that preserve an
    // executable predecessor. The core copies it into the per-hook result;
    // engines that do not provide one leave has_continuation false.
    bool has_continuation;
    hk_continuation_info_t continuation;

    // Chain coordination supplied by the core. A chain-capable engine must
    // compare its prepared predecessor with this value before its first
    // write, then publish that predecessor through `published_original`.
    // Non-chainable engines leave the requirement false; the ownership ledger
    // still records them so a later same-target request can report a real
    // mechanism conflict instead of guessing.
    bool require_predecessor_match;
    void *required_predecessor;

    // A real mutation whose artifact could not be recorded is not safely
    // classifiable as complete; the core upgrades that commit to UNKNOWN.
    bool record_failed;

    // OR of effects observed while recording this hook's artifacts. This is
    // reporting state only; a failed record still marks record_failed, while
    // the effect remains observed so the result cannot under-report a write.
    hk_effects_t observed_effects;
} hk_artifact_sink_t;

static inline void hk_artifact_sink_publish_original(hk_artifact_sink_t *sink,
                                                      void *original) {
    if (!sink) {
        return;
    }
    sink->published_original = original;
    if (sink->original_slot) {
        __atomic_store_n(sink->original_slot, original, __ATOMIC_RELEASE);
    }
    if (sink->legacy_original) {
        __atomic_store_n(sink->legacy_original, original, __ATOMIC_RELEASE);
    }
}

// Stamps the contextual identity onto a copy of *artifact (overwriting any
// the engine left set -- the sink is authoritative for it) and
// appends it to the sink's ledger. Returns false on a NULL argument or when
// the ledger cannot own the record. A false return means "not recorded", never "the
// mutation did not happen". The commit path observes sink->record_failed
// and upgrades an otherwise-complete mutation to UNKNOWN.
bool hk_artifact_sink_record(hk_artifact_sink_t *sink, const hk_artifact_t *artifact);

// Creates an empty ledger. NULL on OOM.
hk_artifact_ledger_t *hk_artifact_ledger_create(void);

// Drops the caller's reference. The records live on while a history that the
// ledger was published to still holds one.
void hk_artifact_ledger_destroy(hk_artifact_ledger_t *ledger);

// Appends one artifact (copied by value -- see the ownership note above).
// Returns false when the ledger cannot own the record; a false return means
// "the ledger could not record this artifact", never "the artifact/mutation did not happen" --
// the caller (the commit path) must treat an untracked-but-real mutation as
// exactly the kind of not-fully-known state HK_MUTATION_UNKNOWN describes,
// not silently drop it.
bool hk_artifact_ledger_append(hk_artifact_ledger_t *ledger,
                               const hk_artifact_t *artifact);

size_t hk_artifact_ledger_count(const hk_artifact_ledger_t *ledger);

// Marks the artifacts emitted by one verified commit. The range is bounded
// by the caller's pre/post counts, so no artifact from another hook can be
// promoted accidentally. No allocation occurs; false means invalid input.
bool hk_artifact_ledger_mark_verified(hk_artifact_ledger_t *ledger,
                                      size_t start,
                                      size_t count);

// Marks a committed range as compensated after the engine restored the
// affected targets. Like verification, this is an in-place state transition
// on the mutable commit ledger; snapshots retain the state captured at copy.
bool hk_artifact_ledger_mark_compensated(hk_artifact_ledger_t *ledger,
                                         size_t start,
                                         size_t count);

// One runtime's published ledgers, oldest first.
typedef struct {
    hk_artifact_ledger_t *first;
    hk_artifact_ledger_t *last;
} hk_artifact_history_t;

// Adds a finished ledger to the runtime's history and to the process history,
// which lives until process exit. Both share the ledger instead of copying it,
// so this cannot fail: it runs after the mutation the records describe.
// Publish a ledger once, and do not change it afterwards.
void hk_artifact_ledger_publish(hk_artifact_ledger_t *ledger,
                                hk_artifact_history_t *runtime_history);

// Releases a runtime's history. The process history is unaffected.
void hk_artifact_history_clear(hk_artifact_history_t *runtime_history);

hk_status_t hk_artifact_history_snapshot(const hk_artifact_history_t *runtime_history,
                                         hk_artifact_snapshot_t **out_snapshot);
hk_status_t hk_artifact_process_snapshot(hk_artifact_snapshot_t **out_snapshot);

// Deep-copies the ledger's current contents into a fresh immutable
// snapshot (spec section 7.5). The snapshot is independent of the ledger:
// later appends do not change it. Out-param set to a new snapshot the
// caller must release with hk_artifact_snapshot_release. A NULL or empty
// ledger yields a valid snapshot of count 0, not an error. Returns
// HK_STATUS_OUT_OF_MEMORY (out untouched) if the copy cannot be allocated.
hk_status_t hk_artifact_snapshot_from_ledger(const hk_artifact_ledger_t *ledger,
                                             hk_artifact_snapshot_t **out_snapshot);

#ifdef __cplusplus
}
#endif

#endif // HK_CORE_ARTIFACT_LEDGER_H
