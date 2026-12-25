#include <assert.h>
#include "test_fixtures.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Included for the live index, which is kept for the whole process.
#include "../../src/resolvers/HKDyldCachePatches.c"
#include "../../src/resolvers/HKDyldCache.h"

#define CACHE_SIZE 0x3000u
// Above ordinary host heap addresses, so the slide is negative.
#define UNSLID UINT64_C(0x0000700000000000)
#define IMPORTER_OFF 0x800u
#define OTHER_OFF 0x600u
#define SLOT0_OFF 0xA00u
#define SLOT1_OFF 0xA08u
#define GOT_OFF 0xC00u
#define PATCH_OFF 0x1000u
#define TEXTS_OFF 0x2000u
#define IMPORTER_PATH "/usr/lib/importer.dylib"

static uint32_t old_bits(bool auth, bool addr_div, uint8_t key,
                         uint16_t diversity, uint8_t addend) {
    return ((uint32_t)addend << 7) | ((uint32_t)auth << 12) |
           ((uint32_t)addr_div << 13) | ((uint32_t)key << 14) |
           ((uint32_t)diversity << 16);
}

static uint32_t v4_bits(bool auth, bool weak, bool addr_div, bool data_key,
                        uint16_t diversity, uint32_t addend) {
    uint32_t bits = (uint32_t)auth | ((uint32_t)weak << 8) |
                    (addend << 9);
    if (auth) {
        bits |= ((uint32_t)addr_div << 14) |
                ((uint32_t)data_key << 15) |
                ((uint32_t)diversity << 16);
    }
    return bits;
}

static void build_importer(uint8_t *cache, uint32_t offset) {
    uint8_t *header = cache + offset;
    put_u32(header, 0, HK_MH_MAGIC_64);
    put_u32(header, 4, 0x0100000c);
    put_u32(header, 8, 2);
    put_u32(header, 12, 6);
    put_u32(header, 16, 1);
    put_u32(header, 20, HK_SEGMENT_COMMAND_64_SIZE);
    put_u32(header, 32, HK_LC_SEGMENT_64);
    put_u32(header, 36, HK_SEGMENT_COMMAND_64_SIZE);
    memcpy(header + 40, "__DATA", 6);
    put_u64(header, 56, UNSLID + offset);
    put_u64(header, 64, 0x400);
    put_u64(header, 72, offset);
    put_u64(header, 80, 0x400);
    put_u32(header, 88, 3);
    put_u32(header, 92, 3);
}

static void build_cache_header(uint8_t *cache, uint32_t version) {
    uint32_t mapping_offset = version == 1 ? 0x180u : 0x200u;
    put_u32(cache, 16, mapping_offset);
    put_u32(cache, 20, 1);
    put_u64(cache, 152, UNSLID + PATCH_OFF);
    put_u64(cache, 160, 0x400);
    put_u32(cache, 220, 1u << 11);
    put_u64(cache, mapping_offset, UNSLID);
    put_u64(cache, mapping_offset + 8, CACHE_SIZE);
    put_u64(cache, mapping_offset + 16, 0);
    if (version == 1) {
        put_u32(cache, 24, 0x240);
        put_u32(cache, 28, 2);
    } else {
        put_u32(cache, 448, 0x240);
        put_u32(cache, 452, 2);
    }
    put_u64(cache, 0x240, UNSLID + OTHER_OFF);
    put_u32(cache, 0x258, 0x300);
    put_u64(cache, 0x260, UNSLID + IMPORTER_OFF);
    put_u32(cache, 0x278, 0x320);
    memcpy(cache + 0x300, "/usr/lib/def.dylib", 19);
    memcpy(cache + 0x320, IMPORTER_PATH, 24);
    build_importer(cache, IMPORTER_OFF);
}

static void build_v1(uint8_t *cache) {
    uint8_t *p = cache + PATCH_OFF;
    put_u64(p, 0, UNSLID + 0x1080);
    put_u64(p, 8, 2);
    put_u64(p, 16, UNSLID + 0x1090);
    put_u64(p, 24, 1);
    put_u64(p, 32, UNSLID + 0x10A0);
    put_u64(p, 40, 2);
    put_u64(p, 48, UNSLID + 0x10C0);
    put_u64(p, 56, 5);
    put_u32(cache, 0x1080, 0);
    put_u32(cache, 0x1084, 1);
    put_u32(cache, 0x1090, 0x100);
    put_u32(cache, 0x1094, 0);
    put_u32(cache, 0x1098, 2);
    put_u32(cache, 0x109C, 0);
    put_u32(cache, 0x10A0, SLOT0_OFF);
    put_u32(cache, 0x10A8, old_bits(true, true, HK_PAC_KEY_IA, 0x1111, 5));
    put_u32(cache, 0x10B0, SLOT1_OFF);
    put_u32(cache, 0x10B8, old_bits(false, false, 0, 0, 7));
    memcpy(cache + 0x10C0, "_foo", 5);
}

static void pair(uint8_t *p, size_t off, uint64_t address, uint64_t count) {
    put_u64(p, off, address);
    put_u64(p, off + 8, count);
}

static void build_v2_v4(uint8_t *cache, uint32_t version) {
    uint8_t *p = cache + PATCH_OFF;
    put_u32(p, 0, version);
    put_u32(p, 4, 0);
    pair(p, 8, UNSLID + 0x1100, 2);
    pair(p, 24, UNSLID + 0x1120, 1);
    pair(p, 40, UNSLID + 0x1128, 1);
    pair(p, 56, UNSLID + 0x1138, 1);
    pair(p, 72, UNSLID + 0x1148, 2);
    pair(p, 88, UNSLID + 0x1160, 5);
    if (version >= 3) {
        pair(p, 104, UNSLID + 0x1170, 2);
        pair(p, 120, UNSLID + 0x1180, 1);
        pair(p, 136, UNSLID + 0x1190, 1);
    }
    put_u32(cache, 0x1100, 0);
    put_u32(cache, 0x1104, 1);
    put_u32(cache, 0x1108, 0);
    put_u32(cache, 0x110C, 1);
    put_u32(cache, 0x1120, 0x100);
    put_u32(cache, 0x1124, 0);
    put_u32(cache, 0x1128, 1);
    put_u32(cache, 0x112C, 0);
    put_u32(cache, 0x1130, 1);
    put_u32(cache, 0x1138, 0);
    put_u32(cache, 0x113C, 0);
    put_u32(cache, 0x1140, 2);
    put_u32(cache, 0x1148, 0x200);
    put_u32(cache, 0x114C, version == 4
        ? v4_bits(true, true, true, false, 0x1234, 5)
        : old_bits(true, true, HK_PAC_KEY_IB, 0x1234, 5));
    put_u32(cache, 0x1150, 0x208);
    put_u32(cache, 0x1154, version == 4
        ? v4_bits(false, false, false, false, 0, 0x12345)
        : old_bits(false, false, 0, 0, 7));
    memcpy(cache + 0x1160, "_foo", 5);
    if (version >= 3) {
        put_u32(cache, 0x1170, 0);
        put_u32(cache, 0x1174, 1);
        put_u32(cache, 0x1180, 0);
        put_u32(cache, 0x1184, 0);
        put_u32(cache, 0x1188, 1);
        put_u64(cache, 0x1190, GOT_OFF);
        put_u32(cache, 0x1198, version == 4
            ? v4_bits(true, false, false, true, 0x4321, 3)
            : old_bits(true, false, HK_PAC_KEY_DA, 0x4321, 3));
    }
}

static void build_cache(uint8_t *cache, uint32_t version) {
    memset(cache, 0, CACHE_SIZE);
    build_cache_header(cache, version);
    if (version == 1) build_v1(cache);
    else build_v2_v4(cache, version);
}

// Two importers of two exports, both named "_foo", at the same two offsets
// from their own headers, so using one importer's locations for the other
// shows. Only the first export also has a shared GOT slot.
static void build_two_importers(uint8_t *cache, uint32_t version) {
    build_cache(cache, version);
    build_importer(cache, OTHER_OFF);
    pair(cache + PATCH_OFF, 24, UNSLID + 0x1230, 2);
    pair(cache + PATCH_OFF, 40, UNSLID + 0x1200, 2);
    pair(cache + PATCH_OFF, 56, UNSLID + 0x1250, 2);
    put_u32(cache, 0x1104, 2);
    put_u32(cache, 0x110C, 2);
    for (uint32_t i = 0; i < 2; i++) {
        put_u32(cache, 0x1200 + i * 12, i);
        put_u32(cache, 0x1208 + i * 12, 2);
        put_u32(cache, 0x1230 + i * 8, 0x100 + i * 8);
        put_u32(cache, 0x1250 + i * 12, i);
        put_u32(cache, 0x1254 + i * 12, i);
        put_u32(cache, 0x1258 + i * 12, 1);
    }
}

typedef struct {
    hk_macho_image_t image;
    hk_cache_patch_target_t target;
} view_t;

static void open_view(view_t *view, uint8_t *cache, uint32_t importer) {
    assert(hk_macho_open_loaded(cache + importer,
                                (uintptr_t)cache - (uintptr_t)UNSLID,
                                &view->image) == HK_MACHO_OK);
    view->target = (hk_cache_patch_target_t){
        .cache_base = cache,
        .cache_size = CACHE_SIZE,
        .image = &view->image,
        .image_path = importer == IMPORTER_OFF ? IMPORTER_PATH : "/usr/lib/def.dylib",
        .include_shared_got = true,
    };
}

typedef struct {
    hk_import_use_t uses[8];
    size_t count;
} collected_t;

static void collect(void *opaque, const hk_import_use_t *use) {
    collected_t *result = opaque;
    assert(result->count < 8);
    result->uses[result->count++] = *use;
}

static hk_cache_patch_status_t iterate(const hk_cache_patch_target_t *target,
                                       const char *name,
                                       hk_symbol_name_convention_t convention,
                                       collected_t *out) {
    hk_symbol_candidates_t candidates;
    assert(hk_symbol_build_candidates(name, convention, &candidates));
    out->count = 0;
    return hk_dyld_cache_iterate_symbol_uses(target, &candidates, collect, out);
}

// The query succeeds and visits exactly these uses, in any order.
static void expect_uses(const hk_cache_patch_target_t *target, const char *name,
                        hk_symbol_name_convention_t convention,
                        const uint8_t *cache, const hk_import_use_t *expected,
                        size_t count) {
    collected_t got;
    assert(iterate(target, name, convention, &got) == HK_CACHE_PATCH_OK);
    assert(got.count == count);
    for (size_t i = 0; i < count; i++) {
        const uintptr_t address = (uintptr_t)cache + expected[i].address;
        size_t matches = 0;
        for (size_t j = 0; j < got.count; j++) {
            const hk_import_use_t *use = &got.uses[j];
            matches += use->address == address &&
                       use->addend == expected[i].addend &&
                       use->weak_import == expected[i].weak_import &&
                       use->schema.authenticated == expected[i].schema.authenticated &&
                       use->schema.address_diversity == expected[i].schema.address_diversity &&
                       use->schema.key == expected[i].schema.key &&
                       use->schema.diversity == expected[i].schema.diversity;
        }
        assert(matches == 1);
    }
}

// `address` is a cache offset here.
#define AUTH(off, key_, diversity_, by_address, addend_, weak) \
    { .address = (off), .addend = (addend_), .weak_import = (weak), \
      .schema = { .authenticated = true, .key = (key_), \
                  .diversity = (diversity_), .address_diversity = (by_address) } }
#define PLAIN(off, addend_) { .address = (off), .addend = (addend_) }

static void test_every_version_decodes_its_uses(uint8_t *cache) {
    const hk_import_use_t v1[] = {
        AUTH(SLOT0_OFF, HK_PAC_KEY_IA, 0x1111, true, 5, false),
        PLAIN(SLOT1_OFF, 7),
    };
    // Versions 2 and 3; only 3 has the third, shared one.
    const hk_import_use_t v3[] = {
        AUTH(SLOT0_OFF, HK_PAC_KEY_IB, 0x1234, true, 5, false),
        PLAIN(SLOT1_OFF, 7),
        AUTH(GOT_OFF, HK_PAC_KEY_DA, 0x4321, false, 3, false),
    };
    const hk_import_use_t v4[] = {
        AUTH(SLOT0_OFF, HK_PAC_KEY_IA, 0x1234, true, 5, true),
        PLAIN(SLOT1_OFF, 0x12345),
        AUTH(GOT_OFF, HK_PAC_KEY_DA, 0x4321, false, 3, false),
    };
    const struct { const hk_import_use_t *uses; size_t count; } versions[] = {
        { v1, 2 }, { v3, 2 }, { v3, 3 }, { v4, 3 },
    };
    for (uint32_t version = 1; version <= 4; version++) {
        build_cache(cache, version);
        view_t view;
        open_view(&view, cache, IMPORTER_OFF);
        expect_uses(&view.target, "foo", HK_SYMBOL_NAME_C, cache,
                    versions[version - 1].uses, versions[version - 1].count);
        expect_uses(&view.target, "missing", HK_SYMBOL_NAME_C, cache, NULL, 0);
        expect_uses(&view.target, "foo", HK_SYMBOL_NAME_MACHO_EXACT, cache, NULL, 0);
        if (version >= 3) {
            view.target.include_shared_got = false;
            collected_t got;
            assert(iterate(&view.target, "foo", HK_SYMBOL_NAME_C, &got) ==
                   HK_CACHE_PATCH_SCOPE_UNREPRESENTABLE);
        }
    }
}

// Every export whose name matches is followed, in whichever image defines it.
static void test_all_matching_definitions_are_followed(uint8_t *cache) {
    const hk_import_use_t slot0 = AUTH(SLOT0_OFF, HK_PAC_KEY_IA, 0x1234, true, 5, true);
    const hk_import_use_t slot1 = PLAIN(SLOT1_OFF, 0x12345);
    const hk_import_use_t got = AUTH(GOT_OFF, HK_PAC_KEY_DA, 0x4321, false, 3, false);
    const hk_import_use_t all[] = { slot0, slot1, got };
    const hk_import_use_t first[] = { slot0, got };
    view_t view;

    // One export is "_foo", the other "foo": both are spellings of the C name.
    build_two_importers(cache, 4);
    put_u32(cache, 0x123C, 1);
    open_view(&view, cache, IMPORTER_OFF);
    expect_uses(&view.target, "foo", HK_SYMBOL_NAME_C, cache, all, 3);
    expect_uses(&view.target, "foo", HK_SYMBOL_NAME_MACHO_EXACT, cache, &slot1, 1);
    expect_uses(&view.target, "_foo", HK_SYMBOL_NAME_MACHO_EXACT, cache, first, 2);

    // The same name defined once in each of two images.
    build_two_importers(cache, 4);
    put_u32(cache, 0x1104, 1);
    put_u32(cache, 0x110C, 1);
    put_u32(cache, 0x1110, 1);
    put_u32(cache, 0x1114, 1);
    put_u32(cache, 0x1118, 1);
    put_u32(cache, 0x111C, 1);
    put_u32(cache, 0x1200, 1);
    put_u32(cache, 0x1208, 1);
    put_u32(cache, 0x1210, 1);
    put_u32(cache, 0x1214, 1);
    open_view(&view, cache, IMPORTER_OFF);
    expect_uses(&view.target, "foo", HK_SYMBOL_NAME_C, cache, all, 3);
}

static void test_only_a_live_cache_is_indexed_once(uint8_t *cache) {
    const hk_import_use_t mine[] = {
        AUTH(SLOT0_OFF, HK_PAC_KEY_IA, 0x1234, true, 5, true),
        PLAIN(SLOT1_OFF, 0x12345),
        AUTH(GOT_OFF, HK_PAC_KEY_DA, 0x4321, false, 3, false),
    };
    const hk_import_use_t theirs[] = {
        AUTH(OTHER_OFF + 0x200, HK_PAC_KEY_IA, 0x1234, true, 5, true),
        PLAIN(OTHER_OFF + 0x208, 0x12345),
        AUTH(GOT_OFF, HK_PAC_KEY_DA, 0x4321, false, 3, false),
    };
    view_t me, other;

    build_two_importers(cache, 4);
    open_view(&me, cache, IMPORTER_OFF);
    open_view(&other, cache, OTHER_OFF);
    expect_uses(&me.target, "foo", HK_SYMBOL_NAME_C, cache, mine, 3);
    expect_uses(&other.target, "foo", HK_SYMBOL_NAME_C, cache, theirs, 3);
    memcpy(cache + 0x1160, "_bar", 5);
    expect_uses(&me.target, "foo", HK_SYMBOL_NAME_C, cache, NULL, 0);
    expect_uses(&me.target, "bar", HK_SYMBOL_NAME_C, cache, mine, 3);
    assert(!g_live.built);

    build_two_importers(cache, 4);
    put_u32(cache, 0x1234, 0x0FFFFFFF);
    me.target.is_live = other.target.is_live = true;
    collected_t got;
    assert(iterate(&me.target, "foo", HK_SYMBOL_NAME_C, &got) ==
           HK_CACHE_PATCH_MALFORMED);
    assert(!g_live.built);
    put_u32(cache, 0x1234, 0);
    expect_uses(&me.target, "foo", HK_SYMBOL_NAME_C, cache, mine, 3);
    const index_entry_t *entries = g_live.index.entries;
    assert(g_live.built);
    expect_uses(&other.target, "foo", HK_SYMBOL_NAME_C, cache, theirs, 3);
    expect_uses(&me.target, "missing", HK_SYMBOL_NAME_C, cache, NULL, 0);
    assert(g_live.index.entries == entries);
}

static hk_cache_patch_status_t status_of(const hk_cache_patch_target_t *target) {
    collected_t got;
    return iterate(target, "foo", HK_SYMBOL_NAME_C, &got);
}

static void test_refusals(uint8_t *cache) {
    const struct {
        uint32_t version;
        size_t offset;
        uint32_t value;
        hk_cache_patch_status_t status;
    } cases[] = {
        // Cache header.
        { 4, 16, CACHE_SIZE + 1, HK_CACHE_PATCH_MALFORMED },   // header size
        { 4, 20, 0, HK_CACHE_PATCH_MALFORMED },                // no mappings
        { 4, 0x210, 1, HK_CACHE_PATCH_MALFORMED },             // first file offset
        { 4, 452, 1, HK_CACHE_PATCH_MALFORMED },               // importer unlisted
        { 4, 452, 3, HK_CACHE_PATCH_MALFORMED },               // image counts differ
        { 4, 0x278, 0x300, HK_CACHE_PATCH_MALFORMED },         // another path
        // Patch table.
        { 4, 160, 2, HK_CACHE_PATCH_MALFORMED },               // no version word
        { 4, 160, 32, HK_CACHE_PATCH_MALFORMED },              // arrays outside it
        { 4, 160, CACHE_SIZE, HK_CACHE_PATCH_MALFORMED },      // outside the cache
        { 4, PATCH_OFF, 0, HK_CACHE_PATCH_UNSUPPORTED },
        { 4, PATCH_OFF, 99, HK_CACHE_PATCH_UNSUPPORTED },
        { 4, PATCH_OFF + 4, 1, HK_CACHE_PATCH_MALFORMED },     // reserved
        { 4, PATCH_OFF + 112, 1, HK_CACHE_PATCH_MALFORMED },   // GOT image count
        // Rows.
        { 4, 0x110C, 9, HK_CACHE_PATCH_MALFORMED },            // export run
        { 4, 0x1124, 0x0FFFFFFF, HK_CACHE_PATCH_MALFORMED },   // name offset
        { 4, 0x1124, 0x10000000, HK_CACHE_PATCH_UNSUPPORTED }, // use kind
        { 4, 0x1104, 9, HK_CACHE_PATCH_MALFORMED },            // client run
        { 4, 0x1130, 9, HK_CACHE_PATCH_MALFORMED },            // client export run
        { 4, 0x1140, 9, HK_CACHE_PATCH_MALFORMED },            // location run
        { 4, 0x1174, 9, HK_CACHE_PATCH_MALFORMED },            // GOT export run
        { 4, 0x1188, 9, HK_CACHE_PATCH_MALFORMED },            // GOT location run
        { 4, 0x1148, 0x400, HK_CACHE_PATCH_MALFORMED },        // past the segment
        { 4, IMPORTER_OFF + 92, 1, HK_CACHE_PATCH_MALFORMED }, // read-only segment
        { 4, 0x1190, CACHE_SIZE, HK_CACHE_PATCH_MALFORMED },   // GOT slot outside
        { 1, 0x1084, 9, HK_CACHE_PATCH_MALFORMED },            // v1 export run
        { 1, 0x1098, 9, HK_CACHE_PATCH_MALFORMED },            // v1 location run
    };
    view_t view;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        build_cache(cache, cases[i].version);
        put_u32(cache, cases[i].offset, cases[i].value);
        open_view(&view, cache, IMPORTER_OFF);
        const hk_cache_patch_status_t status = status_of(&view.target);
        if (status != cases[i].status) {
            fprintf(stderr, "refusal case %zu: status %d\n", i, status);
        }
        assert(status == cases[i].status);
    }

    build_cache(cache, 4);
    open_view(&view, cache, IMPORTER_OFF);
    view.target.cache_size = HK_DYLD_CACHE_PATCH_INFO_SIZE;
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);
    view.target.cache_size = IMPORTER_OFF;  // the importer lies outside
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);
    view.target.cache_size = CACHE_SIZE;
    view.image.slide += 8;
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);

    uint8_t uuid[16] = { 0xAB, 0xCD };
    open_view(&view, cache, IMPORTER_OFF);
    view.target.uuid = uuid;
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);  // none listed
    put_u64(cache, HK_DYLD_CACHE_IMAGES_TEXT_OFFSET, TEXTS_OFF);
    put_u64(cache, HK_DYLD_CACHE_IMAGES_TEXT_COUNT, 1);
    memcpy(cache + TEXTS_OFF, uuid, sizeof(uuid));
    put_u64(cache, TEXTS_OFF + 16, UNSLID + IMPORTER_OFF);
    assert(status_of(&view.target) == HK_CACHE_PATCH_OK);
    uuid[15] = 1;
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);

    // Only a cache built from chained fixups must have patch tables.
    build_cache(cache, 4);
    open_view(&view, cache, IMPORTER_OFF);
    put_u64(cache, 152, 0);
    assert(status_of(&view.target) == HK_CACHE_PATCH_MALFORMED);
    put_u32(cache, 220, 0);
    assert(status_of(&view.target) == HK_CACHE_PATCH_NO_METADATA);
}

int main(void) {
    uint8_t *cache = aligned_alloc(64, CACHE_SIZE);
    assert(cache);
    assert(hk_dyld_cache_contains(cache, CACHE_SIZE, cache));
    assert(hk_dyld_cache_contains(cache, CACHE_SIZE, cache + CACHE_SIZE - 1));
    assert(!hk_dyld_cache_contains(cache, CACHE_SIZE, cache + CACHE_SIZE));
    assert(!hk_dyld_cache_contains(NULL, CACHE_SIZE, cache));
    test_every_version_decodes_its_uses(cache);
    test_all_matching_definitions_are_followed(cache);
    test_only_a_live_cache_is_indexed_once(cache);
    test_refusals(cache);
    free(cache);
    printf("dyld shared-cache patch v1-v4 tests passed\n");
    return 0;
}
