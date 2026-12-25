// Which of an image's two sources hk_resolve_symbol answers from, and how
// hk_symbol_sources finds them.

#include <assert.h>
#include <stdio.h>

#include "macho_builder.h"
#include "../../src/resolvers/HKSymbolResolve.h"

#define HDR_ADDR ((uintptr_t)0x10000)
#define SLIDE    ((uintptr_t)0x20000)

static const char k_strings[] =
    "\0_in_both\0_only_local\0_malloc\0__hidden\0_only_symtab\0malloc";

static const hk_macho_nlist64_t k_nlist[] = {
    {1,  HK_N_SECT | HK_N_EXT, 1, 0, 0x5000},  // _in_both
    {10, HK_N_SECT,            1, 0, 0x6000},  // _only_local
    {22, HK_N_SECT | HK_N_EXT, 1, 0, 0x7000},  // _malloc
    {30, HK_N_SECT | HK_N_EXT, 1, 0, 0x8000},  // __hidden
    {39, HK_N_SECT | HK_N_EXT, 1, 0, 0x9000},  // _only_symtab
    {52, HK_N_SECT | HK_N_EXT, 1, 0, 0xA000},  // malloc
};

// A trie exporting one regular or absolute symbol.
static size_t export_trie(uint8_t *b, const char *name, uint8_t flags, uint64_t address) {
    uint8_t term[11] = { flags };
    size_t len = 1;
    do {
        term[len++] = (uint8_t)((address & 0x7f) | (address > 0x7f ? 0x80 : 0));
        address >>= 7;
    } while (address);
    return mb_trie(b, name, term, len);
}

static hk_symbol_sources_t make_sources(const uint8_t *trie, size_t trie_size,
                                        bool with_symbol_table) {
    hk_symbol_sources_t s = {
        .export_trie = trie,
        .export_trie_size = trie_size,
        .header_address = HDR_ADDR,
        .slide = SLIDE,
    };
    if (with_symbol_table) {
        s.symbol_table = (hk_symbol_table_view_t){
            .nlist = k_nlist,
            .nlist_count = sizeof(k_nlist) / sizeof(k_nlist[0]),
            .strings = (const uint8_t *)k_strings,
            .strings_size = sizeof(k_strings),
        };
    }
    return s;
}

static hk_resolve_status_t resolve(const hk_symbol_sources_t *sources, const char *name,
                                   hk_symbol_visibility_t visibility,
                                   hk_symbol_resolution_t *r) {
    return hk_resolve_symbol(sources, name, HK_SYMBOL_NAME_C, visibility, r);
}

// The same name has a different address in each source, so the address tells
// which one answered.
static void test_visibility_selects_source(void) {
    uint8_t trie[64];
    hk_symbol_sources_t s = make_sources(trie, export_trie(trie, "_in_both", 0, 0x100), true);
    hk_symbol_resolution_t r;

    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == HDR_ADDR + 0x100);

    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_SYMBOL_TABLE && r.address == SLIDE + 0x5000);
    assert(r.n_sect == 1);

    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_EXPORTED_ONLY, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == HDR_ADDR + 0x100);
    puts("  visibility-selects-source: PASS");
}

static void test_fallbacks(void) {
    uint8_t trie[64];
    hk_symbol_sources_t s = make_sources(trie, export_trie(trie, "_trie_only", 0, 0x300), true);
    hk_symbol_resolution_t r;

    // A trie is the authority on exports, so EXPORTED_ONLY stops there.
    assert(resolve(&s, "_only_symtab", HK_SYMBOL_VISIBILITY_EXPORTED_ONLY, &r) ==
           HK_RESOLVE_NOT_FOUND);
    assert(resolve(&s, "_only_symtab", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_SYMBOL_TABLE && r.address == SLIDE + 0x9000);
    assert(resolve(&s, "_trie_only", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == HDR_ADDR + 0x300);

    // Without one, the table's external symbols stand in.
    s = make_sources(NULL, 0, true);
    assert(resolve(&s, "_only_symtab", HK_SYMBOL_VISIBILITY_EXPORTED_ONLY, &r) == HK_RESOLVE_OK);
    assert(r.address == SLIDE + 0x9000);
    assert(resolve(&s, "_only_local", HK_SYMBOL_VISIBILITY_EXPORTED_ONLY, &r) ==
           HK_RESOLVE_NOT_FOUND);
    assert(resolve(&s, "_only_local", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(r.address == SLIDE + 0x6000);

    s = make_sources(NULL, 0, false);
    for (int v = HK_SYMBOL_VISIBILITY_EXPORTED_ONLY; v <= HK_SYMBOL_VISIBILITY_ANY; v++) {
        assert(resolve(&s, "_x", (hk_symbol_visibility_t)v, &r) == HK_RESOLVE_NOT_FOUND);
    }
    puts("  fallbacks: PASS");
}

static void test_name_forms(void) {
    uint8_t trie[64];
    hk_symbol_sources_t s = make_sources(trie, export_trie(trie, "_malloc", 0, 0x400), false);
    hk_symbol_resolution_t r;
    assert(resolve(&s, "malloc", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.address == HDR_ADDR + 0x400);

    s = make_sources(NULL, 0, true);
    // The name as given wins over the underscored one.
    assert(resolve(&s, "malloc", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.address == SLIDE + 0xA000);
    // C's _hidden is __hidden: an underscore does not suppress the prefix.
    assert(resolve(&s, "_hidden", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.address == SLIDE + 0x8000);

    assert(hk_resolve_symbol(&s, "_malloc", HK_SYMBOL_NAME_MACHO_EXACT,
                             HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.address == SLIDE + 0x7000);
    assert(hk_resolve_symbol(&s, "only_symtab", HK_SYMBOL_NAME_MACHO_EXACT,
                             HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_NOT_FOUND);
    puts("  name-forms: PASS");
}

static void test_reexport_and_absolute_exports(void) {
    uint8_t trie[64];
    const uint8_t reexport[] = { HK_EXPORT_FLAGS_REEXPORT, 1, 0 };
    hk_symbol_sources_t s =
        make_sources(trie, mb_trie(trie, "_re", reexport, sizeof(reexport)), true);
    hk_symbol_resolution_t r;
    assert(resolve(&s, "_re", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_REEXPORT);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == 0);
    assert(r.export_flags & HK_EXPORT_FLAGS_REEXPORT);

    s = make_sources(trie, export_trie(trie, "_abs", HK_EXPORT_FLAGS_KIND_ABSOLUTE, 0x1234),
                     false);
    assert(resolve(&s, "_abs", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.address == 0x1234);
    puts("  reexport-and-absolute-exports: PASS");
}

static void test_malformed_trie(void) {
    const uint8_t trie[] = { 0x00, 0x01, '_' };  // edge never terminates
    hk_symbol_sources_t s = make_sources(trie, sizeof(trie), true);
    hk_symbol_resolution_t r;
    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_MALFORMED_IMAGE);
    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_EXPORTED_ONLY, &r) ==
           HK_RESOLVE_MALFORMED_IMAGE);
    // PRIVATE_ALLOWED only reaches the trie when the table lacks the name.
    assert(resolve(&s, "_in_both", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(resolve(&s, "_absent", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) ==
           HK_RESOLVE_MALFORMED_IMAGE);
    puts("  malformed-trie: PASS");
}

static void test_name_bounds(void) {
    hk_symbol_sources_t s = make_sources(NULL, 0, true);
    hk_symbol_resolution_t r;
    char name[HK_SYMBOL_MAX_NAME + 2];
    memset(name, 'a', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';

    assert(resolve(&s, name, HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_INVALID_NAME);
    name[HK_SYMBOL_MAX_NAME] = '\0';
    assert(resolve(&s, name, HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_NOT_FOUND);
    assert(resolve(&s, "", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_INVALID_NAME);
    puts("  name-bounds: PASS");
}

static void test_sources_from_file_image(void) {
    //   [32,56) LC_SYMTAB   [56,72) LC_DYLD_EXPORTS_TRIE
    //   [72,88) one nlist   [88,104) strings   [104,..) trie
    _Alignas(8) uint8_t img[256] = {0};
    const size_t trie_size = export_trie(img + 104, "_exported", 0, 0x11);
    mb_header(img, HK_MH_MAGIC_64, 2, HK_SYMTAB_COMMAND_SIZE + HK_LINKEDIT_DATA_CMD_SIZE);
    mb_symtab(img, 32, 72, 1, 88, 16);
    mb_linkedit_data(img, 56, HK_LC_DYLD_EXPORTS_TRIE, 104, (uint32_t)trie_size);
    mb_nlist(img, 72, 1, HK_N_SECT, 1, 0x3000);
    memcpy(img + 88, "\0_priv", 7);

    hk_macho_image_t image;
    hk_symbol_sources_t s;
    hk_symbol_resolution_t r;
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    assert(hk_symbol_sources(&image, &s) == HK_RESOLVE_OK);
    assert(resolve(&s, "exported", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == (uintptr_t)img + 0x11);
    assert(resolve(&s, "priv", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_SYMBOL_TABLE && r.address == (uintptr_t)img + 0x3000);

    // A table declared past the file.
    mb_symtab(img, 32, 72, 1000, 88, 16);
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    assert(hk_symbol_sources(&image, &s) == HK_RESOLVE_MALFORMED_IMAGE);

    // No tables at all is not an error.
    mb_header(img, HK_MH_MAGIC_64, 0, 0);
    assert(hk_macho_open_file(img, sizeof(img), &image) == HK_MACHO_OK);
    assert(hk_symbol_sources(&image, &s) == HK_RESOLVE_OK);
    assert(resolve(&s, "_x", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_NOT_FOUND);
    puts("  sources-from-file-image: PASS");
}

// The tables are reached through __LINKEDIT, whose address and file offsets
// differ here, so using a file offset directly would miss them.
static void test_sources_from_loaded_image(void) {
    _Alignas(8) uint8_t img[0x400] = {0};
    const uint64_t vmaddr = 0x100000000ull;
    const size_t trie_size = export_trie(img + 0x1C0, "_lexp", 0, 0x22);
    mb_header(img, HK_MH_MAGIC_64, 4,
              2 * HK_SEGMENT_COMMAND_64_SIZE + HK_SYMTAB_COMMAND_SIZE +
                  HK_LINKEDIT_DATA_CMD_SIZE);
    mb_segment(img, 32, "__TEXT", vmaddr, 0x140, 0, 0x40, 0);
    mb_segment(img, 104, "__LINKEDIT", vmaddr + 0x140, 0x200, 0x40, 0x200, 0);
    mb_symtab(img, 176, 0x80, 1, 0x90, 16);        // img + 0x180, img + 0x190
    mb_linkedit_data(img, 200, HK_LC_DYLD_EXPORTS_TRIE, 0xC0, (uint32_t)trie_size);
    mb_nlist(img, 0x180, 1, HK_N_SECT, 1, 0x4000);
    memcpy(img + 0x190, "\0_lpriv", 8);

    const uintptr_t slide = (uintptr_t)img - (uintptr_t)vmaddr;
    hk_macho_image_t image;
    hk_symbol_sources_t s;
    hk_symbol_resolution_t r;
    assert(hk_macho_open_loaded(img, slide, &image) == HK_MACHO_OK);
    assert(hk_symbol_sources(&image, &s) == HK_RESOLVE_OK);
    assert(resolve(&s, "lexp", HK_SYMBOL_VISIBILITY_ANY, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_EXPORT_TRIE && r.address == (uintptr_t)img + 0x22);
    assert(resolve(&s, "lpriv", HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &r) == HK_RESOLVE_OK);
    assert(r.source == HK_RESOLVE_SOURCE_SYMBOL_TABLE && r.address == slide + 0x4000);
    puts("  sources-from-loaded-image: PASS");
}

int main(void) {
    test_visibility_selects_source();
    test_fallbacks();
    test_name_forms();
    test_reexport_and_absolute_exports();
    test_malformed_trie();
    test_name_bounds();
    test_sources_from_file_image();
    test_sources_from_loaded_image();
    puts("all symbol resolve tests passed");
    return 0;
}
