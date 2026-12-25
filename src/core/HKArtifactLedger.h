// Append-only artifact records, the histories they are published to, and the
// immutable snapshots callers read. Every string and byte view is copied on
// append and again into each snapshot.

#ifndef HK_CORE_ARTIFACT_LEDGER_H
#define HK_CORE_ARTIFACT_LEDGER_H

#include <stdbool.h>
#include <stddef.h>

#include "../../include/HookKit/HookKitArtifacts.h"

typedef struct hk_artifact_ledger hk_artifact_ledger_t;

hk_artifact_ledger_t *hk_artifact_ledger_create(void);

// Drops the caller's reference; histories the ledger was published to keep it.
void hk_artifact_ledger_destroy(hk_artifact_ledger_t *ledger);

// False when the record could not be copied.
bool hk_artifact_ledger_append(hk_artifact_ledger_t *ledger,
                               const hk_artifact_t *artifact);

size_t hk_artifact_ledger_count(const hk_artifact_ledger_t *ledger);

// Marks every record from index `start` on.
void hk_artifact_ledger_mark_verified(hk_artifact_ledger_t *ledger, size_t start);

// One runtime's published ledgers, oldest first.
typedef struct {
    hk_artifact_ledger_t *first;
    hk_artifact_ledger_t *last;
} hk_artifact_history_t;

// Shares a finished ledger with the runtime's history and with the process
// history, which lives until exit. Cannot fail: it runs after the mutation the
// records describe. Publish a ledger once, and do not change it afterwards.
void hk_artifact_ledger_publish(hk_artifact_ledger_t *ledger,
                                hk_artifact_history_t *runtime_history);

void hk_artifact_history_clear(hk_artifact_history_t *runtime_history);

hk_status_t hk_artifact_history_snapshot(const hk_artifact_history_t *runtime_history,
                                         hk_artifact_snapshot_t **out_snapshot);

hk_status_t hk_artifact_snapshot_from_ledger(const hk_artifact_ledger_t *ledger,
                                             hk_artifact_snapshot_t **out_snapshot);

#endif // HK_CORE_ARTIFACT_LEDGER_H
