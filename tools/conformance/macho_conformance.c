// Run the resolvers over a real Mach-O image as a file and as dyld maps it,
// and cross-check the output against nm and otool.
//
//   make conformance IMAGE=/path/to/libfoo.dylib SYMBOLS="malloc free"
//
// Use a bootstrap library, app binary or installed framework; shared-cache
// dylibs are not files on disk. CI greps this output.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/resolvers/HKChainedFixups.h"
#include "../../src/resolvers/HKImportSlots.h"
#include "../../src/resolvers/HKSymbolResolve.h"

#define CPU_ARM64 0x0100000Cu
#define MAX_SEGMENTS 64u

typedef struct {
    hk_macho_segment_t items[MAX_SEGMENTS];
    uint32_t count;
} segments_t;

static bool collect_segment(void *ctx, uint32_t index,
                            const hk_macho_segment_t *segment) {
    segments_t *segments = ctx;
    if (index >= MAX_SEGMENTS) {
        return false;
    }
    segments->items[index] = *segment;
    segments->count = index + 1;
    return true;
}

static bool count_section(void *ctx, uint8_t n_sect,
                          const hk_macho_section_t *section) {
    (void)n_sect;
    (void)section;
    (*(int *)ctx)++;
    return true;
}

typedef struct {
    uintptr_t slide;
    int count;
    char first[128];
} slot_tally_t;

static bool count_slot(void *ctx, const hk_import_slot_t *slot) {
    slot_tally_t *tally = ctx;
    if (tally->count++ == 0) {
        snprintf(tally->first, sizeof(tally->first), "%s @ 0x%llx (%s)",
                 slot->symbol_name,
                 (unsigned long long)(slot->address - tally->slide), slot->sectname);
    }
    return true;
}

typedef struct {
    int count;
    uint32_t first_import;
    uint64_t first_offset;
} bind_tally_t;

static bool count_bind(void *ctx, const hk_chained_bind_t *bind) {
    bind_tally_t *tally = ctx;
    if (tally->count++ == 0) {
        tally->first_import = bind->import_index;
        tally->first_offset = bind->image_offset;
    }
    return true;
}

// The chains exist only in the file: dyld overwrites them while loading.
static void report_binds(const hk_macho_image_t *image, const segments_t *segments,
                         const hk_chained_fixups_t *fixups) {
    const uint64_t text_vmaddr = (uintptr_t)image->base - image->slide;
    hk_chained_segment_t chained[MAX_SEGMENTS] = {0};
    for (uint32_t i = 0; i < segments->count; i++) {
        const hk_macho_segment_t *s = &segments->items[i];
        if (strcmp(s->segname, "__PAGEZERO") != 0) {
            chained[i] = (hk_chained_segment_t){
                .image_offset = s->vmaddr - text_vmaddr,
                .file_offset = s->fileoff,
                .file_size = s->filesize,
            };
        }
    }
    bind_tally_t binds = {0};
    const hk_chained_status_t status = hk_chained_fixups_iterate_binds(
        fixups, image->base, image->size, chained, segments->count, count_bind, &binds);
    printf("     binds:           status=%d n=%d (first import=%u @0x%llx)\n",
           status, binds.count, binds.first_import,
           (unsigned long long)binds.first_offset);
}

static void report(const hk_macho_image_t *image, bool loaded, int argc, char **argv) {
    const char *tag = loaded ? "[loaded] " : "";

    segments_t segments = {0};
    hk_macho_status_t status =
        hk_macho_iterate_segments(image, collect_segment, &segments);
    printf("   %ssegments:   status=%d n=%u\n", tag, status, segments.count);
    int sections = 0;
    status = hk_macho_iterate_sections(image, count_section, &sections);
    printf("   %ssections:   status=%d n=%d\n", tag, status, sections);

    hk_symbol_table_view_t table = {0};
    status = hk_macho_symbol_table(image, &table);
    printf("   %ssymtab:     status=%d nsyms=%u strsize=%zu\n", tag, status,
           table.nlist_count, table.strings_size);
    const uint8_t *trie = NULL;
    size_t trie_size = 0;
    status = hk_macho_export_trie(image, &trie, &trie_size);
    printf("   %strie:       status=%d size=%zu\n", tag, status, trie_size);

    slot_tally_t slots = { .slide = image->slide };
    status = hk_import_slots_iterate(image, count_slot, &slots);
    printf("   %sslots:      status=%d n=%d  %s\n", tag, status, slots.count, slots.first);

    const uint8_t *blob = NULL;
    size_t blob_size = 0;
    status = hk_macho_chained_fixups(image, &blob, &blob_size);
    printf("   %schained fixups: status=%d size=%zu\n", tag, status, blob_size);
    if (status == HK_MACHO_OK) {
        hk_chained_fixups_t fixups = {0};
        const hk_chained_status_t parsed =
            hk_chained_fixups_parse(blob, blob_size, &fixups);
        printf("   %s  parse:    status=%d imports=%u fmt=%u\n", tag, parsed,
               fixups.imports_count, fixups.imports_format);
        for (uint32_t i = 0; i < fixups.imports_count && i < 3; i++) {
            hk_chained_import_t import;
            if (hk_chained_import_at(&fixups, i, &import) == HK_CHAINED_OK) {
                printf("   %s  import[%u]: %s weak=%d\n", tag, i, import.symbol_name,
                       import.weak_import);
            }
        }
        if (parsed == HK_CHAINED_OK && !loaded) {
            report_binds(image, &segments, &fixups);
        }
    }

    hk_symbol_sources_t sources;
    const hk_resolve_status_t found = hk_symbol_sources(image, &sources);
    printf("   %ssources:    status=%d\n", tag, found);
    for (int i = 2; i < argc; i++) {
        hk_symbol_resolution_t r;
        const hk_resolve_status_t resolved = hk_resolve_symbol(
            &sources, argv[i], HK_SYMBOL_NAME_C, HK_SYMBOL_VISIBILITY_ANY, &r);
        // Unslid, so that the two layouts must print the same value.
        const bool absolute = (r.export_flags & HK_EXPORT_FLAGS_KIND_MASK) ==
                              HK_EXPORT_FLAGS_KIND_ABSOLUTE;
        const uintptr_t raw =
            resolved != HK_RESOLVE_OK ? 0 : r.address - (absolute ? 0 : image->slide);
        printf("%sresolve %-24s status=%d src=%d raw=0x%llx\n",
               loaded ? "   [loaded] " : "     ", argv[i], resolved, r.source,
               (unsigned long long)raw);
    }
}

// Places each segment at its vmaddr, so that the two layouts differ wherever
// the file's offsets and addresses do.
static void report_loaded(const hk_macho_image_t *file, int argc, char **argv) {
    hk_macho_loaded_image_t extent;
    segments_t segments = {0};
    if (hk_macho_describe_loaded_image(file->base, 0, &extent) != HK_MACHO_OK ||
        hk_macho_iterate_segments(file, collect_segment, &segments) != HK_MACHO_OK ||
        !extent.mapped || extent.end - extent.start > (64u << 20)) {
        printf("   [loaded] no plausible VM span\n");
        return;
    }
    const size_t span = extent.end - extent.start;
    const size_t text = (uintptr_t)file->base - file->slide - extent.start;
    uint8_t *mapped = aligned_alloc(0x4000, (span + 0x3fff) & ~(size_t)0x3fff);
    if (!mapped || text >= span) {
        printf("   [loaded] cannot map\n");
        free(mapped);
        return;
    }
    memset(mapped, 0, span);

    int total = 0, diverging = 0;
    for (uint32_t i = 0; i < segments.count; i++) {
        const hk_macho_segment_t *s = &segments.items[i];
        const uint64_t at = s->vmaddr - extent.start;
        if (s->filesize == 0 || s->vmaddr < extent.start || at > span ||
            s->filesize > span - at || s->fileoff > file->size ||
            s->filesize > file->size - s->fileoff) {
            continue;
        }
        memcpy(mapped + at, file->base + s->fileoff, (size_t)s->filesize);
        total++;
        diverging += at != s->fileoff;
    }
    // With no divergence this pass repeats the file one and proves nothing.
    printf("   [loaded] layout diverges from file in %d of %d segments\n",
           diverging, total);

    hk_macho_image_t image;
    const hk_macho_status_t status = hk_macho_open_loaded(
        mapped + text, (uintptr_t)mapped - extent.start, &image);
    printf("   [loaded] header:     status=%d\n", status);
    if (status == HK_MACHO_OK) {
        report(&image, true, argc, argv);
    }
    free(mapped);
}

static uint8_t *read_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    uint8_t *bytes = NULL;
    long size = -1;
    if (f && fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0) {
        rewind(f);
        bytes = malloc((size_t)size);
        if (bytes && fread(bytes, 1, (size_t)size, f) != (size_t)size) {
            free(bytes);
            bytes = NULL;
        }
    }
    if (f) {
        fclose(f);
    }
    *out_size = bytes ? (size_t)size : 0;
    return bytes;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <mach-o image> [symbol...]\n", argv[0]);
        return 2;
    }
    size_t size;
    uint8_t *bytes = read_file(argv[1], &size);
    if (!bytes) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }

    hk_macho_image_t image;
    hk_macho_status_t status = hk_macho_open_file(bytes, size, &image);
    const bool universal = status == HK_MACHO_FAT_UNSUPPORTED;
    if (universal) {
        status = hk_macho_open_slice(bytes, size, CPU_ARM64, 0, &image);
        if (status == HK_MACHO_NOT_FOUND) {
            status = hk_macho_open_slice(bytes, size, CPU_ARM64, 2, &image);  // arm64e
        }
    }
    printf("== %s\n   %zu bytes, %s\n", argv[1], size,
           universal ? "universal: arm64 slice" : "thin");
    printf("   header:     status=%d", status);
    if (status == HK_MACHO_OK) {
        printf(" filetype=%u ncmds=%u sizeofcmds=%u\n", image.header.filetype,
               image.header.ncmds, image.header.sizeofcmds);
        report(&image, false, argc, argv);
        report_loaded(&image, argc, argv);
    } else {
        printf("\n");
    }

    free(bytes);
    return status == HK_MACHO_OK ? 0 : 1;
}
