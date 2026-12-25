#include "HKImageScope.h"

#include <string.h>

#include "../resolvers/HKMachO.h"

typedef struct {
    const uint8_t *expected_uuid;
    uintptr_t address;
    // The furthest any matching image got.
    hk_image_scope_status_t status;
} scope_check_t;

static hk_image_scope_status_t check_entry(const scope_check_t *check,
                                           const hk_image_entry_t *entry) {
    if (check->expected_uuid &&
        (!entry->uuid_present ||
         memcmp(entry->uuid, check->expected_uuid, sizeof(entry->uuid)) != 0)) {
        return HK_IMAGE_SCOPE_UUID_MISMATCH;
    }
    hk_macho_loaded_image_t image;
    if (hk_macho_describe_loaded_image(entry->header, entry->slide, &image) !=
            HK_MACHO_OK || !image.mapped) {
        return HK_IMAGE_SCOPE_UNREADABLE_IMAGE;
    }
    return check->address >= image.start && check->address < image.end
        ? HK_IMAGE_SCOPE_OK : HK_IMAGE_SCOPE_ADDRESS_OUTSIDE;
}

static bool visit_entry(void *opaque, const hk_image_entry_t *entry) {
    scope_check_t *check = opaque;
    const hk_image_scope_status_t status = check_entry(check, entry);
    if (status == HK_IMAGE_SCOPE_OK || status > check->status) {
        check->status = status;
    }
    return status != HK_IMAGE_SCOPE_OK;
}

hk_image_scope_status_t hk_image_scope_check(const hk_image_catalog_t *catalog,
                                             const hk_image_selector_t *selector,
                                             const uint8_t expected_uuid[16],
                                             uintptr_t address) {
    if (hk_image_catalog_count(catalog) == 0) {
        return HK_IMAGE_SCOPE_NO_CATALOG;
    }
    scope_check_t check = {
        .expected_uuid = expected_uuid,
        .address = address,
        .status = HK_IMAGE_SCOPE_NO_MATCH,
    };
    hk_image_catalog_match(catalog, selector, visit_entry, &check);
    return check.status;
}

const char *hk_image_scope_describe(hk_image_scope_status_t status) {
    switch (status) {
        case HK_IMAGE_SCOPE_OK:
            return "address is inside the expected image";
        case HK_IMAGE_SCOPE_NO_CATALOG:
            return "image scope not checked: no image catalog is available";
        case HK_IMAGE_SCOPE_NO_MATCH:
            return "the image the request named is not loaded";
        case HK_IMAGE_SCOPE_UUID_MISMATCH:
            return "the image is loaded but is a different build than the request expected";
        case HK_IMAGE_SCOPE_ADDRESS_OUTSIDE:
            return "the address is not inside the image the request named";
        case HK_IMAGE_SCOPE_UNREADABLE_IMAGE:
            return "a matching image's header could not be parsed to bound it";
    }
    return "unknown image scope status";
}
