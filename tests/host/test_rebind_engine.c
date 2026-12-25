#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rebind_fixture.h"
#include "../../src/engines/HKRebindEngine.h"

#define REPLACEMENT UINT64_C(0xBBBB0002)

typedef struct { unsigned calls, fail_on; } writer_t;
static hk_mutation_state_t test_write(void *ctx, uintptr_t address, uint64_t value) {
    writer_t *writer = ctx;
    if (++writer->calls == writer->fail_on) return HK_MUTATION_NONE;
    memcpy((void *)address, &value, sizeof(value));
    return HK_MUTATION_COMPLETE;
}

static hk_rebind_status_t prepare(hk_rebind_image_t *image, const char *symbol,
                                  hk_symbol_name_convention_t convention,
                                  hk_rebind_plan_t **plan) {
    hk_import_use_list_t uses = {0};
    hk_rebind_status_t status = hk_rebind_find_uses(image, symbol, convention, &uses);
    if (status == HK_REBIND_OK) status = hk_rebind_capture(&uses, plan);
    free(uses.items);
    return status;
}

static uint64_t slot(const uint8_t *img, size_t off) {
    uint64_t value;
    memcpy(&value, img + off, sizeof(value));
    return value;
}

static void test_capture_and_failures(void) {
    uint8_t *img = aligned_alloc(64, IMG_SIZE);
    uint8_t *before = malloc(IMG_SIZE);
    assert(img && before);
    hk_rebind_image_t image = { .header = img, .slide = (uintptr_t)img - V_BASE };
    hk_artifact_sink_t sink = {0};
    hk_rebind_plan_t *plan = NULL;
    hk_test_build_rebind_image(img);
    memcpy(before, img, IMG_SIZE);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
    assert(plan->count == 2 && plan->originals_agree && plan->original == ORIGINAL);
    assert(plan->sites[0].use.address == (uintptr_t)img + GOT_OFF);
    assert(plan->sites[1].use.address == (uintptr_t)img + GOT_OFF + 8);
    assert(memcmp(before, img, IMG_SIZE) == 0);
    writer_t writer = { .fail_on = 1 };
    assert(hk_rebind_commit(plan, (void *)(uintptr_t)REPLACEMENT, test_write, &writer, &sink) == HK_MUTATION_NONE);
    assert(slot(img, GOT_OFF) == ORIGINAL && slot(img, GOT_OFF + 8) == ORIGINAL);
    writer = (writer_t){ .fail_on = 2 };
    assert(hk_rebind_commit(plan, (void *)(uintptr_t)REPLACEMENT, test_write, &writer, &sink) == HK_MUTATION_PARTIAL);
    assert(slot(img, GOT_OFF) == REPLACEMENT && slot(img, GOT_OFF + 8) == ORIGINAL);
    free(plan);

    for (unsigned changed = 0; changed < 2; changed++) {
        hk_test_build_rebind_image(img);
        assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
        put_u64(img, GOT_OFF + 8 * changed, 0xDEAD);
        writer = (writer_t){0};
        assert(hk_rebind_commit(plan, (void *)(uintptr_t)REPLACEMENT, test_write, &writer, &sink) ==
               (changed ? HK_MUTATION_PARTIAL : HK_MUTATION_NONE));
        assert(writer.calls == changed && slot(img, GOT_OFF + 8 * changed) == 0xDEAD);
        free(plan);
    }
    hk_test_build_rebind_image(img);
    assert(prepare(&image, "nosuchsymbol", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_NOT_FOUND);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_MACHO_EXACT, &plan) == HK_REBIND_NOT_FOUND);
    assert(prepare(&image, "_malloc", HK_SYMBOL_NAME_MACHO_EXACT, &plan) == HK_REBIND_OK);
    free(plan);
    put_u64(img, GOT_OFF, 0);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_MALFORMED_IMAGE);
    free(before);
    free(img);
}

static void test_more_than_32_sites(void) {
    enum { COUNT = 40, SLOTS = 0x300, INDIRECT = 0x480 };
    uint8_t *img = aligned_alloc(64, IMG_SIZE);
    assert(img);
    hk_test_build_rebind_image(img);
    put_u64(img, 104 + 32, V_BASE + SLOTS);
    put_u64(img, 104 + 40, COUNT * 8);
    put_u32(img, 280 + 56, INDIRECT - 0x200);
    put_u32(img, 280 + 60, COUNT);
    for (unsigned i = 0; i < COUNT; i++) {
        put_u64(img, SLOTS + i * 8, ORIGINAL);
        put_u32(img, INDIRECT + i * 4, 0);
    }
    hk_rebind_image_t image = { .header = img, .slide = (uintptr_t)img - V_BASE };
    hk_rebind_plan_t *plan = NULL;
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
    assert(plan->count == COUNT);
    writer_t writer = {0};
    hk_artifact_sink_t sink = {0};
    assert(hk_rebind_commit(plan, (void *)(uintptr_t)REPLACEMENT, test_write, &writer, &sink) == HK_MUTATION_COMPLETE);
    assert(writer.calls == COUNT);
    for (unsigned i = 0; i < COUNT; i++) assert(slot(img, SLOTS + i * 8) == REPLACEMENT);
    free(plan);
    free(img);
}

static void test_cache_recaptures_slots_and_metadata(void) {
    const size_t cache_size = 0x2000, image_off = 0x400, slot_off = 0x600;
    uint8_t *cache = aligned_alloc(64, cache_size);
    assert(cache);
    memset(cache, 0, cache_size);
    put_u32(cache, 16, 0x200);
    put_u32(cache, 20, 1);
    put_u64(cache, 0x200, V_BASE);
    put_u64(cache, 0x208, cache_size);
    put_u64(cache, 152, V_BASE + 0x1000);
    put_u64(cache, 160, 0x400);
    put_u32(cache, 448, 0x240);
    put_u32(cache, 452, 1);
    put_u64(cache, 0x240, V_BASE + image_off);
    put_u32(cache, 0x258, 0x300);
    memcpy(cache + 0x300, "/usr/lib/importer.dylib", 24);
    uint8_t *img = cache + image_off;
    put_u32(img, 0, HK_MH_MAGIC_64);
    put_u32(img, 16, 1);
    put_u32(img, 20, HK_SEGMENT_COMMAND_64_SIZE);
    put_u32(img, 32, HK_LC_SEGMENT_64);
    put_u32(img, 36, HK_SEGMENT_COMMAND_64_SIZE);
    memcpy(img + 40, "__DATA", 6);
    put_u64(img, 56, V_BASE + image_off);
    put_u64(img, 64, 0x400);
    put_u32(img, 88, 3);
    put_u32(img, 92, 3);
    put_u32(cache, 0x1000, 2);
    const size_t arrays[] = {0x1100, 0x1120, 0x1130, 0x1140, 0x1150, 0x1160};
    for (size_t i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++) {
        put_u64(cache, 0x1008 + 16 * i, V_BASE + arrays[i]);
        put_u64(cache, 0x1010 + 16 * i, i == 5 ? 8 : 1);
    }
    put_u32(cache, 0x1104, 1);
    put_u32(cache, 0x110C, 1);
    put_u32(cache, 0x1138, 1);
    put_u32(cache, 0x1148, 1);
    put_u32(cache, 0x1150, slot_off - image_off);
    memcpy(cache + 0x1160, "_malloc", 8);
    put_u64(cache, slot_off, ORIGINAL);
    hk_rebind_image_t image = {
        .header = img, .slide = (uintptr_t)cache - V_BASE,
        .path = "/usr/lib/importer.dylib",
        .cache_base = cache, .cache_size = cache_size,
    };
    hk_rebind_plan_t *plan = NULL;
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
    assert(plan->count == 1 && plan->original == ORIGINAL);
    free(plan);
    put_u64(cache, slot_off, REPLACEMENT);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
    assert(plan->sites[0].original == REPLACEMENT && plan->original == REPLACEMENT);
    free(plan);
    image.path = "/wrong/path";
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_MALFORMED_IMAGE);
    image.path = "/usr/lib/importer.dylib";
    memcpy(cache + 0x1160, "_other!", 8);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_NOT_FOUND);
    memcpy(cache + 0x1160, "_malloc", 8);
    assert(prepare(&image, "malloc", HK_SYMBOL_NAME_C, &plan) == HK_REBIND_OK);
    assert(plan->original == REPLACEMENT);
    free(plan);
    free(cache);
}

int main(void) {
    test_capture_and_failures();
    test_more_than_32_sites();
    test_cache_recaptures_slots_and_metadata();
    puts("all rebind engine tests passed");
    return 0;
}
