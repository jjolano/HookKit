#include "hk_native.h"
#include "../internal/HKPointerAuth.h"

#if defined(__arm64__) || defined(__aarch64__)

#include "../resolvers/HKMachO.h"
#include "../resolvers/HKSymbolTable.h"

#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Pointer authentication (arm64e only; identity on plain arm64): private
// symbols that resolve into instruction sections are returned signed with the
// function-pointer key, discriminator 0 -- the same recipe hk_native.c uses
// for the originals it hands out. Data symbols stay unsigned.
#define hk_sym_strip(p) ((void *)hk_pac_strip_code((uintptr_t)(p)))
#define hk_sym_sign(p)  ((void *)hk_pac_make_callable((uintptr_t)(p)))

#pragma mark - dyld shared cache local symbols

// Cached images keep their local symbols in the cache files but outside the
// mapped regions, so they have to be read from disk. iOS 16+ splits them into a
// .symbols subcache; iOS 15 and earlier embed them in the main cache. Both use
// the same header layout, so one probe loop covers both.

extern const void *_dyld_get_shared_cache_range(size_t *length) __attribute__((weak_import));

// Byte offsets into dyld_cache_header. Fixed since the format was introduced;
// the header only ever grew past them.
#define HK_DCH_MAGIC              0
#define HK_DCH_MAPPING_OFFSET     16
#define HK_DCH_LOCAL_SYMS_OFFSET  72
#define HK_DCH_LOCAL_SYMS_SIZE    80
#define HK_DCH_MIN_MAPPING_OFFSET 88    // header must reach at least this far for the fields above to exist

struct hk_local_symbols_info {
    uint32_t nlistOffset;
    uint32_t nlistCount;
    uint32_t stringsOffset;
    uint32_t stringsSize;
    uint32_t entriesOffset;
    uint32_t entriesCount;
};

struct hk_cache_symbols {
    const hk_macho_nlist64_t *nlist;
    uint32_t nlist_count;
    const char *strings;
    uint32_t strings_size;
    const uint8_t *entries;
    uint32_t entries_count;
    size_t entry_stride;            // 12 (uint32 dylibOffset) or 16 (uint64)
    // Sorted (dylibOffset, entryIndex) index over `entries`, built once so
    // bind_cache_symbols is O(log entries) instead of a linear scan per
    // image.
    struct hk_cache_entry_index *entry_index;
    uint32_t entry_index_count;
    bool valid;
};

struct hk_cache_entry_index {
    uint64_t dylib_offset;
    uint32_t entry_index;
};

static int entry_index_cmp(const void *a, const void *b) {
    uint64_t da = ((const struct hk_cache_entry_index *)a)->dylib_offset;
    uint64_t db = ((const struct hk_cache_entry_index *)b)->dylib_offset;
    return da < db ? -1 : da > db ? 1 : 0;
}

static uint64_t entry_dylib_offset(const uint8_t *entry, size_t stride) {
    if(stride == 16) {
        uint64_t value;
        memcpy(&value, entry, sizeof(value));
        return value;
    }

    uint32_t value;
    memcpy(&value, entry, sizeof(value));
    return value;
}

static uint32_t entry_nlist_start(const uint8_t *entry, size_t stride) {
    uint32_t value;
    memcpy(&value, entry + (stride == 16 ? 8 : 4), sizeof(value));
    return value;
}

static uint32_t entry_nlist_count(const uint8_t *entry, size_t stride) {
    uint32_t value;
    memcpy(&value, entry + (stride == 16 ? 12 : 8), sizeof(value));
    return value;
}

// Discriminates the 32-bit and 64-bit entry layouts: with the wrong stride the
// nlist ranges read as garbage and overrun the symbol table almost immediately.
static bool entries_plausible(const uint8_t *entries, uint32_t count, size_t stride,
                              uint32_t nlist_total, size_t available) {
    if(count == 0 || (size_t)count * stride > available) {
        return false;
    }

    uint32_t probe = count < 8 ? count : 8;

    for(uint32_t i = 0; i < probe; i++) {
        const uint8_t *entry = entries + ((size_t)i * stride);

        if((uint64_t)entry_nlist_start(entry, stride) + entry_nlist_count(entry, stride) > nlist_total) {
            return false;
        }
    }

    return true;
}

static bool parse_cache_symbols(const uint8_t *map, size_t map_size, struct hk_cache_symbols *out) {
    if(map_size < 0x100 || memcmp(map + HK_DCH_MAGIC, "dyld_v1", 7) != 0) {
        return false;
    }

    uint32_t mapping_offset;
    memcpy(&mapping_offset, map + HK_DCH_MAPPING_OFFSET, sizeof(mapping_offset));

    if(mapping_offset < HK_DCH_MIN_MAPPING_OFFSET) {
        return false;
    }

    uint64_t syms_offset;
    uint64_t syms_size;
    memcpy(&syms_offset, map + HK_DCH_LOCAL_SYMS_OFFSET, sizeof(syms_offset));
    memcpy(&syms_size, map + HK_DCH_LOCAL_SYMS_SIZE, sizeof(syms_size));

    if(syms_offset == 0 || syms_size < sizeof(struct hk_local_symbols_info)) {
        return false;
    }

    if(syms_offset > map_size || syms_size > map_size - syms_offset) {
        return false;
    }

    const uint8_t *region = map + syms_offset;
    struct hk_local_symbols_info info;
    memcpy(&info, region, sizeof(info));


    if((uint64_t)info.nlistOffset + ((uint64_t)info.nlistCount * sizeof(hk_macho_nlist64_t)) > syms_size) {
        return false;
    }
    uintptr_t nlist_address = (uintptr_t)(region + info.nlistOffset);
    if((nlist_address % _Alignof(hk_macho_nlist64_t)) != 0) {
        return false;
    }

    if((uint64_t)info.stringsOffset + info.stringsSize > syms_size) {
        return false;
    }

    if(info.entriesOffset > syms_size) {
        return false;
    }

    const uint8_t *entries = region + info.entriesOffset;
    size_t entries_available = (size_t)(syms_size - info.entriesOffset);
    size_t stride = 0;

    // A separate .symbols subcache implies the 64-bit layout, but probe rather
    // than assume: validate one and fall back to the other.
    if(entries_plausible(entries, info.entriesCount, 16, info.nlistCount, entries_available)) {
        stride = 16;
    } else if(entries_plausible(entries, info.entriesCount, 12, info.nlistCount, entries_available)) {
        stride = 12;
    } else {
        return false;
    }

    out->nlist = (const hk_macho_nlist64_t *)(region + info.nlistOffset);
    out->nlist_count = info.nlistCount;
    out->strings = (const char *)(region + info.stringsOffset);
    out->strings_size = info.stringsSize;
    out->entries = entries;
    out->entries_count = info.entriesCount;
    out->entry_stride = stride;
    out->valid = true;
    return true;
}

// Mapped once for the process lifetime: the region is large and read-only, and
// every cached image needs it.
static const struct hk_cache_symbols *cache_symbols(void) {
    static struct hk_cache_symbols symbols;
    static dispatch_once_t once = 0;

    dispatch_once(&once, ^{
        // Deliberately NOT routed through the jailbreak-root helper. That prefixes the
        // jailbreak root (/var/jb/...) onto paths a rootless install
        // relocates, and the shared cache is not one of them -- it stays at
        // its system path on every jailbreak. Prefixing here would only ever
        // produce paths that do not exist.
        static const char *candidates[] = {
            "/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64e.symbols",
            "/System/Cryptexes/OS/System/Library/dyld/dyld_shared_cache_arm64.symbols",
            "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e",
            "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64"
        };

        for(size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
            int fd = open(candidates[i], O_RDONLY);

            if(fd < 0) {
                continue;
            }

            struct stat st;

            if(fstat(fd, &st) != 0 || st.st_size <= 0) {
                close(fd);
                continue;
            }

            void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
            close(fd);

            if(map == MAP_FAILED) {
                continue;
            }

            if(parse_cache_symbols((const uint8_t *)map, (size_t)st.st_size, &symbols)) {
                // Index the entries once (process lifetime, like the map):
                // bind_cache_symbols binary-searches it. The table is static
                // while the process lives — the cache file never changes.
                symbols.entry_index = malloc((size_t)symbols.entries_count * sizeof(struct hk_cache_entry_index));

                if(symbols.entry_index) {
                    for(uint32_t i = 0; i < symbols.entries_count; i++) {
                        symbols.entry_index[i].dylib_offset = entry_dylib_offset(symbols.entries + ((size_t)i * symbols.entry_stride), symbols.entry_stride);
                        symbols.entry_index[i].entry_index = i;
                    }

                    qsort(symbols.entry_index, symbols.entries_count, sizeof(struct hk_cache_entry_index), entry_index_cmp);
                    symbols.entry_index_count = symbols.entries_count;
                }

                return;
            }

            munmap(map, (size_t)st.st_size);
        }
    });

    return symbols.valid ? &symbols : NULL;
}

// A cached dylib's mach_header and the cache base are both slid by the same
// amount, so their difference is exactly the unslid file offset the local
// symbols entries are keyed by.
static bool cache_image_offset(const void *header, uint64_t *out_offset) {
    if(!_dyld_get_shared_cache_range) {
        return false;
    }

    size_t length = 0;
    const void *base = _dyld_get_shared_cache_range(&length);

    if(!base || length == 0) {
        return false;
    }

    uintptr_t addr = (uintptr_t)header;
    uintptr_t start = (uintptr_t)base;

    if(addr < start || addr >= start + length) {
        return false;
    }

    *out_offset = (uint64_t)(addr - start);
    return true;
}

static bool bind_entry(const struct hk_cache_symbols *symbols, const uint8_t *entry,
                       hk_symbol_table_view_t *out_view) {
    uint32_t start = entry_nlist_start(entry, symbols->entry_stride);
    uint32_t count = entry_nlist_count(entry, symbols->entry_stride);

    if((uint64_t)start + count > symbols->nlist_count) {
        return false;
    }

    out_view->nlist = symbols->nlist + start;
    out_view->nlist_count = count;
    out_view->strings = symbols->strings;
    out_view->strings_size = symbols->strings_size;
    return true;
}

static bool bind_cache_symbols(const void *header, hk_symbol_table_view_t *out_view) {
    const struct hk_cache_symbols *symbols = cache_symbols();
    uint64_t dylib_offset = 0;

    if(!symbols || !cache_image_offset(header, &dylib_offset)) {
        return false;
    }

    if(symbols->entry_index) {
        // Binary search the sorted index; the linear scan is the OOM fallback.
        size_t lo = 0;
        size_t hi = symbols->entry_index_count;

        while(lo < hi) {
            size_t mid = (lo + hi) / 2;

            if(symbols->entry_index[mid].dylib_offset < dylib_offset) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }

        if(lo < symbols->entry_index_count && symbols->entry_index[lo].dylib_offset == dylib_offset) {
            return bind_entry(symbols, symbols->entries + ((size_t)symbols->entry_index[lo].entry_index * symbols->entry_stride), out_view);
        }

        return false;
    }

    for(uint32_t i = 0; i < symbols->entries_count; i++) {
        const uint8_t *entry = symbols->entries + ((size_t)i * symbols->entry_stride);

        if(entry_dylib_offset(entry, symbols->entry_stride) != dylib_offset) {
            continue;
        }

        return bind_entry(symbols, entry, out_view);
    }

    return false;
}

#pragma mark - Public API

// The load-command region of a live image: the fixed header plus its declared
// sizeofcmds. The header is dyld-validated; this is the honest bound the
// bounded Mach-O parser requires.
static bool loaded_header_region(const void *header, size_t *out_size) {
    hk_macho_header_t parsed;

    if(hk_macho_peek_header(header, HK_MACHO_HEADER_64_SIZE, &parsed) != HK_MACHO_OK) {
        return false;
    }

    if((uint64_t)parsed.sizeofcmds > SIZE_MAX - HK_MACHO_HEADER_64_SIZE) {
        return false;
    }

    *out_size = HK_MACHO_HEADER_64_SIZE + (size_t)parsed.sizeofcmds;
    return true;
}

void *hk_native_find_loaded_cache_symbol(const void *header, intptr_t slide,
                                         const char *name,
                                         uint64_t *out_raw_value) {
    if(out_raw_value) {
        *out_raw_value = 0;
    }
    if(!header || !name || !*name) {
        return NULL;
    }

    hk_symbol_table_view_t view;

    if(!bind_cache_symbols(header, &view)) {
        return NULL;
    }

    hk_symbol_query_t query = {
        .name = name,
        .convention = HK_SYMBOL_NAME_C,
        .visibility = HK_SYMBOL_VISIBILITY_ANY,
    };
    hk_symbol_match_t match;

    if(!hk_symbol_table_find(&view, &query, &match)) {
        return NULL;
    }

    void *address = (void *)(uintptr_t)((intptr_t)match.n_value + slide);

    // Sign code only: n_sect identifies the Mach-O section the symbol lives
    // in. Instruction sections (code) get the function-pointer signature;
    // data symbols and unknown sections stay unsigned (fail closed -- the
    // callers that consume these strip them anyway).
    size_t header_region = 0;
    uint32_t section_flags = 0;

    if(match.n_sect != 0 &&
       loaded_header_region(header, &header_region) &&
       hk_macho_section_flags(header, header_region, match.n_sect, &section_flags) == HK_MACHO_OK &&
       hk_macho_section_is_code(section_flags)) {
        address = hk_sym_sign(hk_sym_strip(address));
    }

    if(out_raw_value) {
        *out_raw_value = match.n_value;
    }

    return address;
}

#else   // !arm64

void *hk_native_find_loaded_cache_symbol(const void *header, intptr_t slide,
                                         const char *name,
                                         uint64_t *out_raw_value) {
    (void)header;
    (void)slide;
    (void)name;
    if(out_raw_value) {
        *out_raw_value = 0;
    }
    return NULL;
}

#endif
