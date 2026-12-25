#include "HKDyldCachePatches.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "HKByteOrder.h"
#include "HKDyldCache.h"

#define MAPPING_INFO_SIZE 32u
#define IMAGE_INFO_SIZE   32u
#define TEXT_INFO_SIZE    32u

typedef struct {
    const uint8_t *data;
    uint64_t count;
    size_t stride;
} rows_t;

// Version 1 only has images, exports, locations and names. Versions 3 and 4 add
// the got_* tables, whose slots serve every image.
typedef struct {
    uint32_t version;
    rows_t images;
    rows_t exports;
    rows_t clients;
    rows_t client_exports;
    rows_t locations;
    rows_t names;
    rows_t got_clients;
    rows_t got_exports;
    rows_t got_locations;
} patch_table_t;

typedef struct {
    const hk_cache_patch_target_t *target;
    const uint8_t *cache;
    uint64_t unslid_base;
    const uint8_t *patch;  // the table's extent in the cache
    uint64_t patch_size;
    uint32_t importer_index;
    patch_table_t table;
    hk_import_use_visit_fn visit;
    void *ctx;
} query_t;

static bool rows_at(const query_t *query, uint64_t offset, uint64_t count,
                    size_t stride, rows_t *out) {
    const size_t size = query->target->cache_size;
    if (offset > size || count > (size - offset) / stride) {
        return false;
    }
    *out = (rows_t){ query->cache + (size_t)offset, count, stride };
    return true;
}

static const uint8_t *row(const rows_t *rows, uint64_t index) {
    return rows->data + index * rows->stride;
}

// A run given as two uint32s, first and count, that must lie in `rows`.
static bool read_run(const uint8_t *fields, const rows_t *rows,
                     uint32_t *first, uint32_t *count) {
    *first = hk_read_u32(fields);
    *count = hk_read_u32(fields + 4);
    return (uint64_t)*first + *count <= rows->count;
}

// ---- The table ----

// One of the header's arrays: its unslid address, then its count.
static bool read_rows(const query_t *query, uint32_t field, size_t stride,
                      rows_t *out) {
    if (query->patch_size < field + 16u) {
        return false;
    }
    const uint64_t offset = hk_read_u64(query->patch + field) - query->unslid_base;
    if (!rows_at(query, offset, hk_read_u64(query->patch + field + 8), stride, out)) {
        return false;
    }
    const uint64_t in_patch = offset - (uint64_t)(query->patch - query->cache);
    return in_patch <= query->patch_size &&
           out->count <= (query->patch_size - in_patch) / stride;
}

static hk_cache_patch_status_t load_table(query_t *query) {
    patch_table_t *table = &query->table;
    if (table->version == 1) {
        return read_rows(query, 0, 8, &table->images) &&
                       read_rows(query, 16, 16, &table->exports) &&
                       read_rows(query, 32, 16, &table->locations) &&
                       read_rows(query, 48, 1, &table->names)
                   ? HK_CACHE_PATCH_OK : HK_CACHE_PATCH_MALFORMED;
    }
    if (table->version > 4) {
        return HK_CACHE_PATCH_UNSUPPORTED;
    }
    if (hk_read_u32(query->patch + 4) != 0 ||
        !read_rows(query, 8, 16, &table->images) ||
        !read_rows(query, 24, 8, &table->exports) ||
        !read_rows(query, 40, 12, &table->clients) ||
        !read_rows(query, 56, 12, &table->client_exports) ||
        !read_rows(query, 72, 8, &table->locations) ||
        !read_rows(query, 88, 1, &table->names)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    if (table->version >= 3 &&
        (!read_rows(query, 104, 8, &table->got_clients) ||
         !read_rows(query, 120, 12, &table->got_exports) ||
         !read_rows(query, 136, 16, &table->got_locations) ||
         table->got_clients.count != table->images.count)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    return HK_CACHE_PATCH_OK;
}

// `kind` is non-zero for uses that are not plain pointers.
static const char *export_name(const patch_table_t *table, uint32_t index,
                               uint32_t *kind) {
    const uint32_t name = hk_read_u32(row(&table->exports, index) +
                                      (table->version == 1 ? 12 : 4));
    *kind = table->version == 1 ? 0 : name >> 28;
    return hk_macho_string_in(table->names.data, (size_t)table->names.count,
                              table->version == 1 ? name : name & 0x0fffffffu);
}

// ---- The uses of one export ----

typedef struct {
    uintptr_t address;
    uintptr_t slide;
    bool found;
} segment_search_t;

static bool match_writable_segment(void *opaque, uint32_t index,
                                   const hk_macho_segment_t *segment) {
    (void)index;
    segment_search_t *search = opaque;
    const uintptr_t start = (uintptr_t)segment->vmaddr + search->slide;
    const uint32_t writable = 2;  // VM_PROT_WRITE
    search->found = (segment->initprot & writable) != 0 &&
                    search->address - start < segment->vmsize;
    return !search->found;
}

static bool belongs_to_importer(const query_t *query, uint64_t offset) {
    segment_search_t search = {
        .address = (uintptr_t)query->cache + (uintptr_t)offset,
        .slide = query->target->image->slide,
    };
    return hk_macho_iterate_segments(query->target->image, match_writable_segment,
                                     &search) == HK_MACHO_OK && search.found;
}

static hk_import_use_t decode_use(uint32_t version, uint32_t bits) {
    if (version < 4) {
        // addend:5 at 7, authenticated, address diversity, key:2, diversity:16
        return (hk_import_use_t){
            .addend = (bits >> 7) & 0x1Fu,
            .schema = {
                .authenticated = ((bits >> 12) & 1u) != 0,
                .address_diversity = ((bits >> 13) & 1u) != 0,
                .key = (hk_pac_key_t)((bits >> 14) & 3u),
                .diversity = (uint16_t)(bits >> 16),
            },
        };
    }
    // authenticated:1, reserved:7, weak:1, then either addend:23 or
    // addend:5, address diversity, data key, diversity:16
    hk_import_use_t use = { .weak_import = ((bits >> 8) & 1u) != 0 };
    if ((bits & 1u) == 0) {
        use.addend = bits >> 9;
        return use;
    }
    use.addend = (bits >> 9) & 0x1Fu;
    use.schema = (hk_pac_schema_t){
        .authenticated = true,
        .address_diversity = ((bits >> 14) & 1u) != 0,
        .key = ((bits >> 15) & 1u) ? HK_PAC_KEY_DA : HK_PAC_KEY_IA,
        .diversity = (uint16_t)(bits >> 16),
    };
    return use;
}

static bool visit_use(const query_t *query, uint64_t offset, uint32_t bits) {
    if (offset > query->target->cache_size - sizeof(uint64_t)) {
        return false;
    }
    hk_import_use_t use = decode_use(query->table.version, bits);
    use.address = (uintptr_t)query->cache + (uintptr_t)offset;
    query->visit(query->ctx, &use);
    return true;
}

// Version 1 lists an export's uses without saying whose they are.
static hk_cache_patch_status_t visit_uses_v1(const query_t *query, uint32_t export) {
    const rows_t *locations = &query->table.locations;
    uint32_t first, count;
    if (!read_run(row(&query->table.exports, export) + 4, locations, &first, &count)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *location = row(locations, (uint64_t)first + i);
        const uint32_t offset = hk_read_u32(location);
        if (belongs_to_importer(query, offset) &&
            !visit_use(query, offset, hk_read_u32(location + 8))) {
            return HK_CACHE_PATCH_MALFORMED;
        }
    }
    return HK_CACHE_PATCH_OK;
}

// Later versions list them per client image, relative to that image.
static hk_cache_patch_status_t visit_client_uses(const query_t *query,
                                                 uint32_t definer, uint32_t export) {
    const patch_table_t *table = &query->table;
    const uint64_t importer_offset =
        (uint64_t)(query->target->image->base - query->cache);
    uint32_t first_client, client_count;
    if (!read_run(row(&table->images, definer), &table->clients, &first_client,
                  &client_count)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    for (uint32_t c = 0; c < client_count; c++) {
        const uint8_t *client = row(&table->clients, (uint64_t)first_client + c);
        uint32_t first_export, export_count;
        if (!read_run(client + 4, &table->client_exports, &first_export, &export_count)) {
            return HK_CACHE_PATCH_MALFORMED;
        }
        if (hk_read_u32(client) != query->importer_index) {
            continue;
        }
        for (uint32_t e = 0; e < export_count; e++) {
            const uint8_t *used = row(&table->client_exports, (uint64_t)first_export + e);
            if (hk_read_u32(used) != export) {
                continue;
            }
            uint32_t first, count;
            if (!read_run(used + 4, &table->locations, &first, &count)) {
                return HK_CACHE_PATCH_MALFORMED;
            }
            for (uint32_t i = 0; i < count; i++) {
                const uint8_t *location = row(&table->locations, (uint64_t)first + i);
                const uint64_t offset = importer_offset + hk_read_u32(location);
                if (!belongs_to_importer(query, offset) ||
                    !visit_use(query, offset, hk_read_u32(location + 4))) {
                    return HK_CACHE_PATCH_MALFORMED;
                }
            }
        }
    }
    return HK_CACHE_PATCH_OK;
}

static hk_cache_patch_status_t visit_got_uses(const query_t *query,
                                              uint32_t definer, uint32_t export) {
    const patch_table_t *table = &query->table;
    uint32_t first_export, export_count;
    if (!read_run(row(&table->got_clients, definer), &table->got_exports,
                  &first_export, &export_count)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    for (uint32_t e = 0; e < export_count; e++) {
        const uint8_t *used = row(&table->got_exports, (uint64_t)first_export + e);
        if (hk_read_u32(used) != export) {
            continue;
        }
        uint32_t first, count;
        if (!read_run(used + 4, &table->got_locations, &first, &count)) {
            return HK_CACHE_PATCH_MALFORMED;
        }
        if (count > 0 && !query->target->include_shared_got) {
            return HK_CACHE_PATCH_SCOPE_UNREPRESENTABLE;
        }
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *location = row(&table->got_locations, (uint64_t)first + i);
            if (!visit_use(query, hk_read_u64(location), hk_read_u32(location + 8))) {
                return HK_CACHE_PATCH_MALFORMED;
            }
        }
    }
    return HK_CACHE_PATCH_OK;
}

static hk_cache_patch_status_t visit_export_uses(const query_t *query,
                                                 uint32_t definer, uint32_t export) {
    if (query->table.version == 1) {
        return visit_uses_v1(query, export);
    }
    const hk_cache_patch_status_t status = visit_client_uses(query, definer, export);
    return status == HK_CACHE_PATCH_OK && query->table.version >= 3
        ? visit_got_uses(query, definer, export) : status;
}

// ---- Exports by name ----

typedef struct {
    const char *name;
    uint32_t definer;
    uint32_t export;
} index_entry_t;

typedef struct {
    index_entry_t *entries;
    size_t count;
} export_index_t;

static int compare_names(const void *left, const void *right) {
    return strcmp(((const index_entry_t *)left)->name,
                  ((const index_entry_t *)right)->name);
}

static bool exports_of(const patch_table_t *table, uint32_t definer,
                       uint32_t *first, uint32_t *count) {
    return read_run(row(&table->images, definer) + (table->version == 1 ? 0 : 8),
                    &table->exports, first, count);
}

static hk_cache_patch_status_t build_index(const patch_table_t *table,
                                           export_index_t *out) {
    // Rows may overlap, so this can exceed the number of exports.
    size_t capacity = 0;
    uint32_t first, count;
    for (uint32_t definer = 0; definer < table->images.count; definer++) {
        if (!exports_of(table, definer, &first, &count) ||
            __builtin_add_overflow(capacity, count, &capacity)) {
            return HK_CACHE_PATCH_MALFORMED;
        }
    }
    *out = (export_index_t){0};
    if (capacity == 0) {
        return HK_CACHE_PATCH_OK;
    }
    out->entries = calloc(capacity, sizeof(*out->entries));
    if (!out->entries) {
        return HK_CACHE_PATCH_OUT_OF_MEMORY;
    }
    for (uint32_t definer = 0; definer < table->images.count; definer++) {
        (void)exports_of(table, definer, &first, &count);
        for (uint32_t e = 0; e < count; e++) {
            uint32_t kind;
            const char *name = export_name(table, first + e, &kind);
            if (!name) {
                free(out->entries);
                return HK_CACHE_PATCH_MALFORMED;
            }
            out->entries[out->count++] = (index_entry_t){ name, definer, first + e };
        }
    }
    qsort(out->entries, out->count, sizeof(*out->entries), compare_names);
    return HK_CACHE_PATCH_OK;
}

static size_t first_with_name(const export_index_t *index, const char *name) {
    size_t low = 0, high = index->count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (strcmp(index->entries[middle].name, name) < 0) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return low;
}

static struct {
    pthread_mutex_t lock;
    bool built;
    export_index_t index;
} g_live = { .lock = PTHREAD_MUTEX_INITIALIZER };

static hk_cache_patch_status_t live_index(const patch_table_t *table,
                                          export_index_t *out) {
    hk_cache_patch_status_t status = HK_CACHE_PATCH_OK;
    pthread_mutex_lock(&g_live.lock);
    if (!g_live.built) {
        status = build_index(table, &g_live.index);
        g_live.built = status == HK_CACHE_PATCH_OK;
    }
    *out = g_live.index;
    pthread_mutex_unlock(&g_live.lock);
    return status;
}

static hk_cache_patch_status_t visit_named(const query_t *query,
                                           const export_index_t *index,
                                           const char *name) {
    for (size_t i = first_with_name(index, name);
         i < index->count && strcmp(index->entries[i].name, name) == 0; i++) {
        const index_entry_t *entry = &index->entries[i];
        uint32_t kind;
        (void)export_name(&query->table, entry->export, &kind);
        const hk_cache_patch_status_t status = kind != 0
            ? HK_CACHE_PATCH_UNSUPPORTED
            : visit_export_uses(query, entry->definer, entry->export);
        if (status != HK_CACHE_PATCH_OK) {
            return status;
        }
    }
    return HK_CACHE_PATCH_OK;
}

// ---- The cache header ----

static bool uuid_matches(const query_t *query, uint32_t header_size,
                         uint64_t unslid_image) {
    rows_t texts;
    if (header_size < HK_DYLD_CACHE_IMAGES_TEXT_COUNT + 8u ||
        !rows_at(query, hk_read_u64(query->cache + HK_DYLD_CACHE_IMAGES_TEXT_OFFSET),
                 hk_read_u64(query->cache + HK_DYLD_CACHE_IMAGES_TEXT_COUNT),
                 TEXT_INFO_SIZE, &texts)) {
        return false;
    }
    for (uint64_t i = 0; i < texts.count; i++) {
        if (hk_read_u64(row(&texts, i) + 16) == unslid_image) {
            return memcmp(row(&texts, i), query->target->uuid, 16) == 0;
        }
    }
    return false;
}

// Finds the importer among the cache's images and checks it is the one meant.
static bool find_importer(query_t *query, uint32_t header_size, rows_t *images) {
    const bool is_new = header_size >= HK_DYLD_CACHE_IMAGES_COUNT + 4u;
    const uint8_t *offset_field = query->cache +
        (is_new ? HK_DYLD_CACHE_IMAGES_OFFSET : HK_DYLD_CACHE_IMAGES_OFFSET_OLD);
    if (!rows_at(query, hk_read_u32(offset_field), hk_read_u32(offset_field + 4),
                 IMAGE_INFO_SIZE, images)) {
        return false;
    }
    const uint64_t unslid_image = query->unslid_base +
        (uint64_t)(query->target->image->base - query->cache);
    for (uint32_t i = 0; i < images->count; i++) {
        const uint8_t *info = row(images, i);
        if (hk_read_u64(info) != unslid_image) {
            continue;
        }
        const char *path = hk_macho_string_in(query->cache, query->target->cache_size,
                                              hk_read_u32(info + 24));
        query->importer_index = i;
        return path && strcmp(path, query->target->image_path) == 0 &&
               (!query->target->uuid || uuid_matches(query, header_size, unslid_image));
    }
    return false;
}

static hk_cache_patch_status_t open_table(query_t *query) {
    const uint8_t *cache = query->cache;
    const size_t cache_size = query->target->cache_size;
    if (cache_size < HK_DYLD_CACHE_PATCH_INFO_SIZE + 8u ||
        cache_size > UINTPTR_MAX - (uintptr_t)cache ||
        !hk_dyld_cache_contains(cache, cache_size, query->target->image->base)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    const uint32_t header_size = hk_read_u32(cache + HK_DYLD_CACHE_MAPPING_OFFSET);
    rows_t mappings;
    if (header_size > cache_size ||
        !rows_at(query, header_size, hk_read_u32(cache + HK_DYLD_CACHE_MAPPING_COUNT),
                 MAPPING_INFO_SIZE, &mappings) ||
        mappings.count == 0 || hk_read_u64(mappings.data + 16) != 0) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    query->unslid_base = hk_read_u64(mappings.data);
    rows_t images;
    if (query->target->image->slide !=
            (uintptr_t)cache - (uintptr_t)query->unslid_base ||
        !find_importer(query, header_size, &images)) {
        return HK_CACHE_PATCH_MALFORMED;
    }

    const uint64_t address = hk_read_u64(cache + HK_DYLD_CACHE_PATCH_INFO_ADDR);
    query->patch_size = hk_read_u64(cache + HK_DYLD_CACHE_PATCH_INFO_SIZE);
    if (address == 0 || query->patch_size == 0) {
        // A cache built from chained fixups has discarded its images' own
        // binding data, so it must have a patch table.
        const uint32_t from_chains = 1u << 11;
        return header_size >= HK_DYLD_CACHE_FORMAT_FLAGS + 4u &&
                       (hk_read_u32(cache + HK_DYLD_CACHE_FORMAT_FLAGS) & from_chains)
                   ? HK_CACHE_PATCH_MALFORMED : HK_CACHE_PATCH_NO_METADATA;
    }
    rows_t patch;
    if (query->patch_size < 24 ||
        !rows_at(query, address - query->unslid_base, query->patch_size, 1, &patch)) {
        return HK_CACHE_PATCH_MALFORMED;
    }
    query->patch = patch.data;
    // Version 1 has no version field.
    query->table.version = header_size <= HK_DYLD_CACHE_SWIFT_OPTS_SIZE
        ? 1 : hk_read_u32(query->patch);
    if (query->table.version == 0) {
        return HK_CACHE_PATCH_UNSUPPORTED;
    }
    const hk_cache_patch_status_t status = load_table(query);
    return status == HK_CACHE_PATCH_OK && query->table.images.count != images.count
        ? HK_CACHE_PATCH_MALFORMED : status;
}

hk_cache_patch_status_t hk_dyld_cache_iterate_symbol_uses(
    const hk_cache_patch_target_t *target,
    const hk_symbol_candidates_t *candidates, hk_import_use_visit_fn visit,
    void *ctx) {
    query_t query = {
        .target = target, .cache = target->cache_base, .visit = visit, .ctx = ctx,
    };
    hk_cache_patch_status_t status = open_table(&query);
    if (status != HK_CACHE_PATCH_OK) {
        return status;
    }
    export_index_t index;
    status = target->is_live ? live_index(&query.table, &index)
                             : build_index(&query.table, &index);
    if (status != HK_CACHE_PATCH_OK) {
        return status;
    }
    for (unsigned i = 0; i < candidates->count && status == HK_CACHE_PATCH_OK; i++) {
        status = visit_named(&query, &index, candidates->names[i]);
    }
    if (!target->is_live) {
        free(index.entries);
    }
    return status;
}
