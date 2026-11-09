// Shared image-scope policy for engine adapters. NO_CATALOG is a skip, not a
// refusal; every adapter must make that decision the same way.

#ifndef HK_ENGINES_ENGINE_SCOPE_H
#define HK_ENGINES_ENGINE_SCOPE_H

#include "../core/HKEngineInternal.h"
#include "../core/HKImageScope.h"

#define HK_ENGINE_DIAG_IMAGE_SCOPE_BASE 100
#define HK_ENGINE_DIAG_NON_ATOMIC_PATCH 200

static inline bool hk_engine_check_address_scope(
    const hk_image_catalog_t *catalog,
    const hk_image_selector_t *selector,
    bool expect_uuid,
    const uint8_t expected_uuid[16],
    uintptr_t address,
    hk_prepare_diag_t *diag) {
    hk_image_scope_status_t scope = hk_image_scope_check(
        catalog, selector, expect_uuid, expected_uuid, address);
    if (scope == HK_IMAGE_SCOPE_OK || scope == HK_IMAGE_SCOPE_NO_CATALOG) {
        return true;
    }
    diag->error_code = HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)scope;
    diag->error_message = hk_image_scope_describe(scope);
    return false;
}

static inline bool hk_engine_check_header_scope(
    const hk_image_catalog_t *catalog,
    const hk_image_selector_t *selector,
    bool expect_uuid,
    const uint8_t expected_uuid[16],
    const void *header,
    hk_prepare_diag_t *diag) {
    hk_image_scope_status_t scope = hk_image_scope_check_header(
        catalog, selector, expect_uuid, expected_uuid, header);
    if (scope == HK_IMAGE_SCOPE_OK || scope == HK_IMAGE_SCOPE_NO_CATALOG) {
        return true;
    }
    diag->error_code = HK_ENGINE_DIAG_IMAGE_SCOPE_BASE + (int64_t)scope;
    diag->error_message = hk_image_scope_describe(scope);
    return false;
}

#endif // HK_ENGINES_ENGINE_SCOPE_H
