#include "HKArtifactLedger.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    hk_artifact_t value;
    char *payload;
} hk_owned_artifact_t;

// The history links live in the ledger so that publishing allocates nothing.
enum { IN_RUNTIME, IN_PROCESS, HISTORY_KINDS };

struct hk_artifact_ledger {
    hk_owned_artifact_t *items;
    size_t count;
    size_t capacity;
    unsigned references;
    struct hk_artifact_ledger *next[HISTORY_KINDS];
};

struct hk_artifact_snapshot {
    hk_owned_artifact_t *items;
    size_t count;
};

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
        free(ledger->items[i].payload);
    }
    free(ledger->items);
    free(ledger);
}

bool hk_artifact_ledger_append(hk_artifact_ledger_t *ledger,
                               const hk_artifact_t *artifact) {
    hk_owned_artifact_t owned;
    if (!owned_copy(artifact, &owned)) {
        return false;
    }
    if (ledger->count == ledger->capacity) {
        const size_t capacity = ledger->capacity ? ledger->capacity * 2 : 4;
        hk_owned_artifact_t *grown =
            realloc(ledger->items, capacity * sizeof(*grown));
        if (!grown) {
            free(owned.payload);
            return false;
        }
        ledger->items = grown;
        ledger->capacity = capacity;
    }
    ledger->items[ledger->count++] = owned;
    return true;
}

size_t hk_artifact_ledger_count(const hk_artifact_ledger_t *ledger) {
    return ledger->count;
}

void hk_artifact_ledger_mark_verified(hk_artifact_ledger_t *ledger, size_t start) {
    for (size_t i = start; i < ledger->count; i++) {
        ledger->items[i].value.state = HK_ARTIFACT_VERIFIED;
        ledger->items[i].value.verified = true;
    }
}

void hk_artifact_ledger_publish(hk_artifact_ledger_t *ledger,
                                hk_artifact_history_t *runtime_history) {
    if (ledger->count == 0) {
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

// Copies `first` and, when `linked`, every ledger after it in history `kind`.
static hk_status_t snapshot_build(const hk_artifact_ledger_t *first, bool linked,
                                  int kind, hk_artifact_snapshot_t **out_snapshot) {
    hk_artifact_snapshot_t *snapshot = calloc(1, sizeof(*snapshot));
    if (!snapshot) {
        return HK_STATUS_OUT_OF_MEMORY;
    }
    size_t count = 0;
    for (const hk_artifact_ledger_t *ledger = first; ledger;
         ledger = linked ? ledger->next[kind] : NULL) {
        count += ledger->count;
    }
    if (count > 0) {
        snapshot->items = calloc(count, sizeof(*snapshot->items));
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
    return snapshot_build(ledger, false, 0, out_snapshot);
}

hk_status_t hk_artifact_history_snapshot(const hk_artifact_history_t *runtime_history,
                                         hk_artifact_snapshot_t **out_snapshot) {
    return snapshot_build(runtime_history->first, true, IN_RUNTIME, out_snapshot);
}

hk_status_t hk_copy_process_artifacts(hk_artifact_snapshot_t **out_snapshot) {
    if (!out_snapshot) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_snapshot = NULL;
    pthread_mutex_lock(&g_process_history_lock);
    hk_status_t status =
        snapshot_build(g_process_history.first, true, IN_PROCESS, out_snapshot);
    pthread_mutex_unlock(&g_process_history_lock);
    return status;
}

size_t hk_artifact_snapshot_count(const hk_artifact_snapshot_t *snapshot) {
    return snapshot ? snapshot->count : 0;
}

hk_status_t hk_artifact_snapshot_copy_at(const hk_artifact_snapshot_t *snapshot,
                                         size_t index,
                                         hk_artifact_t *out_artifact) {
    if (!snapshot || !out_artifact || index >= snapshot->count) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_artifact = snapshot->items[index].value;
    return HK_STATUS_OK;
}

void hk_artifact_snapshot_release(hk_artifact_snapshot_t *snapshot) {
    if (!snapshot) {
        return;
    }
    for (size_t i = 0; i < snapshot->count; i++) {
        free(snapshot->items[i].payload);
    }
    free(snapshot->items);
    free(snapshot);
}
