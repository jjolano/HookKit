// LC_DYLD_CHAINED_FIXUPS: the symbols an image imports and, by walking the
// chains threaded through its data pages, the pointer slots bound to them.
// Decoded with shifts and masks because the compiler's bitfield layout is not
// part of the format; the tests compare the result with Apple's own structs.

#ifndef HK_RESOLVERS_CHAINED_FIXUPS_H
#define HK_RESOLVERS_CHAINED_FIXUPS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../internal/HKPointerAuth.h"

#define HK_CHAINED_HEADER_SIZE 28u

// imports_format
#define HK_CHAINED_IMPORT          1u
#define HK_CHAINED_IMPORT_ADDEND   2u
#define HK_CHAINED_IMPORT_ADDEND64 3u

// pointer_format. The others are for kernels, firmware or 32-bit images.
#define HK_CHAINED_PTR_ARM64E            1u
#define HK_CHAINED_PTR_64                2u
#define HK_CHAINED_PTR_64_OFFSET         6u
#define HK_CHAINED_PTR_ARM64E_USERLAND   9u
#define HK_CHAINED_PTR_ARM64E_USERLAND24 12u

// page_start[]
#define HK_CHAINED_PTR_START_NONE  0xFFFFu
#define HK_CHAINED_PTR_START_MULTI 0x8000u  // the rest indexes a list of starts
#define HK_CHAINED_PTR_START_LAST  0x8000u  // ends such a list

#define HK_CHAINED_STARTS_IN_SEGMENT_HEADER 22u

typedef enum {
    HK_CHAINED_OK = 0,
    HK_CHAINED_MALFORMED,
    HK_CHAINED_UNSUPPORTED,  // a version or encoding this parser does not know
} hk_chained_status_t;

// Borrows the payload.
typedef struct {
    const uint8_t *blob;
    size_t size;
    uint32_t starts_offset;
    uint32_t imports_offset;
    uint32_t symbols_offset;
    uint32_t imports_count;
    uint32_t imports_format;
} hk_chained_fixups_t;

hk_chained_status_t hk_chained_fixups_parse(const uint8_t *blob, size_t size,
                                            hk_chained_fixups_t *out_fixups);

typedef struct {
    const char *symbol_name;
    bool weak_import;
    int64_t addend;
} hk_chained_import_t;

// MALFORMED also for an index past the end.
hk_chained_status_t hk_chained_import_at(const hk_chained_fixups_t *fixups,
                                         uint32_t index,
                                         hk_chained_import_t *out_import);

typedef struct {
    uint64_t image_offset;  // of the slot, from the start of the image
    uint32_t import_index;
    hk_pac_schema_t schema;
    int64_t addend;         // on top of the import's own
} hk_chained_bind_t;

// Where one of the image's segments, in load-command order, lies in the file.
typedef struct {
    uint64_t image_offset;
    uint64_t file_offset;
    uint64_t file_size;
} hk_chained_segment_t;

// Visits the slots bound to imports; false stops early. The chains only exist
// in the file: dyld overwrites them while loading.
typedef bool (*hk_chained_bind_visit_fn)(void *ctx, const hk_chained_bind_t *bind);
hk_chained_status_t hk_chained_fixups_iterate_binds(
    const hk_chained_fixups_t *fixups, const uint8_t *file, size_t file_size,
    const hk_chained_segment_t *segments, uint32_t segment_count,
    hk_chained_bind_visit_fn visit, void *ctx);

#endif // HK_RESOLVERS_CHAINED_FIXUPS_H
