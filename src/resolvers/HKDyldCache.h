// The live dyld shared cache, and the offsets of its header fields.

#ifndef HK_RESOLVERS_DYLD_CACHE_H
#define HK_RESOLVERS_DYLD_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "HKSymbolTable.h"

// The header only ever grows, and its first mapping follows it: a field exists
// when it lies below the value at MAPPING_OFFSET.
#define HK_DYLD_CACHE_MAPPING_OFFSET     16u
#define HK_DYLD_CACHE_MAPPING_COUNT      20u
#define HK_DYLD_CACHE_IMAGES_OFFSET_OLD  24u
#define HK_DYLD_CACHE_LOCAL_SYMS_OFFSET  72u
#define HK_DYLD_CACHE_LOCAL_SYMS_SIZE    80u
#define HK_DYLD_CACHE_IMAGES_TEXT_OFFSET 136u
#define HK_DYLD_CACHE_IMAGES_TEXT_COUNT  144u
#define HK_DYLD_CACHE_PATCH_INFO_ADDR    152u
#define HK_DYLD_CACHE_PATCH_INFO_SIZE    160u
#define HK_DYLD_CACHE_FORMAT_FLAGS       220u
#define HK_DYLD_CACHE_SWIFT_OPTS_SIZE    384u
#define HK_DYLD_CACHE_IMAGES_OFFSET      448u
#define HK_DYLD_CACHE_IMAGES_COUNT       452u

// False when the process has no shared cache, always so on hosts.
bool hk_dyld_shared_cache_range(const void **out_base, size_t *out_size);
bool hk_dyld_cache_contains(const void *base, size_t size, const void *header);

// The local symbols of an image in the live cache. The image's own symbol
// table lacks them: they stay in the cache's files, unmapped.
bool hk_dyld_local_symbols(const void *header, hk_symbol_table_view_t *out_view);

#endif // HK_RESOLVERS_DYLD_CACHE_H
