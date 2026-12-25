// Image catalog implementation. Structure/selector matching is portable;
// the dyld population path is compiled only on Darwin.

#include "HKImageCatalog.h"

#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include "../resolvers/HKMachO.h"
#endif

struct hk_image_catalog {
    hk_image_entry_t *entries;   // path points into per-entry owned storage
    size_t count;
    size_t capacity;
    uint64_t generation;
};

hk_image_catalog_t *hk_image_catalog_create(void) {
    return (hk_image_catalog_t *)calloc(1, sizeof(hk_image_catalog_t));
}

void hk_image_catalog_destroy(hk_image_catalog_t *catalog) {
    if (!catalog) {
        return;
    }
    for (size_t i = 0; i < catalog->count; i++) {
        free((char *)catalog->entries[i].path);  // catalog-owned copy
    }
    free(catalog->entries);
    free(catalog);
}

static bool copy_path(const char *path, const char **out_owned) {
    *out_owned = NULL;
    if (!path) {
        return true;
    }
    size_t n = strlen(path) + 1;
    char *owned = (char *)malloc(n);
    if (!owned) {
        return false;
    }
    memcpy(owned, path, n);
    *out_owned = owned;
    return true;
}

bool hk_image_catalog_add_entry(hk_image_catalog_t *catalog,
                                const hk_image_entry_t *entry) {
    if (!catalog || !entry) {
        return false;
    }
    // Deep-copy the path first, so a mid-add OOM leaves the catalog unchanged.
    const char *owned_path;
    if (!copy_path(entry->path, &owned_path)) {
        return false;
    }

    if (catalog->count == catalog->capacity) {
        size_t new_capacity = catalog->capacity == 0 ? 8 : catalog->capacity * 2;
        hk_image_entry_t *grown = (hk_image_entry_t *)realloc(
            catalog->entries, new_capacity * sizeof(hk_image_entry_t));
        if (!grown) {
            free((char *)owned_path);
            return false;
        }
        catalog->entries = grown;
        catalog->capacity = new_capacity;
    }

    hk_image_entry_t *slot = &catalog->entries[catalog->count];
    *slot = *entry;
    slot->path = owned_path;
    catalog->count++;
    catalog->generation++;
    return true;
}

size_t hk_image_catalog_count(const hk_image_catalog_t *catalog) {
    return catalog ? catalog->count : 0;
}

uint64_t hk_image_catalog_generation(const hk_image_catalog_t *catalog) {
    return catalog ? catalog->generation : 0;
}

// Does a single entry satisfy a selector? Written as "test the entry" rather
// than "find entries for the kind" so that (a) each entry is naturally
// considered once -- the caller iterates entries in order, dedup for free --
// and (b) EXPLICIT_SET is just "matches any sub-selector", recursively.
static bool entry_matches_selector(const hk_image_entry_t *e,
                                   const hk_image_selector_t *sel) {
    switch (sel->kind) {
    case HK_IMAGE_ANY_LOADED:
        return true;
    case HK_IMAGE_MAIN_EXECUTABLE:
        return e->is_main_executable;
    case HK_IMAGE_EXACT_PATH:
        return e->path && sel->path && strcmp(e->path, sel->path) == 0;
    case HK_IMAGE_EXACT_UUID:
        return e->uuid_present && memcmp(e->uuid, sel->uuid, sizeof(e->uuid)) == 0;
    case HK_IMAGE_EXACT_HEADER:
        return e->header != NULL && e->header == sel->header;
    case HK_IMAGE_EXPLICIT_SET:
        for (size_t i = 0; i < sel->explicit_set_count; i++) {
            const hk_image_selector_t *sub = sel->explicit_set[i];
            if (sub && entry_matches_selector(e, sub)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

size_t hk_image_catalog_match(const hk_image_catalog_t *catalog,
                              const hk_image_selector_t *selector,
                              hk_image_visit_fn visit, void *ctx) {
    if (!catalog || !selector || !visit) {
        return 0;
    }
    size_t visited = 0;
    for (size_t i = 0; i < catalog->count; i++) {
        if (entry_matches_selector(&catalog->entries[i], selector)) {
            visited++;
            if (!visit(ctx, i, &catalog->entries[i])) {
                break;
            }
        }
    }
    return visited;
}

static bool same_image(const hk_image_entry_t *a, const hk_image_entry_t *b) {
    return a->header == b->header && a->slide == b->slide &&
           a->is_main_executable == b->is_main_executable &&
           a->uuid_present == b->uuid_present &&
           (!a->uuid_present || memcmp(a->uuid, b->uuid, sizeof(a->uuid)) == 0) &&
           ((!a->path && !b->path) ||
            (a->path && b->path && strcmp(a->path, b->path) == 0));
}

static size_t header_bucket(const void *header, size_t mask) {
    uintptr_t value = (uintptr_t)header >> 3;
    value ^= value >> 17;
    value *= (uintptr_t)0x9e3779b1u;
    value ^= value >> 11;
    return (size_t)value & mask;
}

// Index of the unclaimed live image identical to `entry`, or `count`.
static size_t find_live(const hk_image_entry_t *live, size_t count,
                        const size_t *table, size_t mask, const bool *claimed,
                        const hk_image_entry_t *entry) {
    for (size_t slot = header_bucket(entry->header, mask); table[slot];
         slot = (slot + 1) & mask) {
        size_t i = table[slot] - 1;
        if (!claimed[i] && same_image(entry, &live[i])) {
            return i;
        }
    }
    return count;
}

bool hk_image_catalog_reconcile(hk_image_catalog_t *catalog,
                                const hk_image_entry_t *live, size_t live_count,
                                size_t *out_added) {
    if (out_added) {
        *out_added = 0;
    }
    // Open addressing, at most half full, so every probe reaches an empty slot.
    size_t buckets = 2;
    while (buckets < live_count * 2) {
        buckets *= 2;
    }
    const size_t slots = live_count ? live_count : 1;
    hk_image_entry_t *next = (hk_image_entry_t *)malloc(slots * sizeof(*next));
    size_t *table = (size_t *)calloc(buckets, sizeof(*table));
    bool *claimed = (bool *)calloc(slots, sizeof(*claimed));
    if (!next || !table || !claimed) {
        free(next);
        free(table);
        free(claimed);
        return false;
    }
    for (size_t i = 0; i < live_count; i++) {
        size_t slot = header_bucket(live[i].header, buckets - 1);
        while (table[slot]) {
            slot = (slot + 1) & (buckets - 1);
        }
        table[slot] = i + 1;
    }

    // Survivors keep their catalog order and their path storage: prepared
    // state borrows those pointers.
    size_t kept = 0;
    for (size_t i = 0; i < catalog->count; i++) {
        size_t match = find_live(live, live_count, table, buckets - 1, claimed,
                                 &catalog->entries[i]);
        if (match != live_count) {
            claimed[match] = true;
            next[kept++] = catalog->entries[i];
        }
    }
    free(table);

    bool copied = true;
    size_t total = kept;
    for (size_t i = 0; copied && i < live_count; i++) {
        if (!claimed[i]) {
            next[total] = live[i];
            copied = copy_path(live[i].path, &next[total].path);
            total += copied;
        }
    }
    free(claimed);
    if (!copied || (total == kept && kept == catalog->count)) {
        for (size_t i = kept; i < total; i++) {
            free((char *)next[i].path);
        }
        free(next);
        return copied;
    }

    for (size_t i = 0, k = 0; i < catalog->count; i++) {
        if (k < kept && next[k].path == catalog->entries[i].path) {
            k++;
        } else {
            free((char *)catalog->entries[i].path);
        }
    }
    free(catalog->entries);
    catalog->entries = next;
    catalog->count = total;
    catalog->capacity = live_count;
    catalog->generation++;
    if (out_added) {
        *out_added = total - kept;
    }
    return true;
}

bool hk_image_catalog_populate_from_dyld(hk_image_catalog_t *catalog,
                                         size_t *out_added) {
    if (out_added) {
        *out_added = 0;
    }
#if defined(__APPLE__)
    if (!catalog) {
        return false;
    }
    const uint32_t count = _dyld_image_count();
    hk_image_entry_t *live =
        (hk_image_entry_t *)calloc(count ? count : 1, sizeof(*live));
    if (!live) {
        return false;
    }

    // An image that cannot be read is left out, not a reason to abandon the
    // rest: an empty catalog means "scope not checked" (HKImageScope.c).
    bool complete = true;
    size_t live_count = 0;
    for (uint32_t i = 0; i < count; i++) {
        const struct mach_header *header = _dyld_get_image_header(i);
        const char *path = _dyld_get_image_name(i);
        const uintptr_t slide = (uintptr_t)_dyld_get_image_vmaddr_slide(i);
        hk_macho_loaded_image_t image;
        const hk_macho_status_t status =
            hk_macho_describe_loaded_image(header, slide, &image);
        // A malformed command still leaves a usable header.
        if (!path || (status != HK_MACHO_OK && status != HK_MACHO_MALFORMED)) {
            complete = false;
            continue;
        }

        hk_image_entry_t *entry = &live[live_count++];
        entry->path = path;
        entry->header = header;
        entry->slide = slide;
        // Jailbreak injection can place a dylib before the executable in the
        // dyld list, so index 0 is not a reliable main-image test.
        entry->is_main_executable = (image.filetype == HK_MH_EXECUTE);
        entry->uuid_present = image.uuid_present;
        memcpy(entry->uuid, image.uuid, sizeof(entry->uuid));
    }
    if (!hk_image_catalog_reconcile(catalog, live, live_count, out_added)) {
        complete = false;
    }
    free(live);
    return complete;
#else
    (void)catalog;
    return false;
#endif
}
