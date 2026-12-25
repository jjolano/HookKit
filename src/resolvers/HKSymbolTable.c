#include "HKSymbolTable.h"

#include <string.h>

#include "HKMachO.h"

bool hk_symbol_build_candidates(const char *name,
                                hk_symbol_name_convention_t convention,
                                hk_symbol_candidates_t *out) {
    const size_t length = name ? strlen(name) : 0;
    if (length == 0 || length > HK_SYMBOL_MAX_NAME) {
        return false;
    }
    out->names[0] = name;
    out->count = 1;
    if (convention != HK_SYMBOL_NAME_MACHO_EXACT) {
        out->underscored[0] = '_';
        memcpy(out->underscored + 1, name, length + 1);
        out->names[out->count++] = out->underscored;
    }
    return true;
}

// Index of the matching candidate, or `count` for none.
static unsigned candidate_index(const hk_symbol_candidates_t *candidates,
                                const char *name) {
    unsigned i = 0;
    while (i < candidates->count && strcmp(candidates->names[i], name) != 0) {
        i++;
    }
    return i;
}

bool hk_symbol_candidates_contain(const hk_symbol_candidates_t *candidates,
                                  const char *name) {
    return candidate_index(candidates, name) < candidates->count;
}

const char *hk_symbol_table_name(const hk_symbol_table_view_t *view, uint32_t index) {
    return index < view->nlist_count
        ? hk_macho_string_in(view->strings, view->strings_size, view->nlist[index].n_strx)
        : NULL;
}

bool hk_symbol_table_find(const hk_symbol_table_view_t *view,
                          const hk_symbol_candidates_t *candidates,
                          bool exported_only, hk_symbol_match_t *out_match) {
    unsigned best = candidates->count;
    for (uint32_t i = 0; i < view->nlist_count && best > 0; i++) {
        const hk_macho_nlist64_t *symbol = &view->nlist[i];
        // The STAB test comes first: some debug types also read as HK_N_SECT.
        if ((symbol->n_type & HK_N_STAB) != 0 ||
            (symbol->n_type & HK_N_TYPE) != HK_N_SECT ||
            symbol->n_value == 0 ||
            (exported_only && (symbol->n_type & HK_N_EXT) == 0)) {
            continue;
        }
        const char *name = hk_symbol_table_name(view, i);
        const unsigned index = name ? candidate_index(candidates, name)
                                    : candidates->count;
        if (index < best) {
            best = index;
            *out_match = (hk_symbol_match_t){ symbol->n_value, symbol->n_sect };
        }
    }
    return best < candidates->count;
}
