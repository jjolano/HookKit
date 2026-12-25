#include "HKDyldCache.h"

#if defined(__APPLE__)
extern const void *_dyld_get_shared_cache_range(size_t *length)
    __attribute__((weak_import));
#endif

bool hk_dyld_shared_cache_range(const void **out_base, size_t *out_size) {
    *out_base = NULL;
    *out_size = 0;
#if defined(__APPLE__)
    if (_dyld_get_shared_cache_range) {
        *out_base = _dyld_get_shared_cache_range(out_size);
    }
#endif
    return *out_base != NULL && *out_size != 0;
}

bool hk_dyld_cache_contains(const void *base, size_t size, const void *header) {
    return base && (uintptr_t)header - (uintptr_t)base < size;
}

#if defined(__APPLE__) && defined(__arm64__)

#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "HKByteOrder.h"

// The local-symbols region: offsets and counts, relative to its start.
#define LOCAL_NLIST_OFFSET    0u
#define LOCAL_NLIST_COUNT     4u
#define LOCAL_STRINGS_OFFSET  8u
#define LOCAL_STRINGS_SIZE    12u
#define LOCAL_ENTRIES_OFFSET  16u
#define LOCAL_ENTRIES_COUNT   20u
#define LOCAL_HEADER_SIZE     24u

static struct {
    hk_symbol_table_view_t symbols;  // of every image
    // Which run of `symbols` belongs to the image at an offset in the cache.
    const uint8_t *entries;
    uint32_t entry_count;
    // 12 with a 32-bit image offset, 16 with a 64-bit one. 0 until loaded.
    size_t entry_size;
} g_local;

typedef struct {
    uint64_t image_offset;
    uint32_t first;
    uint32_t count;
} local_entry_t;

static local_entry_t read_entry(const uint8_t *entries, size_t entry_size, uint32_t index) {
    const uint8_t *entry = entries + (size_t)index * entry_size;
    const uint8_t *run = entry + entry_size - 8;
    return (local_entry_t){
        .image_offset = entry_size == 16 ? hk_read_u64(entry) : hk_read_u32(entry),
        .first = hk_read_u32(run),
        .count = hk_read_u32(run + 4),
    };
}

static bool run_in_table(local_entry_t entry, uint32_t total) {
    return (uint64_t)entry.first + entry.count <= total;
}

// Nothing in the file says which entry size it uses. Read with the wrong one,
// the first few runs overrun the symbol table.
static bool entries_have_size(const uint8_t *entries, uint32_t count, size_t entry_size,
                              uint32_t total, uint64_t available) {
    if (count == 0 || (uint64_t)count * entry_size > available) {
        return false;
    }
    for (uint32_t i = 0; i < count && i < 8; i++) {
        if (!run_in_table(read_entry(entries, entry_size, i), total)) {
            return false;
        }
    }
    return true;
}

static bool parse_local_symbols(const uint8_t *file, size_t file_size) {
    if (file_size < 0x100 || memcmp(file, "dyld_v1", 7) != 0 ||
        hk_read_u32(file + HK_DYLD_CACHE_MAPPING_OFFSET) <
            HK_DYLD_CACHE_LOCAL_SYMS_SIZE + 8u) {
        return false;
    }
    const uint64_t offset = hk_read_u64(file + HK_DYLD_CACHE_LOCAL_SYMS_OFFSET);
    const uint64_t size = hk_read_u64(file + HK_DYLD_CACHE_LOCAL_SYMS_SIZE);
    if (offset == 0 || size < LOCAL_HEADER_SIZE || offset > file_size ||
        size > file_size - offset) {
        return false;
    }
    const uint8_t *region = file + offset;
    const uint32_t nlist_offset = hk_read_u32(region + LOCAL_NLIST_OFFSET);
    const uint32_t nlist_count = hk_read_u32(region + LOCAL_NLIST_COUNT);
    const uint32_t strings_offset = hk_read_u32(region + LOCAL_STRINGS_OFFSET);
    const uint32_t strings_size = hk_read_u32(region + LOCAL_STRINGS_SIZE);
    const uint32_t entries_offset = hk_read_u32(region + LOCAL_ENTRIES_OFFSET);
    const uint32_t entry_count = hk_read_u32(region + LOCAL_ENTRIES_COUNT);
    if (nlist_offset + (uint64_t)nlist_count * sizeof(hk_macho_nlist64_t) > size ||
        (uint64_t)strings_offset + strings_size > size || entries_offset > size ||
        (uintptr_t)(region + nlist_offset) % _Alignof(hk_macho_nlist64_t) != 0) {
        return false;
    }
    const uint8_t *entries = region + entries_offset;
    const uint64_t available = size - entries_offset;
    g_local.entry_size =
        entries_have_size(entries, entry_count, 16, nlist_count, available)   ? 16
        : entries_have_size(entries, entry_count, 12, nlist_count, available) ? 12 : 0;
    g_local.entries = entries;
    g_local.entry_count = entry_count;
    g_local.symbols = (hk_symbol_table_view_t){
        .nlist = (const hk_macho_nlist64_t *)(const void *)(region + nlist_offset),
        .nlist_count = nlist_count,
        .strings = region + strings_offset,
        .strings_size = strings_size,
    };
    return g_local.entry_size != 0;
}

// The mapping is kept for the life of the process.
static void load_local_symbols(void) {
    // iOS 16 split these symbols off into a file of their own. The cache is a
    // system file, so its path does not move with the jailbreak root.
    static const char *const paths[] = {
        "/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e.symbols",
        "/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64.symbols",
        "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e",
        "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        const int fd = open(paths[i], O_RDONLY);
        if (fd < 0) {
            continue;
        }
        struct stat status;
        void *map = MAP_FAILED;
        if (fstat(fd, &status) == 0 && status.st_size > 0) {
            map = mmap(NULL, (size_t)status.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
        }
        close(fd);
        if (map == MAP_FAILED) {
            continue;
        }
        if (parse_local_symbols(map, (size_t)status.st_size)) {
            return;
        }
        munmap(map, (size_t)status.st_size);
    }
}

bool hk_dyld_local_symbols(const void *header, hk_symbol_table_view_t *out_view) {
    const void *base;
    size_t size;
    if (!hk_dyld_shared_cache_range(&base, &size) ||
        !hk_dyld_cache_contains(base, size, header)) {
        return false;
    }
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load_local_symbols);
    if (g_local.entry_size == 0) {
        return false;
    }
    const uint64_t image_offset = (uintptr_t)header - (uintptr_t)base;
    for (uint32_t i = 0; i < g_local.entry_count; i++) {
        const local_entry_t entry = read_entry(g_local.entries, g_local.entry_size, i);
        if (entry.image_offset == image_offset) {
            *out_view = g_local.symbols;
            out_view->nlist += entry.first;
            out_view->nlist_count = entry.count;
            return run_in_table(entry, g_local.symbols.nlist_count);
        }
    }
    return false;
}

#else

bool hk_dyld_local_symbols(const void *header, hk_symbol_table_view_t *out_view) {
    (void)header;
    (void)out_view;
    return false;
}

#endif
