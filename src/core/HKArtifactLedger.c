// Artifact ledger + the immutable snapshot it produces. See
// HKArtifactLedger.h for the write side and the ownership-honesty note; the
// snapshot read side (count/copy_at/release) is declared publicly in
// HookKitArtifacts.h and defined here against the snapshot type below.

#include "HKArtifactLedger.h"

#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include "HKIDs.h"

typedef struct {
    hk_artifact_t value;
    char *payload;
} hk_owned_artifact_t;

// Mutable, append-only. Grows geometrically -- the same array-doubling the
// plan's hook array uses (HKPlan.c). Every borrowed view is copied beside the
// value so snapshots do not depend on an engine's temporary storage.
//
// `next` links the ledger into the histories it was published to. The links
// live here so publishing needs no allocation.
enum { IN_RUNTIME, IN_PROCESS, HISTORY_KINDS };

struct hk_artifact_ledger {
    hk_owned_artifact_t *items;
    size_t count;
    size_t capacity;
    unsigned references;
    struct hk_artifact_ledger *next[HISTORY_KINDS];
};

// Immutable: fixed-size array captured at snapshot time. No capacity field
// because it never grows.
struct hk_artifact_snapshot {
    hk_owned_artifact_t *items;
    size_t count;
};

static void owned_release(hk_owned_artifact_t *item) {
    if (!item) {
        return;
    }
    free(item->payload);
    memset(item, 0, sizeof(*item));
}

static bool owned_copy(const hk_artifact_t *source, hk_owned_artifact_t *out) {
    memset(out, 0, sizeof(*out));
    out->value = *source;
    hk_string_view_t path = {
        .data = source->image.path,
        .length = source->image.path ? strlen(source->image.path) : 0,
    };
    hk_string_view_t *strings[] = {
        &out->value.engine_id, &out->value.mechanism_id, &path,
    };
    hk_byte_storage_t *bytes[] = {
        &out->value.original_bytes, &out->value.expected_bytes,
        &out->value.expected_mask, &out->value.current_bytes,
    };
    size_t sizes[4] = {0};
    size_t total = 0;
    for (size_t i = 0; i < 3; i++) {
        if (!strings[i]->data) {
            if (strings[i]->length != 0) {
                return false;
            }
            continue;
        }
        if (strings[i]->length == SIZE_MAX ||
            strings[i]->length + 1 > SIZE_MAX - total) {
            return false;
        }
        total += strings[i]->length + 1;
    }
    for (size_t i = 0; i < 4; i++) {
        if (bytes[i]->representation != HK_BYTE_STORAGE_INLINE &&
            bytes[i]->representation != HK_BYTE_STORAGE_INLINE_AND_HASH) {
            continue;
        }
        sizes[i] = bytes[i]->inline_bytes.size;
        if (sizes[i] == 0) {
            bytes[i]->inline_bytes.data = NULL;
        }
        if ((sizes[i] && !bytes[i]->inline_bytes.data) ||
            sizes[i] > SIZE_MAX - total) {
            return false;
        }
        total += sizes[i];
    }
    if (total == 0) {
        return true;
    }
    // Only character/byte views live here, so no alignment padding is needed.
    // Each ledger/snapshot still owns an independent deep copy.
    out->payload = malloc(total);
    if (!out->payload) {
        return false;
    }
    char *cursor = out->payload;
    for (size_t i = 0; i < 3; i++) {
        if (!strings[i]->data) {
            continue;
        }
        memcpy(cursor, strings[i]->data, strings[i]->length);
        cursor[strings[i]->length] = '\0';
        strings[i]->data = cursor;
        cursor += strings[i]->length + 1;
    }
    out->value.image.path = path.data;
    for (size_t i = 0; i < 4; i++) {
        if (sizes[i] == 0) {
            continue;
        }
        memcpy(cursor, bytes[i]->inline_bytes.data, sizes[i]);
        bytes[i]->inline_bytes.data = (const uint8_t *)cursor;
        cursor += sizes[i];
    }
    return true;
}

static bool ensure_capacity(hk_artifact_ledger_t *ledger, size_t needed) {
    if (needed <= ledger->capacity) {
        return true;
    }
    size_t capacity = ledger->capacity == 0 ? 4 : ledger->capacity;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    hk_owned_artifact_t *grown = (hk_owned_artifact_t *)realloc(
        ledger->items, capacity * sizeof(*grown));
    if (!grown) {
        return false;
    }
    ledger->items = grown;
    ledger->capacity = capacity;
    return true;
}

static hk_artifact_history_t g_process_history;
static pthread_mutex_t g_process_history_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_process_cleanup_registered;

static void history_append(hk_artifact_history_t *history, int kind,
                           hk_artifact_ledger_t *ledger) {
    __atomic_fetch_add(&ledger->references, 1, __ATOMIC_RELAXED);
    if (history->last) {
        history->last->next[kind] = ledger;
    } else {
        history->first = ledger;
    }
    history->last = ledger;
}

static void history_clear(hk_artifact_history_t *history, int kind) {
    hk_artifact_ledger_t *ledger = history->first;
    memset(history, 0, sizeof(*history));
    while (ledger) {
        hk_artifact_ledger_t *next = ledger->next[kind];
        hk_artifact_ledger_destroy(ledger);
        ledger = next;
    }
}

static void hk_artifact_process_cleanup(void) {
    pthread_mutex_lock(&g_process_history_lock);
    history_clear(&g_process_history, IN_PROCESS);
    pthread_mutex_unlock(&g_process_history_lock);
}

hk_artifact_ledger_t *hk_artifact_ledger_create(void) {
    hk_artifact_ledger_t *ledger = calloc(1, sizeof(*ledger));
    if (ledger) {
        ledger->references = 1;
    }
    return ledger;
}

void hk_artifact_ledger_destroy(hk_artifact_ledger_t *ledger) {
    if (!ledger ||
        __atomic_sub_fetch(&ledger->references, 1, __ATOMIC_ACQ_REL) != 0) {
        return;
    }
    for (size_t i = 0; i < ledger->count; i++) {
        owned_release(&ledger->items[i]);
    }
    free(ledger->items);
    free(ledger);
}

bool hk_artifact_ledger_append(hk_artifact_ledger_t *ledger,
                               const hk_artifact_t *artifact) {
    if (!ledger || !artifact) {
        return false;
    }
    hk_owned_artifact_t owned;
    if (!owned_copy(artifact, &owned)) {
        return false;
    }
    if (!ensure_capacity(ledger, ledger->count + 1)) {
        owned_release(&owned);
        return false;
    }
    ledger->items[ledger->count] = owned;
    ledger->count++;
    return true;
}

size_t hk_artifact_ledger_count(const hk_artifact_ledger_t *ledger) {
    return ledger ? ledger->count : 0;
}

bool hk_artifact_ledger_mark_verified(hk_artifact_ledger_t *ledger,
                                      size_t start,
                                      size_t count) {
    if (!ledger || start > ledger->count || count > ledger->count - start) {
        return false;
    }
    for (size_t i = start; i < start + count; i++) {
        ledger->items[i].value.state = HK_ARTIFACT_VERIFIED;
        ledger->items[i].value.verified = true;
    }
    return true;
}

bool hk_artifact_ledger_mark_compensated(hk_artifact_ledger_t *ledger,
                                         size_t start,
                                         size_t count) {
    if (!ledger || start > ledger->count || count > ledger->count - start) {
        return false;
    }
    for (size_t i = start; i < start + count; i++) {
        ledger->items[i].value.state = HK_ARTIFACT_COMPENSATED;
        ledger->items[i].value.verified = false;
    }
    return true;
}

void hk_artifact_ledger_publish(hk_artifact_ledger_t *ledger,
                                hk_artifact_history_t *runtime_history) {
    if (hk_artifact_ledger_count(ledger) == 0) {
        return;
    }
    history_append(runtime_history, IN_RUNTIME, ledger);
    pthread_mutex_lock(&g_process_history_lock);
    if (!g_process_cleanup_registered) {
        (void)atexit(hk_artifact_process_cleanup);
        g_process_cleanup_registered = true;
    }
    history_append(&g_process_history, IN_PROCESS, ledger);
    pthread_mutex_unlock(&g_process_history_lock);
}

void hk_artifact_history_clear(hk_artifact_history_t *runtime_history) {
    history_clear(runtime_history, IN_RUNTIME);
}

bool hk_artifact_sink_record(hk_artifact_sink_t *sink, const hk_artifact_t *artifact) {
    if (!sink || !artifact || !sink->ledger) {
        if (sink) {
            sink->record_failed = true;
        }
        return false;
    }
    sink->observed_effects |= artifact->effects;
    // Copy the engine's mechanism facts, then overwrite the contextual
    // identity -- the sink is authoritative for it. artifact_id is freshly
    // generated per record; two artifacts from one commit get distinct ids.
    hk_artifact_t stamped = *artifact;
    stamped.artifact_id = hk_id_generate();
    stamped.plan_id = sink->plan_id;
    stamped.request_id = sink->request_id;
    stamped.runtime_owner_id = sink->runtime_owner_id;
    if (sink->engine_id) {
        stamped.engine_id.data = sink->engine_id;
        stamped.engine_id.length = strlen(sink->engine_id);
    } else {
        stamped.engine_id.data = NULL;
        stamped.engine_id.length = 0;
    }
    bool ok = hk_artifact_ledger_append(sink->ledger, &stamped);
    if (!ok) {
        sink->record_failed = true;
    }
    return ok;
}

// Copies `first` and, for a history, every ledger linked after it. HISTORY_KINDS
// means `first` alone.
static hk_status_t snapshot_build(const hk_artifact_ledger_t *first, int kind,
                                  hk_artifact_snapshot_t **out_snapshot) {
    if (!out_snapshot) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_snapshot = NULL;

    hk_artifact_snapshot_t *snapshot =
        (hk_artifact_snapshot_t *)calloc(1, sizeof(hk_artifact_snapshot_t));
    if (!snapshot) {
        return HK_STATUS_OUT_OF_MEMORY;
    }

    const bool linked = kind != HISTORY_KINDS;
    size_t count = 0;
    for (const hk_artifact_ledger_t *ledger = first; ledger;
         ledger = linked ? ledger->next[kind] : NULL) {
        count += ledger->count;
    }
    if (count > 0) {
        snapshot->items = (hk_owned_artifact_t *)calloc(count, sizeof(*snapshot->items));
        if (!snapshot->items) {
            free(snapshot);
            return HK_STATUS_OUT_OF_MEMORY;
        }
    }
    for (const hk_artifact_ledger_t *ledger = first; ledger;
         ledger = linked ? ledger->next[kind] : NULL) {
        for (size_t i = 0; i < ledger->count; i++) {
            if (!owned_copy(&ledger->items[i].value,
                            &snapshot->items[snapshot->count])) {
                hk_artifact_snapshot_release(snapshot);
                return HK_STATUS_OUT_OF_MEMORY;
            }
            snapshot->count++;
        }
    }
    *out_snapshot = snapshot;
    return HK_STATUS_OK;
}

hk_status_t hk_artifact_snapshot_from_ledger(const hk_artifact_ledger_t *ledger,
                                             hk_artifact_snapshot_t **out_snapshot) {
    return snapshot_build(ledger, HISTORY_KINDS, out_snapshot);
}

hk_status_t hk_artifact_history_snapshot(const hk_artifact_history_t *runtime_history,
                                         hk_artifact_snapshot_t **out_snapshot) {
    return snapshot_build(runtime_history->first, IN_RUNTIME, out_snapshot);
}

hk_status_t hk_artifact_process_snapshot(hk_artifact_snapshot_t **out_snapshot) {
    pthread_mutex_lock(&g_process_history_lock);
    hk_status_t status =
        snapshot_build(g_process_history.first, IN_PROCESS, out_snapshot);
    pthread_mutex_unlock(&g_process_history_lock);
    return status;
}

// --- public read side (declared in HookKitArtifacts.h) ---

size_t hk_artifact_snapshot_count(const hk_artifact_snapshot_t *snapshot) {
    return snapshot ? snapshot->count : 0;
}

hk_status_t hk_artifact_snapshot_copy_at(const hk_artifact_snapshot_t *snapshot,
                                         size_t index,
                                         hk_artifact_t *out_artifact) {
    if (!snapshot || !out_artifact) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    if (index >= snapshot->count) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    // Straight value copy. There is exactly one ABI version (3.0) today, so
    // no struct_size-aware partial copy is needed; when a later ABI adds
    // fields, this is where a size-clamped copy would go (the snapshot item
    // already carries its own struct_size/struct_version from append time).
    *out_artifact = snapshot->items[index].value;
    return HK_STATUS_OK;
}

void hk_artifact_snapshot_release(hk_artifact_snapshot_t *snapshot) {
    if (!snapshot) {
        return;
    }
    for (size_t i = 0; i < snapshot->count; i++) {
        owned_release(&snapshot->items[i]);
    }
    free(snapshot->items);
    free(snapshot);
}

hk_status_t hk_copy_process_artifacts(hk_artifact_snapshot_t **out_snapshot) {
    if (out_snapshot) {
        *out_snapshot = NULL;
    }
    return hk_artifact_process_snapshot(out_snapshot);
}
