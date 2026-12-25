// Mach-O container parsing. See HKMachO.h for the contract, the reuse
// survey, and the two robustness properties (bounded reads, alignment-safe
// reads) this implementation exists to guarantee.

#include "HKMachO.h"
#include "HKByteOrder.h"

#include <string.h>

// The first 28 bytes are laid out the same in both word sizes.
static void read_header_fields(const uint8_t *base, hk_macho_header_t *out) {
    out->magic      = hk_read_u32(base);
    out->cputype    = hk_read_u32(base + 4);
    out->cpusubtype = hk_read_u32(base + 8);
    out->filetype   = hk_read_u32(base + 12);
    out->ncmds      = hk_read_u32(base + 16);
    out->sizeofcmds = hk_read_u32(base + 20);
    out->flags      = hk_read_u32(base + 24);
}

hk_macho_status_t hk_macho_peek_header(const void *image, size_t size,
                                       hk_macho_header_t *out_header) {
    if (!image || !out_header) {
        return HK_MACHO_NOT_MACHO;
    }
    if (size < sizeof(uint32_t)) {
        return HK_MACHO_TOO_SMALL;
    }
    const uint8_t *base = (const uint8_t *)image;

    uint32_t magic = hk_read_u32(base);
    switch (magic) {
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

    read_header_fields(base, out_header);
    // base + 28 is `reserved`, deliberately not surfaced.
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_read_header(const void *image, size_t size,
                                       hk_macho_header_t *out_header) {
    // Everything read_header does EXCEPT the region check below is exactly
    // peek_header, so it is one call rather than a second copy that could
    // drift from it.
    hk_macho_status_t status = hk_macho_peek_header(image, size, out_header);
    if (status != HK_MACHO_OK) {
        return status;
    }
    // The whole load-command region must lie inside the buffer. Written as a
    // subtraction so no addition can overflow.
    if (out_header->sizeofcmds > size - HK_MACHO_HEADER_64_SIZE) {
        return HK_MACHO_MALFORMED;
    }
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_select_slice(const void *file, size_t file_size,
                                        uint32_t cputype, uint32_t cpusubtype,
                                        const void **out_slice,
                                        size_t *out_slice_size) {
    if (!file || !out_slice || !out_slice_size || file_size < 4) {
        return HK_MACHO_TOO_SMALL;
    }
    const uint8_t *base = file;
    hk_macho_header_t thin;
    hk_macho_status_t thin_status = hk_macho_read_header(file, file_size, &thin);
    if (thin_status == HK_MACHO_OK) {
        if (thin.cputype != cputype ||
            !hk_macho_cpusubtype_matches(thin.cpusubtype, cpusubtype)) {
            return HK_MACHO_NOT_FOUND;
        }
        *out_slice = file;
        *out_slice_size = file_size;
        return HK_MACHO_OK;
    }

    uint32_t magic = hk_read_be32(base);
    bool fat64 = magic == HK_FAT_MAGIC_64;
    if (magic != HK_FAT_MAGIC && !fat64) {
        return thin_status;
    }
    if (file_size < 8) {
        return HK_MACHO_MALFORMED;
    }
    uint32_t count = hk_read_be32(base + 4);
    size_t stride = fat64 ? 32u : 20u;
    if ((uint64_t)count * stride > file_size - 8u) {
        return HK_MACHO_MALFORMED;
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *arch = base + 8u + (size_t)i * stride;
        if (hk_read_be32(arch) != cputype ||
            !hk_macho_cpusubtype_matches(hk_read_be32(arch + 4), cpusubtype)) {
            continue;
        }
        uint64_t offset = fat64 ? hk_read_be64(arch + 8) : hk_read_be32(arch + 8);
        uint64_t size = fat64 ? hk_read_be64(arch + 16) : hk_read_be32(arch + 12);
        if (offset > file_size || size > file_size - offset || size > SIZE_MAX) {
            return HK_MACHO_MALFORMED;
        }
        hk_macho_header_t selected;
        if (hk_macho_read_header(base + (size_t)offset, (size_t)size,
                                 &selected) != HK_MACHO_OK ||
            selected.cputype != cputype ||
            !hk_macho_cpusubtype_matches(selected.cpusubtype, cpusubtype)) {
            return HK_MACHO_MALFORMED;
        }
        *out_slice = base + (size_t)offset;
        *out_slice_size = (size_t)size;
        return HK_MACHO_OK;
    }
    return HK_MACHO_NOT_FOUND;
}

hk_macho_status_t hk_macho_copy_uuid(const void *image, size_t size,
                                     uint8_t out_uuid[16]) {
    if (!out_uuid) {
        return HK_MACHO_NOT_MACHO;
    }
    size_t offset = 0;
    uint32_t cmdsize = 0;
    hk_macho_status_t status = hk_macho_find_load_command(
        image, size, HK_LC_UUID, &offset, &cmdsize);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (cmdsize < 24u) {
        return HK_MACHO_MALFORMED;
    }
    memcpy(out_uuid, (const uint8_t *)image + offset + 8u, 16u);
    return HK_MACHO_OK;
}

// Walks the commands after a header whose region is known to be readable.
static hk_macho_status_t walk_load_commands(const uint8_t *base,
                                            const hk_macho_header_t *header,
                                            hk_macho_lc_visit_fn visit,
                                            void *ctx) {
    const bool is_64_bit = header->magic == HK_MH_MAGIC_64;
    const uint32_t alignment = is_64_bit ? 8u : 4u;
    size_t offset = is_64_bit ? HK_MACHO_HEADER_64_SIZE : HK_MACHO_HEADER_32_SIZE;
    // Only a 32-bit size_t can wrap here, and then the checks below pass.
    if (header->sizeofcmds > SIZE_MAX - offset) {
        return HK_MACHO_MALFORMED;
    }
    const size_t end = offset + header->sizeofcmds;

    for (uint32_t i = 0; i < header->ncmds; i++) {
        // Invariant: offset <= end, so `end - offset` never underflows.
        if (end - offset < HK_LOAD_COMMAND_SIZE) {
            return HK_MACHO_MALFORMED;
        }
        uint32_t cmd = hk_read_u32(base + offset);
        uint32_t cmdsize = hk_read_u32(base + offset + 4);

        // cmdsize < 8 would mean the cursor never advances -- reject before
        // any chance of an infinite loop. Command sizes are also multiples of
        // the word size.
        if (cmdsize < HK_LOAD_COMMAND_SIZE || (cmdsize % alignment) != 0u) {
            return HK_MACHO_MALFORMED;
        }
        if (cmdsize > end - offset) {
            return HK_MACHO_MALFORMED;
        }

        if (!visit(ctx, cmd, offset, cmdsize)) {
            return HK_MACHO_OK;  // caller-requested early stop, not an error
        }
        offset += cmdsize;
    }
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_iterate_load_commands(const void *image, size_t size,
                                                 hk_macho_lc_visit_fn visit,
                                                 void *ctx) {
    if (!visit) {
        return HK_MACHO_NOT_MACHO;
    }
    hk_macho_header_t header;
    hk_macho_status_t status = hk_macho_read_header(image, size, &header);
    if (status != HK_MACHO_OK) {
        return status;
    }
    return walk_load_commands((const uint8_t *)image, &header, visit, ctx);
}

typedef struct {
    uint32_t wanted;
    size_t offset;
    uint32_t cmdsize;
    bool found;
} find_lc_ctx_t;

static bool find_lc_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    find_lc_ctx_t *f = (find_lc_ctx_t *)ctx;
    if (cmd == f->wanted) {
        f->offset = offset;
        f->cmdsize = cmdsize;
        f->found = true;
        return false;  // first match wins; stop
    }
    return true;
}

hk_macho_status_t hk_macho_find_load_command(const void *image, size_t size,
                                             uint32_t cmd, size_t *out_offset,
                                             uint32_t *out_cmdsize) {
    if (!out_offset || !out_cmdsize) {
        return HK_MACHO_NOT_MACHO;
    }
    find_lc_ctx_t f;
    f.wanted = cmd;
    f.offset = 0;
    f.cmdsize = 0;
    f.found = false;

    hk_macho_status_t status = hk_macho_iterate_load_commands(image, size, find_lc_visit, &f);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!f.found) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_offset = f.offset;
    *out_cmdsize = f.cmdsize;
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_find_symtab_view(const void *image, size_t size,
                                            hk_symbol_table_view_t *out_view) {
    if (!out_view) {
        return HK_MACHO_NOT_MACHO;
    }
    size_t offset = 0;
    uint32_t cmdsize = 0;
    hk_macho_status_t status =
        hk_macho_find_load_command(image, size, HK_LC_SYMTAB, &offset, &cmdsize);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (cmdsize < HK_SYMTAB_COMMAND_SIZE) {
        return HK_MACHO_MALFORMED;
    }

    const uint8_t *base = (const uint8_t *)image;
    uint32_t symoff  = hk_read_u32(base + offset + 8);
    uint32_t nsyms   = hk_read_u32(base + offset + 12);
    uint32_t stroff  = hk_read_u32(base + offset + 16);
    uint32_t strsize = hk_read_u32(base + offset + 20);

    // Both referenced ranges must lie inside the image. The nlist span is
    // computed in 64 bits so a large nsyms cannot wrap.
    uint64_t nlist_bytes = (uint64_t)nsyms * (uint64_t)sizeof(hk_macho_nlist64_t);
    if (symoff > size || nlist_bytes > (uint64_t)(size - symoff)) {
        return HK_MACHO_MALFORMED;
    }
    if (stroff > size || strsize > size - stroff) {
        return HK_MACHO_MALFORMED;
    }

    // The view hands out a TYPED nlist pointer, which callers dereference --
    // so unlike this file's own memcpy-based reads, it genuinely requires
    // 8-byte alignment (hk_macho_nlist64_t contains a uint64_t). Any real
    // linker-produced image satisfies this; a hostile or corrupt one might
    // not, and a misaligned load is undefined behaviour, so reject rather
    // than hand back a pointer that is unsound to use.
    if ((((uintptr_t)base + symoff) % _Alignof(hk_macho_nlist64_t)) != 0) {
        return HK_MACHO_MALFORMED;
    }

    out_view->nlist = (const hk_macho_nlist64_t *)(const void *)(base + symoff);
    out_view->nlist_count = nsyms;
    out_view->strings = (const char *)(base + stroff);
    out_view->strings_size = strsize;
    return HK_MACHO_OK;
}

// ---- segments and sections ---------------------------------------------

// Reads a segment command's fields. `offset`/`cmdsize` come from the bounded
// iteration, so the command itself is known to be inside the image; this only
// has to check that the command is large enough to hold the structure.
static bool read_segment(const uint8_t *base, size_t offset, uint32_t cmdsize,
                         hk_macho_segment_t *out) {
    if (cmdsize < HK_SEGMENT_COMMAND_64_SIZE) {
        return false;
    }
    // segname is a fixed 16-byte field that need not be NUL-terminated, so it
    // is copied out and terminated rather than ever read as a C string.
    memcpy(out->segname, base + offset + 8, 16);
    out->segname[16] = '\0';

    out->vmaddr   = hk_read_u64(base + offset + 24);
    out->vmsize   = hk_read_u64(base + offset + 32);
    out->fileoff  = hk_read_u64(base + offset + 40);
    out->filesize = hk_read_u64(base + offset + 48);
    out->initprot = hk_read_u32(base + offset + 60);
    out->nsects   = hk_read_u32(base + offset + 64);
    out->flags    = hk_read_u32(base + offset + 68);
    out->command_offset = offset;
    out->cmdsize = cmdsize;
    return true;
}

// A segment's section array lives inside the segment command itself, so it
// must fit within that command's cmdsize when parsing arbitrary bytes.
static bool sections_fit(const hk_macho_segment_t *seg) {
    uint64_t need = (uint64_t)HK_SEGMENT_COMMAND_64_SIZE +
                    (uint64_t)seg->nsects * (uint64_t)HK_SECTION_64_SIZE;
    return need <= (uint64_t)seg->cmdsize;
}

typedef struct {
    const uint8_t *base;
    hk_macho_segment_visit_fn visit;
    void *ctx;
    uint32_t index;
    bool malformed;
} segments_ctx_t;

static bool segments_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    segments_ctx_t *s = (segments_ctx_t *)ctx;
    if (cmd != HK_LC_SEGMENT_64) {
        return true;
    }
    hk_macho_segment_t seg;
    if (!read_segment(s->base, offset, cmdsize, &seg)) {
        s->malformed = true;
        return false;
    }
    return s->visit(s->ctx, s->index++, &seg);
}

hk_macho_status_t hk_macho_iterate_segments(const void *image, size_t size,
                                            hk_macho_segment_visit_fn visit, void *ctx) {
    if (!image || !visit) {
        return HK_MACHO_NOT_MACHO;
    }
    segments_ctx_t s;
    s.base = (const uint8_t *)image;
    s.visit = visit;
    s.ctx = ctx;
    s.index = 0;
    s.malformed = false;

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, segments_visit, &s);
    if (status != HK_MACHO_OK) {
        return status;
    }
    return s.malformed ? HK_MACHO_MALFORMED : HK_MACHO_OK;
}

typedef struct {
    const uint8_t *base;
    const char *wanted;
    hk_macho_segment_t segment;
    bool found;
    bool malformed;
} find_segment_ctx_t;

static bool find_segment_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    find_segment_ctx_t *f = (find_segment_ctx_t *)ctx;
    if (cmd != HK_LC_SEGMENT_64) {
        return true;
    }
    hk_macho_segment_t seg;
    if (!read_segment(f->base, offset, cmdsize, &seg)) {
        f->malformed = true;
        return false;
    }
    if (strcmp(seg.segname, f->wanted) == 0) {
        f->segment = seg;
        f->found = true;
        return false;
    }
    return true;
}

hk_macho_status_t hk_macho_find_segment(const void *image, size_t size,
                                        const char *segname,
                                        hk_macho_segment_t *out_segment) {
    if (!image || !segname || !out_segment) {
        return HK_MACHO_NOT_MACHO;
    }
    find_segment_ctx_t f;
    f.base = (const uint8_t *)image;
    f.wanted = segname;
    f.found = false;
    f.malformed = false;
    memset(&f.segment, 0, sizeof(f.segment));

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, find_segment_visit, &f);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (f.malformed) {
        return HK_MACHO_MALFORMED;
    }
    if (!f.found) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_segment = f.segment;
    return HK_MACHO_OK;
}

// Reads one section_64 at `offset`, which the caller has already bounded.
static void read_section(const uint8_t *base, size_t offset, hk_macho_section_t *out) {
    memcpy(out->sectname, base + offset, 16);
    out->sectname[16] = '\0';
    memcpy(out->segname, base + offset + 16, 16);
    out->segname[16] = '\0';
    out->addr      = hk_read_u64(base + offset + 32);
    out->size      = hk_read_u64(base + offset + 40);
    out->offset    = hk_read_u32(base + offset + 48);
    out->flags     = hk_read_u32(base + offset + 64);
    out->reserved1 = hk_read_u32(base + offset + 68);
}

typedef struct {
    const uint8_t *base;
    hk_macho_section_visit_fn visit;
    void *ctx;
    uint32_t running;    // sections counted in preceding segments
    bool malformed;
} sections_ctx_t;

static bool sections_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    sections_ctx_t *s = (sections_ctx_t *)ctx;
    if (cmd != HK_LC_SEGMENT_64) {
        return true;
    }
    hk_macho_segment_t seg;
    if (!read_segment(s->base, offset, cmdsize, &seg) || !sections_fit(&seg)) {
        s->malformed = true;
        return false;
    }
    for (uint32_t i = 0; i < seg.nsects; i++) {
        size_t section_offset = offset + HK_SEGMENT_COMMAND_64_SIZE +
                                (size_t)i * HK_SECTION_64_SIZE;
        hk_macho_section_t section;
        read_section(s->base, section_offset, &section);

        uint32_t n_sect = s->running + i + 1;  // 1-based, across all segments
        if (n_sect > 0xffu) {
            // n_sect is a uint8_t in an nlist, so sections past 255 cannot be
            // named by one. Report the image as malformed rather than silently
            // returning a truncated scan.
            s->malformed = true;
            return false;
        }
        if (!s->visit(s->ctx, (uint8_t)n_sect, &section)) {
            return false;
        }
    }
    s->running += seg.nsects;
    return true;
}

hk_macho_status_t hk_macho_iterate_sections(const void *image, size_t size,
                                            hk_macho_section_visit_fn visit, void *ctx) {
    if (!image || !visit) {
        return HK_MACHO_NOT_MACHO;
    }
    sections_ctx_t s;
    s.base = (const uint8_t *)image;
    s.visit = visit;
    s.ctx = ctx;
    s.running = 0;
    s.malformed = false;

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, sections_visit, &s);
    if (status != HK_MACHO_OK) {
        return status;
    }
    return s.malformed ? HK_MACHO_MALFORMED : HK_MACHO_OK;
}

typedef struct {
    uint8_t wanted;
    hk_macho_section_t section;
    bool found;
} section_lookup_ctx_t;

static bool section_lookup_visit(void *ctx, uint8_t n_sect, const hk_macho_section_t *section) {
    section_lookup_ctx_t *l = (section_lookup_ctx_t *)ctx;
    if (n_sect == l->wanted) {
        l->section = *section;
        l->found = true;
        return false;
    }
    return true;
}

static hk_macho_status_t hk_macho_section_info(const void *image, size_t size,
                                        uint8_t n_sect, hk_macho_section_t *out_section) {
    if (!image || !out_section) {
        return HK_MACHO_NOT_MACHO;
    }
    if (n_sect == 0) {
        return HK_MACHO_NOT_FOUND;  // NO_SECT: the symbol is in no section
    }
    section_lookup_ctx_t l;
    l.wanted = n_sect;
    l.found = false;
    memset(&l.section, 0, sizeof(l.section));

    hk_macho_status_t status =
        hk_macho_iterate_sections(image, size, section_lookup_visit, &l);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!l.found) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_section = l.section;
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_section_flags(const void *image, size_t size,
                                         uint8_t n_sect, uint32_t *out_flags) {
    if (!out_flags) {
        return HK_MACHO_NOT_MACHO;
    }
    hk_macho_section_t section;
    hk_macho_status_t status = hk_macho_section_info(image, size, n_sect, &section);
    if (status != HK_MACHO_OK) {
        return status;
    }
    *out_flags = section.flags;
    return HK_MACHO_OK;
}

typedef struct {
    uintptr_t slide;
    uintptr_t address;
    bool found;
    bool code;
} address_section_ctx_t;

// Applies a dyld slide, which is stored as a two's-complement uintptr_t and
// may be negative. Returns false when the result would leave the address
// space.
static bool address_add_slide(uint64_t value, uintptr_t slide,
                              uintptr_t *out) {
    intptr_t delta = (intptr_t)slide;
    if (delta >= 0) {
        uint64_t magnitude = (uint64_t)delta;
        if (value > (uint64_t)UINTPTR_MAX - magnitude) {
            return false;
        }
        *out = (uintptr_t)(value + magnitude);
        return true;
    }
    uint64_t magnitude = (uint64_t)(-(delta + 1)) + 1;
    if (value < magnitude) {
        return false;
    }
    *out = (uintptr_t)(value - magnitude);
    return true;
}

static bool address_section_visit(void *opaque, uint8_t n_sect,
                                  const hk_macho_section_t *section) {
    (void)n_sect;
    address_section_ctx_t *ctx = opaque;
    if (section->size > UINT64_MAX - section->addr) {
        return true;
    }
    uintptr_t start = 0;
    uintptr_t end = 0;
    if (!address_add_slide(section->addr, ctx->slide, &start) ||
        !address_add_slide(section->addr + section->size, ctx->slide, &end) ||
        end <= start) {
        return true;
    }
    if (ctx->address >= start && ctx->address < end) {
        ctx->found = true;
        ctx->code = hk_macho_section_is_code(section->flags);
        return false;
    }
    return true;
}

hk_macho_status_t hk_macho_runtime_address_is_code(const void *header,
                                                   size_t header_region_size,
                                                   uintptr_t slide,
                                                   uintptr_t address,
                                                   bool *out_is_code) {
    if (!header || !out_is_code) {
        return HK_MACHO_NOT_MACHO;
    }
    address_section_ctx_t ctx = {
        .slide = slide,
        .address = address,
    };
    hk_macho_status_t status = hk_macho_iterate_sections(
        header, header_region_size, address_section_visit, &ctx);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!ctx.found) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_is_code = ctx.code;
    return HK_MACHO_OK;
}

// ---- indirect symbol table ---------------------------------------------

typedef struct {
    const uint8_t *base;
    uint32_t offset;
    uint32_t count;
    bool found;
    bool malformed;
} dysymtab_ctx_t;

static bool dysymtab_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    dysymtab_ctx_t *d = (dysymtab_ctx_t *)ctx;
    if (cmd != HK_LC_DYSYMTAB) {
        return true;
    }
    if (cmdsize < HK_DYSYMTAB_COMMAND_SIZE) {
        d->malformed = true;
        return false;
    }
    // dysymtab_command: indirectsymoff at 56, nindirectsyms at 60.
    d->offset = hk_read_u32(d->base + offset + 56);
    d->count = hk_read_u32(d->base + offset + 60);
    d->found = true;
    return false;
}

hk_macho_status_t hk_macho_find_indirect_symbols(const void *image, size_t size,
                                                 uint32_t *out_file_offset,
                                                 uint32_t *out_count) {
    if (!image || !out_file_offset || !out_count) {
        return HK_MACHO_NOT_MACHO;
    }
    dysymtab_ctx_t d;
    d.base = (const uint8_t *)image;
    d.offset = 0;
    d.count = 0;
    d.found = false;
    d.malformed = false;

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, dysymtab_visit, &d);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (d.malformed) {
        return HK_MACHO_MALFORMED;
    }
    if (!d.found || d.count == 0) {
        return HK_MACHO_NOT_FOUND;  // no indirect symbols is not an error
    }
    *out_file_offset = d.offset;
    *out_count = d.count;
    return HK_MACHO_OK;
}

// ---- loaded-image symbol table -----------------------------------------

// Accumulates the widest [min vmaddr, max vmaddr+vmsize) across mappable
// segments. See the header for why __PAGEZERO and empty segments are skipped.
typedef struct {
    uint64_t min_vmaddr;
    uint64_t max_end;
    bool any;
} span_acc_t;

static bool span_visit(void *ctx, uint32_t index, const hk_macho_segment_t *seg) {
    (void)index;
    span_acc_t *acc = ctx;
    if (seg->vmsize == 0) {
        return true;
    }
    // segname is the parser's own NUL-terminated copy (the on-disk field is
    // fixed-width and need not be terminated), so this is a safe C compare.
    if (strcmp(seg->segname, "__PAGEZERO") == 0) {
        return true;
    }
    uint64_t end = seg->vmaddr + seg->vmsize;
    if (end < seg->vmaddr) {
        return true;  // overflowing segment: refuse to let it widen the span
    }
    if (!acc->any || seg->vmaddr < acc->min_vmaddr) {
        acc->min_vmaddr = seg->vmaddr;
    }
    if (!acc->any || end > acc->max_end) {
        acc->max_end = end;
    }
    acc->any = true;
    return true;
}

hk_macho_status_t hk_macho_image_span_for_loaded_image(const void *header,
                                                       size_t header_region_size,
                                                       uintptr_t slide,
                                                       uintptr_t *out_start,
                                                       uintptr_t *out_end) {
    if (!header || !out_start || !out_end) {
        return HK_MACHO_NOT_MACHO;
    }
    span_acc_t acc;
    acc.min_vmaddr = 0;
    acc.max_end = 0;
    acc.any = false;

    hk_macho_status_t status = hk_macho_iterate_segments(header, header_region_size,
                                                         span_visit, &acc);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!acc.any) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_start = (uintptr_t)(acc.min_vmaddr + slide);
    *out_end = (uintptr_t)(acc.max_end + slide);
    return HK_MACHO_OK;
}

typedef struct {
    const uint8_t *base;
    bool is_64_bit;
    bool malformed;
    span_acc_t span;
    hk_macho_loaded_image_t *out;
} describe_ctx_t;

static bool describe_visit(void *opaque, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    describe_ctx_t *d = opaque;
    if (cmd == HK_LC_UUID && !d->out->uuid_present) {
        if (cmdsize < 24u) {
            d->malformed = true;
            return true;
        }
        memcpy(d->out->uuid, d->base + offset + 8, sizeof(d->out->uuid));
        d->out->uuid_present = true;
        return true;
    }
    if (cmd != (d->is_64_bit ? HK_LC_SEGMENT_64 : HK_LC_SEGMENT)) {
        return true;
    }
    hk_macho_segment_t segment;
    if (d->is_64_bit) {
        if (!read_segment(d->base, offset, cmdsize, &segment)) {
            d->malformed = true;
            return true;
        }
    } else {
        if (cmdsize < HK_SEGMENT_COMMAND_32_SIZE) {
            d->malformed = true;
            return true;
        }
        // Only what the span needs; the layout differs from here on.
        memcpy(segment.segname, d->base + offset + 8, 16);
        segment.segname[16] = '\0';
        segment.vmaddr = hk_read_u32(d->base + offset + 24);
        segment.vmsize = hk_read_u32(d->base + offset + 28);
    }
    return span_visit(&d->span, 0, &segment);
}

hk_macho_status_t hk_macho_describe_loaded_image(const void *header,
                                                 uintptr_t slide,
                                                 hk_macho_loaded_image_t *out) {
    if (!header || !out) {
        return HK_MACHO_NOT_MACHO;
    }
    memset(out, 0, sizeof(*out));

    hk_macho_header_t parsed;
    hk_macho_status_t status =
        hk_macho_peek_header(header, HK_MACHO_HEADER_64_SIZE, &parsed);
    if (status == HK_MACHO_NOT_64_BIT &&
        hk_read_u32((const uint8_t *)header) == HK_MH_MAGIC) {
        read_header_fields((const uint8_t *)header, &parsed);
    } else if (status != HK_MACHO_OK) {
        return status;
    }
    out->filetype = parsed.filetype;

    describe_ctx_t ctx = {
        .base = (const uint8_t *)header,
        .is_64_bit = parsed.magic == HK_MH_MAGIC_64,
        .out = out,
    };
    status = walk_load_commands(ctx.base, &parsed, describe_visit, &ctx);
    if (ctx.span.any) {
        out->mapped = true;
        out->start = (uintptr_t)(ctx.span.min_vmaddr + slide);
        out->end = (uintptr_t)(ctx.span.max_end + slide);
    }
    return status == HK_MACHO_OK && ctx.malformed ? HK_MACHO_MALFORMED : status;
}

hk_macho_status_t hk_macho_symtab_view_for_loaded_image(const void *header,
                                                        size_t header_region_size,
                                                        uintptr_t slide,
                                                        hk_symbol_table_view_t *out_view) {
    if (!header || !out_view) {
        return HK_MACHO_NOT_MACHO;
    }

    hk_macho_segment_t linkedit;
    uintptr_t linkedit_base = 0;
    uint64_t le_start = 0, le_end = 0;
    hk_macho_status_t status = hk_macho_linkedit_mapping(
        header, header_region_size, slide, &linkedit, &linkedit_base,
        &le_start, &le_end);
    if (status != HK_MACHO_OK) {
        return status;
    }

    size_t cmd_offset = 0;
    uint32_t cmdsize = 0;
    status = hk_macho_find_load_command(header, header_region_size, HK_LC_SYMTAB,
                                        &cmd_offset, &cmdsize);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (cmdsize < HK_SYMTAB_COMMAND_SIZE) {
        return HK_MACHO_MALFORMED;
    }

    const uint8_t *base = (const uint8_t *)header;
    uint64_t symoff  = hk_read_u32(base + cmd_offset + 8);
    uint64_t nsyms   = hk_read_u32(base + cmd_offset + 12);
    uint64_t stroff  = hk_read_u32(base + cmd_offset + 16);
    uint64_t strsize = hk_read_u32(base + cmd_offset + 20);

    // Both tables must lie inside __LINKEDIT's declared file range, so a
    // corrupt LC_SYMTAB cannot point at unrelated memory.
    uint64_t nlist_bytes = nsyms * (uint64_t)sizeof(hk_macho_nlist64_t);  // nsyms is 32-bit; no overflow in 64
    if (!hk_macho_within_linkedit(symoff, nlist_bytes, le_start, le_end)) {
        return HK_MACHO_MALFORMED;
    }
    if (!hk_macho_within_linkedit(stroff, strsize, le_start, le_end)) {
        return HK_MACHO_MALFORMED;
    }

    uintptr_t nlist_addr = linkedit_base + (uintptr_t)symoff;

    // Same typed-pointer alignment requirement as the file-image path.
    if ((nlist_addr % _Alignof(hk_macho_nlist64_t)) != 0) {
        return HK_MACHO_MALFORMED;
    }

    out_view->nlist = (const hk_macho_nlist64_t *)(const void *)nlist_addr;
    out_view->nlist_count = (uint32_t)nsyms;
    out_view->strings = (const char *)(linkedit_base + (uintptr_t)stroff);
    out_view->strings_size = (size_t)strsize;
    return HK_MACHO_OK;
}

// ---- export trie location ----------------------------------------------

typedef struct {
    const uint8_t *base;
    uint32_t data_off;
    uint32_t data_size;
    bool found;
    bool malformed;
} export_trie_ctx_t;

static bool export_trie_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    export_trie_ctx_t *e = (export_trie_ctx_t *)ctx;

    if (cmd == HK_LC_DYLD_EXPORTS_TRIE) {
        // linkedit_data_command: dataoff at 8, datasize at 12.
        if (cmdsize < HK_LINKEDIT_DATA_CMD_SIZE) {
            e->malformed = true;
            return false;
        }
        e->data_off = hk_read_u32(e->base + offset + 8);
        e->data_size = hk_read_u32(e->base + offset + 12);
        e->found = true;
        return false;  // the modern form wins outright
    }

    if ((cmd == HK_LC_DYLD_INFO || cmd == HK_LC_DYLD_INFO_ONLY) && !e->found) {
        // dyld_info_command: export_off at 40, export_size at 44.
        if (cmdsize < HK_DYLD_INFO_COMMAND_SIZE) {
            e->malformed = true;
            return false;
        }
        e->data_off = hk_read_u32(e->base + offset + 40);
        e->data_size = hk_read_u32(e->base + offset + 44);
        e->found = true;
        // Keep scanning: a later LC_DYLD_EXPORTS_TRIE takes precedence.
    }
    return true;
}

// The load-command half, shared by both layouts: reports the trie's declared
// FILE range without validating it, because what it must be validated against
// differs (the image itself vs. __LINKEDIT).
static hk_macho_status_t export_trie_file_range(const void *image, size_t size,
                                                uint32_t *out_off, uint32_t *out_size) {
    export_trie_ctx_t e;
    e.base = (const uint8_t *)image;
    e.data_off = 0;
    e.data_size = 0;
    e.found = false;
    e.malformed = false;

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, export_trie_visit, &e);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (e.malformed) {
        return HK_MACHO_MALFORMED;
    }
    if (!e.found || e.data_size == 0) {
        return HK_MACHO_NOT_FOUND;  // an empty trie is "no exports", not an error
    }
    *out_off = e.data_off;
    *out_size = e.data_size;
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_find_export_trie(const void *image, size_t size,
                                            size_t *out_offset, size_t *out_size) {
    if (!image || !out_offset || !out_size) {
        return HK_MACHO_NOT_MACHO;
    }
    uint32_t off = 0, len = 0;
    hk_macho_status_t status = export_trie_file_range(image, size, &off, &len);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (off > size || len > size - off) {
        return HK_MACHO_MALFORMED;
    }
    *out_offset = off;
    *out_size = len;
    return HK_MACHO_OK;
}

// ---- loaded-image __LINKEDIT translation (shared) ----------------------

// Locates __LINKEDIT and computes its mapped base:
//     linkedit_base = slide + vmaddr - fileoff
// Shared by every loaded-image table lookup so the arithmetic and its guards
// live in one place rather than being repeated per table.
hk_macho_status_t hk_macho_linkedit_mapping(const void *header, size_t region_size,
                                            uintptr_t slide,
                                            hk_macho_segment_t *out_segment,
                                            uintptr_t *out_base,
                                            uint64_t *out_file_start,
                                            uint64_t *out_file_end) {
    hk_macho_status_t status =
        hk_macho_find_segment(header, region_size, "__LINKEDIT", out_segment);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (out_segment->filesize > UINT64_MAX - out_segment->fileoff) {
        return HK_MACHO_MALFORMED;
    }
    // A fileoff beyond vmaddr would wrap the subtraction below.
    if (out_segment->fileoff > out_segment->vmaddr) {
        return HK_MACHO_MALFORMED;
    }
    *out_file_start = out_segment->fileoff;
    *out_file_end = out_segment->fileoff + out_segment->filesize;
    *out_base = slide + (uintptr_t)(out_segment->vmaddr - out_segment->fileoff);
    return HK_MACHO_OK;
}

// True if [offset, offset+length) lies within __LINKEDIT's declared file range.
bool hk_macho_within_linkedit(uint64_t offset, uint64_t length,
                              uint64_t file_start, uint64_t file_end) {
    if (offset < file_start || offset > file_end) {
        return false;
    }
    return length <= file_end - offset;
}

hk_macho_status_t hk_macho_export_trie_for_loaded_image(const void *header,
                                                        size_t header_region_size,
                                                        uintptr_t slide,
                                                        const void **out_trie,
                                                        size_t *out_size) {
    if (!header || !out_trie || !out_size) {
        return HK_MACHO_NOT_MACHO;
    }
    uint32_t off = 0, len = 0;
    hk_macho_status_t status =
        export_trie_file_range(header, header_region_size, &off, &len);
    if (status != HK_MACHO_OK) {
        return status;
    }

    hk_macho_segment_t linkedit;
    uintptr_t linkedit_base = 0;
    uint64_t file_start = 0, file_end = 0;
    status = hk_macho_linkedit_mapping(header, header_region_size, slide, &linkedit,
                              &linkedit_base, &file_start, &file_end);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!hk_macho_within_linkedit(off, len, file_start, file_end)) {
        return HK_MACHO_MALFORMED;
    }

    *out_trie = (const void *)(linkedit_base + (uintptr_t)off);
    *out_size = len;
    return HK_MACHO_OK;
}

// ---- chained fixups location -------------------------------------------

typedef struct {
    const uint8_t *base;
    uint32_t data_off;
    uint32_t data_size;
    bool found;
    bool malformed;
} linkedit_data_ctx_t;

static bool linkedit_data_visit(void *ctx, uint32_t cmd, size_t offset, uint32_t cmdsize) {
    linkedit_data_ctx_t *d = (linkedit_data_ctx_t *)ctx;
    if (cmd != HK_LC_DYLD_CHAINED_FIXUPS) {
        return true;
    }
    if (cmdsize < HK_LINKEDIT_DATA_CMD_SIZE) {
        d->malformed = true;
        return false;
    }
    d->data_off = hk_read_u32(d->base + offset + 8);
    d->data_size = hk_read_u32(d->base + offset + 12);
    d->found = true;
    return false;
}

// Shared load-command half; what the range must be validated against differs
// between file and loaded layouts, exactly as for the export trie.
static hk_macho_status_t chained_fixups_file_range(const void *image, size_t size,
                                                   uint32_t *out_off, uint32_t *out_size) {
    linkedit_data_ctx_t d;
    d.base = (const uint8_t *)image;
    d.data_off = 0;
    d.data_size = 0;
    d.found = false;
    d.malformed = false;

    hk_macho_status_t status =
        hk_macho_iterate_load_commands(image, size, linkedit_data_visit, &d);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (d.malformed) {
        return HK_MACHO_MALFORMED;
    }
    if (!d.found || d.data_size == 0) {
        return HK_MACHO_NOT_FOUND;
    }
    *out_off = d.data_off;
    *out_size = d.data_size;
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_find_chained_fixups(const void *image, size_t size,
                                               size_t *out_offset, size_t *out_size) {
    if (!image || !out_offset || !out_size) {
        return HK_MACHO_NOT_MACHO;
    }
    uint32_t off = 0, len = 0;
    hk_macho_status_t status = chained_fixups_file_range(image, size, &off, &len);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (off > size || len > size - off) {
        return HK_MACHO_MALFORMED;
    }
    *out_offset = off;
    *out_size = len;
    return HK_MACHO_OK;
}

hk_macho_status_t hk_macho_chained_fixups_for_loaded_image(const void *header,
                                                           size_t header_region_size,
                                                           uintptr_t slide,
                                                           const void **out_blob,
                                                           size_t *out_size) {
    if (!header || !out_blob || !out_size) {
        return HK_MACHO_NOT_MACHO;
    }
    uint32_t off = 0, len = 0;
    hk_macho_status_t status =
        chained_fixups_file_range(header, header_region_size, &off, &len);
    if (status != HK_MACHO_OK) {
        return status;
    }

    hk_macho_segment_t linkedit;
    uintptr_t linkedit_base = 0;
    uint64_t file_start = 0, file_end = 0;
    status = hk_macho_linkedit_mapping(header, header_region_size, slide, &linkedit,
                              &linkedit_base, &file_start, &file_end);
    if (status != HK_MACHO_OK) {
        return status;
    }
    if (!hk_macho_within_linkedit(off, len, file_start, file_end)) {
        return HK_MACHO_MALFORMED;
    }
    *out_blob = (const void *)(linkedit_base + (uintptr_t)off);
    *out_size = len;
    return HK_MACHO_OK;
}
