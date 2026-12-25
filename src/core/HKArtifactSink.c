#include "HKArtifactSink.h"

#include "HKArtifactLedger.h"
#include "HKIDs.h"

bool hk_artifact_sink_record(hk_artifact_sink_t *sink, const hk_artifact_t *artifact) {
    if (!sink) {
        return false;
    }
    sink->observed_effects |= artifact->effects;
    hk_artifact_t stamped = *artifact;
    stamped.artifact_id = hk_id_generate();
    stamped.plan_id = sink->plan_id;
    stamped.request_id = sink->request_id;
    stamped.runtime_owner_id = sink->runtime_owner_id;
    stamped.engine_id = hk_string_view(sink->engine_id);
    if (!sink->ledger || !hk_artifact_ledger_append(sink->ledger, &stamped)) {
        sink->record_failed = true;
        return false;
    }
    return true;
}

hk_artifact_t hk_artifact_make(hk_artifact_kind_t kind, hk_effects_t effects,
                               hk_mutation_state_t mutation, bool reversible) {
    hk_artifact_t artifact = {
        .struct_size = sizeof(artifact),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = kind,
        .state = mutation == HK_MUTATION_COMPLETE
            ? HK_ARTIFACT_COMMITTED : HK_ARTIFACT_PARTIALLY_APPLIED,
        .effects = effects,
        .mechanically_reversible = reversible,
        .safe_to_reverse_after_activation =
            reversible && mutation == HK_MUTATION_COMPLETE,
    };
    return artifact;
}

void hk_artifact_set_original_bytes(hk_artifact_t *artifact,
                                    const uint8_t *bytes, size_t size) {
    artifact->size = size;
    artifact->original_bytes.representation = HK_BYTE_STORAGE_INLINE;
    artifact->original_bytes.inline_bytes.data = bytes;
    artifact->original_bytes.inline_bytes.size = size;
    artifact->original_bytes.length = size;
}
