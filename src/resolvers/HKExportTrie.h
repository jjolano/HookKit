// Looks a name up in an export trie, the ULEB128-encoded prefix tree dyld
// itself resolves exports from.

#ifndef HK_RESOLVERS_EXPORT_TRIE_H
#define HK_RESOLVERS_EXPORT_TRIE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HK_EXPORT_FLAGS_KIND_MASK         0x03u
#define HK_EXPORT_FLAGS_KIND_ABSOLUTE     0x02u
#define HK_EXPORT_FLAGS_REEXPORT          0x08u
#define HK_EXPORT_FLAGS_STUB_AND_RESOLVER 0x10u

typedef enum {
    HK_EXPORT_OK = 0,
    HK_EXPORT_NOT_FOUND,
    HK_EXPORT_MALFORMED,
    HK_EXPORT_REEXPORT,  // exported on behalf of another image; no address here
} hk_export_status_t;

typedef struct {
    uint64_t flags;
    // Offset from the mach header, or an address if the kind is ABSOLUTE. With
    // STUB_AND_RESOLVER, the stub's.
    uint64_t address;
} hk_export_symbol_t;

// `name` must be in linker form: C's malloc is "_malloc". For a re-export only
// `flags` is filled.
hk_export_status_t hk_export_trie_find(const uint8_t *trie, size_t size,
                                       const char *name,
                                       hk_export_symbol_t *out_symbol);

// Decodes one ULEB128 at *offset and advances past it. False when it is
// truncated or does not fit 64 bits.
bool hk_export_read_uleb128(const uint8_t *buffer, size_t size,
                            size_t *offset, uint64_t *out_value);

#endif // HK_RESOLVERS_EXPORT_TRIE_H
