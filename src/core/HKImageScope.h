// Does an address lie in the image a request names, and is that the build it
// expects?

#ifndef HK_CORE_IMAGE_SCOPE_H
#define HK_CORE_IMAGE_SCOPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitTargets.h"
#include "HKImageCatalog.h"

// Each status past NO_CATALOG says how far the check got.
typedef enum {
    HK_IMAGE_SCOPE_OK = 0,
    // No populated catalog, so nothing was checked. Not a refusal.
    HK_IMAGE_SCOPE_NO_CATALOG,
    HK_IMAGE_SCOPE_NO_MATCH,
    HK_IMAGE_SCOPE_UUID_MISMATCH,
    HK_IMAGE_SCOPE_ADDRESS_OUTSIDE,
    HK_IMAGE_SCOPE_UNREADABLE_IMAGE,
} hk_image_scope_status_t;

// Accepts `address` if any image matching the selector contains it: one path can
// be loaded more than once. `expected_uuid` is optional.
hk_image_scope_status_t hk_image_scope_check(const hk_image_catalog_t *catalog,
                                             const hk_image_selector_t *selector,
                                             const uint8_t expected_uuid[16],
                                             uintptr_t address);

// Static text; never NULL.
const char *hk_image_scope_describe(hk_image_scope_status_t status);

#endif // HK_CORE_IMAGE_SCOPE_H
