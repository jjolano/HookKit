// Resolves a name in one image to a runtime address, choosing between its
// export trie and its symbol table.

#ifndef HK_RESOLVERS_SYMBOL_RESOLVE_H
#define HK_RESOLVERS_SYMBOL_RESOLVE_H

#include "HKExportTrie.h"
#include "HKMachO.h"

typedef enum {
    HK_RESOLVE_OK = 0,
    HK_RESOLVE_NOT_FOUND,
    HK_RESOLVE_INVALID_NAME,
    HK_RESOLVE_MALFORMED_IMAGE,
    HK_RESOLVE_REEXPORT,  // the image re-exports it from another one
} hk_resolve_status_t;

typedef enum {
    HK_RESOLVE_SOURCE_EXPORT_TRIE = 1,
    HK_RESOLVE_SOURCE_SYMBOL_TABLE,
} hk_resolve_source_t;

// Either may be absent, with a zero size or count.
typedef struct {
    hk_symbol_table_view_t symbol_table;
    const uint8_t *export_trie;
    size_t export_trie_size;
    uintptr_t header_address;
    uintptr_t slide;
} hk_symbol_sources_t;

typedef struct {
    uintptr_t address;
    hk_resolve_source_t source;
    uint8_t n_sect;         // from the symbol table; 0 otherwise
    uint64_t export_flags;  // from the export trie; 0 otherwise
} hk_symbol_resolution_t;

// OK also for an image with neither source.
hk_resolve_status_t hk_symbol_sources(const hk_macho_image_t *image,
                                      hk_symbol_sources_t *out_sources);

// EXPORTED_ONLY trusts the trie alone if there is one, since a symbol missing
// from it is not exported; without one, the table's external symbols stand in.
// ANY prefers the trie and PRIVATE_ALLOWED the table, each falling back to the
// other and then to the shared cache's local symbols.
hk_resolve_status_t hk_resolve_symbol(const hk_symbol_sources_t *sources,
                                      const char *name,
                                      hk_symbol_name_convention_t convention,
                                      hk_symbol_visibility_t visibility,
                                      hk_symbol_resolution_t *out_resolution);

#endif // HK_RESOLVERS_SYMBOL_RESOLVE_H
