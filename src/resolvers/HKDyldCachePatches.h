// dyld's patch table: for every export of a shared-cache image, the pointer
// slots across the cache that were bound to it when the cache was built.

#ifndef HK_RESOLVERS_DYLD_CACHE_PATCHES_H
#define HK_RESOLVERS_DYLD_CACHE_PATCHES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../internal/HKPointerAuth.h"
#include "HKMachO.h"

typedef enum {
    HK_CACHE_PATCH_OK = 0,
    HK_CACHE_PATCH_NO_METADATA,  // the cache predates patch tables
    HK_CACHE_PATCH_MALFORMED,
    HK_CACHE_PATCH_UNSUPPORTED,
    // Some uses are slots shared by every image, which the caller did not want.
    HK_CACHE_PATCH_SCOPE_UNREPRESENTABLE,
    HK_CACHE_PATCH_OUT_OF_MEMORY,
} hk_cache_patch_status_t;

typedef struct {
    const void *cache_base;
    size_t cache_size;
    // The live cache cannot change, so what is worked out from it is kept for
    // the life of the process.
    bool is_live;
    // The importer. It must lie in the cache, with `path` and, when given,
    // `uuid` as the cache lists them.
    const hk_macho_image_t *image;
    const char *image_path;
    const uint8_t *uuid;
    bool include_shared_got;
} hk_cache_patch_target_t;

// A pointer slot that reaches an imported symbol, and how its value is formed.
typedef struct {
    uintptr_t address;
    hk_pac_schema_t schema;
    int64_t addend;
    bool weak_import;
} hk_import_use_t;

// Visits the importer's uses of the symbol.
typedef void (*hk_import_use_visit_fn)(void *ctx, const hk_import_use_t *use);
hk_cache_patch_status_t hk_dyld_cache_iterate_symbol_uses(
    const hk_cache_patch_target_t *target,
    const hk_symbol_candidates_t *candidates, hk_import_use_visit_fn visit,
    void *ctx);

#endif // HK_RESOLVERS_DYLD_CACHE_PATCHES_H
