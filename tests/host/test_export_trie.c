#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "macho_builder.h"
#include "../../src/resolvers/HKExportTrie.h"

static const uint8_t k_trie[] = {
    0x00, 0x01, '_', 0x00, 0x05,                // node0
    0x00, 0x02,                                 // node1
    'a', 'l', 'p', 'h', 'a', 0x00, 0x14,        // -> node2 (20)
    'b', 'e', 't', 'a', 0x00, 0x19,             // -> node3 (25)
    0x03, 0x00, 0x80, 0x20, 0x00,               // node2: address 0x1000
    0x03, 0x00, 0x80, 0x40, 0x00,               // node3: address 0x2000
};

static void test_uleb128(void) {
    const struct { uint8_t bytes[10]; size_t len; uint64_t value; } good[] = {
        { {0x00}, 1, 0 },
        { {0x7F}, 1, 127 },
        { {0x80, 0x01}, 2, 128 },
        { {0xE5, 0x8E, 0x26}, 3, 624485 },
        { {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x01}, 10, UINT64_MAX },
    };
    for (size_t i = 0; i < sizeof(good) / sizeof(good[0]); i++) {
        size_t off = 0;
        uint64_t v = 0;
        assert(hk_export_read_uleb128(good[i].bytes, good[i].len, &off, &v));
        assert(v == good[i].value && off == good[i].len);
    }

    const struct { uint8_t bytes[11]; size_t len, start; } bad[] = {
        { {0x80}, 1, 0 },                                                    // truncated
        { {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x02}, 10, 0 },     // overflow
        { {0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x00}, 11, 0 }, // overlong
        { {0x01}, 1, 1 },                                                    // at the end
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        size_t off = bad[i].start;
        uint64_t v;
        assert(!hk_export_read_uleb128(bad[i].bytes, bad[i].len, &off, &v));
    }
    printf("  uleb128: PASS\n");
}

static void test_finds_exported_symbols(void) {
    hk_export_symbol_t sym;
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "_alpha", &sym) == HK_EXPORT_OK);
    assert(sym.flags == 0 && sym.address == 0x1000);
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "_beta", &sym) == HK_EXPORT_OK);
    assert(sym.address == 0x2000);
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "_zzz", &sym) == HK_EXPORT_NOT_FOUND);
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "_alph", &sym) == HK_EXPORT_NOT_FOUND);
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "_alphaX", &sym) == HK_EXPORT_NOT_FOUND);
    assert(hk_export_trie_find(k_trie, sizeof(k_trie), "alpha", &sym) == HK_EXPORT_NOT_FOUND);
    printf("  finds-exported-symbols: PASS\n");
}

static void test_terminal_kinds(void) {
    uint8_t buf[64];
    hk_export_symbol_t sym;

    const uint8_t absolute[] = { HK_EXPORT_FLAGS_KIND_ABSOLUTE, 0x30 };
    size_t n = mb_trie(buf, "_a", absolute, sizeof(absolute));
    assert(hk_export_trie_find(buf, n, "_a", &sym) == HK_EXPORT_OK);
    assert((sym.flags & HK_EXPORT_FLAGS_KIND_MASK) == HK_EXPORT_FLAGS_KIND_ABSOLUTE);
    assert(sym.address == 0x30);

    const uint8_t stub[] = { HK_EXPORT_FLAGS_STUB_AND_RESOLVER, 0x40, 0x50 };
    n = mb_trie(buf, "_s", stub, sizeof(stub));
    assert(hk_export_trie_find(buf, n, "_s", &sym) == HK_EXPORT_OK);
    assert((sym.flags & HK_EXPORT_FLAGS_STUB_AND_RESOLVER) && sym.address == 0x40);

    // Another image's symbol: no address to give.
    const uint8_t reexport[] = { HK_EXPORT_FLAGS_REEXPORT, 0x01, 0x00 };
    n = mb_trie(buf, "_r", reexport, sizeof(reexport));
    assert(hk_export_trie_find(buf, n, "_r", &sym) == HK_EXPORT_REEXPORT);
    assert(sym.flags == HK_EXPORT_FLAGS_REEXPORT && sym.address == 0);
    printf("  terminal-kinds: PASS\n");
}

static void test_malformed_tries(void) {
    hk_export_symbol_t sym;

    // An empty edge back to the root consumes no name, so only depth ends it.
    const uint8_t cyclic[] = { 0x00, 0x01, 0x00, 0x00 };
    assert(hk_export_trie_find(cyclic, sizeof(cyclic), "anything", &sym) == HK_EXPORT_MALFORMED);

    uint8_t bad[sizeof(k_trie)];
    memcpy(bad, k_trie, sizeof(bad));
    bad[4] = 0x7F;   // child offset outside the trie
    assert(hk_export_trie_find(bad, sizeof(bad), "_alpha", &sym) == HK_EXPORT_MALFORMED);

    memcpy(bad, k_trie, sizeof(bad));
    bad[20] = 0x7F;  // terminal longer than the trie
    assert(hk_export_trie_find(bad, sizeof(bad), "_alpha", &sym) == HK_EXPORT_MALFORMED);

    // The address may not be read from beyond the terminal's declared size.
    uint8_t buf[64];
    const uint8_t flags_only[] = { 0x00 };
    const size_t n = mb_trie(buf, "_x", flags_only, sizeof(flags_only));
    assert(hk_export_trie_find(buf, n, "_x", &sym) == HK_EXPORT_MALFORMED);

    // Exact-size heap buffers, so an over-read is visible to ASan.
    const uint8_t unterminated[] = { 0x00, 0x01, 'a', 'b', 'c' };
    uint8_t *edge = malloc(sizeof(unterminated));
    assert(edge);
    memcpy(edge, unterminated, sizeof(unterminated));
    assert(hk_export_trie_find(edge, sizeof(unterminated), "abc", &sym) == HK_EXPORT_MALFORMED);
    free(edge);

    // A cut may still hold the whole path to _alpha, but never a wrong answer.
    unsigned succeeded = 0;
    for (size_t len = 1; len < sizeof(k_trie); len++) {
        uint8_t *cut = malloc(len);
        assert(cut);
        memcpy(cut, k_trie, len);
        const hk_export_status_t status = hk_export_trie_find(cut, len, "_alpha", &sym);
        if (status == HK_EXPORT_OK) {
            assert(sym.address == 0x1000);
            succeeded++;
        } else {
            assert(status == HK_EXPORT_MALFORMED || status == HK_EXPORT_NOT_FOUND);
        }
        free(cut);
    }
    assert(succeeded > 0);
    printf("  malformed-tries: PASS\n");
}

// ---- locating the trie in an image ----

#define IMG_SIZE 256u
#define TRIE_AT  128u

static hk_macho_status_t locate(const uint8_t *img, const uint8_t **trie, size_t *size) {
    hk_macho_image_t image;
    assert(hk_macho_open_file(img, IMG_SIZE, &image) == HK_MACHO_OK);
    return hk_macho_export_trie(&image, trie, size);
}

static void put_dyld_info(uint8_t *img, size_t at, uint32_t offset, uint32_t size) {
    mb_command(img, at, HK_LC_DYLD_INFO_ONLY, HK_DYLD_INFO_COMMAND_SIZE);
    put_u32(img, at + 40, offset);
    put_u32(img, at + 44, size);
}

static void test_locates_trie(void) {
    _Alignas(8) uint8_t img[IMG_SIZE] = {0};
    const uint8_t *trie;
    size_t size;
    memcpy(img + TRIE_AT, k_trie, sizeof(k_trie));

    mb_header(img, HK_MH_MAGIC_64, 1, HK_LINKEDIT_DATA_CMD_SIZE);
    mb_linkedit_data(img, 32, HK_LC_DYLD_EXPORTS_TRIE, TRIE_AT, sizeof(k_trie));
    assert(locate(img, &trie, &size) == HK_MACHO_OK);
    assert(trie == img + TRIE_AT && size == sizeof(k_trie));

    mb_header(img, HK_MH_MAGIC_64, 1, HK_DYLD_INFO_COMMAND_SIZE);
    put_dyld_info(img, 32, TRIE_AT, sizeof(k_trie));
    assert(locate(img, &trie, &size) == HK_MACHO_OK);
    assert(trie == img + TRIE_AT && size == sizeof(k_trie));

    // The dedicated command wins, on either side of the older one.
    mb_header(img, HK_MH_MAGIC_64, 2, HK_DYLD_INFO_COMMAND_SIZE + HK_LINKEDIT_DATA_CMD_SIZE);
    for (int dedicated_first = 0; dedicated_first < 2; dedicated_first++) {
        put_dyld_info(img, dedicated_first ? 32 + HK_LINKEDIT_DATA_CMD_SIZE : 32,
                      TRIE_AT + 8, 8);
        mb_linkedit_data(img, dedicated_first ? 32 : 32 + HK_DYLD_INFO_COMMAND_SIZE,
                         HK_LC_DYLD_EXPORTS_TRIE, TRIE_AT, sizeof(k_trie));
        assert(locate(img, &trie, &size) == HK_MACHO_OK);
        assert(trie == img + TRIE_AT && size == sizeof(k_trie));
    }
    printf("  locates-trie: PASS\n");
}

static void test_trie_absent_or_out_of_range(void) {
    _Alignas(8) uint8_t img[IMG_SIZE] = {0};
    const uint8_t *trie;
    size_t size;

    mb_header(img, HK_MH_MAGIC_64, 0, 0);
    assert(locate(img, &trie, &size) == HK_MACHO_NOT_FOUND);

    mb_header(img, HK_MH_MAGIC_64, 1, HK_LINKEDIT_DATA_CMD_SIZE);
    mb_linkedit_data(img, 32, HK_LC_DYLD_EXPORTS_TRIE, TRIE_AT, 0);
    assert(locate(img, &trie, &size) == HK_MACHO_NOT_FOUND);
    mb_linkedit_data(img, 32, HK_LC_DYLD_EXPORTS_TRIE, TRIE_AT, IMG_SIZE);
    assert(locate(img, &trie, &size) == HK_MACHO_MALFORMED);

    const uint32_t truncated[] = { HK_LC_DYLD_EXPORTS_TRIE, HK_LC_DYLD_INFO_ONLY };
    for (size_t i = 0; i < 2; i++) {
        mb_header(img, HK_MH_MAGIC_64, 1, 8);
        mb_command(img, 32, truncated[i], 8);
        assert(locate(img, &trie, &size) == HK_MACHO_MALFORMED);
    }
    printf("  trie-absent-or-out-of-range: PASS\n");
}

int main(void) {
    test_uleb128();
    test_finds_exported_symbols();
    test_terminal_kinds();
    test_malformed_tries();
    test_locates_trie();
    test_trie_absent_or_out_of_range();
    printf("all export trie tests passed\n");
    return 0;
}
