#include "test_harness.h"

static hk_image_entry_t image(const char *path, uintptr_t header, uint8_t uuid) {
    hk_image_entry_t entry = {
        .path = path, .header = (const void *)header, .slide = 0x4000, .uuid_present = true,
    };
    memset(entry.uuid, uuid, sizeof(entry.uuid));
    return entry;
}

static hk_image_catalog_t *catalog_of(const hk_image_entry_t *images, size_t count) {
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(catalog && hk_image_catalog_reconcile(catalog, images, count, NULL));
    return catalog;
}

typedef struct {
    hk_image_entry_t entries[4];
    size_t count;
    size_t limit;
} visited_t;

static bool visit(void *ctx, const hk_image_entry_t *entry) {
    visited_t *visited = ctx;
    assert(visited->count < 4);
    visited->entries[visited->count++] = *entry;
    return visited->count != visited->limit;
}

static visited_t match(const hk_image_catalog_t *catalog, hk_image_selector_t selector) {
    visited_t visited = {0};
    hk_image_catalog_match(catalog, &selector, visit, &visited);
    return visited;
}

static visited_t all_of(const hk_image_catalog_t *catalog) {
    return match(catalog, (hk_image_selector_t){ .kind = HK_IMAGE_ANY_LOADED });
}

#define MATCHES(catalog, selector, ...) \
    matches(match(catalog, selector), (const uintptr_t[]){ __VA_ARGS__, 0 })
static bool matches(visited_t visited, const uintptr_t *headers) {
    size_t i = 0;
    for (; headers[i]; i++) {
        if (i >= visited.count || visited.entries[i].header != (const void *)headers[i]) {
            return false;
        }
    }
    return i == visited.count;
}

#define SELECT(...) ((hk_image_selector_t){ __VA_ARGS__ })

static void test_selectors(void) {
    hk_image_entry_t images[] = {
        image("/usr/lib/libA.dylib", 0x1000, 0xAA),
        image("/var/app/Main", 0x2000, 0xBB),
        image("/usr/lib/libB.dylib", 0x3000, 0),
    };
    images[1].is_main_executable = true;
    images[2].uuid_present = false;
    hk_image_catalog_t *catalog = catalog_of(images, 3);

    assert(MATCHES(catalog, SELECT(.kind = HK_IMAGE_ANY_LOADED), 0x1000, 0x2000, 0x3000));
    assert(MATCHES(catalog, SELECT(.kind = HK_IMAGE_MAIN_EXECUTABLE), 0x2000));
    assert(MATCHES(catalog, SELECT(.kind = HK_IMAGE_EXACT_HEADER,
                                   .header = (const void *)0x2000), 0x2000));

    const hk_image_selector_t path_b =
        SELECT(.kind = HK_IMAGE_EXACT_PATH, .path = "/usr/lib/libB.dylib");
    assert(MATCHES(catalog, path_b, 0x3000));
    assert(match(catalog, SELECT(.kind = HK_IMAGE_EXACT_PATH, .path = "/nope")).count == 0);

    hk_image_selector_t uuid = SELECT(.kind = HK_IMAGE_EXACT_UUID);
    // Having no UUID is not the same as having a zero one.
    assert(match(catalog, uuid).count == 0);
    memset(uuid.uuid, 0xAA, sizeof(uuid.uuid));
    assert(MATCHES(catalog, uuid, 0x1000));

    // Visited once and in catalog order, however the set overlaps.
    const hk_image_selector_t main_image = SELECT(.kind = HK_IMAGE_MAIN_EXECUTABLE);
    const hk_image_selector_t main_path =
        SELECT(.kind = HK_IMAGE_EXACT_PATH, .path = "/var/app/Main");
    const hk_image_selector_t *members[] = { &path_b, &main_image, &main_path };
    assert(MATCHES(catalog, SELECT(.kind = HK_IMAGE_EXPLICIT_SET, .explicit_set = members,
                                   .explicit_set_count = 3), 0x2000, 0x3000));

    visited_t first = { .limit = 1 };
    hk_image_catalog_match(catalog, &SELECT(.kind = HK_IMAGE_ANY_LOADED), visit, &first);
    assert(first.count == 1);
    hk_image_catalog_destroy(catalog);
    printf("  selectors: PASS\n");
}

static void test_reconcile_tracks_loads_and_unloads(void) {
    const hk_image_entry_t a = image("/a", 0x1000, 1);
    const hk_image_entry_t b = image("/b", 0x2000, 2);
    const hk_image_entry_t c = image("/c", 0x3000, 3);
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    size_t added = 0;

    assert(hk_image_catalog_reconcile(catalog, (hk_image_entry_t[]){a, b}, 2, &added));
    assert(added == 2 && hk_image_catalog_generation(catalog) == 1);
    const visited_t first = all_of(catalog);
    assert(first.count == 2 && first.entries[0].path != a.path);  // copied

    assert(hk_image_catalog_reconcile(catalog, (hk_image_entry_t[]){b, a}, 2, &added));
    visited_t now = all_of(catalog);
    assert(added == 0 && hk_image_catalog_generation(catalog) == 1);
    assert(now.entries[0].path == first.entries[0].path &&
           now.entries[1].path == first.entries[1].path);

    assert(hk_image_catalog_reconcile(catalog, (hk_image_entry_t[]){c, b}, 2, &added));
    now = all_of(catalog);
    assert(added == 1 && hk_image_catalog_generation(catalog) == 2 && now.count == 2);
    assert(now.entries[0].path == first.entries[1].path && now.entries[1].header == c.header);

    // Another image at an address that was used before, told apart by its UUID,
    // its path or its slide.
    hk_image_entry_t reused[] = {
        image("/b", 0x2000, 9), image("/other", 0x2000, 9), image("/other", 0x2000, 9),
    };
    reused[2].slide = 0x8000;
    for (size_t i = 0; i < 3; i++) {
        assert(hk_image_catalog_reconcile(catalog, (hk_image_entry_t[]){reused[i], c}, 2,
                                          &added));
        assert(added == 1 && hk_image_catalog_generation(catalog) == 3 + i);
        now = all_of(catalog);
        assert(now.count == 2 && now.entries[0].header == c.header &&
               strcmp(now.entries[1].path, reused[i].path) == 0);
    }

    assert(hk_image_catalog_reconcile(catalog, NULL, 0, &added));
    assert(added == 0 && hk_image_catalog_count(catalog) == 0);
    assert(hk_image_catalog_generation(catalog) == 6);
    hk_image_catalog_destroy(catalog);
    printf("  reconcile-tracks-loads-and-unloads: PASS\n");
}

// Enough images for the header index to collide and wrap.
static void test_reconcile_many_images(void) {
    enum { N = 1000 };
    static hk_image_entry_t live[N];
    for (size_t i = 0; i < N; i++) {
        live[i] = image("/image", 0x100000000u + i * 0x4000u, (uint8_t)i);
    }
    hk_image_catalog_t *catalog = catalog_of(live, N);
    size_t added = 0;
    assert(hk_image_catalog_reconcile(catalog, live, N, &added) && added == 0);
    assert(hk_image_catalog_generation(catalog) == 1);

    for (size_t i = 0; i < N / 2; i++) {
        live[i] = live[2 * i];
    }
    assert(hk_image_catalog_reconcile(catalog, live, N / 2, &added) && added == 0);
    assert(hk_image_catalog_count(catalog) == N / 2);
    assert(hk_image_catalog_generation(catalog) == 2);
    for (size_t i = 0; i < N; i++) {
        assert(match(catalog, SELECT(.kind = HK_IMAGE_EXACT_HEADER,
                                     .header = (const void *)(0x100000000u + i * 0x4000u)))
                   .count == (i % 2 == 0));
    }
    hk_image_catalog_destroy(catalog);
    printf("  reconcile-many-images: PASS\n");
}

#if defined(__APPLE__)
static void test_dyld_population(void) {
    hk_image_catalog_t *catalog = hk_image_catalog_create();
    assert(hk_image_catalog_populate_from_dyld(catalog, NULL));
    assert(hk_image_catalog_count(catalog) > 0);
    hk_image_catalog_destroy(catalog);
    printf("  dyld-population: PASS\n");
}
#endif

int main(void) {
    test_selectors();
    test_reconcile_tracks_loads_and_unloads();
    test_reconcile_many_images();
#if defined(__APPLE__)
    test_dyld_population();
#endif
    printf("all image catalog tests passed\n");
    return 0;
}
