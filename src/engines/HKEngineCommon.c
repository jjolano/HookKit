#include "HKEngineCommon.h"

hk_prepare_result_t hk_engine_refuse(hk_prepare_diag_t *diag, int64_t code,
                                     const char *message) {
    diag->error_code = code;
    diag->error_message = message;
    return HK_PREPARE_FAILED;
}

bool hk_engine_in_scope(hk_image_scope_status_t scope, hk_prepare_diag_t *diag) {
    if (scope == HK_IMAGE_SCOPE_OK || scope == HK_IMAGE_SCOPE_NO_CATALOG) {
        return true;
    }
    (void)hk_engine_refuse(diag, HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)scope,
                           hk_image_scope_describe(scope));
    return false;
}

bool hk_engine_check_address_target(const hk_image_catalog_t *catalog,
                                    const hk_address_target_t *target,
                                    uintptr_t entry, hk_prepare_diag_t *diag) {
    return hk_engine_in_scope(
        hk_image_scope_check(catalog, &target->expected_image,
                             target->expected_uuid_present ? target->expected_uuid
                                                           : NULL,
                             entry),
        diag);
}

hk_prepare_result_t hk_engine_refuse_non_atomic(hk_prepare_diag_t *diag) {
    return hk_engine_refuse(
        diag, HK_ENGINE_DIAG_NON_ATOMIC_PATCH,
        "entry patch would not be a single aligned store; a thread could enter the function part-patched");
}

void hk_engine_record_entry_patch(hk_artifact_sink_t *sink, uintptr_t address,
                                  const uint8_t *original, size_t size,
                                  void *replacement, void *original_pointer,
                                  hk_mutation_state_t mutation) {
    hk_artifact_t artifact = hk_artifact_make(
        HK_ARTIFACT_TARGET_TEXT_PATCH, HK_EFFECT_TARGET_TEXT_MUTATION, mutation, true);
    artifact.address = address;
    artifact.replacement_pointer = replacement;
    artifact.original_pointer = original_pointer;
    hk_artifact_set_original_bytes(&artifact, original, size);
    (void)hk_artifact_sink_record(sink, &artifact);
}
