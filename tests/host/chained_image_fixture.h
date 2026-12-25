#ifndef HK_TEST_CHAINED_IMAGE_FIXTURE_H
#define HK_TEST_CHAINED_IMAGE_FIXTURE_H

#include "test_fixtures.h"
#include "../../src/resolvers/HKChainedFixups.h"
#include "../../src/resolvers/HKMachO.h"
#include <assert.h>
#include <string.h>

#define VM_BASE UINT64_C(0x100000000)
#define IMAGE_SIZE 0x700u
#define FILE_SIZE 0x600u
#define DATA_FILE_OFFSET 0x200u
#define SLOT_IMAGE_OFFSET 0x410u
#define FIXUPS_FILE_OFFSET 0x320u
#define FIXUPS_SIZE 85u
#define BASE_ORIGINAL UINT64_C(0x12345000)

static void put_segment(uint8_t *b, size_t off, const char *name,
                        uint64_t vmaddr, uint64_t vmsize,
                        uint64_t fileoff, uint64_t filesize, uint32_t initprot) {
    put_u32(b, off, HK_LC_SEGMENT_64);
    put_u32(b, off + 4, HK_SEGMENT_COMMAND_64_SIZE);
    memcpy(b + off + 8, name, strlen(name));
    put_u64(b, off + 24, vmaddr);
    put_u64(b, off + 32, vmsize);
    put_u64(b, off + 40, fileoff);
    put_u64(b, off + 48, filesize);
    put_u32(b, off + 56, initprot);
    put_u32(b, off + 60, initprot);
}

static uint64_t auth_bind(uint32_t ordinal, uint16_t diversity,
                          bool addr_div, uint8_t key, uint32_t next) {
    return ordinal | ((uint64_t)diversity << 32) |
           ((uint64_t)addr_div << 48) | ((uint64_t)key << 49) |
           ((uint64_t)next << 51) | (UINT64_C(1) << 62) |
           (UINT64_C(1) << 63);
}

static void build_header(uint8_t *b, const uint8_t uuid[16]) {
    put_u32(b, 0, HK_MH_MAGIC_64);
    put_u32(b, 4, UINT32_C(0x0100000c));
    put_u32(b, 8, 2);
    put_u32(b, 12, 6);
    put_u32(b, 16, 6);
    put_u32(b, 20, 328);
    put_segment(b, 32, "__PAGEZERO", 0, VM_BASE, 0, 0, 0);
    put_segment(b, 104, "__TEXT", VM_BASE, 0x400, 0, 0x200, 5);
    put_segment(b, 176, "__DATA", VM_BASE + 0x400, 0x100, DATA_FILE_OFFSET, 0x100, 3);
    put_segment(b, 248, "__LINKEDIT", VM_BASE + 0x500, 0x200, 0x300, 0x200, 1);
    put_u32(b, 320, HK_LC_UUID);
    put_u32(b, 324, 24);
    memcpy(b + 328, uuid, 16);
    put_u32(b, 344, HK_LC_DYLD_CHAINED_FIXUPS);
    put_u32(b, 348, HK_LINKEDIT_DATA_CMD_SIZE);
    put_u32(b, 352, FIXUPS_FILE_OFFSET);
    put_u32(b, 356, FIXUPS_SIZE);
}

static void build_fixups(uint8_t *file, const char *symbol) {
    uint8_t *b = file + FIXUPS_FILE_OFFSET;
    memset(b, 0, FIXUPS_SIZE);
    put_u32(b, 4, 28);
    put_u32(b, 8, 72);
    put_u32(b, 12, 80);
    put_u32(b, 16, 1);
    put_u32(b, 20, HK_CHAINED_IMPORT_ADDEND);
    put_u32(b, 28, 4);
    put_u32(b, 40, 20);
    put_u32(b, 48, 24);
    put_u16(b, 52, 0x100);
    put_u16(b, 54, HK_CHAINED_PTR_ARM64E_USERLAND24);
    put_u64(b, 56, 0x400);
    put_u16(b, 68, 1);
    put_u16(b, 70, 0x10);
    put_u32(b, 72, 1);
    put_u32(b, 76, 5);
    size_t len = strlen(symbol) + 1;
    assert(80 + len <= FIXUPS_SIZE);
    memcpy(b + 80, symbol, len);
    put_u64(file, DATA_FILE_OFFSET + 0x10, auth_bind(0, 0x1111, true, HK_PAC_KEY_IA, 1));
    put_u64(file, DATA_FILE_OFFSET + 0x18, auth_bind(0, 0x2222, false, HK_PAC_KEY_DB, 0));
}

// The two slots as dyld leaves them: bound to BASE_ORIGINAL plus the addend.
static void bind_slots(uint8_t *live) {
    const hk_pac_schema_t schemas[] = {
        { .authenticated = true, .key = HK_PAC_KEY_IA, .diversity = 0x1111,
          .address_diversity = true },
        { .authenticated = true, .key = HK_PAC_KEY_DB, .diversity = 0x2222 },
    };
    for (size_t i = 0; i < 2; i++) {
        const size_t offset = SLOT_IMAGE_OFFSET + i * 8;
        put_u64(live, offset, hk_pac_sign_slot(BASE_ORIGINAL + 5, &schemas[i],
                                               (uintptr_t)live + offset));
    }
}

#endif
