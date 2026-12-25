#include "HKRebindUses.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../resolvers/HKChainedFixups.h"
#include "../resolvers/HKDyldCache.h"
#include "../resolvers/HKImportSlots.h"
#include "../resolvers/HKMachO.h"

typedef struct {
    const hk_rebind_image_t *image;
    hk_macho_image_t macho;
    const char *symbol_name;
    hk_symbol_name_convention_t convention;
    hk_symbol_candidates_t candidates;
    hk_import_use_list_t *uses;
    // Why a visitor stopped the walk.
    hk_rebind_status_t status;
} search_t;

static bool same_schema(const hk_import_use_t *a, const hk_import_use_t *b) {
    return a->schema.authenticated == b->schema.authenticated &&
           a->schema.key == b->schema.key &&
           a->schema.diversity == b->schema.diversity &&
           a->schema.address_diversity == b->schema.address_diversity &&
           a->addend == b->addend;
}

static hk_rebind_status_t append_use(hk_import_use_list_t *list,
                                     const hk_import_use_t *use) {
    // Every cached image reports the cache-wide slots, in the same order, so a
    // repeat is most likely the one after the last repeat.
    for (size_t i = 0; i < list->count; i++) {
        const size_t at = (list->next_repeat + i) % list->count;
        if (list->items[at].address == use->address) {
            list->next_repeat = at + 1;
            return same_schema(&list->items[at], use) ? HK_REBIND_OK
                                                      : HK_REBIND_MALFORMED_IMAGE;
        }
    }
    if (list->count == list->capacity) {
        const size_t capacity = list->capacity ? list->capacity * 2 : 8;
        hk_import_use_t *items = realloc(list->items, capacity * sizeof(*items));
        if (!items) {
            return HK_REBIND_OUT_OF_MEMORY;
        }
        list->items = items;
        list->capacity = capacity;
    }
    list->items[list->count++] = *use;
    return HK_REBIND_OK;
}

static bool add_use(search_t *search, const hk_import_use_t *use) {
    search->status = append_use(search->uses, use);
    return search->status == HK_REBIND_OK;
}

// ---- LC_DYSYMTAB ----

static bool visit_import_slot(void *opaque, const hk_import_slot_t *slot) {
    search_t *search = opaque;
    if (!hk_symbol_candidates_contain(&search->candidates, slot->symbol_name)) {
        return true;
    }
    hk_import_use_t use = { .address = slot->address };
    if (strcmp(slot->sectname, "__auth_got") == 0) {
        use.schema = (hk_pac_schema_t){
            .authenticated = true, .key = HK_PAC_KEY_IA, .address_diversity = true,
        };
    }
    return add_use(search, &use);
}

static hk_rebind_status_t find_in_symbol_table(search_t *search) {
    const hk_macho_status_t status =
        hk_import_slots_iterate(&search->macho, visit_import_slot, search);
    return search->status == HK_REBIND_OK && status != HK_MACHO_OK
        ? HK_REBIND_MALFORMED_IMAGE : search->status;
}

// ---- dyld shared cache ----

static void visit_cache_use(void *opaque, const hk_import_use_t *use) {
    search_t *search = opaque;
    // The walk goes on after a failure.
    if (search->status == HK_REBIND_OK) {
        (void)add_use(search, use);
    }
}

// NOT_FOUND when the cache predates patch tables.
static hk_rebind_status_t find_in_cache(search_t *search, const void *cache_base,
                                        size_t cache_size, bool is_live) {
    const hk_rebind_image_t *image = search->image;
    const hk_cache_patch_target_t target = {
        .cache_base = cache_base,
        .cache_size = cache_size,
        .is_live = is_live,
        .image = &search->macho,
        .image_path = image->path,
        .uuid = image->uuid_present ? image->uuid : NULL,
        .include_shared_got = image->include_shared_cache_got,
    };
    const hk_cache_patch_status_t status = hk_dyld_cache_iterate_symbol_uses(
        &target, &search->candidates, visit_cache_use, search);
    if (search->status != HK_REBIND_OK) {
        return search->status;
    }
    switch (status) {
    case HK_CACHE_PATCH_OK:                    return HK_REBIND_OK;
    case HK_CACHE_PATCH_NO_METADATA:           return HK_REBIND_NOT_FOUND;
    case HK_CACHE_PATCH_SCOPE_UNREPRESENTABLE: return HK_REBIND_SCOPE_UNREPRESENTABLE;
    case HK_CACHE_PATCH_UNSUPPORTED:           return HK_REBIND_UNSUPPORTED_FORMAT;
    case HK_CACHE_PATCH_OUT_OF_MEMORY:         return HK_REBIND_OUT_OF_MEMORY;
    case HK_CACHE_PATCH_MALFORMED:             break;
    }
    return HK_REBIND_MALFORMED_IMAGE;
}

// ---- Chained fixups ----

#define MAX_SEGMENTS 64u

typedef struct {
    const void *file;
    size_t file_size;
    bool mapped;
    hk_macho_image_t slice;
    hk_chained_fixups_t fixups;
    hk_chained_segment_t segments[MAX_SEGMENTS];
    uint32_t segment_count;
    uint64_t base_vmaddr;
} chained_file_t;

static bool visit_segment(void *opaque, uint32_t index,
                          const hk_macho_segment_t *segment) {
    chained_file_t *file = opaque;
    file->segment_count = index + 1;
    if (index >= MAX_SEGMENTS) {
        return false;
    }
    // __PAGEZERO keeps its index but maps nothing.
    if (strcmp(segment->segname, "__PAGEZERO") != 0) {
        file->segments[index] = (hk_chained_segment_t){
            .image_offset = segment->vmaddr,
            .file_offset = segment->fileoff,
            .file_size = segment->filesize,
        };
        if (segment->vmaddr < file->base_vmaddr) {
            file->base_vmaddr = segment->vmaddr;
        }
    }
    return true;
}

static hk_rebind_status_t map_segments(chained_file_t *file) {
    file->base_vmaddr = UINT64_MAX;
    const hk_macho_status_t status =
        hk_macho_iterate_segments(&file->slice, visit_segment, file);
    if (file->segment_count > MAX_SEGMENTS) {
        return HK_REBIND_UNSUPPORTED_FORMAT;
    }
    if (status != HK_MACHO_OK || file->base_vmaddr == UINT64_MAX) {
        return HK_REBIND_MALFORMED_IMAGE;
    }
    for (uint32_t i = 0; i < file->segment_count; i++) {
        if (file->segments[i].image_offset >= file->base_vmaddr) {
            file->segments[i].image_offset -= file->base_vmaddr;
        }
    }
    return HK_REBIND_OK;
}

static hk_rebind_status_t parse_chained_file(const search_t *search,
                                             const uint8_t uuid[16],
                                             chained_file_t *file) {
    const hk_macho_status_t slice = hk_macho_open_slice(
        file->file, file->file_size, search->macho.header.cputype,
        search->macho.header.cpusubtype, &file->slice);
    if (slice != HK_MACHO_OK) {
        return slice == HK_MACHO_NOT_FOUND ? HK_REBIND_UNSUPPORTED_FORMAT
                                           : HK_REBIND_MALFORMED_IMAGE;
    }
    uint8_t file_uuid[16];
    const uint8_t *fixups;
    size_t size;
    if (hk_macho_copy_uuid(&file->slice, file_uuid) != HK_MACHO_OK ||
        memcmp(file_uuid, uuid, sizeof(file_uuid)) != 0 ||
        hk_macho_chained_fixups(&file->slice, &fixups, &size) != HK_MACHO_OK) {
        return HK_REBIND_MALFORMED_IMAGE;
    }
    switch (hk_chained_fixups_parse(fixups, size, &file->fixups)) {
    case HK_CHAINED_OK:          return map_segments(file);
    case HK_CHAINED_UNSUPPORTED: return HK_REBIND_UNSUPPORTED_FORMAT;
    case HK_CHAINED_MALFORMED:   break;
    }
    return HK_REBIND_MALFORMED_IMAGE;
}

static void close_chained_file(chained_file_t *file) {
    if (file->mapped) {
        munmap((void *)file->file, file->file_size);
    }
}

static bool map_file(const char *path, chained_file_t *file) {
    const int fd = path ? open(path, O_RDONLY) : -1;
    if (fd < 0) {
        return false;
    }
    struct stat status;
    void *map = MAP_FAILED;
    if (fstat(fd, &status) == 0 && status.st_size > 0 &&
        (uint64_t)status.st_size <= SIZE_MAX) {
        map = mmap(NULL, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    }
    close(fd);
    if (map == MAP_FAILED) {
        return false;
    }
    file->file = map;
    file->file_size = (size_t)status.st_size;
    file->mapped = true;
    return true;
}

static hk_rebind_status_t open_chained_file(const search_t *search,
                                            const uint8_t uuid[16],
                                            chained_file_t *file) {
    memset(file, 0, sizeof(*file));
    if (search->image->file_image) {
        file->file = search->image->file_image;
        file->file_size = search->image->file_image_size;
    } else if (!map_file(search->image->path, file)) {
        return HK_REBIND_METADATA_UNAVAILABLE;
    }
    const hk_rebind_status_t status = parse_chained_file(search, uuid, file);
    if (status != HK_REBIND_OK) {
        close_chained_file(file);
    }
    return status;
}

typedef struct {
    search_t *search;
    const hk_chained_fixups_t *fixups;
    hk_macho_loaded_image_t loaded;
} bind_walk_t;

static bool visit_bind(void *opaque, const hk_chained_bind_t *bind) {
    bind_walk_t *walk = opaque;
    search_t *search = walk->search;
    hk_chained_import_t import;
    if (hk_chained_import_at(walk->fixups, bind->import_index, &import) !=
        HK_CHAINED_OK) {
        search->status = HK_REBIND_MALFORMED_IMAGE;
        return false;
    }
    if (!hk_symbol_candidates_contain(&search->candidates, import.symbol_name)) {
        return true;
    }
    const uintptr_t header = (uintptr_t)search->image->header;
    const size_t mapped = walk->loaded.end - header;
    hk_import_use_t use = {
        .address = header + (uintptr_t)bind->image_offset,
        .weak_import = import.weak_import,
        .schema = bind->schema,
    };
    if (bind->image_offset > mapped ||
        mapped - bind->image_offset < sizeof(uint64_t) ||
        __builtin_add_overflow(import.addend, bind->addend, &use.addend)) {
        search->status = HK_REBIND_MALFORMED_IMAGE;
        return false;
    }
    return add_use(search, &use);
}

static hk_rebind_status_t walk_chains(search_t *search, const chained_file_t *file) {
    bind_walk_t walk = { .search = search, .fixups = &file->fixups };
    if (hk_macho_describe_loaded_image(search->image->header, search->image->slide,
                                       &walk.loaded) != HK_MACHO_OK ||
        !walk.loaded.mapped || walk.loaded.end < (uintptr_t)search->image->header) {
        return HK_REBIND_MALFORMED_IMAGE;
    }
    const hk_chained_status_t status = hk_chained_fixups_iterate_binds(
        &file->fixups, file->slice.base, file->slice.size, file->segments,
        file->segment_count, visit_bind, &walk);
    if (search->status != HK_REBIND_OK || status == HK_CHAINED_OK) {
        return search->status;
    }
    return status == HK_CHAINED_MALFORMED ? HK_REBIND_MALFORMED_IMAGE
                                          : HK_REBIND_UNSUPPORTED_FORMAT;
}

// Mapping a file and walking its thousands of binds dominates a hook, and hooks
// come in runs over the same images. The UUID tells a rebuilt image that was
// loaded at the same address apart.
typedef struct {
    const void *header;
    uint8_t uuid[16];
} image_key_t;

typedef struct {
    image_key_t image;
    chained_file_t file;
} cached_file_t;

typedef struct {
    image_key_t image;
    char *symbol_name;
    hk_symbol_name_convention_t convention;
    hk_import_use_t *items;
    size_t count;
} cached_uses_t;

// ponytail: small rings searched linearly. A map per image if hooks ever cycle
// through more images than this.
#define CACHED_FILES 4u
#define CACHED_USES  8u

static struct {
    pthread_mutex_t lock;
    cached_file_t files[CACHED_FILES];
    unsigned next_file;
    cached_uses_t uses[CACHED_USES];
    unsigned next_uses;
} g_cache = { .lock = PTHREAD_MUTEX_INITIALIZER };

static bool same_image(const image_key_t *a, const image_key_t *b) {
    return a->header == b->header && memcmp(a->uuid, b->uuid, sizeof(a->uuid)) == 0;
}

static const cached_uses_t *find_cached_uses(const search_t *search,
                                             const image_key_t *image) {
    for (unsigned i = 0; i < CACHED_USES; i++) {
        const cached_uses_t *entry = &g_cache.uses[i];
        if (entry->symbol_name && same_image(&entry->image, image) &&
            entry->convention == search->convention &&
            strcmp(entry->symbol_name, search->symbol_name) == 0) {
            return entry;
        }
    }
    return NULL;
}

static const chained_file_t *find_cached_file(const image_key_t *image) {
    for (unsigned i = 0; i < CACHED_FILES; i++) {
        if (g_cache.files[i].image.header && same_image(&g_cache.files[i].image, image)) {
            return &g_cache.files[i].file;
        }
    }
    return NULL;
}

static void cache_file(const image_key_t *image, const chained_file_t *file) {
    cached_file_t *entry = &g_cache.files[g_cache.next_file++ % CACHED_FILES];
    close_chained_file(&entry->file);
    *entry = (cached_file_t){ .image = *image, .file = *file };
}

static void forget_uses(cached_uses_t *entry) {
    free(entry->symbol_name);
    free(entry->items);
    *entry = (cached_uses_t){0};
}

// Uses of a symbol the image does not import are cached too: ruling that out
// takes a full walk. A failed allocation only means nothing is remembered.
static void cache_uses(const search_t *search, const image_key_t *image, size_t first) {
    const size_t count = search->uses->count - first;
    const size_t name_size = strlen(search->symbol_name) + 1;
    char *symbol_name = malloc(name_size);
    hk_import_use_t *items = count ? malloc(count * sizeof(*items)) : NULL;
    if (!symbol_name || (count && !items)) {
        free(symbol_name);
        free(items);
        return;
    }
    memcpy(symbol_name, search->symbol_name, name_size);
    if (count) {
        memcpy(items, search->uses->items + first, count * sizeof(*items));
    }
    cached_uses_t *entry = &g_cache.uses[g_cache.next_uses++ % CACHED_USES];
    forget_uses(entry);
    *entry = (cached_uses_t){
        .image = *image,
        .symbol_name = symbol_name,
        .convention = search->convention,
        .items = items,
        .count = count,
    };
}

static hk_rebind_status_t find_in_chains(search_t *search) {
    image_key_t image = { .header = search->image->header };
    if (hk_macho_copy_uuid(&search->macho, image.uuid) != HK_MACHO_OK) {
        return HK_REBIND_MALFORMED_IMAGE;
    }
    const size_t first = search->uses->count;
    chained_file_t own;
    hk_rebind_status_t status;

    if (search->image->file_image) {
        status = open_chained_file(search, image.uuid, &own);
        return status == HK_REBIND_OK ? walk_chains(search, &own) : status;
    }

    // A cached file is walked under the lock: another thread could otherwise
    // evict and unmap it. For the same reason an uncached one is walked before
    // it is published.
    pthread_mutex_lock(&g_cache.lock);
    const cached_uses_t *known = find_cached_uses(search, &image);
    if (known) {
        for (size_t i = 0; i < known->count && add_use(search, &known->items[i]); i++) {
        }
        pthread_mutex_unlock(&g_cache.lock);
        return search->status;
    }
    const chained_file_t *file = find_cached_file(&image);
    if (file) {
        status = walk_chains(search, file);
    } else {
        pthread_mutex_unlock(&g_cache.lock);
        status = open_chained_file(search, image.uuid, &own);
        if (status != HK_REBIND_OK) {
            return status;
        }
        status = walk_chains(search, &own);
        pthread_mutex_lock(&g_cache.lock);
        cache_file(&image, &own);
    }
    if (status == HK_REBIND_OK) {
        cache_uses(search, &image, first);
    }
    pthread_mutex_unlock(&g_cache.lock);
    return status;
}

// ----

hk_rebind_status_t hk_rebind_find_uses(const hk_rebind_image_t *image,
                                       const char *symbol_name,
                                       hk_symbol_name_convention_t convention,
                                       hk_import_use_list_t *uses) {
    search_t search = {
        .image = image,
        .symbol_name = symbol_name,
        .convention = convention,
        .uses = uses,
    };
    if (!hk_symbol_build_candidates(symbol_name, convention, &search.candidates)) {
        return HK_REBIND_INVALID_ARGUMENT;
    }
    if (hk_macho_open_loaded(image->header, image->slide, &search.macho) != HK_MACHO_OK) {
        return HK_REBIND_MALFORMED_IMAGE;
    }

    const void *cache_base = image->cache_base;
    size_t cache_size = image->cache_size;
    const bool is_live =
        !cache_base && hk_dyld_shared_cache_range(&cache_base, &cache_size);
    if (hk_dyld_cache_contains(cache_base, cache_size, image->header)) {
        const hk_rebind_status_t status =
            find_in_cache(&search, cache_base, cache_size, is_live);
        if (status != HK_REBIND_NOT_FOUND) {
            return status;
        }
    }

    const uint8_t *command;
    switch (hk_macho_find_load_command(&search.macho, HK_LC_DYLD_CHAINED_FIXUPS,
                                       HK_LINKEDIT_DATA_CMD_SIZE, &command)) {
    case HK_MACHO_OK:        return find_in_chains(&search);
    case HK_MACHO_NOT_FOUND: return find_in_symbol_table(&search);
    default:                 return HK_REBIND_MALFORMED_IMAGE;
    }
}
