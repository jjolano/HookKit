#include <assert.h>
#include "test_fixtures.h"
#include "test_harness.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/core/HKImageScope.h"
#include "../../src/resolvers/HKMachO.h"

// A minimal Mach-O with one __TEXT segment.

#define IMG_SIZE 0x200u
#define HDR      32u
#define SEG_CMD  72u   // sizeof(segment_command_64)

// Builds an image whose __TEXT is [vmaddr, vmaddr+vmsize).
static uint8_t *build_image(uint64_t vmaddr, uint64_t vmsize) {
    uint8_t *b = calloc(1, IMG_SIZE);
    assert(b);
    put_u32(b, 0, 0xFEEDFACFu);   // MH_MAGIC_64
    put_u32(b, 16, 1);            // ncmds
    put_u32(b, 20, SEG_CMD);      // sizeofcmds

    put_u32(b, HDR + 0, 0x19u);   // LC_SEGMENT_64
    put_u32(b, HDR + 4, SEG_CMD);
    memcpy(b + HDR + 8, "__TEXT", 6);
    put_u64(b, HDR + 24, vmaddr);
    put_u64(b, HDR + 32, vmsize);
    return b;
}

static const uint8_t UUID_A[16] = {0xAA, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
static const uint8_t UUID_B[16] = {0xBB, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

static hk_image_entry_t entry_for(const char *path, const void *header,
                                  uintptr_t slide, const uint8_t *uuid) {
    hk_image_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path = path;
    e.header = header;
    e.slide = slide;
    if (uuid) {
        e.uuid_present = true;
        memcpy(e.uuid, uuid, 16);
    }
    return e;
}

static hk_image_selector_t selector_path(const char *path) {
    hk_image_selector_t s;
    memset(&s, 0, sizeof(s));
    s.struct_size = sizeof(s);
    s.struct_version = HK_ABI_VERSION_3_0;
    s.kind = HK_IMAGE_EXACT_PATH;
    s.path = path;
    return s;
}

// ---- tests ----

static void test_address_inside_and_outside(void) {
    const uint64_t base = 0x100000000ull;
    const uintptr_t slide = 0x4000;
    uint8_t *img = build_image(base, 0x2000);

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e = entry_for("/usr/lib/libfoo.dylib", img, slide, UUID_A);
    test_catalog_add(cat, &e);

    hk_image_selector_t sel = selector_path("/usr/lib/libfoo.dylib");
    const uintptr_t start = (uintptr_t)base + slide;
    const uintptr_t end = (uintptr_t)(base + 0x2000) + slide;

    assert(hk_image_scope_check(cat, &sel, NULL, start) == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, start + 0x1000) == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, end - 1) == HK_IMAGE_SCOPE_OK);

    assert(hk_image_scope_check(cat, &sel, NULL, start - 1)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);
    assert(hk_image_scope_check(cat, &sel, NULL, end)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);

    assert(hk_image_scope_check(cat, &sel, NULL, (uintptr_t)base)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);

    hk_image_catalog_destroy(cat);
    free(img);
    printf("  address-inside-and-outside: PASS\n");
}

static void test_uuid_distinguishes_builds(void) {
    const uint64_t base = 0x100000000ull;
    uint8_t *img = build_image(base, 0x2000);

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e = entry_for("/usr/lib/libfoo.dylib", img, 0, UUID_A);
    test_catalog_add(cat, &e);
    hk_image_selector_t sel = selector_path("/usr/lib/libfoo.dylib");
    const uintptr_t inside = (uintptr_t)base + 0x100;

    assert(hk_image_scope_check(cat, &sel, UUID_A, inside) == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, UUID_B, inside)
           == HK_IMAGE_SCOPE_UUID_MISMATCH);
    assert(hk_image_scope_check(cat, &sel, NULL, inside) == HK_IMAGE_SCOPE_OK);

    hk_image_catalog_t *cat2 = hk_image_catalog_create();
    hk_image_entry_t anon = entry_for("/usr/lib/libfoo.dylib", img, 0, NULL);
    test_catalog_add(cat2, &anon);
    assert(hk_image_scope_check(cat2, &sel, UUID_A, inside)
           == HK_IMAGE_SCOPE_UUID_MISMATCH);
    assert(hk_image_scope_check(cat2, &sel, NULL, inside) == HK_IMAGE_SCOPE_OK);

    hk_image_catalog_destroy(cat2);
    hk_image_catalog_destroy(cat);
    free(img);
    printf("  uuid-distinguishes-builds: PASS\n");
}

// The same path can be loaded more than once; any matching image containing
// the address satisfies the selector.
static void test_any_matching_image_satisfies(void) {
    const uint64_t base_a = 0x100000000ull;
    const uint64_t base_b = 0x200000000ull;
    uint8_t *img_a = build_image(base_a, 0x1000);
    uint8_t *img_b = build_image(base_b, 0x1000);

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t ea = entry_for("/usr/lib/libfoo.dylib", img_a, 0, UUID_A);
    hk_image_entry_t eb = entry_for("/usr/lib/libfoo.dylib", img_b, 0, UUID_B);
    test_catalog_add(cat, &ea);
    test_catalog_add(cat, &eb);
    hk_image_selector_t sel = selector_path("/usr/lib/libfoo.dylib");

    assert(hk_image_scope_check(cat, &sel, NULL, (uintptr_t)base_b + 0x10)
           == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, (uintptr_t)base_a + 0x10)
           == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, 0x900000000ull)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);
    assert(hk_image_scope_check(cat, &sel, UUID_A, (uintptr_t)base_b + 0x10)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);
    assert(hk_image_scope_check(cat, &sel, UUID_B, (uintptr_t)base_b + 0x10)
           == HK_IMAGE_SCOPE_OK);

    hk_image_catalog_destroy(cat);
    free(img_a);
    free(img_b);
    printf("  any-matching-image-satisfies: PASS\n");
}

static void test_no_catalog_is_a_skip_not_a_failure(void) {
    hk_image_selector_t sel = selector_path("/usr/lib/libfoo.dylib");

    assert(hk_image_scope_check(NULL, &sel, NULL, 0x1000)
           == HK_IMAGE_SCOPE_NO_CATALOG);
    hk_image_catalog_t *empty = hk_image_catalog_create();
    assert(hk_image_scope_check(empty, &sel, NULL, 0x1000)
           == HK_IMAGE_SCOPE_NO_CATALOG);
    const uint64_t base = 0x100000000ull;
    uint8_t *img = build_image(base, 0x1000);
    hk_image_entry_t e = entry_for("/usr/lib/libother.dylib", img, 0, UUID_A);
    test_catalog_add(empty, &e);
    assert(hk_image_scope_check(empty, &sel, NULL, (uintptr_t)base)
           == HK_IMAGE_SCOPE_NO_MATCH);

    hk_image_catalog_destroy(empty);
    free(img);
    printf("  no-catalog-is-a-skip-not-a-failure: PASS\n");
}

static void test_unreadable_image_is_not_outside(void) {
    hk_image_catalog_t *cat = hk_image_catalog_create();

    uint8_t junk[IMG_SIZE];
    memset(junk, 0xCD, sizeof(junk));
    hk_image_entry_t bad = entry_for("/usr/lib/libjunk.dylib", junk, 0, UUID_A);
    test_catalog_add(cat, &bad);
    hk_image_selector_t sel = selector_path("/usr/lib/libjunk.dylib");
    assert(hk_image_scope_check(cat, &sel, NULL, 0x1000)
           == HK_IMAGE_SCOPE_UNREADABLE_IMAGE);

    hk_image_catalog_destroy(cat);
    printf("  unreadable-image-is-not-outside: PASS\n");
}

static void test_32_bit_image_is_bounded(void) {
    uint8_t *img = calloc(1, IMG_SIZE);
    assert(img);
    put_u32(img, 0, 0xFEEDFACEu);  // MH_MAGIC
    put_u32(img, 16, 1);           // ncmds
    put_u32(img, 20, 56);          // sizeofcmds
    put_u32(img, 28, 0x1u);        // LC_SEGMENT
    put_u32(img, 32, 56);
    memcpy(img + 36, "__TEXT", 6);
    put_u32(img, 52, 0x4000);      // vmaddr
    put_u32(img, 56, 0x2000);      // vmsize

    hk_image_catalog_t *cat = hk_image_catalog_create();
    hk_image_entry_t e = entry_for("/usr/lib/libold.dylib", img, 0x1000, NULL);
    test_catalog_add(cat, &e);
    hk_image_selector_t sel = selector_path("/usr/lib/libold.dylib");
    assert(hk_image_scope_check(cat, &sel, NULL, 0x5000) == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, 0x6FFF) == HK_IMAGE_SCOPE_OK);
    assert(hk_image_scope_check(cat, &sel, NULL, 0x4FFF)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);
    assert(hk_image_scope_check(cat, &sel, NULL, 0x7000)
           == HK_IMAGE_SCOPE_ADDRESS_OUTSIDE);
    hk_image_catalog_destroy(cat);
    free(img);
    printf("  32-bit-image-is-bounded: PASS\n");
}

int main(void) {
    test_32_bit_image_is_bounded();
    test_address_inside_and_outside();
    test_uuid_distinguishes_builds();
    test_any_matching_image_satisfies();
    test_no_catalog_is_a_skip_not_a_failure();
    test_unreadable_image_is_not_outside();
    printf("all image scope tests passed\n");
    return 0;
}
