#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/resolvers/HKSymbolTable.h"

// hk_macho_nlist64_t stands in for Apple's struct nlist_64.
_Static_assert(sizeof(hk_macho_nlist64_t) == 16, "nlist_64 is 16 bytes");
_Static_assert(offsetof(hk_macho_nlist64_t, n_strx) == 0, "n_strx first");
_Static_assert(offsetof(hk_macho_nlist64_t, n_type) == 4, "n_type at 4");
_Static_assert(offsetof(hk_macho_nlist64_t, n_sect) == 5, "n_sect at 5");
_Static_assert(offsetof(hk_macho_nlist64_t, n_desc) == 6, "n_desc at 6");
_Static_assert(offsetof(hk_macho_nlist64_t, n_value) == 8, "n_value at 8");

#define EXT_SECT (HK_N_SECT | HK_N_EXT)

static hk_macho_nlist64_t sym(uint32_t strx, uint8_t type, uint8_t sect, uint64_t value) {
    return (hk_macho_nlist64_t){ strx, type, sect, 0, value };
}

static const char k_strings[] = "\0_alpha\0alpha";
#define OFF_UNDERSCORED 1u
#define OFF_BARE        8u

static bool find_in(const hk_symbol_table_view_t *view, const char *name,
                    hk_symbol_name_convention_t convention, bool exported_only,
                    hk_symbol_match_t *match) {
    hk_symbol_candidates_t candidates;
    assert(hk_symbol_build_candidates(name, convention, &candidates));
    return hk_symbol_table_find(view, &candidates, exported_only, match);
}

static bool find(const hk_macho_nlist64_t *nl, uint32_t count, const char *name,
                 bool exported_only, hk_symbol_match_t *match) {
    const hk_symbol_table_view_t view = {
        nl, count, (const uint8_t *)k_strings, sizeof(k_strings),
    };
    return find_in(&view, name, HK_SYMBOL_NAME_C, exported_only, match);
}

static void test_candidates_by_convention(void) {
    const hk_symbol_name_convention_t linker_prefixed[] = {
        HK_SYMBOL_NAME_C, HK_SYMBOL_NAME_CXX_MANGLED, HK_SYMBOL_NAME_SWIFT_MANGLED,
    };
    hk_symbol_candidates_t c;
    for (size_t i = 0; i < 3; i++) {
        assert(hk_symbol_build_candidates("alpha", linker_prefixed[i], &c));
        assert(hk_symbol_candidates_contain(&c, "alpha"));
        assert(hk_symbol_candidates_contain(&c, "_alpha"));
        assert(!hk_symbol_candidates_contain(&c, "__alpha"));
    }
    assert(hk_symbol_build_candidates("alpha", HK_SYMBOL_NAME_MACHO_EXACT, &c));
    assert(hk_symbol_candidates_contain(&c, "alpha"));
    assert(!hk_symbol_candidates_contain(&c, "_alpha"));

    char name[HK_SYMBOL_MAX_NAME + 2];
    memset(name, 'a', sizeof(name));
    name[HK_SYMBOL_MAX_NAME + 1] = '\0';
    assert(!hk_symbol_build_candidates(name, HK_SYMBOL_NAME_C, &c));
    name[HK_SYMBOL_MAX_NAME] = '\0';
    assert(hk_symbol_build_candidates(name, HK_SYMBOL_NAME_C, &c));
    assert(!hk_symbol_build_candidates("", HK_SYMBOL_NAME_C, &c));
    assert(!hk_symbol_build_candidates(NULL, HK_SYMBOL_NAME_C, &c));  // a public request may
    printf("  candidates-by-convention: PASS\n");
}

static void test_match_and_preference(void) {
    const hk_macho_nlist64_t nl[] = {
        sym(OFF_UNDERSCORED, EXT_SECT, 1, 0),       // no address
        sym(OFF_UNDERSCORED, EXT_SECT, 2, 0x7000),
        sym(OFF_UNDERSCORED, EXT_SECT, 3, 0x8000),
        sym(OFF_BARE, EXT_SECT, 4, 0x9000),
    };
    hk_symbol_match_t m;
    // The first usable table entry, unslid.
    assert(find(nl, 3, "alpha", false, &m) && m.n_value == 0x7000 && m.n_sect == 2);
    assert(find(nl, 3, "_alpha", false, &m) && m.n_value == 0x7000);
    // The name as given beats the underscored one, wherever it sits.
    assert(find(nl, 4, "alpha", false, &m) && m.n_value == 0x9000 && m.n_sect == 4);
    assert(!find(nl, 4, "nosuch", false, &m));
    assert(!find(nl, 0, "alpha", false, &m));
    printf("  match-and-preference: PASS\n");
}

static void test_exported_only_rejects_local_symbol(void) {
    hk_macho_nlist64_t nl[] = { sym(OFF_UNDERSCORED, HK_N_SECT, 1, 0x4000) };
    hk_symbol_match_t m;
    assert(!find(nl, 1, "alpha", true, &m));
    assert(find(nl, 1, "alpha", false, &m) && m.n_value == 0x4000);
    nl[0].n_type = EXT_SECT;
    assert(find(nl, 1, "alpha", true, &m) && m.n_value == 0x4000);
    printf("  exported-only-rejects-local-symbol: PASS\n");
}

static void test_entries_without_an_address_rejected(void) {
    const hk_macho_nlist64_t nl[] = {
        // Debug records whose type bits also read as N_SECT.
        sym(OFF_UNDERSCORED, 0x2e, 1, 0x4000),            // N_BNSYM
        sym(OFF_UNDERSCORED, 0x4e, 1, 0x4000),            // N_ENSYM
        sym(OFF_UNDERSCORED, 0x0 | HK_N_EXT, 0, 0),       // undefined
        sym(OFF_UNDERSCORED, 0x2 | HK_N_EXT, 0, 0x1234),  // absolute
        sym(OFF_UNDERSCORED, 0xa | HK_N_EXT, 0, 0x1234),  // indirect
        sym(OFF_UNDERSCORED, EXT_SECT, 1, 0),             // no address
        sym(0, EXT_SECT, 1, 0x4000),                      // unnamed
        sym(99999, EXT_SECT, 1, 0x4000),                  // name outside the table
    };
    hk_symbol_match_t m;
    assert(!find(nl, sizeof(nl) / sizeof(nl[0]), "alpha", false, &m));
    printf("  entries-without-an-address-rejected: PASS\n");
}

// Exact-size heap tables, so a read past the end is visible to ASan.
static void test_string_table_bounds(void) {
    const hk_macho_nlist64_t nl[] = { sym(1, EXT_SECT, 1, 0x4000) };
    for (size_t size = 6; size <= 7; size++) {
        uint8_t *strings = malloc(size);
        assert(strings);
        memcpy(strings, "\0_abcd", size);  // 6 bytes leave it unterminated
        const hk_symbol_table_view_t view = { nl, 1, strings, size };
        hk_symbol_match_t m;
        const bool terminated = size == 7;
        assert(find_in(&view, "_abcd", HK_SYMBOL_NAME_MACHO_EXACT, false, &m) == terminated);
        assert(find_in(&view, "abcd", HK_SYMBOL_NAME_C, false, &m) == terminated);
        free(strings);
    }
    const hk_symbol_table_view_t no_strings = { nl, 1, (const uint8_t *)k_strings, 0 };
    hk_symbol_match_t m;
    assert(!find_in(&no_strings, "alpha", HK_SYMBOL_NAME_C, false, &m));
    printf("  string-table-bounds: PASS\n");
}

int main(void) {
    test_candidates_by_convention();
    test_match_and_preference();
    test_exported_only_rejects_local_symbol();
    test_entries_without_an_address_rejected();
    test_string_table_bounds();
    printf("all symbol table tests passed\n");
    return 0;
}
