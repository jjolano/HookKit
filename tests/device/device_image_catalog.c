#include "../../src/core/HKImageCatalog.h"

#include <stdio.h>

static bool count_image(void *ctx, const hk_image_entry_t *entry) {
    *(size_t *)ctx += entry->header && entry->path;
    return true;
}

int main(void) {
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    size_t usable = 0;
    size_t added = 1;
    bool pass = catalog && hk_image_catalog_populate_from_dyld(catalog, NULL);
    if (pass) {
        const size_t count = hk_image_catalog_count(catalog);
        const uint64_t generation = hk_image_catalog_generation(catalog);
        hk_image_catalog_match(catalog, &(hk_image_selector_t){ .kind = HK_IMAGE_ANY_LOADED },
                               count_image, &usable);
        pass = count != 0 && usable == count &&
               hk_image_catalog_populate_from_dyld(catalog, &added) && added == 0 &&
               hk_image_catalog_generation(catalog) == generation;
    }
    printf("HookKit image catalog: %s (%zu images)\n", pass ? "PASS" : "FAIL", usable);
    hk_image_catalog_destroy(catalog);
    return pass ? 0 : 1;
}
