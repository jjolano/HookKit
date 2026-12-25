#include <assert.h>
#include <stdio.h>

#include "macho_builder.h"
#include "../../src/resolvers/HKImportSlots.h"

// __got (2 slots, indirect entries 0-1) and __la_symbol_ptr (3 slots, 2-4),
// then the symbol table, strings "\0_malloc\0_free\0_local" and the indirect
// table.
#define SEG_OFF      32u
#define SEG_CMDSIZE  (HK_SEGMENT_COMMAND_64_SIZE + 2u * HK_SECTION_64_SIZE)
#define SECT_GOT     (SEG_OFF + HK_SEGMENT_COMMAND_64_SIZE)
#define SECT_LA      (SECT_GOT + HK_SECTION_64_SIZE)
#define SYMTAB_OFF   (SEG_OFF + SEG_CMDSIZE)
#define DYSYM_OFF    (SYMTAB_OFF + HK_SYMTAB_COMMAND_SIZE)
#define SIZEOFCMDS   (SEG_CMDSIZE + HK_SYMTAB_COMMAND_SIZE + HK_DYSYMTAB_COMMAND_SIZE)
#define NLIST_OFF    368u
#define STR_OFF      416u
#define STR_SIZE     22u
#define INDIRECT_OFF 440u
#define INDIRECT_N   5u
#define IMG_SIZE     512u
// Indirect entries that name no symbol.
#define ENTRY_LOCAL  0x80000000u
#define ENTRY_ABS    0x40000000u

static void build_image(uint8_t *b) {
    memset(b, 0, IMG_SIZE);
    mb_header(b, HK_MH_MAGIC_64, 3, SIZEOFCMDS);
    mb_segment(b, SEG_OFF, "__DATA", 0x1000, 0x2000, 0, 0, 2);
    mb_section(b, SECT_GOT, "__got", "__DATA", 0x1000, 16, HK_S_NON_LAZY_SYMBOL_POINTERS, 0);
    mb_section(b, SECT_LA, "__la_symbol_ptr", "__DATA", 0x2000, 24, HK_S_LAZY_SYMBOL_POINTERS, 2);
    mb_symtab(b, SYMTAB_OFF, NLIST_OFF, 3, STR_OFF, STR_SIZE);
    mb_dysymtab(b, DYSYM_OFF, INDIRECT_OFF, INDIRECT_N);

    mb_nlist(b, NLIST_OFF, 1, HK_N_EXT, 0, 0);
    mb_nlist(b, NLIST_OFF + 16, 9, HK_N_EXT, 0, 0);
    mb_nlist(b, NLIST_OFF + 32, 15, HK_N_EXT, 0, 0);
    memcpy(b + STR_OFF, "\0_malloc\0_free\0_local", STR_SIZE);

    const uint32_t entries[INDIRECT_N] = { 0, ENTRY_LOCAL, 1, 2, ENTRY_ABS };
    memcpy(b + INDIRECT_OFF, entries, sizeof(entries));
}

typedef struct {
    hk_import_slot_t slots[8];
    size_t n, stop_after;
} collect_t;

static bool collect(void *ctx, const hk_import_slot_t *slot) {
    collect_t *c = ctx;
    assert(c->n < 8);
    c->slots[c->n] = *slot;
    return ++c->n != c->stop_after;
}

static hk_macho_status_t iterate(const uint8_t *img, collect_t *c) {
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, IMG_SIZE, &image) == HK_MACHO_OK);
    return hk_import_slots_iterate(&image, collect, c);
}

static void test_iterates_slots_with_names(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);

    collect_t c = {0};
    assert(hk_import_slots_iterate(&image, collect, &c) == HK_MACHO_OK);
    assert(c.n == 3);  // the local and absolute entries name no symbol
    assert(strcmp(c.slots[0].sectname, "__got") == 0);
    assert(c.slots[0].address == image.slide + 0x1000);
    assert(strcmp(c.slots[0].symbol_name, "_malloc") == 0);
    assert(strcmp(c.slots[1].sectname, "__la_symbol_ptr") == 0);
    assert(c.slots[1].address == image.slide + 0x2000);
    assert(strcmp(c.slots[1].symbol_name, "_free") == 0);
    assert(c.slots[2].address == image.slide + 0x2008);
    assert(strcmp(c.slots[2].symbol_name, "_local") == 0);

    collect_t first = { .stop_after = 1 };
    assert(hk_import_slots_iterate(&image, collect, &first) == HK_MACHO_OK);
    assert(first.n == 1);

    // Sections of other types hold no import slots.
    put_u32(img, SECT_GOT + 64, 0);
    collect_t lazy = {0};
    assert(hk_import_slots_iterate(&image, collect, &lazy) == HK_MACHO_OK);
    assert(lazy.n == 2);
    printf("  iterates-slots-with-names: PASS\n");
}

static void expect_malformed(size_t offset, uint32_t value) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img);
    put_u32(img, offset, value);
    collect_t c = {0};
    assert(iterate(img, &c) == HK_MACHO_MALFORMED);
}

static void test_malformed_sections_and_tables(void) {
    expect_malformed(SECT_GOT + 68, 4);              // window runs past the indirect table
    expect_malformed(SECT_GOT + 68, 6);              // window starts past it
    expect_malformed(SECT_GOT + 40, 17);             // not a whole number of pointers
    expect_malformed(INDIRECT_OFF, 99);              // no such symbol
    expect_malformed(NLIST_OFF, STR_SIZE + 10);      // name outside the string table
    expect_malformed(SYMTAB_OFF + 20, 4);            // name not terminated inside it
    expect_malformed(DYSYM_OFF + 56, IMG_SIZE + 8);  // indirect table outside the file
    expect_malformed(DYSYM_OFF + 60, 0x40000000u);   // indirect table longer than the file

    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img);
    mb_header(img, HK_MH_MAGIC_64, 3, SEG_CMDSIZE + HK_SYMTAB_COMMAND_SIZE + 8);
    mb_command(img, DYSYM_OFF, HK_LC_DYSYMTAB, 8);
    collect_t c = {0};
    assert(iterate(img, &c) == HK_MACHO_MALFORMED);
    printf("  malformed-sections-and-tables: PASS\n");
}

static void test_absent_tables_are_not_errors(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    const struct { size_t offset; uint32_t value; } cases[] = {
        { DYSYM_OFF, HK_LC_UUID },
        { SYMTAB_OFF, HK_LC_UUID },
        { DYSYM_OFF + 60, 0 },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        build_image(img);
        put_u32(img, cases[i].offset, cases[i].value);
        collect_t c = {0};
        assert(iterate(img, &c) == HK_MACHO_OK);
        assert(c.n == 0);
    }
    printf("  absent-tables-are-not-errors: PASS\n");
}

int main(void) {
    test_iterates_slots_with_names();
    test_malformed_sections_and_tables();
    test_absent_tables_are_not_errors();
    printf("all import slot tests passed\n");
    return 0;
}
