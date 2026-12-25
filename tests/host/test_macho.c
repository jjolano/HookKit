#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "macho_builder.h"

#define CPU_ARM64 0x0100000cu
#define V         0x100000000ull

static const uint32_t k_code = HK_S_ATTR_PURE_INSTRUCTIONS;

// ---- one image with every table ----
// __TEXT [0,0x400) holds __text at 0x300 and __const at 0x340; __LINKEDIT is
// file [0x400,0x600) and holds the tables. `vm_delta` moves where __LINKEDIT is
// mapped, and therefore where the loaded opening looks for them.

#define TEXT_CMD     32u
#define TEXT_SECTION (TEXT_CMD + HK_SEGMENT_COMMAND_64_SIZE)
#define LE_CMD       (TEXT_SECTION + 2u * HK_SECTION_64_SIZE)
#define SYMTAB_CMD   (LE_CMD + HK_SEGMENT_COMMAND_64_SIZE)
#define DYSYM_CMD    (SYMTAB_CMD + HK_SYMTAB_COMMAND_SIZE)
#define TRIE_CMD     (DYSYM_CMD + HK_DYSYMTAB_COMMAND_SIZE)
#define FIXUPS_CMD   (TRIE_CMD + HK_LINKEDIT_DATA_CMD_SIZE)
#define UUID_CMD     (FIXUPS_CMD + HK_LINKEDIT_DATA_CMD_SIZE)
#define CMDS_END     (UUID_CMD + HK_UUID_COMMAND_SIZE)

#define NLIST    0x400u
#define STRINGS  0x410u
#define INDIRECT 0x418u
#define TRIE     0x420u
#define FIXUPS   0x440u
#define IMG_SIZE 0x700u

static void build_image(uint8_t *b, uint64_t vm_delta) {
    memset(b, 0, IMG_SIZE);
    mb_header(b, HK_MH_MAGIC_64, 7, CMDS_END - HK_MACHO_HEADER_64_SIZE);
    mb_segment(b, TEXT_CMD, "__TEXT", V, 0x400, 0, 0x400, 2);
    mb_section(b, TEXT_SECTION, "__text", "__TEXT", V + 0x300, 0x40, k_code, 0);
    mb_section(b, TEXT_SECTION + HK_SECTION_64_SIZE, "__const", "__TEXT",
               V + 0x340, 0x40, 0, 0);
    mb_segment(b, LE_CMD, "__LINKEDIT", V + 0x400 + vm_delta, 0x200, 0x400, 0x200, 0);
    mb_symtab(b, SYMTAB_CMD, NLIST, 1, STRINGS, 8);
    mb_dysymtab(b, DYSYM_CMD, INDIRECT, 2);
    mb_linkedit_data(b, TRIE_CMD, HK_LC_DYLD_EXPORTS_TRIE, TRIE, 16);
    mb_linkedit_data(b, FIXUPS_CMD, HK_LC_DYLD_CHAINED_FIXUPS, FIXUPS, 8);
    mb_command(b, UUID_CMD, HK_LC_UUID, HK_UUID_COMMAND_SIZE);
    memset(b + UUID_CMD + 8, 0xAB, 16);

    mb_nlist(b, NLIST, 1, HK_N_SECT | HK_N_EXT, 1, 0x4000);
    memcpy(b + STRINGS, "\0_alpha", 8);
}

static uintptr_t slide_of(const uint8_t *b) {
    return (uintptr_t)b - (uintptr_t)V;
}

typedef struct {
    hk_symbol_table_view_t symbols;
    const uint8_t *trie, *fixups, *indirect;
    size_t trie_size, fixups_size;
    uint32_t indirect_count;
    uint8_t uuid[16];
} tables_t;

static tables_t read_tables(const hk_macho_image_t *image) {
    tables_t t;
    assert(hk_macho_symbol_table(image, &t.symbols) == HK_MACHO_OK);
    assert(hk_macho_export_trie(image, &t.trie, &t.trie_size) == HK_MACHO_OK);
    assert(hk_macho_chained_fixups(image, &t.fixups, &t.fixups_size) == HK_MACHO_OK);
    assert(hk_macho_indirect_symbols(image, &t.indirect, &t.indirect_count) == HK_MACHO_OK);
    assert(hk_macho_copy_uuid(image, t.uuid) == HK_MACHO_OK);
    return t;
}

static void test_both_openings_read_the_same_tables(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0);
    hk_macho_image_t file, loaded;
    assert(hk_macho_open_file(img, sizeof(img), &file) == HK_MACHO_OK);
    assert(hk_macho_open_loaded(img, slide_of(img), &loaded) == HK_MACHO_OK);
    assert(file.slide == loaded.slide);

    const tables_t a = read_tables(&file), b = read_tables(&loaded);
    assert((const uint8_t *)a.symbols.nlist == img + NLIST && a.symbols.nlist == b.symbols.nlist);
    assert(a.symbols.nlist_count == 1 && b.symbols.nlist_count == 1);
    assert(a.symbols.strings == img + STRINGS && b.symbols.strings == a.symbols.strings);
    assert(a.symbols.strings_size == 8 && b.symbols.strings_size == 8);
    assert(a.trie == img + TRIE && b.trie == a.trie && a.trie_size == 16 && b.trie_size == 16);
    assert(a.fixups == img + FIXUPS && b.fixups == a.fixups);
    assert(a.fixups_size == 8 && b.fixups_size == 8);
    assert(a.indirect == img + INDIRECT && b.indirect == a.indirect);
    assert(a.indirect_count == 2 && b.indirect_count == 2);
    assert(a.uuid[0] == 0xAB && memcmp(a.uuid, b.uuid, 16) == 0);
    printf("  both-openings-read-the-same-tables: PASS\n");
}

// Mapped 0x100 further on than the file offsets say: the file offsets hold a
// decoy that only a missing translation would return.
static void test_loaded_tables_are_found_through_linkedit(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0x100);
    memcpy(img + NLIST + 0x100, img + NLIST, 0x100);
    mb_nlist(img, NLIST, 1, HK_N_SECT | HK_N_EXT, 1, 0xDEAD);

    hk_macho_image_t file, loaded;
    assert(hk_macho_open_file(img, sizeof(img), &file) == HK_MACHO_OK);
    assert(hk_macho_open_loaded(img, slide_of(img), &loaded) == HK_MACHO_OK);
    const tables_t a = read_tables(&file), b = read_tables(&loaded);
    assert(a.symbols.nlist[0].n_value == 0xDEAD);
    assert(b.symbols.nlist[0].n_value == 0x4000);
    assert(b.symbols.strings == img + STRINGS + 0x100);
    assert(b.trie == img + TRIE + 0x100);
    assert(b.fixups == img + FIXUPS + 0x100);
    assert(b.indirect == img + INDIRECT + 0x100);
    printf("  loaded-tables-are-found-through-linkedit: PASS\n");
}

static hk_macho_status_t symbols_of_file(const uint8_t *img, size_t size) {
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, size, &image) == HK_MACHO_OK);
    hk_symbol_table_view_t view;
    return hk_macho_symbol_table(&image, &view);
}

static void test_symbol_table_ranges_validated(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];

    build_image(img, 0);
    put_u32(img, SYMTAB_CMD + 8, IMG_SIZE + 8);
    assert(symbols_of_file(img, sizeof(img)) == HK_MACHO_MALFORMED);

    // The span overflows 32 bits.
    build_image(img, 0);
    put_u32(img, SYMTAB_CMD + 12, 0xFFFFFFFFu);
    assert(symbols_of_file(img, sizeof(img)) == HK_MACHO_MALFORMED);

    build_image(img, 0);
    put_u32(img, SYMTAB_CMD + 20, IMG_SIZE);
    assert(symbols_of_file(img, sizeof(img)) == HK_MACHO_MALFORMED);

    // In range, but only 4-aligned.
    build_image(img, 0);
    put_u32(img, SYMTAB_CMD + 8, NLIST - 4);
    assert(symbols_of_file(img, sizeof(img)) == HK_MACHO_MALFORMED);

    _Alignas(8) uint8_t small[HK_MACHO_HEADER_64_SIZE + 8];
    mb_header(small, HK_MH_MAGIC_64, 1, 8);
    mb_command(small, 32, HK_LC_SYMTAB, 8);
    assert(symbols_of_file(small, sizeof(small)) == HK_MACHO_MALFORMED);

    mb_header(small, HK_MH_MAGIC_64, 0, 0);
    assert(symbols_of_file(small, HK_MACHO_HEADER_64_SIZE) == HK_MACHO_NOT_FOUND);
    printf("  symbol-table-ranges-validated: PASS\n");
}

// Odd base: every header and command read must still be sound, and the nlist
// pointer it would yield is refused.
static void test_misaligned_image(void) {
    uint8_t *raw = malloc(IMG_SIZE + 1);
    assert(raw);
    build_image(raw + 1, 0);
    assert(symbols_of_file(raw + 1, IMG_SIZE) == HK_MACHO_MALFORMED);
    free(raw);
    printf("  misaligned-image: PASS\n");
}

static void test_loaded_tables_must_lie_in_linkedit(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    hk_macho_image_t image;
    hk_symbol_table_view_t view;
    // All inside the buffer, so only __LINKEDIT's bounds refuse them.
    const struct { uint32_t field, value; } cases[] = {
        { 8, 0x10 },          // symbols before __LINKEDIT
        { 12, 0x30 },         // symbols running past it
        { 20, 0x200 },        // strings running past it
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        build_image(img, 0);
        put_u32(img, SYMTAB_CMD + cases[i].field, cases[i].value);
        assert(hk_macho_open_loaded(img, slide_of(img), &image) == HK_MACHO_OK);
        assert(hk_macho_symbol_table(&image, &view) == HK_MACHO_MALFORMED);
    }

    // A table with no __LINKEDIT to live in.
    build_image(img, 0);
    memcpy(img + LE_CMD + 8, "__OTHER\0\0\0", 10);
    assert(hk_macho_open_loaded(img, slide_of(img), &image) == HK_MACHO_OK);
    assert(hk_macho_symbol_table(&image, &view) == HK_MACHO_MALFORMED);

    build_image(img, 0);
    put_u64(img, LE_CMD + 40, V + 0x1000);  // fileoff past vmaddr
    assert(hk_macho_open_loaded(img, slide_of(img), &image) == HK_MACHO_MALFORMED);

    build_image(img, 0);
    put_u64(img, LE_CMD + 48, UINT64_MAX);  // fileoff + filesize wraps
    assert(hk_macho_open_loaded(img, slide_of(img), &image) == HK_MACHO_MALFORMED);
    printf("  loaded-tables-must-lie-in-linkedit: PASS\n");
}

static void test_chained_fixups_range_validated_and_absent(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    hk_macho_image_t image;
    const uint8_t *blob;
    size_t size;

    build_image(img, 0);
    put_u32(img, FIXUPS_CMD + 12, IMG_SIZE);
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    assert(hk_macho_chained_fixups(&image, &blob, &size) == HK_MACHO_MALFORMED);

    put_u32(img, FIXUPS_CMD + 12, 0);
    assert(hk_macho_chained_fixups(&image, &blob, &size) == HK_MACHO_NOT_FOUND);
    put_u32(img, FIXUPS_CMD, HK_LC_UUID);
    assert(hk_macho_chained_fixups(&image, &blob, &size) == HK_MACHO_NOT_FOUND);

    _Alignas(8) uint8_t small[HK_MACHO_HEADER_64_SIZE + 8];
    mb_header(small, HK_MH_MAGIC_64, 1, 8);
    mb_command(small, 32, HK_LC_DYLD_CHAINED_FIXUPS, 8);
    assert(hk_macho_open_file(small, sizeof(small), &image) == HK_MACHO_OK);
    assert(hk_macho_chained_fixups(&image, &blob, &size) == HK_MACHO_MALFORMED);
    printf("  chained-fixups-range-validated-and-absent: PASS\n");
}

// ---- header and slices ----

static hk_macho_status_t open_bytes(const uint8_t *b, size_t size) {
    hk_macho_image_t image;
    return hk_macho_open_file(b, size, &image);
}

static void test_header_refusals(void) {
    _Alignas(8) uint8_t img[HK_MACHO_HEADER_64_SIZE];
    const struct { uint32_t magic; hk_macho_status_t status; } magics[] = {
        { HK_MH_CIGAM_64, HK_MACHO_BYTE_ORDER_UNSUPPORTED },
        { HK_MH_MAGIC, HK_MACHO_NOT_64_BIT },
        { HK_MH_CIGAM, HK_MACHO_NOT_64_BIT },
        { HK_FAT_MAGIC, HK_MACHO_FAT_UNSUPPORTED },
        { HK_FAT_CIGAM, HK_MACHO_FAT_UNSUPPORTED },
        { 0xdeadbeefu, HK_MACHO_NOT_MACHO },
    };
    for (size_t i = 0; i < sizeof(magics) / sizeof(magics[0]); i++) {
        mb_header(img, HK_MH_MAGIC_64, 0, 0);
        put_u32(img, 0, magics[i].magic);
        assert(open_bytes(img, sizeof(img)) == magics[i].status);
    }

    mb_header(img, HK_MH_MAGIC_64, 0, 0);
    assert(open_bytes(img, 2) == HK_MACHO_TOO_SMALL);
    assert(open_bytes(img, 8) == HK_MACHO_TOO_SMALL);
    assert(open_bytes(img, sizeof(img) - 1) == HK_MACHO_TOO_SMALL);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    assert(image.header.cputype == CPU_ARM64 && image.header.filetype == 6);

    mb_header(img, HK_MH_MAGIC_64, 1, 100);
    assert(open_bytes(img, sizeof(img)) == HK_MACHO_MALFORMED);
    printf("  header-refusals: PASS\n");
}

static void put_be32(uint8_t *b, size_t off, uint32_t v) {
    put_u32(b, off, __builtin_bswap32(v));
}

static void put_be64(uint8_t *b, size_t off, uint64_t v) {
    put_u64(b, off, __builtin_bswap64(v));
}

#define SLICE_AT 128u
#define FAT_SIZE (SLICE_AT + HK_MACHO_HEADER_64_SIZE)

static void build_fat(uint8_t *b, uint32_t magic, uint32_t arch_subtype,
                      uint32_t slice_subtype) {
    memset(b, 0, FAT_SIZE);
    put_be32(b, 0, magic);
    put_be32(b, 4, 1);
    put_be32(b, 8, CPU_ARM64);
    put_be32(b, 12, arch_subtype);
    if (magic == HK_FAT_MAGIC_64) {
        put_be64(b, 16, SLICE_AT);
        put_be64(b, 24, HK_MACHO_HEADER_64_SIZE);
    } else {
        put_be32(b, 16, SLICE_AT);
        put_be32(b, 20, HK_MACHO_HEADER_64_SIZE);
    }
    mb_header(b + SLICE_AT, HK_MH_MAGIC_64, 0, 0);
    put_u32(b + SLICE_AT, 8, slice_subtype);
}

static hk_macho_status_t slice_of(const uint8_t *file, size_t size, uint32_t cputype,
                                  uint32_t subtype, const uint8_t *expected) {
    hk_macho_image_t image;
    const hk_macho_status_t status =
        hk_macho_open_slice(file, size, cputype, subtype, &image);
    if (status == HK_MACHO_OK) {
        assert(image.base == expected);
    }
    return status;
}

static void test_slice_selection(void) {
    const uint32_t lib64 = 0x80000000u;  // capability bits live in the high byte

    _Alignas(8) uint8_t thin[HK_MACHO_HEADER_64_SIZE];
    mb_header(thin, HK_MH_MAGIC_64, 0, 0);
    put_u32(thin, 8, 2 | lib64);
    assert(slice_of(thin, sizeof(thin), CPU_ARM64, 2, thin) == HK_MACHO_OK);
    assert(slice_of(thin, sizeof(thin), CPU_ARM64, 2 | lib64, thin) == HK_MACHO_OK);
    assert(slice_of(thin, sizeof(thin), CPU_ARM64, 0, thin) == HK_MACHO_NOT_FOUND);
    assert(slice_of(thin, sizeof(thin), CPU_ARM64 + 1, 2, thin) == HK_MACHO_NOT_FOUND);

    _Alignas(8) uint8_t fat[FAT_SIZE];
    const uint32_t magics[] = { HK_FAT_MAGIC, HK_FAT_MAGIC_64 };
    for (size_t i = 0; i < 2; i++) {
        build_fat(fat, magics[i], 2 | lib64, 2);
        assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, fat + SLICE_AT) == HK_MACHO_OK);
        assert(slice_of(fat, sizeof(fat), CPU_ARM64, 0, NULL) == HK_MACHO_NOT_FOUND);
        assert(slice_of(fat, sizeof(fat) - 1, CPU_ARM64, 2, NULL) == HK_MACHO_MALFORMED);
        put_be32(fat, 4, 100);  // more entries than the file holds
        assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, NULL) == HK_MACHO_MALFORMED);
    }

    build_fat(fat, HK_FAT_MAGIC_64, 2, 2);
    put_be64(fat, 16, UINT64_MAX);
    assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, NULL) == HK_MACHO_MALFORMED);

    build_fat(fat, HK_FAT_MAGIC, 2, 0);  // slice is not what its entry says
    assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, NULL) == HK_MACHO_MALFORMED);

    build_fat(fat, HK_FAT_MAGIC, 2, 2);
    put_u32(fat, SLICE_AT, 0);
    assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, NULL) == HK_MACHO_MALFORMED);

    put_u32(fat, 0, 0xdeadbeefu);
    assert(slice_of(fat, sizeof(fat), CPU_ARM64, 2, NULL) == HK_MACHO_NOT_MACHO);
    assert(slice_of(fat, 6, CPU_ARM64, 2, NULL) == HK_MACHO_TOO_SMALL);
    printf("  slice-selection: PASS\n");
}

// ---- load commands ----

typedef struct {
    uint32_t cmds[4];
    size_t offsets[4];
    size_t n, stop_after;
} commands_t;

static bool record(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    (void)cmdsize;
    commands_t *c = ctx;
    assert(c->n < 4);
    c->cmds[c->n] = cmd;
    c->offsets[c->n] = offset;
    return ++c->n != c->stop_after;
}

static void test_load_commands(void) {
    _Alignas(8) uint8_t img[HK_MACHO_HEADER_64_SIZE + 32];
    mb_header(img, HK_MH_MAGIC_64, 3, 32);
    mb_command(img, 32, HK_LC_UUID, 8);
    mb_command(img, 40, HK_LC_SYMTAB, 16);
    mb_command(img, 56, HK_LC_DYSYMTAB, 8);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);

    commands_t all = {0};
    assert(hk_macho_iterate_load_commands(&image, record, &all) == HK_MACHO_OK);
    assert(all.n == 3);
    assert(all.cmds[0] == HK_LC_UUID && all.offsets[0] == 32);
    assert(all.cmds[1] == HK_LC_SYMTAB && all.offsets[1] == 40);
    assert(all.cmds[2] == HK_LC_DYSYMTAB && all.offsets[2] == 56);

    commands_t first = { .stop_after = 1 };
    assert(hk_macho_iterate_load_commands(&image, record, &first) == HK_MACHO_OK);
    assert(first.n == 1);

    const uint8_t *command;
    assert(hk_macho_find_load_command(&image, HK_LC_SYMTAB, 16, &command) == HK_MACHO_OK);
    assert(command == img + 40);
    assert(hk_macho_find_load_command(&image, HK_LC_SYMTAB, 24, &command) == HK_MACHO_MALFORMED);
    assert(hk_macho_find_load_command(&image, HK_LC_DYLD_EXPORTS_TRIE, 8, &command) ==
           HK_MACHO_NOT_FOUND);

    uint8_t uuid[16];
    assert(hk_macho_copy_uuid(&image, uuid) == HK_MACHO_MALFORMED);
    put_u32(img, 32, HK_LC_DYSYMTAB);
    assert(hk_macho_copy_uuid(&image, uuid) == HK_MACHO_NOT_FOUND);
    printf("  load-commands: PASS\n");
}

// Both openings walk the commands, so both refuse.
static void expect_bad_commands(uint32_t ncmds, uint32_t cmdsize) {
    _Alignas(8) uint8_t img[HK_MACHO_HEADER_64_SIZE + 16] = {0};
    mb_header(img, HK_MH_MAGIC_64, ncmds, 8);
    put_u32(img, 32, HK_LC_UUID);
    put_u32(img, 36, cmdsize);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_MALFORMED);
    assert(hk_macho_open_loaded(img, 0, &image) == HK_MACHO_MALFORMED);
}

static void test_malformed_load_commands(void) {
    expect_bad_commands(1, 0);    // would never advance
    expect_bad_commands(1, 4);    // below the minimum
    expect_bad_commands(1, 16);   // past the command region
    expect_bad_commands(2, 8);    // more commands than the region holds

    _Alignas(8) uint8_t img[HK_MACHO_HEADER_64_SIZE + 16];
    mb_header(img, HK_MH_MAGIC_64, 1, 16);
    mb_command(img, 32, HK_LC_UUID, 16);
    put_u32(img, 36, 12);         // not a multiple of 8
    assert(open_bytes(img, sizeof(img)) == HK_MACHO_MALFORMED);
    printf("  malformed-load-commands: PASS\n");
}

// ---- segments and sections ----

typedef struct {
    hk_macho_segment_t segments[2];
    uint32_t n, stop_after;
} segments_t;

static bool collect_segment(void *ctx, uint32_t index, const hk_macho_segment_t *segment) {
    segments_t *s = ctx;
    assert(index == s->n && s->n < 2);
    s->segments[s->n] = *segment;
    return ++s->n != s->stop_after;
}

static void test_segments(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);

    segments_t all = {0};
    assert(hk_macho_iterate_segments(&image, collect_segment, &all) == HK_MACHO_OK);
    assert(all.n == 2);
    assert(strcmp(all.segments[0].segname, "__TEXT") == 0 && all.segments[0].vmaddr == V);
    assert(strcmp(all.segments[1].segname, "__LINKEDIT") == 0);
    assert(all.segments[1].fileoff == 0x400 && all.segments[1].filesize == 0x200);

    segments_t first = { .stop_after = 1 };
    assert(hk_macho_iterate_segments(&image, collect_segment, &first) == HK_MACHO_OK);
    assert(first.n == 1);

    // A full 16-byte name has no terminator of its own.
    memcpy(img + LE_CMD + 8, "ABCDEFGHIJKLMNOP", 16);
    segments_t named = {0};
    assert(hk_macho_iterate_segments(&image, collect_segment, &named) == HK_MACHO_OK);
    assert(strcmp(named.segments[1].segname, "ABCDEFGHIJKLMNOP") == 0);

    // Truncated after __TEXT, so only the walk meets it.
    mb_header(img, HK_MH_MAGIC_64, 2, LE_CMD + 8 - HK_MACHO_HEADER_64_SIZE);
    mb_command(img, LE_CMD, HK_LC_SEGMENT_64, 8);
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    segments_t bad = {0};
    assert(hk_macho_iterate_segments(&image, collect_segment, &bad) == HK_MACHO_MALFORMED);
    printf("  segments: PASS\n");
}

static void test_code_classification(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);

    bool code = false;
    assert(hk_macho_section_is_code(&image, 1, &code) == HK_MACHO_OK && code);
    assert(hk_macho_section_is_code(&image, 2, &code) == HK_MACHO_OK && !code);
    assert(hk_macho_section_is_code(&image, 3, &code) == HK_MACHO_NOT_FOUND);
    assert(hk_macho_address_is_code(&image, (uintptr_t)img + 0x310, &code) == HK_MACHO_OK && code);
    assert(hk_macho_address_is_code(&image, (uintptr_t)img + 0x350, &code) == HK_MACHO_OK && !code);
    assert(hk_macho_address_is_code(&image, (uintptr_t)img + 0x390, &code) == HK_MACHO_NOT_FOUND);

    put_u32(img, TEXT_SECTION + 64, HK_S_ATTR_SOME_INSTRUCTIONS);
    assert(hk_macho_section_is_code(&image, 1, &code) == HK_MACHO_OK && code);

    // A negative slide is carried modulo uintptr_t.
    assert(hk_macho_open_loaded(img, (uintptr_t)-0x1000, &image) == HK_MACHO_OK);
    assert(hk_macho_address_is_code(&image, (uintptr_t)(V - 0x1000 + 0x310), &code) ==
           HK_MACHO_OK && code);
    printf("  code-classification: PASS\n");
}

static void test_section_array_must_fit_in_cmdsize(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0);
    put_u32(img, TEXT_CMD + 64, 99);
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    bool code;
    assert(hk_macho_section_is_code(&image, 1, &code) == HK_MACHO_MALFORMED);
    assert(hk_macho_section_is_code(&image, 50, &code) == HK_MACHO_MALFORMED);
    printf("  section-array-must-fit-in-cmdsize: PASS\n");
}

static bool last_section(void *ctx, uint8_t n_sect, const hk_macho_section_t *section) {
    (void)section;
    *(unsigned *)ctx = n_sect;
    return true;
}

static void test_no_more_sections_than_an_nlist_can_name(void) {
    enum { FIRST = 200, CMD_A = HK_SEGMENT_COMMAND_64_SIZE + FIRST * HK_SECTION_64_SIZE };
    static _Alignas(8) uint8_t img[32 + CMD_A + HK_SEGMENT_COMMAND_64_SIZE +
                                   56 * HK_SECTION_64_SIZE];
    for (uint32_t second = 55; second <= 56; second++) {
        const uint32_t cmd_b = HK_SEGMENT_COMMAND_64_SIZE + second * HK_SECTION_64_SIZE;
        mb_header(img, HK_MH_MAGIC_64, 2, CMD_A + cmd_b);
        mb_segment(img, 32, "__TEXT", 0, 0, 0, 0, FIRST);
        mb_segment(img, 32 + CMD_A, "__DATA", 0, 0, 0, 0, second);
        hk_macho_image_t image;
        assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
        unsigned last = 0;
        assert(hk_macho_iterate_sections(&image, last_section, &last) ==
               (second == 55 ? HK_MACHO_OK : HK_MACHO_MALFORMED));
        assert(last == 255);
    }
    printf("  no-more-sections-than-an-nlist-can-name: PASS\n");
}

static void test_bounded_string_lookup(void) {
    const uint8_t pool[] = {'a', 'b', 'c', '\0', 'd', '\0', 'e'};
    assert(strcmp(hk_macho_string_in(pool, sizeof(pool), 0), "abc") == 0);
    assert(strcmp(hk_macho_string_in(pool, sizeof(pool), 4), "d") == 0);
    assert(hk_macho_string_in(pool, sizeof(pool), 6) == NULL);
    assert(hk_macho_string_in(pool, sizeof(pool), sizeof(pool)) == NULL);
    printf("  bounded-string-lookup: PASS\n");
}

// ---- describing a loaded image ----

static void expect_span(const uint8_t *img, uintptr_t slide, uint64_t start, uint64_t end) {
    hk_macho_loaded_image_t image;
    assert(hk_macho_describe_loaded_image(img, slide, &image) == HK_MACHO_OK);
    assert(image.mapped && image.start == (uintptr_t)start + slide);
    assert(image.end == (uintptr_t)end + slide);
}

static void test_image_span(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    build_image(img, 0);
    hk_macho_loaded_image_t image;
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_OK);
    assert(image.filetype == 6 && image.uuid_present && image.uuid[15] == 0xAB);
    expect_span(img, 0, V, V + 0x600);
    expect_span(img, 0x7F000000u, V, V + 0x600);

    // __PAGEZERO and segments mapping nothing do not widen it.
    mb_segment(img, LE_CMD, "__PAGEZERO", 0, V, 0, 0, 0);
    expect_span(img, 0, V, V + 0x400);
    mb_segment(img, LE_CMD, "__EMPTY", V - 0x9000, 0, 0, 0, 0);
    expect_span(img, 0, V, V + 0x400);

    // Either end can come from a segment other than __TEXT.
    mb_segment(img, LE_CMD, "__BELOW", V - 0x2000, 0x1000, 0, 0, 0);
    expect_span(img, 0, V - 0x2000, V + 0x400);
    mb_segment(img, LE_CMD, "__ABOVE", V + 0x5000, 0x1000, 0, 0, 0);
    expect_span(img, 0, V, V + 0x6000);
    printf("  image-span: PASS\n");
}

static void test_describe_refusals(void) {
    _Alignas(8) uint8_t img[IMG_SIZE];
    hk_macho_loaded_image_t image;

    build_image(img, 0);
    put_u32(img, UUID_CMD + 4, 8);
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_MALFORMED);
    assert(!image.uuid_present && image.filetype == 6);

    build_image(img, 0);
    mb_header(img, HK_MH_MAGIC_64, 2, LE_CMD + 8 - HK_MACHO_HEADER_64_SIZE);
    mb_command(img, LE_CMD, HK_LC_SEGMENT_64, 8);
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_MALFORMED);

    put_u32(img, 0, HK_MH_CIGAM);
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_NOT_64_BIT);
    put_u32(img, 0, 0xdeadbeefu);
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_NOT_MACHO);
    printf("  describe-refusals: PASS\n");
}

static size_t put_segment_32(uint8_t *b, size_t at, const char *name,
                             uint32_t vmaddr, uint32_t vmsize) {
    mb_command(b, at, HK_LC_SEGMENT, HK_SEGMENT_COMMAND_32_SIZE);
    memcpy(b + at + 8, name, strlen(name));
    put_u32(b, at + 24, vmaddr);
    put_u32(b, at + 28, vmsize);
    return at + HK_SEGMENT_COMMAND_32_SIZE;
}

static void test_describes_32_bit_loaded_image(void) {
    _Alignas(8) uint8_t img[512] = {0};
    size_t at = HK_MACHO_HEADER_32_SIZE;
    at = put_segment_32(img, at, "__PAGEZERO", 0, 0x4000);
    at = put_segment_32(img, at, "__TEXT", 0x4000, 0x8000);
    // 12 bytes: valid in a 32-bit image, misaligned in a 64-bit one.
    mb_command(img, at, 0x26u, 12);
    at += 12;
    mb_command(img, at, HK_LC_UUID, HK_UUID_COMMAND_SIZE);
    memset(img + at + 8, 0xAB, 16);
    at += HK_UUID_COMMAND_SIZE;
    const size_t data_segment = at;
    at = put_segment_32(img, at, "__DATA", 0xC000, 0x4000);
    mb_header(img, HK_MH_MAGIC, 5, (uint32_t)(at - HK_MACHO_HEADER_32_SIZE));
    put_u32(img, 12, HK_MH_EXECUTE);

    hk_macho_loaded_image_t image;
    assert(hk_macho_describe_loaded_image(img, 0x1000, &image) == HK_MACHO_OK);
    assert(image.filetype == HK_MH_EXECUTE);
    assert(image.uuid_present && image.uuid[0] == 0xAB && image.uuid[15] == 0xAB);
    assert(image.mapped && image.start == 0x5000 && image.end == 0x11000);

    // A bad command is reported, but the image can still be identified.
    put_u32(img, data_segment + 4, 52);
    assert(hk_macho_describe_loaded_image(img, 0, &image) == HK_MACHO_MALFORMED);
    assert(image.filetype == HK_MH_EXECUTE && image.uuid_present);
    printf("  describes-32-bit-loaded-image: PASS\n");
}

int main(void) {
    test_both_openings_read_the_same_tables();
    test_loaded_tables_are_found_through_linkedit();
    test_symbol_table_ranges_validated();
    test_misaligned_image();
    test_loaded_tables_must_lie_in_linkedit();
    test_chained_fixups_range_validated_and_absent();
    test_header_refusals();
    test_slice_selection();
    test_load_commands();
    test_malformed_load_commands();
    test_segments();
    test_code_classification();
    test_section_array_must_fit_in_cmdsize();
    test_no_more_sections_than_an_nlist_can_name();
    test_bounded_string_lookup();
    test_image_span();
    test_describe_refusals();
    test_describes_32_bit_loaded_image();
    printf("all mach-o tests passed\n");
    return 0;
}
