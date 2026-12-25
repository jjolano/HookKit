#include "HKChainedFixups.h"

#include "HKByteOrder.h"
#include "HKMachO.h"

static uint32_t import_size(uint32_t format) {
    switch (format) {
    case HK_CHAINED_IMPORT:          return 4;
    case HK_CHAINED_IMPORT_ADDEND:   return 8;
    case HK_CHAINED_IMPORT_ADDEND64: return 16;
    default:                         return 0;
    }
}

hk_chained_status_t hk_chained_fixups_parse(const uint8_t *blob, size_t size,
                                            hk_chained_fixups_t *out_fixups) {
    if (size < HK_CHAINED_HEADER_SIZE) {
        return HK_CHAINED_MALFORMED;
    }
    const uint32_t version = hk_read_u32(blob);
    const uint32_t symbols_format = hk_read_u32(blob + 24);  // 1 is zlib
    *out_fixups = (hk_chained_fixups_t){
        .blob = blob,
        .size = size,
        .starts_offset = hk_read_u32(blob + 4),
        .imports_offset = hk_read_u32(blob + 8),
        .symbols_offset = hk_read_u32(blob + 12),
        .imports_count = hk_read_u32(blob + 16),
        .imports_format = hk_read_u32(blob + 20),
    };
    const uint32_t entry_size = import_size(out_fixups->imports_format);
    if (version != 0 || symbols_format != 0 ||
        (out_fixups->imports_count > 0 && entry_size == 0)) {
        return HK_CHAINED_UNSUPPORTED;
    }
    return out_fixups->starts_offset <= size && out_fixups->imports_offset <= size &&
                   out_fixups->symbols_offset <= size &&
                   (uint64_t)out_fixups->imports_count * entry_size <=
                       size - out_fixups->imports_offset
               ? HK_CHAINED_OK : HK_CHAINED_MALFORMED;
}

hk_chained_status_t hk_chained_import_at(const hk_chained_fixups_t *fixups,
                                         uint32_t index,
                                         hk_chained_import_t *out_import) {
    if (index >= fixups->imports_count) {
        return HK_CHAINED_MALFORMED;
    }
    const uint8_t *entry = fixups->blob + fixups->imports_offset +
                           (size_t)index * import_size(fixups->imports_format);
    uint32_t name_offset;
    if (fixups->imports_format == HK_CHAINED_IMPORT_ADDEND64) {
        // lib_ordinal:16, weak_import:1, reserved:15, name_offset:32
        out_import->weak_import = ((hk_read_u32(entry) >> 16) & 1u) != 0;
        out_import->addend = (int64_t)hk_read_u64(entry + 8);
        name_offset = hk_read_u32(entry + 4);
    } else {
        // lib_ordinal:8, weak_import:1, name_offset:23
        const uint32_t word = hk_read_u32(entry);
        out_import->weak_import = ((word >> 8) & 1u) != 0;
        out_import->addend = fixups->imports_format == HK_CHAINED_IMPORT_ADDEND
            ? (int32_t)hk_read_u32(entry + 4) : 0;
        name_offset = word >> 9;
    }
    out_import->symbol_name =
        hk_macho_string_in(fixups->blob + fixups->symbols_offset,
                           fixups->size - fixups->symbols_offset, name_offset);
    return out_import->symbol_name ? HK_CHAINED_OK : HK_CHAINED_MALFORMED;
}

static bool is_arm64e_format(uint16_t format) {
    return format == HK_CHAINED_PTR_ARM64E || format == HK_CHAINED_PTR_ARM64E_USERLAND ||
           format == HK_CHAINED_PTR_ARM64E_USERLAND24;
}

// Bytes per unit of `next`, or 0 for a format not decoded here.
static uint32_t stride_of(uint16_t format) {
    return is_arm64e_format(format) ? 8
         : format == HK_CHAINED_PTR_64 || format == HK_CHAINED_PTR_64_OFFSET ? 4 : 0;
}

// Decodes one chain entry. False when it is a rebase, which names no symbol.
static bool decode_entry(uint64_t raw, uint16_t format, uint32_t *next,
                         hk_chained_bind_t *bind) {
    if (!is_arm64e_format(format)) {
        // ordinal:24, addend:8, reserved:19, next:12, bind:1
        *next = (uint32_t)(raw >> 51) & 0xFFFu;
        bind->import_index = (uint32_t)raw & 0xFFFFFFu;
        bind->addend = (int64_t)((raw >> 24) & 0xFFu);
        return (raw >> 63) != 0;
    }
    // ordinal:16 or 24 in the low half, next:11 at 51, bind:1, auth:1
    *next = (uint32_t)(raw >> 51) & 0x7FFu;
    bind->import_index = (uint32_t)raw &
        (format == HK_CHAINED_PTR_ARM64E_USERLAND24 ? 0xFFFFFFu : 0xFFFFu);
    if ((raw >> 63) != 0) {
        // diversity:16 at 32, address_diversity:1, key:2
        bind->schema = (hk_pac_schema_t){
            .authenticated = true,
            .diversity = (uint16_t)(raw >> 32),
            .address_diversity = ((raw >> 48) & 1u) != 0,
            .key = (hk_pac_key_t)((raw >> 49) & 3u),
        };
    } else {
        // addend:19 at 32, signed
        bind->addend = (int64_t)(((raw >> 32) & 0x7FFFFu) ^ 0x40000u) - 0x40000;
    }
    return ((raw >> 62) & 1u) != 0;
}

typedef struct {
    const uint8_t *data;    // the segment in the file
    uint64_t readable;      // bytes of it that hold pages and exist in the file
    uint64_t image_offset;
    uint16_t format;
    hk_chained_bind_visit_fn visit;
    void *ctx;
    bool stopped;
} chain_walk_t;

// `at` is an offset into the segment.
static hk_chained_status_t walk_chain(chain_walk_t *walk, uint64_t at) {
    for (;;) {
        if (walk->readable < 8 || at > walk->readable - 8) {
            return HK_CHAINED_MALFORMED;
        }
        uint32_t next;
        hk_chained_bind_t bind = { .image_offset = walk->image_offset + at };
        if (decode_entry(hk_read_u64(walk->data + (size_t)at), walk->format, &next, &bind) &&
            !walk->visit(walk->ctx, &bind)) {
            walk->stopped = true;
            return HK_CHAINED_OK;
        }
        if (next == 0) {
            return HK_CHAINED_OK;
        }
        at += (uint64_t)next * stride_of(walk->format);
    }
}

// `starts` is the segment's dyld_chained_starts_in_segment, `available` bytes
// of which lie in the payload.
static hk_chained_status_t walk_segment(const uint8_t *starts, size_t available,
                                        const uint8_t *file, size_t file_size,
                                        const hk_chained_segment_t *segment,
                                        chain_walk_t *walk) {
    if (available < HK_CHAINED_STARTS_IN_SEGMENT_HEADER) {
        return HK_CHAINED_MALFORMED;
    }
    const uint32_t declared_size = hk_read_u32(starts);
    const uint16_t page_size = hk_read_u16(starts + 4);
    walk->format = hk_read_u16(starts + 6);
    walk->image_offset = hk_read_u64(starts + 8);
    const uint16_t page_count = hk_read_u16(starts + 20);
    const uint8_t *page_starts = starts + HK_CHAINED_STARTS_IN_SEGMENT_HEADER;
    if (stride_of(walk->format) == 0) {
        return HK_CHAINED_UNSUPPORTED;
    }
    // Lists of starts follow the per-page entries, so the declared size and not
    // the page count bounds the array.
    if (page_size == 0 || declared_size < HK_CHAINED_STARTS_IN_SEGMENT_HEADER ||
        declared_size > available ||
        segment->image_offset != walk->image_offset ||
        segment->file_size > UINT64_MAX - segment->image_offset ||
        segment->file_offset > file_size ||
        segment->file_size > file_size - segment->file_offset) {
        return HK_CHAINED_MALFORMED;
    }
    const uint32_t start_count =
        (declared_size - HK_CHAINED_STARTS_IN_SEGMENT_HEADER) / sizeof(uint16_t);
    if (page_count > start_count) {
        return HK_CHAINED_MALFORMED;
    }
    const uint64_t span = (uint64_t)page_count * page_size;
    walk->data = file + (size_t)segment->file_offset;
    walk->readable = span < segment->file_size ? span : segment->file_size;

    for (uint32_t page = 0; page < page_count && !walk->stopped; page++) {
        uint16_t start = hk_read_u16(page_starts + page * sizeof(uint16_t));
        if (start == HK_CHAINED_PTR_START_NONE) {
            continue;
        }
        const bool is_list = (start & HK_CHAINED_PTR_START_MULTI) != 0;
        uint32_t index = start & ~HK_CHAINED_PTR_START_MULTI;
        bool last = !is_list;
        do {
            if (is_list) {
                if (index >= start_count) {
                    return HK_CHAINED_MALFORMED;
                }
                start = hk_read_u16(page_starts + index++ * sizeof(uint16_t));
                last = (start & HK_CHAINED_PTR_START_LAST) != 0;
                start &= (uint16_t)~HK_CHAINED_PTR_START_LAST;
            }
            const hk_chained_status_t status =
                walk_chain(walk, (uint64_t)page * page_size + start);
            if (status != HK_CHAINED_OK) {
                return status;
            }
        } while (!last && !walk->stopped);
    }
    return HK_CHAINED_OK;
}

hk_chained_status_t hk_chained_fixups_iterate_binds(
    const hk_chained_fixups_t *fixups, const uint8_t *file, size_t file_size,
    const hk_chained_segment_t *segments, uint32_t segment_count,
    hk_chained_bind_visit_fn visit, void *ctx) {
    // dyld_chained_starts_in_image: a count, then an offset from here per
    // segment, 0 for one without fixups.
    const uint8_t *starts = fixups->blob + fixups->starts_offset;
    const size_t available = fixups->size - fixups->starts_offset;
    if (available < sizeof(uint32_t)) {
        return HK_CHAINED_MALFORMED;
    }
    const uint32_t count = hk_read_u32(starts);
    if (count > (available - sizeof(uint32_t)) / sizeof(uint32_t)) {
        return HK_CHAINED_MALFORMED;
    }
    chain_walk_t walk = { .visit = visit, .ctx = ctx };
    for (uint32_t i = 0; i < count && !walk.stopped; i++) {
        const uint32_t offset = hk_read_u32(starts + (i + (size_t)1) * sizeof(uint32_t));
        if (offset == 0) {
            continue;
        }
        if (i >= segment_count || offset > available) {
            return HK_CHAINED_MALFORMED;
        }
        const hk_chained_status_t status = walk_segment(
            starts + offset, available - offset, file, file_size, &segments[i], &walk);
        if (status != HK_CHAINED_OK) {
            return status;
        }
    }
    return HK_CHAINED_OK;
}
