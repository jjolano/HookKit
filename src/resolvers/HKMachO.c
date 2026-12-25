#include "HKMachO.h"

#include "HKByteOrder.h"

// The first 24 bytes are laid out the same in both word sizes.
static void read_header_fields(const uint8_t *base, hk_macho_header_t *out) {
    out->magic      = hk_read_u32(base);
    out->cputype    = hk_read_u32(base + 4);
    out->cpusubtype = hk_read_u32(base + 8);
    out->filetype   = hk_read_u32(base + 12);
    out->ncmds      = hk_read_u32(base + 16);
    out->sizeofcmds = hk_read_u32(base + 20);
}

static hk_macho_status_t read_header(const uint8_t *base, size_t size,
                                     hk_macho_header_t *out) {
    if (!base) {
        return HK_MACHO_NOT_MACHO;
    }
    if (size < sizeof(uint32_t)) {
        return HK_MACHO_TOO_SMALL;
    }
    switch (hk_read_u32(base)) {
    case HK_MH_MAGIC_64:
        break;
    case HK_MH_CIGAM_64:
        return HK_MACHO_BYTE_ORDER_UNSUPPORTED;
    case HK_MH_MAGIC:
    case HK_MH_CIGAM:
        return HK_MACHO_NOT_64_BIT;
    case HK_FAT_MAGIC:
    case HK_FAT_CIGAM:
        return HK_MACHO_FAT_UNSUPPORTED;
    default:
        return HK_MACHO_NOT_MACHO;
    }
    if (size < HK_MACHO_HEADER_64_SIZE) {
        return HK_MACHO_TOO_SMALL;
    }
    read_header_fields(base, out);
    return HK_MACHO_OK;
}

typedef struct {
    const char *name;
    hk_macho_segment_t segment;
    bool found;
} segment_search_t;

static bool match_segment(void *opaque, uint32_t index,
                          const hk_macho_segment_t *segment) {
    (void)index;
    segment_search_t *search = opaque;
    if (strcmp(segment->segname, search->name) != 0) {
        return true;
    }
    search->segment = *segment;
    search->found = true;
    return false;
}

hk_macho_status_t hk_macho_open_file(const void *bytes, size_t size,
                                     hk_macho_image_t *out_image) {
    *out_image = (hk_macho_image_t){
        .base = bytes,
        .size = size,
        .tables = (uintptr_t)bytes,
        .tables_end = size,
    };
    hk_macho_status_t status = read_header(bytes, size, &out_image->header);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (out_image->header.sizeofcmds > size - HK_MACHO_HEADER_64_SIZE) {
        return HK_MACHO_MALFORMED;
    }
    segment_search_t text = { .name = "__TEXT" };
    status = hk_macho_iterate_segments(out_image, match_segment, &text);
    out_image->slide = (uintptr_t)bytes - (uintptr_t)text.segment.vmaddr;
    return status;
}

hk_macho_status_t hk_macho_open_loaded(const void *header, uintptr_t slide,
                                       hk_macho_image_t *out_image) {
    *out_image = (hk_macho_image_t){ .base = header, .slide = slide };
    hk_macho_status_t status =
        read_header(header, HK_MACHO_HEADER_64_SIZE, &out_image->header);
    if (status != HK_MACHO_OK) {
        return status;
    }
    out_image->size = HK_MACHO_HEADER_64_SIZE + out_image->header.sizeofcmds;

    segment_search_t search = { .name = "__LINKEDIT" };
    status = hk_macho_iterate_segments(out_image, match_segment, &search);
    if (status != HK_MACHO_OK || !search.found) {
        return status;
    }
    const hk_macho_segment_t *linkedit = &search.segment;
    if (linkedit->filesize > linkedit->vmsize ||
        linkedit->filesize > UINT64_MAX - linkedit->fileoff ||
        linkedit->fileoff > linkedit->vmaddr) {
        return HK_MACHO_MALFORMED;
    }
    out_image->tables = slide + (uintptr_t)(linkedit->vmaddr - linkedit->fileoff);
    out_image->tables_start = linkedit->fileoff;
    out_image->tables_end = linkedit->fileoff + linkedit->filesize;
    return HK_MACHO_OK;
}

static bool same_architecture(uint32_t cputype, uint32_t cpusubtype,
                              uint32_t wanted_type, uint32_t wanted_subtype) {
    return cputype == wanted_type &&
           ((cpusubtype ^ wanted_subtype) & 0x00ffffffu) == 0;
}

hk_macho_status_t hk_macho_open_slice(const void *file, size_t file_size,
                                      uint32_t cputype, uint32_t cpusubtype,
                                      hk_macho_image_t *out_image) {
    const hk_macho_status_t thin = hk_macho_open_file(file, file_size, out_image);
    if (thin == HK_MACHO_OK) {
        return same_architecture(out_image->header.cputype, out_image->header.cpusubtype,
                                 cputype, cpusubtype)
            ? HK_MACHO_OK : HK_MACHO_NOT_FOUND;
    }
    const uint8_t *base = file;
    if (file_size < 8) {
        return HK_MACHO_TOO_SMALL;
    }
    // Universal headers are big-endian.
    const uint32_t magic = hk_read_be32(base);
    const bool is_fat64 = magic == HK_FAT_MAGIC_64;
    if (magic != HK_FAT_MAGIC && !is_fat64) {
        return thin;
    }
    const uint32_t count = hk_read_be32(base + 4);
    const size_t stride = is_fat64 ? 32u : 20u;
    if ((uint64_t)count * stride > file_size - 8u) {
        return HK_MACHO_MALFORMED;
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *arch = base + 8u + (size_t)i * stride;
        if (!same_architecture(hk_read_be32(arch), hk_read_be32(arch + 4),
                               cputype, cpusubtype)) {
            continue;
        }
        const uint64_t offset = is_fat64 ? hk_read_be64(arch + 8) : hk_read_be32(arch + 8);
        const uint64_t size = is_fat64 ? hk_read_be64(arch + 16) : hk_read_be32(arch + 12);
        if (offset > file_size || size > file_size - offset ||
            hk_macho_open_file(base + (size_t)offset, (size_t)size, out_image) !=
                HK_MACHO_OK ||
            !same_architecture(out_image->header.cputype, out_image->header.cpusubtype,
                               cputype, cpusubtype)) {
            return HK_MACHO_MALFORMED;
        }
        return HK_MACHO_OK;
    }
    return HK_MACHO_NOT_FOUND;
}

// Walks the commands after a header whose region is known to be readable.
static hk_macho_status_t walk_load_commands(const uint8_t *base,
                                            const hk_macho_header_t *header,
                                            hk_macho_lc_visit_fn visit, void *ctx) {
    const bool is_64_bit = header->magic == HK_MH_MAGIC_64;
    const uint32_t alignment = is_64_bit ? 8u : 4u;
    size_t offset = is_64_bit ? HK_MACHO_HEADER_64_SIZE : HK_MACHO_HEADER_32_SIZE;
    // Only a 32-bit size_t can wrap here, and then the checks below pass.
    if (header->sizeofcmds > SIZE_MAX - offset) {
        return HK_MACHO_MALFORMED;
    }
    const size_t end = offset + header->sizeofcmds;

    for (uint32_t i = 0; i < header->ncmds; i++) {
        if (end - offset < HK_LOAD_COMMAND_SIZE) {
            return HK_MACHO_MALFORMED;
        }
        const uint32_t cmd = hk_read_u32(base + offset);
        const uint32_t cmdsize = hk_read_u32(base + offset + 4);
        if (cmdsize < HK_LOAD_COMMAND_SIZE || cmdsize % alignment != 0 ||
            cmdsize > end - offset) {
            return HK_MACHO_MALFORMED;
        }
        if (!visit(ctx, cmd, offset, cmdsize)) {
            return HK_MACHO_OK;
        }
        offset += cmdsize;
    }
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_iterate_load_commands(const hk_macho_image_t *image,
                                                 hk_macho_lc_visit_fn visit,
                                                 void *ctx) {
    return walk_load_commands(image->base, &image->header, visit, ctx);
}

typedef struct {
    uint32_t cmd;
    size_t offset;
    uint32_t cmdsize;  // 0 until found
} command_search_t;

static bool match_command(void *opaque, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    command_search_t *search = opaque;
    if (cmd != search->cmd) {
        return true;
    }
    search->offset = offset;
    search->cmdsize = cmdsize;
    return false;
}

hk_macho_status_t hk_macho_find_load_command(const hk_macho_image_t *image,
                                             uint32_t cmd, uint32_t minimum,
                                             const uint8_t **out_command) {
    command_search_t search = { .cmd = cmd };
    const hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, match_command, &search);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (search.cmdsize == 0) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_command = image->base + search.offset;
    return search.cmdsize < minimum ? HK_MACHO_MALFORMED : HK_MACHO_OK;
}

hk_macho_status_t hk_macho_copy_uuid(const hk_macho_image_t *image,
                                     uint8_t out_uuid[16]) {
    const uint8_t *command;
    const hk_macho_status_t status = hk_macho_find_load_command(
        image, HK_LC_UUID, HK_UUID_COMMAND_SIZE, &command);
    if (status == HK_MACHO_OK) {
        memcpy(out_uuid, command + 8, 16);
    }
    return status;
}

// ---- Segments and sections ----

// The names fill 16 bytes and need not be terminated.
static void copy_name(char out[17], const uint8_t *name) {
    memcpy(out, name, 16);
    out[16] = '\0';
}

static bool read_segment(const uint8_t *command, uint32_t cmdsize,
                         hk_macho_segment_t *out) {
    if (cmdsize < HK_SEGMENT_COMMAND_64_SIZE) {
        return false;
    }
    copy_name(out->segname, command + 8);
    out->vmaddr   = hk_read_u64(command + 24);
    out->vmsize   = hk_read_u64(command + 32);
    out->fileoff  = hk_read_u64(command + 40);
    out->filesize = hk_read_u64(command + 48);
    out->initprot = hk_read_u32(command + 60);
    return true;
}

typedef struct {
    const uint8_t *base;
    hk_macho_segment_visit_fn visit_segment;
    hk_macho_section_visit_fn visit_section;
    void *ctx;
    uint32_t count;  // of segments, or of sections, seen before this command
    bool malformed;
} walk_t;

static bool walk_segment(void *opaque, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    walk_t *walk = opaque;
    hk_macho_segment_t segment;
    if (cmd != HK_LC_SEGMENT_64) {
        return true;
    }
    if (!read_segment(walk->base + offset, cmdsize, &segment)) {
        walk->malformed = true;
        return false;
    }
    return walk->visit_segment(walk->ctx, walk->count++, &segment);
}

hk_macho_status_t hk_macho_iterate_segments(const hk_macho_image_t *image,
                                            hk_macho_segment_visit_fn visit,
                                            void *ctx) {
    walk_t walk = { .base = image->base, .visit_segment = visit, .ctx = ctx };
    const hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, walk_segment, &walk);
    return walk.malformed ? HK_MACHO_MALFORMED : status;
}

static bool walk_sections(void *opaque, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    walk_t *walk = opaque;
    if (cmd != HK_LC_SEGMENT_64) {
        return true;
    }
    const uint8_t *command = walk->base + offset;
    const uint32_t count =
        cmdsize < HK_SEGMENT_COMMAND_64_SIZE ? 0 : hk_read_u32(command + 64);
    if (cmdsize < HK_SEGMENT_COMMAND_64_SIZE ||
        count > (cmdsize - HK_SEGMENT_COMMAND_64_SIZE) / HK_SECTION_64_SIZE) {
        walk->malformed = true;
        return false;
    }
    const uint8_t *entry = command + HK_SEGMENT_COMMAND_64_SIZE;
    for (uint32_t i = 0; i < count; i++, entry += HK_SECTION_64_SIZE) {
        if (++walk->count > UINT8_MAX) {
            walk->malformed = true;
            return false;
        }
        hk_macho_section_t section = {
            .addr = hk_read_u64(entry + 32),
            .size = hk_read_u64(entry + 40),
            .flags = hk_read_u32(entry + 64),
            .reserved1 = hk_read_u32(entry + 68),
        };
        copy_name(section.sectname, entry);
        if (!walk->visit_section(walk->ctx, (uint8_t)walk->count, &section)) {
            return false;
        }
    }
    return true;
}

hk_macho_status_t hk_macho_iterate_sections(const hk_macho_image_t *image,
                                            hk_macho_section_visit_fn visit,
                                            void *ctx) {
    walk_t walk = { .base = image->base, .visit_section = visit, .ctx = ctx };
    const hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, walk_sections, &walk);
    return walk.malformed ? HK_MACHO_MALFORMED : status;
}

typedef struct {
    uint8_t n_sect;      // 0 to search by address
    uintptr_t address;
    uintptr_t slide;
    bool found;
    bool is_code;
} section_search_t;

static bool match_section(void *opaque, uint8_t n_sect,
                          const hk_macho_section_t *section) {
    section_search_t *search = opaque;
    // Modular, because the slide may be negative.
    const uintptr_t offset =
        search->address - ((uintptr_t)section->addr + search->slide);
    if (search->n_sect ? n_sect != search->n_sect : offset >= section->size) {
        return true;
    }
    search->found = true;
    search->is_code = (section->flags & (HK_S_ATTR_PURE_INSTRUCTIONS |
                                         HK_S_ATTR_SOME_INSTRUCTIONS)) != 0;
    return false;
}

static hk_macho_status_t find_section(const hk_macho_image_t *image,
                                      section_search_t search, bool *out_is_code) {
    const hk_macho_status_t status =
        hk_macho_iterate_sections(image, match_section, &search);
    *out_is_code = search.is_code;
    return status == HK_MACHO_OK && !search.found ? HK_MACHO_NOT_FOUND : status;
}

hk_macho_status_t hk_macho_section_is_code(const hk_macho_image_t *image,
                                           uint8_t n_sect, bool *out_is_code) {
    return find_section(image, (section_search_t){ .n_sect = n_sect }, out_is_code);
}

hk_macho_status_t hk_macho_address_is_code(const hk_macho_image_t *image,
                                           uintptr_t address, bool *out_is_code) {
    return find_section(
        image, (section_search_t){ .address = address, .slide = image->slide },
        out_is_code);
}

// ---- Tables ----

static bool table_at(const hk_macho_image_t *image, uint64_t offset, uint64_t length,
                     const uint8_t **out_table) {
    if (offset < image->tables_start || offset > image->tables_end ||
        length > image->tables_end - offset) {
        return false;
    }
    *out_table = (const uint8_t *)(image->tables + (uintptr_t)offset);
    return true;
}

hk_macho_status_t hk_macho_symbol_table(const hk_macho_image_t *image,
                                        hk_symbol_table_view_t *out_view) {
    const uint8_t *command;
    const hk_macho_status_t status = hk_macho_find_load_command(
        image, HK_LC_SYMTAB, HK_SYMTAB_COMMAND_SIZE, &command);
    if (status != HK_MACHO_OK) {
        return status;
    }
    const uint32_t count = hk_read_u32(command + 12);
    const uint32_t strings_size = hk_read_u32(command + 20);
    const uint8_t *entries, *strings;
    if (!table_at(image, hk_read_u32(command + 8),
                  (uint64_t)count * sizeof(hk_macho_nlist64_t), &entries) ||
        !table_at(image, hk_read_u32(command + 16), strings_size, &strings) ||
        (uintptr_t)entries % _Alignof(hk_macho_nlist64_t) != 0) {
        return HK_MACHO_MALFORMED;
    }
    *out_view = (hk_symbol_table_view_t){
        .nlist = (const hk_macho_nlist64_t *)(const void *)entries,
        .nlist_count = count,
        .strings = strings,
        .strings_size = strings_size,
    };
    return HK_MACHO_OK;
}

typedef struct {
    const uint8_t *base;
    uint32_t offset;
    uint32_t size;
    bool malformed;
} trie_search_t;

static bool match_export_trie(void *opaque, uint32_t cmd, size_t offset,
                              uint32_t cmdsize) {
    trie_search_t *search = opaque;
    const bool is_trie = cmd == HK_LC_DYLD_EXPORTS_TRIE;
    if (!is_trie && cmd != HK_LC_DYLD_INFO && cmd != HK_LC_DYLD_INFO_ONLY) {
        return true;
    }
    if (cmdsize < (is_trie ? HK_LINKEDIT_DATA_CMD_SIZE : HK_DYLD_INFO_COMMAND_SIZE)) {
        search->malformed = true;
        return false;
    }
    const uint8_t *field = search->base + offset + (is_trie ? 8 : 40);
    search->offset = hk_read_u32(field);
    search->size = hk_read_u32(field + 4);
    // The dedicated command overrides the older one, whichever comes first.
    return !is_trie;
}

hk_macho_status_t hk_macho_export_trie(const hk_macho_image_t *image,
                                       const uint8_t **out_trie, size_t *out_size) {
    trie_search_t search = { .base = image->base };
    const hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, match_export_trie, &search);
    if (status != HK_MACHO_OK || search.malformed) {
        return HK_MACHO_MALFORMED;
    }
    if (search.size == 0) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_size = search.size;
    return table_at(image, search.offset, search.size, out_trie)
        ? HK_MACHO_OK : HK_MACHO_MALFORMED;
}

hk_macho_status_t hk_macho_chained_fixups(const hk_macho_image_t *image,
                                          const uint8_t **out_blob, size_t *out_size) {
    const uint8_t *command;
    const hk_macho_status_t status = hk_macho_find_load_command(
        image, HK_LC_DYLD_CHAINED_FIXUPS, HK_LINKEDIT_DATA_CMD_SIZE, &command);
    if (status != HK_MACHO_OK) {
        return status;
    }
    *out_size = hk_read_u32(command + 12);
    if (*out_size == 0) {
        return HK_MACHO_NOT_FOUND;
    }
    return table_at(image, hk_read_u32(command + 8), *out_size, out_blob)
        ? HK_MACHO_OK : HK_MACHO_MALFORMED;
}

hk_macho_status_t hk_macho_indirect_symbols(const hk_macho_image_t *image,
                                            const uint8_t **out_entries,
                                            uint32_t *out_count) {
    const uint8_t *command;
    const hk_macho_status_t status = hk_macho_find_load_command(
        image, HK_LC_DYSYMTAB, HK_DYSYMTAB_COMMAND_SIZE, &command);
    if (status != HK_MACHO_OK) {
        return status;
    }
    *out_count = hk_read_u32(command + 60);
    if (*out_count == 0) {
        return HK_MACHO_NOT_FOUND;
    }
    return table_at(image, hk_read_u32(command + 56),
                    (uint64_t)*out_count * sizeof(uint32_t), out_entries)
        ? HK_MACHO_OK : HK_MACHO_MALFORMED;
}

// ---- Loaded images of either word size ----

typedef struct {
    const uint8_t *base;
    bool is_64_bit;
    bool malformed;
    uint64_t start;
    uint64_t end;
    hk_macho_loaded_image_t *out;
} describe_t;

static bool describe_command(void *opaque, uint32_t cmd, size_t offset,
                             uint32_t cmdsize) {
    describe_t *walk = opaque;
    const uint8_t *command = walk->base + offset;
    if (cmd == HK_LC_UUID && !walk->out->uuid_present) {
        if (cmdsize < HK_UUID_COMMAND_SIZE) {
            walk->malformed = true;
            return true;
        }
        memcpy(walk->out->uuid, command + 8, sizeof(walk->out->uuid));
        walk->out->uuid_present = true;
        return true;
    }
    if (cmd != (walk->is_64_bit ? HK_LC_SEGMENT_64 : HK_LC_SEGMENT)) {
        return true;
    }
    hk_macho_segment_t segment;
    if (walk->is_64_bit) {
        if (!read_segment(command, cmdsize, &segment)) {
            walk->malformed = true;
            return true;
        }
    } else {
        if (cmdsize < HK_SEGMENT_COMMAND_32_SIZE) {
            walk->malformed = true;
            return true;
        }
        copy_name(segment.segname, command + 8);
        segment.vmaddr = hk_read_u32(command + 24);
        segment.vmsize = hk_read_u32(command + 28);
    }
    if (segment.vmsize == 0 || segment.vmsize > UINT64_MAX - segment.vmaddr ||
        strcmp(segment.segname, "__PAGEZERO") == 0) {
        return true;
    }
    if (!walk->out->mapped || segment.vmaddr < walk->start) {
        walk->start = segment.vmaddr;
    }
    if (!walk->out->mapped || segment.vmaddr + segment.vmsize > walk->end) {
        walk->end = segment.vmaddr + segment.vmsize;
    }
    walk->out->mapped = true;
    return true;
}

hk_macho_status_t hk_macho_describe_loaded_image(const void *header,
                                                 uintptr_t slide,
                                                 hk_macho_loaded_image_t *out) {
    memset(out, 0, sizeof(*out));
    hk_macho_header_t parsed;
    hk_macho_status_t status = read_header(header, HK_MACHO_HEADER_64_SIZE, &parsed);
    if (status == HK_MACHO_NOT_64_BIT && hk_read_u32(header) == HK_MH_MAGIC) {
        read_header_fields(header, &parsed);
    } else if (status != HK_MACHO_OK) {
        return status;
    }
    out->filetype = parsed.filetype;

    describe_t walk = {
        .base = header,
        .is_64_bit = parsed.magic == HK_MH_MAGIC_64,
        .out = out,
    };
    status = walk_load_commands(walk.base, &parsed, describe_command, &walk);
    out->start = out->mapped ? (uintptr_t)walk.start + slide : 0;
    out->end = out->mapped ? (uintptr_t)walk.end + slide : 0;
    return walk.malformed ? HK_MACHO_MALFORMED : status;
}
