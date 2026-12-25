// Searches a Mach-O symbol table, and defines what counts as a match for a
// name wherever symbols are looked up.

#ifndef HK_RESOLVERS_SYMBOL_TABLE_H
#define HK_RESOLVERS_SYMBOL_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../../include/HookKit/HookKitTargets.h"

// nlist_64
typedef struct {
    uint32_t n_strx;
    uint8_t  n_type;
    uint8_t  n_sect;
    uint16_t n_desc;
    uint64_t n_value;
} hk_macho_nlist64_t;

#define HK_N_STAB 0xe0u  // any of these bits marks a debug record
#define HK_N_TYPE 0x0eu
#define HK_N_EXT  0x01u
#define HK_N_SECT 0xeu   // a HK_N_TYPE value: defined in section n_sect

// Borrows the tables.
typedef struct {
    const hk_macho_nlist64_t *nlist;
    uint32_t nlist_count;
    const uint8_t *strings;
    size_t strings_size;
} hk_symbol_table_view_t;

#define HK_SYMBOL_MAX_NAME 1024u

// The spellings a name may have in an image: as given, then with the underscore
// linkers prepend. MACHO_EXACT names are already in linker form.
typedef struct {
    const char *names[2];
    unsigned count;
    char underscored[HK_SYMBOL_MAX_NAME + 2];
} hk_symbol_candidates_t;

// False for a NULL or empty name or one over HK_SYMBOL_MAX_NAME. Points into both
// `name` and *out.
bool hk_symbol_build_candidates(const char *name,
                                hk_symbol_name_convention_t convention,
                                hk_symbol_candidates_t *out_candidates);
bool hk_symbol_candidates_contain(const hk_symbol_candidates_t *candidates,
                                  const char *name);

typedef struct {
    uint64_t n_value;  // the slide is not applied
    uint8_t n_sect;
} hk_symbol_match_t;

// The name of the entry, or NULL if either is out of bounds.
const char *hk_symbol_table_name(const hk_symbol_table_view_t *view, uint32_t index);

// Finds a symbol that has an address: debug records and undefined or absolute
// symbols never match. An earlier candidate wins over a later one, then an
// earlier table entry.
bool hk_symbol_table_find(const hk_symbol_table_view_t *view,
                          const hk_symbol_candidates_t *candidates,
                          bool exported_only, hk_symbol_match_t *out_match);

#endif // HK_RESOLVERS_SYMBOL_TABLE_H
