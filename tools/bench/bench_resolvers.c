// bench_resolvers.c: synthetic host resolver microbenchmarks.
#include "bench_common.h"
#include "../../src/resolvers/HKMachO.h"
#include "../../src/resolvers/HKSymbolTable.h"
#include "../../src/resolvers/HKExportTrie.h"
#include "../../src/core/HKImageCatalog.h"
#include "../../src/resolvers/HKDyldCachePatches.h"
#include <assert.h>
#include <string.h>
#include <stdlib.h>

static uint8_t g_trie[] = {
    // node at 0: no terminal, 1 child: edge "a" -> 5
    0x00, 0x01, 0x61, 0x00, 0x05,
    // node at 5: no terminal, 1 child: edge "b" -> 10
    0x00, 0x01, 0x62, 0x00, 0x0a,
    // node at 10: 2 terminal bytes (flags 0, address 0x10), no children
    0x02, 0x00, 0x10, 0x00
};

static void bench_export_hit(void *ctx) {
    (void)ctx;
    hk_export_symbol_t out;
    (void)hk_export_trie_find(g_trie, sizeof(g_trie), "ab", &out);
}
static void bench_export_miss(void *ctx) {
    (void)ctx;
    hk_export_symbol_t out;
    (void)hk_export_trie_find(g_trie, sizeof(g_trie), "zz", &out);
}

static void bench_symbol_candidates(void *ctx) {
    (void)ctx;
    hk_symbol_candidates_t c;
    (void)hk_symbol_build_candidates("mySym", HK_SYMBOL_NAME_C, &c);
}

// Minimal 64-bit Mach-O header for the parser.
static uint8_t g_fake_macho[HK_MACHO_HEADER_64_SIZE + 32] = {0};
static void init_fake_macho(void) {
    // magic 64 + ncmds 0 etc.
    g_fake_macho[0]=0xcf; g_fake_macho[1]=0xfa; g_fake_macho[2]=0xed; g_fake_macho[3]=0xfe;
    // cputype arm64 0x0100000c
    g_fake_macho[4]=0x0c; g_fake_macho[5]=0x00; g_fake_macho[6]=0x00; g_fake_macho[7]=0x01;
    // filetype 2
    g_fake_macho[12]=0x02;
    // sizeofcmds 0
}
static void bench_macho_open(void *ctx) {
    (void)ctx;
    hk_macho_image_t image;
    (void)hk_macho_open_loaded(g_fake_macho, 0, &image);
}


static bool visit_noop(void *c, const hk_image_entry_t *e){ (void)c;(void)e; return true; }
static void bench_catalog_100(void *ctx){
    hk_image_catalog_t *cat = ctx;
    hk_image_selector_t sel; memset(&sel,0,sizeof(sel));
    sel.struct_size=sizeof(sel); sel.struct_version=HK_ABI_VERSION_3_0;
    sel.kind=HK_IMAGE_ANY_LOADED;
    hk_image_catalog_match(cat,&sel,visit_noop,NULL);
}
static hk_image_catalog_t *make_catalog(int n){
    hk_image_catalog_t *c = hk_image_catalog_create();
    hk_image_entry_t *live = calloc((size_t)n, sizeof(*live));
    char (*paths)[32] = calloc((size_t)n, sizeof(*paths));
    for(int i=0;i<n;i++){
        snprintf(paths[i],sizeof(paths[i]),"/a/b/%d.dylib",i);
        live[i] = (hk_image_entry_t){.path=paths[i], .header=(void*)(uintptr_t)(0x1000 + i*0x1000)};
    }
    assert(c && hk_image_catalog_reconcile(c, live, (size_t)n, NULL));
    free(live);
    free(paths);
    return c;
}


// One sample models one preparation across 64 importers in a 2048-image cache.
// Keep lookup allocation and its first export scan inside the timed sample.
//
// Besides the single _bench_target symbol, the pool carries CACHE_SYMBOLS
// distinct symbols and every importer's client-export list references all of
// them, so one preparation resolves all of them. Symbols live at the tail of
// the export pool (below _bench_target) and each owns one patch location.
enum {
    CACHE_IMPORTERS = 64, CACHE_IMAGE_COUNT = 2048, CACHE_EXPORTS = 16384,
    CACHE_SYMBOLS = 32,
    // Symbol seeds [0, CACHE_PRESENT_SYMBOLS) exist in the cache; higher seeds
    // are queried under names the cache does not carry (missing-heavy case).
    CACHE_PRESENT_SYMBOLS = 8,
    // Client-export entries per importer: CACHE_SYMBOLS plus _bench_target.
    CACHE_CLIENT_ENTRIES = CACHE_SYMBOLS + 1,
    CACHE_SYMBOL_EXPORT_BASE = CACHE_EXPORTS - 1 - CACHE_SYMBOLS,
    // Location of symbol `k` (location 0 belongs to _bench_target at 0x200).
    CACHE_SYMBOL_LOCATION_BASE = 0x208,
    CACHE_SYMBOL_LOCATION_STRIDE = 8,
    CACHE_HEADERS = 0x20000, CACHE_PATCH = 0x40000,
    CACHE_IMAGES = CACHE_PATCH + 0x100,
    CACHE_EXPORT_TABLE = CACHE_IMAGES + CACHE_IMAGE_COUNT * 16,
    CACHE_CLIENTS = CACHE_EXPORT_TABLE + CACHE_EXPORTS * 8,
    CACHE_CLIENT_EXPORTS = CACHE_CLIENTS + CACHE_IMPORTERS * 12,
    CACHE_LOCATIONS = CACHE_CLIENT_EXPORTS + CACHE_IMPORTERS * CACHE_CLIENT_ENTRIES * 12,
    CACHE_GOT_CLIENTS = CACHE_LOCATIONS + CACHE_CLIENT_ENTRIES * 8,
    CACHE_NAMES = CACHE_GOT_CLIENTS + CACHE_IMAGE_COUNT * 8,
    CACHE_BYTES = CACHE_NAMES + CACHE_EXPORTS * 32
};
#define CACHE_UNSLID UINT64_C(0x0000700000000000)

static void cache_u32(uint8_t *b, size_t off, uint32_t value) {
    memcpy(b + off, &value, sizeof(value));
}
static void cache_u64(uint8_t *b, size_t off, uint64_t value) {
    memcpy(b + off, &value, sizeof(value));
}
static void cache_pair(uint8_t *b, size_t off, size_t address, size_t count) {
    cache_u64(b, off, CACHE_UNSLID + address);
    cache_u64(b, off + 8, count);
}

static uint8_t *make_patch_cache(void) {
    uint8_t *b = calloc(1, CACHE_BYTES);
    assert(b);
    cache_u32(b, 16, 0x200);
    cache_u32(b, 20, 1);
    cache_pair(b, 152, CACHE_PATCH, CACHE_BYTES - CACHE_PATCH);
    cache_u32(b, 220, 1u << 11);
    cache_u64(b, 0x200, CACHE_UNSLID);
    cache_u64(b, 0x208, CACHE_BYTES);
    cache_u32(b, 448, 0x240);
    cache_u32(b, 452, CACHE_IMAGE_COUNT);
    for (unsigned i = 0; i < CACHE_IMPORTERS; i++) {
        size_t header = CACHE_HEADERS + i * 0x400;
        size_t path = 0x11000 + i * 64;
        cache_u64(b, 0x240 + i * 32, CACHE_UNSLID + header);
        cache_u32(b, 0x258 + i * 32, (uint32_t)path);
        snprintf((char *)b + path, 64, "/usr/lib/bench%u.dylib", i);
        cache_u32(b, header, HK_MH_MAGIC_64);
        cache_u32(b, header + 4, 0x0100000c);
        cache_u32(b, header + 8, 2);
        cache_u32(b, header + 12, 6);
        cache_u32(b, header + 16, 1);
        cache_u32(b, header + 20, HK_SEGMENT_COMMAND_64_SIZE);
        cache_u32(b, header + 32, HK_LC_SEGMENT_64);
        cache_u32(b, header + 36, HK_SEGMENT_COMMAND_64_SIZE);
        memcpy(b + header + 40, "__DATA", 6);
        cache_u64(b, header + 56, CACHE_UNSLID + header);
        cache_u64(b, header + 64, 0x400);
        cache_u64(b, header + 72, header);
        cache_u64(b, header + 80, 0x400);
        cache_u32(b, header + 88, 3);
        cache_u32(b, header + 92, 3);
        cache_u32(b, CACHE_CLIENTS + i * 12, i);
        cache_u32(b, CACHE_CLIENTS + i * 12 + 4, i * CACHE_CLIENT_ENTRIES);
        cache_u32(b, CACHE_CLIENTS + i * 12 + 8, CACHE_CLIENT_ENTRIES);
        // Entry 0 is _bench_target; entries 1..CACHE_SYMBOLS are the symbols,
        // each pointing at its own location so emitted addresses stay distinct.
        size_t entry = CACHE_CLIENT_EXPORTS + (size_t)i * CACHE_CLIENT_ENTRIES * 12;
        cache_u32(b, entry, CACHE_EXPORTS - 1);
        cache_u32(b, entry + 8, 1);
        for (unsigned k = 0; k < CACHE_SYMBOLS; k++) {
            size_t symbol_entry = entry + (size_t)(k + 1) * 12;
            cache_u32(b, symbol_entry, CACHE_SYMBOL_EXPORT_BASE + k);
            cache_u32(b, symbol_entry + 4, k + 1);
            cache_u32(b, symbol_entry + 8, 1);
        }
    }
    cache_u32(b, CACHE_PATCH, 4);
    cache_pair(b, CACHE_PATCH + 8, CACHE_IMAGES, CACHE_IMAGE_COUNT);
    cache_pair(b, CACHE_PATCH + 24, CACHE_EXPORT_TABLE, CACHE_EXPORTS);
    cache_pair(b, CACHE_PATCH + 40, CACHE_CLIENTS, CACHE_IMPORTERS);
    cache_pair(b, CACHE_PATCH + 56, CACHE_CLIENT_EXPORTS,
               CACHE_IMPORTERS * CACHE_CLIENT_ENTRIES);
    cache_pair(b, CACHE_PATCH + 72, CACHE_LOCATIONS, CACHE_CLIENT_ENTRIES);
    cache_pair(b, CACHE_PATCH + 88, CACHE_NAMES, CACHE_EXPORTS * 32);
    cache_pair(b, CACHE_PATCH + 104, CACHE_GOT_CLIENTS, CACHE_IMAGE_COUNT);
    cache_pair(b, CACHE_PATCH + 120, CACHE_GOT_CLIENTS, 0);
    cache_pair(b, CACHE_PATCH + 136, CACHE_GOT_CLIENTS, 0);
    cache_u32(b, CACHE_IMAGES + (CACHE_IMAGE_COUNT - 1) * 16 + 4, CACHE_IMPORTERS);
    cache_u32(b, CACHE_IMAGES + (CACHE_IMAGE_COUNT - 1) * 16 + 12, CACHE_EXPORTS);
    cache_u32(b, CACHE_LOCATIONS, 0x200);
    for (unsigned i = 0; i < CACHE_EXPORTS; i++) {
        cache_u32(b, CACHE_EXPORT_TABLE + i * 8 + 4, i * 32);
        snprintf((char *)b + CACHE_NAMES + i * 32, 32, "_irrelevant_export_%u", i);
    }
    for (unsigned k = 0; k < CACHE_SYMBOLS; k++) {
        cache_u32(b, CACHE_LOCATIONS + (k + 1) * CACHE_SYMBOL_LOCATION_STRIDE,
                  CACHE_SYMBOL_LOCATION_BASE + k * CACHE_SYMBOL_LOCATION_STRIDE);
        snprintf((char *)b + CACHE_NAMES + (CACHE_SYMBOL_EXPORT_BASE + k) * 32, 32,
                 "_bench_sym_%02u", k);
    }
    strcpy((char *)b + CACHE_NAMES + (CACHE_EXPORTS - 1) * 32, "_bench_target");
    return b;
}

typedef struct { size_t count; uintptr_t address; } cache_result_t;
static void cache_collect(void *ctx, const hk_import_use_t *use) {
    cache_result_t *result = ctx;
    result->count++;
    result->address = use->address;
    assert(!use->schema.authenticated && !use->weak_import && use->addend == 0);
}
// One importer's preparation: open its image, then query the cache.
static void resolve_one(uint8_t *b, unsigned importer, const char *name, bool is_live,
                        size_t count, size_t location) {
    size_t header = CACHE_HEADERS + (size_t)importer * 0x400;
    hk_macho_image_t image;
    hk_symbol_candidates_t candidates;
    cache_result_t result = {0};
    if (hk_macho_open_loaded(b + header, (uintptr_t)b - (uintptr_t)CACHE_UNSLID,
                             &image) != HK_MACHO_OK ||
        !hk_symbol_build_candidates(name, HK_SYMBOL_NAME_C, &candidates)) {
        abort();
    }
    hk_cache_patch_target_t target = {
        .cache_base = b, .cache_size = CACHE_BYTES, .is_live = is_live,
        .image = &image,
        .image_path = (char *)b + 0x11000 + importer * 64,
    };
    hk_cache_patch_status_t status = hk_dyld_cache_iterate_symbol_uses(
        &target, &candidates, cache_collect, &result);
    assert(status == HK_CACHE_PATCH_OK);
    assert(result.count == count &&
           (count == 0 || result.address == (uintptr_t)b + header + location));
    (void)status; (void)count; (void)location;
}
static void bench_cache_traversal(uint8_t *b, bool is_live) {
    for (unsigned i = 0; i < CACHE_IMPORTERS; i++) {
        resolve_one(b, i, "bench_target", is_live, 1, 0x200);
    }
}
static void bench_cache_per_call(void *ctx) { bench_cache_traversal(ctx, false); }
static void bench_cache_lookup(void *ctx) { bench_cache_traversal(ctx, true); }

typedef struct {
    uint8_t *cache;
    unsigned present_symbols;
} resolve_bench_t;

static void bench_resolve_symbols(void *ctx) {
    const resolve_bench_t *bench = ctx;
    for (unsigned k = 0; k < CACHE_SYMBOLS; k++) {
        const bool present = k < bench->present_symbols;
        char name[32];
        snprintf(name, sizeof(name), present ? "bench_sym_%02u" : "bench_gone_%02u", k);
        for (unsigned i = 0; i < CACHE_IMPORTERS; i++) {
            resolve_one(bench->cache, i, name, true, present,
                        CACHE_SYMBOL_LOCATION_BASE + k * CACHE_SYMBOL_LOCATION_STRIDE);
        }
    }
}

int main(int argc, char **argv){
    size_t iters=50000;
    size_t warmup=200;
    for(int i=1;i<argc;i++){
        if(strcmp(argv[i],"--iters")==0 && i+1<argc) iters=(size_t)atoi(argv[++i]);
        if(strcmp(argv[i],"--warmup")==0 && i+1<argc) warmup=(size_t)atoi(argv[++i]);
    }
    init_fake_macho();
    hk_export_symbol_t found;
    assert(hk_export_trie_find(g_trie, sizeof(g_trie), "ab", &found) == HK_EXPORT_OK);
    hk_image_catalog_t *cat100 = make_catalog(100);
    hk_image_catalog_t *cat1000 = make_catalog(1000);

    hk_bench_run("export_trie_hit", bench_export_hit, NULL, warmup, iters, 1);
    hk_bench_run("export_trie_miss", bench_export_miss, NULL, warmup, iters, 1);
    hk_bench_run("symbol_candidates", bench_symbol_candidates, NULL, warmup, iters, 1);
    hk_bench_run("macho_open", bench_macho_open, NULL, warmup, iters, 1);
    hk_bench_run("catalog_match_100", bench_catalog_100, cat100, warmup, iters, 1);
    hk_bench_run("catalog_match_1000", bench_catalog_100, cat1000, warmup, (iters+9)/10, 1);

    uint8_t *cache = make_patch_cache();
    size_t cache_iters = iters < 30 ? iters : 30;
    size_t cache_warmup = warmup < 2 ? warmup : 2;
    // A cache that is not live is indexed on every call; the live one once.
    hk_bench_run("cache_64_importers_per_call", bench_cache_per_call, cache,
                 cache_warmup, cache_iters, 1);
    hk_bench_run("cache_64_importers_index", bench_cache_lookup, cache,
                 cache_warmup, cache_iters, 1);

    // Live index, medians in ns per (symbol, importer) preparation: every
    // queried name present, and only 8 of the 32.
    int multi_ops = CACHE_SYMBOLS * CACHE_IMPORTERS;
    resolve_bench_t all = { .cache = cache, .present_symbols = CACHE_SYMBOLS };
    resolve_bench_t missing = { .cache = cache, .present_symbols = CACHE_PRESENT_SYMBOLS };
    hk_bench_run("cache_32sym_64imp_index", bench_resolve_symbols, &all,
                 cache_warmup, cache_iters, multi_ops);
    hk_bench_run("cache_32sym_64imp_missheavy_index", bench_resolve_symbols, &missing,
                 cache_warmup, cache_iters, multi_ops);
    free(cache);

    hk_image_catalog_destroy(cat100);
    hk_image_catalog_destroy(cat1000);
    return 0;
}
