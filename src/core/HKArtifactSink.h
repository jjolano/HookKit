// What an engine writes to while it commits: the original it displaced, the
// artifacts it created, and the continuation it built. The core owns the sink
// and stamps every identity field.

#ifndef HK_CORE_ARTIFACT_SINK_H
#define HK_CORE_ARTIFACT_SINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitArtifacts.h"

struct hk_artifact_ledger;

// The replacement already installed on a target through HookKit, if any. An
// engine that installs on top of it must displace exactly this pointer.
typedef struct {
    bool required;
    void *head;
} hk_predecessor_t;

typedef struct {
    struct hk_artifact_ledger *ledger;
    hk_id_t plan_id;
    hk_id_t runtime_owner_id;
    hk_id_t request_id;
    const char *engine_id;

    hk_predecessor_t predecessor;

    // The cell the replacement calls its original through; NULL when the
    // request wants none.
    void **original_cell;
    void *published_original;

    // Starts as the description made at preparation.
    hk_continuation_info_t continuation;

    bool record_failed;
    hk_effects_t observed_effects;
} hk_artifact_sink_t;

// Must run before the replacement becomes reachable.
static inline void hk_artifact_sink_publish_original(hk_artifact_sink_t *sink,
                                                     void *original) {
    if (!sink) {
        return;
    }
    sink->published_original = original;
    if (sink->original_cell) {
        __atomic_store_n(sink->original_cell, original, __ATOMIC_RELEASE);
    }
}

// Appends a copy of *artifact with fresh identity. False means the record was
// lost, not that the mutation did not happen; the core then reports UNKNOWN.
// A NULL sink records nothing.
bool hk_artifact_sink_record(hk_artifact_sink_t *sink, const hk_artifact_t *artifact);

// Starts a record. `reversible` means the engine holds everything needed to put
// the previous state back.
hk_artifact_t hk_artifact_make(hk_artifact_kind_t kind, hk_effects_t effects,
                               hk_mutation_state_t mutation, bool reversible);

// Attaches the bytes a mutation replaced. Borrowed until the record call.
void hk_artifact_set_original_bytes(hk_artifact_t *artifact,
                                    const uint8_t *bytes, size_t size);

// Writers that do not report COMPLETE or PARTIAL cannot be trusted further.
static inline hk_mutation_state_t hk_mutation_normalize(
    hk_mutation_state_t mutation) {
    return mutation == HK_MUTATION_COMPLETE || mutation == HK_MUTATION_PARTIAL
        ? mutation : HK_MUTATION_UNKNOWN;
}

static inline hk_string_view_t hk_string_view(const char *text) {
    hk_string_view_t view = { text, text ? __builtin_strlen(text) : 0 };
    return view;
}

#endif // HK_CORE_ARTIFACT_SINK_H
