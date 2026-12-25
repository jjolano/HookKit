#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chained_image_fixture.h"
#include "../../src/engines/HKRebindEngine.h"

#define REPLACEMENT UINT64_C(0x56789000)

static const uint8_t UUID[16] = {
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
    0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f,
};

static hk_mutation_state_t write_slot(void *opaque, uintptr_t address, uint64_t value) {
    (*(unsigned *)opaque)++;
    memcpy((void *)address, &value, sizeof(value));
    return HK_MUTATION_COMPLETE;
}

static void setup(uint8_t *live, uint8_t *file) {
    memset(live, 0, IMAGE_SIZE);
    memset(file, 0, FILE_SIZE);
    build_header(live, UUID);
    build_header(file, UUID);
    build_fixups(file, "_foo");
    bind_slots(live);
}

int main(void) {
    uint8_t *live = aligned_alloc(64, IMAGE_SIZE);
    uint8_t *file = aligned_alloc(64, FILE_SIZE);
    assert(live && file);
    setup(live, file);
    hk_rebind_image_t image = { .header = live, .slide = (uintptr_t)live - VM_BASE,
                                .file_image = file, .file_image_size = FILE_SIZE };
    hk_import_use_list_t uses = {0};
    hk_rebind_plan_t *plan = NULL;
    assert(hk_rebind_find_uses(&image, "foo", HK_SYMBOL_NAME_C, &uses) == HK_REBIND_OK);
    assert(hk_rebind_capture(&uses, &plan) == HK_REBIND_OK);
    assert(plan->count == 2 && plan->originals_agree);
    assert(hk_pac_strip_code(plan->original) == BASE_ORIGINAL);
    assert(plan->sites[0].original != plan->sites[1].original);
    assert(plan->sites[0].callable_original == plan->sites[1].callable_original);
    assert(plan->sites[0].use.addend == 5 && plan->sites[1].use.addend == 5);
    uint64_t expected0 = hk_pac_sign_slot(REPLACEMENT + 5, &plan->sites[0].use.schema,
                                          plan->sites[0].use.address);
    uint64_t expected1 = hk_pac_sign_slot(REPLACEMENT + 5, &plan->sites[1].use.schema,
                                          plan->sites[1].use.address);
    assert(expected0 != expected1);
    unsigned calls = 0;
    hk_artifact_sink_t sink = {0};
    assert(hk_rebind_commit(plan, (void *)(uintptr_t)REPLACEMENT, write_slot, &calls, &sink) == HK_MUTATION_COMPLETE);
    assert(calls == 2);
    uint64_t actual0, actual1;
    memcpy(&actual0, live + SLOT_IMAGE_OFFSET, 8);
    memcpy(&actual1, live + SLOT_IMAGE_OFFSET + 8, 8);
    assert(actual0 == expected0 && actual1 == expected1);
    free(plan);
    free(uses.items);

    setup(live, file);
    file[328] ^= 1;
    uses = (hk_import_use_list_t){0};
    assert(hk_rebind_find_uses(&image, "foo", HK_SYMBOL_NAME_C, &uses) == HK_REBIND_MALFORMED_IMAGE);
    free(uses.items);

    setup(live, file);
    hk_pac_schema_t wrong = { .authenticated = true, .key = HK_PAC_KEY_IB,
                              .diversity = 0x1111, .address_diversity = true };
    put_u64(live, SLOT_IMAGE_OFFSET, hk_pac_sign_slot(BASE_ORIGINAL + 5, &wrong,
                                                       (uintptr_t)live + SLOT_IMAGE_OFFSET));
    uses = (hk_import_use_list_t){0};
    assert(hk_rebind_find_uses(&image, "foo", HK_SYMBOL_NAME_C, &uses) == HK_REBIND_OK);
    assert(hk_rebind_capture(&uses, &plan) == HK_REBIND_PAC_MISMATCH);
    free(uses.items);
    free(file);
    free(live);
    puts("file-backed chained PAC rebind tests passed");
    return 0;
}
