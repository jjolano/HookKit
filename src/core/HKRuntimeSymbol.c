#include "HKRuntimeInternal.h"

#include "../internal/HKPointerAuth.h"
#include "../resolvers/HKSymbolResolve.h"

#if defined(__LP64__)

typedef struct {
    const char *symbol_name;
    void *address;
    bool unclassified;
} symbol_lookup_t;

// On arm64e a code address must be returned signed and a data address must not,
// so a symbol whose section cannot be found is refused.
static bool sign_if_code(const hk_macho_image_t *image,
                         const hk_symbol_resolution_t *symbol, void **out_address) {
    bool is_code = false;
    hk_macho_status_t status = HK_MACHO_OK;
    if (symbol->n_sect != 0) {
        status = hk_macho_section_is_code(image, symbol->n_sect, &is_code);
    } else if ((symbol->export_flags & HK_EXPORT_FLAGS_KIND_MASK) !=
               HK_EXPORT_FLAGS_KIND_ABSOLUTE) {
        status = hk_macho_address_is_code(image, symbol->address, &is_code);
    }
    *out_address = (void *)(is_code ? hk_pac_make_callable(symbol->address)
                                    : symbol->address);
    return status == HK_MACHO_OK;
}

static bool find_in_image(void *opaque, const hk_image_entry_t *entry) {
    symbol_lookup_t *lookup = opaque;
    hk_macho_image_t image;
    hk_symbol_sources_t sources;
    hk_symbol_resolution_t symbol;
    if (hk_macho_open_loaded(entry->header, entry->slide, &image) != HK_MACHO_OK ||
        hk_symbol_sources(&image, &sources) != HK_RESOLVE_OK ||
        hk_resolve_symbol(&sources, lookup->symbol_name, HK_SYMBOL_NAME_C,
                          HK_SYMBOL_VISIBILITY_PRIVATE_ALLOWED, &symbol) !=
            HK_RESOLVE_OK ||
        symbol.address == 0) {
        return true;
    }
    lookup->unclassified = !sign_if_code(&image, &symbol, &lookup->address);
    return false;
}

#endif  // __LP64__

hk_status_t hk_runtime_find_symbol(hk_runtime_t *runtime, const char *image_path,
                                   const char *symbol_name, void **out_address) {
    if (out_address) {
        *out_address = NULL;
    }
    if (!runtime || !symbol_name || !symbol_name[0] || !out_address) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
#if defined(__LP64__)
    const hk_image_selector_t selector = {
        .struct_size = sizeof(selector),
        .struct_version = HK_ABI_VERSION_3_0,
        .kind = image_path ? HK_IMAGE_EXACT_PATH : HK_IMAGE_ANY_LOADED,
        .path = image_path,
    };
    symbol_lookup_t lookup = { .symbol_name = symbol_name };
    hk_image_catalog_match(runtime->catalog, &selector, find_in_image, &lookup);
    if (!lookup.unclassified) {
        *out_address = lookup.address;
    }
#else
    *out_address = hk_platform_find_symbol(image_path, symbol_name);
#endif
    return *out_address ? HK_STATUS_OK : HK_STATUS_UNAVAILABLE;
}
