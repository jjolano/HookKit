#include "HKSymbolResolve.h"

#include "HKDyldCache.h"

hk_resolve_status_t hk_symbol_sources(const hk_macho_image_t *image,
                                      hk_symbol_sources_t *out_sources) {
    *out_sources = (hk_symbol_sources_t){
        .header_address = (uintptr_t)image->base,
        .slide = image->slide,
    };
    const hk_macho_status_t table =
        hk_macho_symbol_table(image, &out_sources->symbol_table);
    const hk_macho_status_t trie = hk_macho_export_trie(
        image, &out_sources->export_trie, &out_sources->export_trie_size);
    return (table == HK_MACHO_OK || table == HK_MACHO_NOT_FOUND) &&
                   (trie == HK_MACHO_OK || trie == HK_MACHO_NOT_FOUND)
               ? HK_RESOLVE_OK : HK_RESOLVE_MALFORMED_IMAGE;
}

static hk_resolve_status_t find_export(const hk_symbol_sources_t *sources,
                                       const hk_symbol_candidates_t *candidates,
                                       hk_symbol_resolution_t *out) {
    if (sources->export_trie_size == 0) {
        return HK_RESOLVE_NOT_FOUND;
    }
    for (unsigned i = 0; i < candidates->count; i++) {
        hk_export_symbol_t symbol;
        const hk_export_status_t status = hk_export_trie_find(
            sources->export_trie, sources->export_trie_size, candidates->names[i],
            &symbol);
        if (status == HK_EXPORT_NOT_FOUND) {
            continue;
        }
        if (status == HK_EXPORT_MALFORMED) {
            return HK_RESOLVE_MALFORMED_IMAGE;
        }
        *out = (hk_symbol_resolution_t){
            .source = HK_RESOLVE_SOURCE_EXPORT_TRIE,
            .export_flags = symbol.flags,
        };
        if (status == HK_EXPORT_REEXPORT) {
            return HK_RESOLVE_REEXPORT;
        }
        const bool is_absolute = (symbol.flags & HK_EXPORT_FLAGS_KIND_MASK) ==
                                 HK_EXPORT_FLAGS_KIND_ABSOLUTE;
        out->address = (uintptr_t)symbol.address +
                       (is_absolute ? 0 : sources->header_address);
        return HK_RESOLVE_OK;
    }
    return HK_RESOLVE_NOT_FOUND;
}

static hk_resolve_status_t find_in_table(const hk_symbol_table_view_t *table,
                                         uintptr_t slide,
                                         const hk_symbol_candidates_t *candidates,
                                         bool exported_only,
                                         hk_symbol_resolution_t *out) {
    hk_symbol_match_t match;
    if (!hk_symbol_table_find(table, candidates, exported_only, &match)) {
        return HK_RESOLVE_NOT_FOUND;
    }
    *out = (hk_symbol_resolution_t){
        .source = HK_RESOLVE_SOURCE_SYMBOL_TABLE,
        .address = (uintptr_t)match.n_value + slide,
        .n_sect = match.n_sect,
    };
    return HK_RESOLVE_OK;
}

hk_resolve_status_t hk_resolve_symbol(const hk_symbol_sources_t *sources,
                                      const char *name,
                                      hk_symbol_name_convention_t convention,
                                      hk_symbol_visibility_t visibility,
                                      hk_symbol_resolution_t *out) {
    *out = (hk_symbol_resolution_t){0};
    hk_symbol_candidates_t candidates;
    if (!hk_symbol_build_candidates(name, convention, &candidates)) {
        return HK_RESOLVE_INVALID_NAME;
    }
    if (visibility == HK_SYMBOL_VISIBILITY_EXPORTED_ONLY) {
        return sources->export_trie_size != 0
            ? find_export(sources, &candidates, out)
            : find_in_table(&sources->symbol_table, sources->slide, &candidates, true, out);
    }

    hk_resolve_status_t status;
    if (visibility == HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED) {
        status = find_in_table(&sources->symbol_table, sources->slide, &candidates,
                               false, out);
        if (status == HK_RESOLVE_NOT_FOUND) {
            status = find_export(sources, &candidates, out);
        }
    } else {
        status = find_export(sources, &candidates, out);
        if (status == HK_RESOLVE_NOT_FOUND) {
            status = find_in_table(&sources->symbol_table, sources->slide, &candidates,
                                   false, out);
        }
    }
    hk_symbol_table_view_t local;
    if (status == HK_RESOLVE_NOT_FOUND &&
        hk_dyld_local_symbols((const void *)sources->header_address, &local)) {
        status = find_in_table(&local, sources->slide, &candidates, false, out);
    }
    return status;
}
