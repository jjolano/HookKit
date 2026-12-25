// The Mach-O images loaded in this process, which image selectors are matched
// against.

#ifndef HK_CORE_IMAGE_CATALOG_H
#define HK_CORE_IMAGE_CATALOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitTargets.h"

// How deep selectors may nest, so that one containing itself is refused.
#define HK_MAX_IMAGE_SELECTOR_DEPTH 32u

typedef struct {
    // Owned by the catalog until the image is dropped.
    const char *path;
    bool uuid_present;
    uint8_t uuid[16];
    const void *header;
    uintptr_t slide;
    bool is_main_executable;
} hk_image_entry_t;

typedef struct hk_image_catalog hk_image_catalog_t;

hk_image_catalog_t *hk_image_catalog_create(void);
void hk_image_catalog_destroy(hk_image_catalog_t *catalog);

// 0 for a NULL catalog. An empty one means the images are not known, not that
// there are none.
size_t hk_image_catalog_count(const hk_image_catalog_t *catalog);

// Changes whenever the set of images does.
uint64_t hk_image_catalog_generation(const hk_image_catalog_t *catalog);

// Visits every matching image once, in catalog order, until `visit` returns
// false.
typedef bool (*hk_image_visit_fn)(void *ctx, const hk_image_entry_t *entry);
void hk_image_catalog_match(const hk_image_catalog_t *catalog,
                            const hk_image_selector_t *selector,
                            hk_image_visit_fn visit, void *ctx);

// Makes the catalog hold exactly `live`. Images already in it keep their order
// and path storage; new ones follow, with their paths copied. An image at a
// header address that another one used is new. False means out of memory, with
// the catalog unchanged. `out_added` is optional.
bool hk_image_catalog_reconcile(hk_image_catalog_t *catalog,
                                const hk_image_entry_t *live, size_t live_count,
                                size_t *out_added);

// Reconciles with dyld's list of images. The caller keeps images from loading
// or unloading and the catalog from being used meanwhile. False means that an
// image was left out because it could not be read, or out of memory. Always
// false without dyld.
bool hk_image_catalog_populate_from_dyld(hk_image_catalog_t *catalog,
                                         size_t *out_added);

#endif // HK_CORE_IMAGE_CATALOG_H
