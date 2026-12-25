// Finds the pointer slots through which one loaded image reaches an imported
// symbol. Reads only.
//
// Three kinds of image say this in three ways. A shared-cache image has lost
// its own binding data, but dyld's patch table lists every use of an export.
// An image with chained fixups had its chains overwritten while loading, so
// they are read from the original file. Older images keep LC_DYSYMTAB.

#ifndef HK_ENGINES_REBIND_USES_H
#define HK_ENGINES_REBIND_USES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../resolvers/HKDyldCachePatches.h"

// Reported to callers as error codes.
typedef enum {
    HK_REBIND_OK = 0,
    HK_REBIND_NOT_FOUND = 1,
    HK_REBIND_INVALID_ARGUMENT = 2,
    HK_REBIND_MALFORMED_IMAGE = 3,
    HK_REBIND_METADATA_UNAVAILABLE = 5,
    HK_REBIND_PAC_MISMATCH = 6,
    HK_REBIND_UNSUPPORTED_FORMAT = 7,
    HK_REBIND_SCOPE_UNREPRESENTABLE = 8,
    HK_REBIND_OUT_OF_MEMORY = 9,
} hk_rebind_status_t;

typedef struct {
    const void *header;
    uintptr_t slide;
    const char *path;
    bool uuid_present;
    uint8_t uuid[16];
    // Slots shared by the whole cache belong to no single importer. They are
    // only acceptable when every image is in scope.
    bool include_shared_cache_got;
    // Replace the file at `path` and the live shared cache, for tests.
    const void *file_image;
    size_t file_image_size;
    const void *cache_base;
    size_t cache_size;
} hk_rebind_image_t;

typedef struct {
    hk_import_use_t *items;  // free() when done
    size_t count;
    size_t capacity;
    size_t next_repeat;
} hk_import_use_list_t;

// Adds the image's uses of the symbol to the list, each slot once. OK without
// adding any when the image does not import it.
hk_rebind_status_t hk_rebind_find_uses(const hk_rebind_image_t *image,
                                       const char *symbol_name,
                                       hk_symbol_name_convention_t convention,
                                       hk_import_use_list_t *uses);

#endif // HK_ENGINES_REBIND_USES_H
