// A node is
//   terminal_size : ULEB128, 0 when no name ends here
//   terminal      : flags : ULEB128, then
//                     REEXPORT          -> ordinal : ULEB128, name : cstring
//                     STUB_AND_RESOLVER -> stub, resolver : ULEB128
//                     otherwise         -> address : ULEB128
//   child_count   : uint8
//   children      : edge : cstring, node offset from the trie : ULEB128

#include "HKExportTrie.h"

#include <string.h>

// An empty edge back to an ancestor consumes no characters of the name, so
// only this ends the walk of a cyclic trie. Real ones are far shallower.
#define MAX_DEPTH 128u

bool hk_export_read_uleb128(const uint8_t *buffer, size_t size,
                            size_t *offset, uint64_t *out_value) {
    uint64_t result = 0;
    for (unsigned shift = 0; shift < 70 && *offset < size; shift += 7) {
        const uint8_t byte = buffer[(*offset)++];
        const uint64_t bits = byte & 0x7fu;
        // The tenth byte only has room for bit 63.
        if (shift == 63 && bits > 1) {
            return false;
        }
        result |= bits << shift;
        if ((byte & 0x80u) == 0) {
            *out_value = result;
            return true;
        }
    }
    return false;
}

static hk_export_status_t read_terminal(const uint8_t *trie, size_t offset, size_t end,
                                        hk_export_symbol_t *out) {
    *out = (hk_export_symbol_t){0};
    if (!hk_export_read_uleb128(trie, end, &offset, &out->flags)) {
        return HK_EXPORT_MALFORMED;
    }
    if (out->flags & HK_EXPORT_FLAGS_REEXPORT) {
        return HK_EXPORT_REEXPORT;
    }
    return hk_export_read_uleb128(trie, end, &offset, &out->address)
        ? HK_EXPORT_OK : HK_EXPORT_MALFORMED;
}

hk_export_status_t hk_export_trie_find(const uint8_t *trie, size_t size,
                                       const char *name,
                                       hk_export_symbol_t *out_symbol) {
    uint64_t node = 0;
    for (unsigned depth = 0; depth <= MAX_DEPTH && node < size; depth++) {
        size_t at = (size_t)node;
        uint64_t terminal_size;
        if (!hk_export_read_uleb128(trie, size, &at, &terminal_size) ||
            terminal_size >= size - at) {
            return HK_EXPORT_MALFORMED;
        }
        if (*name == '\0' && terminal_size > 0) {
            return read_terminal(trie, at, at + (size_t)terminal_size, out_symbol);
        }
        at += (size_t)terminal_size;

        unsigned children = trie[at++];
        for (; children > 0; children--) {
            const char *edge = (const char *)trie + at;
            const void *end = memchr(edge, 0, size - at);
            if (!end) {
                return HK_EXPORT_MALFORMED;
            }
            const size_t length = (size_t)((const char *)end - edge);
            at += length + 1;
            if (!hk_export_read_uleb128(trie, size, &at, &node)) {
                return HK_EXPORT_MALFORMED;
            }
            if (strncmp(name, edge, length) == 0) {
                name += length;
                break;
            }
        }
        if (children == 0) {
            return HK_EXPORT_NOT_FOUND;
        }
    }
    return HK_EXPORT_MALFORMED;
}
