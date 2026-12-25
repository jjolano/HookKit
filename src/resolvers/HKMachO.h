// Bounded reads of 64-bit Mach-O images, both as files and as dyld maps them.
// Nothing here trusts the bytes: a malformed image yields a status, never a
// read outside the ranges it was opened with. Structure layouts are declared
// here so that the parsers also build and run off Apple platforms.

#ifndef HK_RESOLVERS_MACHO_H
#define HK_RESOLVERS_MACHO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "HKSymbolTable.h"

#define HK_MH_MAGIC_64   0xfeedfacfu
#define HK_MH_CIGAM_64   0xcffaedfeu
#define HK_MH_MAGIC      0xfeedfaceu
#define HK_MH_CIGAM      0xcefaedfeu
#define HK_FAT_MAGIC     0xcafebabeu
#define HK_FAT_CIGAM     0xbebafecau
#define HK_FAT_MAGIC_64  0xcafebabfu
#define HK_MH_EXECUTE    0x2u

#define HK_LC_SEGMENT             0x01u
#define HK_LC_SYMTAB              0x02u
#define HK_LC_DYSYMTAB            0x0bu
#define HK_LC_SEGMENT_64          0x19u
#define HK_LC_UUID                0x1bu
#define HK_LC_DYLD_INFO           0x22u
#define HK_LC_DYLD_INFO_ONLY      0x80000022u
#define HK_LC_DYLD_EXPORTS_TRIE   0x80000033u
#define HK_LC_DYLD_CHAINED_FIXUPS 0x80000034u

#define HK_MACHO_HEADER_32_SIZE    28u
#define HK_MACHO_HEADER_64_SIZE    32u
#define HK_LOAD_COMMAND_SIZE        8u
#define HK_SYMTAB_COMMAND_SIZE     24u
#define HK_UUID_COMMAND_SIZE       24u
#define HK_SEGMENT_COMMAND_32_SIZE 56u
#define HK_SEGMENT_COMMAND_64_SIZE 72u
#define HK_SECTION_64_SIZE         80u
#define HK_LINKEDIT_DATA_CMD_SIZE  16u
#define HK_DYLD_INFO_COMMAND_SIZE  48u
#define HK_DYSYMTAB_COMMAND_SIZE   80u

#define HK_S_ATTR_PURE_INSTRUCTIONS   0x80000000u
#define HK_S_ATTR_SOME_INSTRUCTIONS   0x00000400u
#define HK_SECTION_TYPE               0x000000ffu
#define HK_S_NON_LAZY_SYMBOL_POINTERS 0x00000006u
#define HK_S_LAZY_SYMBOL_POINTERS     0x00000007u

typedef enum {
    HK_MACHO_OK = 0,
    HK_MACHO_TOO_SMALL,
    HK_MACHO_NOT_MACHO,
    HK_MACHO_FAT_UNSUPPORTED,         // pick a slice first
    HK_MACHO_BYTE_ORDER_UNSUPPORTED,
    HK_MACHO_NOT_64_BIT,
    HK_MACHO_MALFORMED,
    HK_MACHO_NOT_FOUND,               // well-formed, without what was asked for
} hk_macho_status_t;

typedef struct {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
} hk_macho_header_t;

// An image whose header and load-command region have been checked. Borrows the
// bytes. Load commands locate everything else by file offset; `tables` is
// where offset 0 would be, valid for [tables_start, tables_end). In a file that
// is the file itself. In a loaded image it is reached through __LINKEDIT, the
// one segment that holds all of these tables.
typedef struct {
    hk_macho_header_t header;
    const uint8_t *base;
    size_t size;          // readable from base; at least the load commands
    uintptr_t slide;      // runtime address minus the address in the image
    uintptr_t tables;
    uint64_t tables_start;
    uint64_t tables_end;
} hk_macho_image_t;

// `slide` is chosen so that __TEXT lies at the start of the buffer.
hk_macho_status_t hk_macho_open_file(const void *bytes, size_t size,
                                     hk_macho_image_t *out_image);

// `header` must be mapped at least as far as its own sizeofcmds says.
hk_macho_status_t hk_macho_open_loaded(const void *header, uintptr_t slide,
                                       hk_macho_image_t *out_image);

// Opens the slice of a thin or universal file for one architecture. Capability
// bits in the subtype's high byte (LIB64, ptrauth version) are ignored.
// NOT_FOUND when the file is for other architectures.
hk_macho_status_t hk_macho_open_slice(const void *file, size_t file_size,
                                      uint32_t cputype, uint32_t cpusubtype,
                                      hk_macho_image_t *out_image);

// Visitors return false to stop early, which is not an error.
typedef bool (*hk_macho_lc_visit_fn)(void *ctx, uint32_t cmd, size_t offset,
                                     uint32_t cmdsize);
hk_macho_status_t hk_macho_iterate_load_commands(const hk_macho_image_t *image,
                                                 hk_macho_lc_visit_fn visit,
                                                 void *ctx);

// The first command of type `cmd`. MALFORMED if smaller than `minimum`.
hk_macho_status_t hk_macho_find_load_command(const hk_macho_image_t *image,
                                             uint32_t cmd, uint32_t minimum,
                                             const uint8_t **out_command);

hk_macho_status_t hk_macho_copy_uuid(const hk_macho_image_t *image,
                                     uint8_t out_uuid[16]);

typedef struct {
    char segname[17];
    uint64_t vmaddr;
    uint64_t vmsize;
    uint64_t fileoff;
    uint64_t filesize;
    uint32_t initprot;
} hk_macho_segment_t;

typedef bool (*hk_macho_segment_visit_fn)(void *ctx, uint32_t index,
                                          const hk_macho_segment_t *segment);
hk_macho_status_t hk_macho_iterate_segments(const hk_macho_image_t *image,
                                            hk_macho_segment_visit_fn visit,
                                            void *ctx);

typedef struct {
    char sectname[17];
    uint64_t addr;
    uint64_t size;
    uint32_t flags;
    uint32_t reserved1;  // for symbol-pointer sections, their first indirect symbol
} hk_macho_section_t;

// `n_sect` counts from 1 across all segments, as an nlist's does. An image with
// more sections than an nlist can name is MALFORMED.
typedef bool (*hk_macho_section_visit_fn)(void *ctx, uint8_t n_sect,
                                          const hk_macho_section_t *section);
hk_macho_status_t hk_macho_iterate_sections(const hk_macho_image_t *image,
                                            hk_macho_section_visit_fn visit,
                                            void *ctx);

// Whether a section, or the one containing a runtime address, holds
// instructions. NOT_FOUND when there is no such section.
hk_macho_status_t hk_macho_section_is_code(const hk_macho_image_t *image,
                                           uint8_t n_sect, bool *out_is_code);
hk_macho_status_t hk_macho_address_is_code(const hk_macho_image_t *image,
                                           uintptr_t address, bool *out_is_code);

// Each table is NOT_FOUND when the image has none, and MALFORMED when it is
// declared outside the ranges the image was opened with.
hk_macho_status_t hk_macho_symbol_table(const hk_macho_image_t *image,
                                        hk_symbol_table_view_t *out_view);
hk_macho_status_t hk_macho_export_trie(const hk_macho_image_t *image,
                                       const uint8_t **out_trie, size_t *out_size);
hk_macho_status_t hk_macho_chained_fixups(const hk_macho_image_t *image,
                                          const uint8_t **out_blob, size_t *out_size);
// Maps symbol-pointer slots to symbol table indices, as unaligned uint32s.
hk_macho_status_t hk_macho_indirect_symbols(const hk_macho_image_t *image,
                                            const uint8_t **out_entries,
                                            uint32_t *out_count);

typedef struct {
    uint32_t filetype;
    bool uuid_present;
    uint8_t uuid[16];
    bool mapped;        // `start` and `end` are valid
    uintptr_t start;    // without __PAGEZERO and empty segments
    uintptr_t end;
} hk_macho_loaded_image_t;

// Identity and extent of a mapped image. Alone here in also accepting 32-bit
// ones. When it returns MALFORMED for a bad load command, `filetype` and a UUID
// found before it are still filled in.
hk_macho_status_t hk_macho_describe_loaded_image(const void *header,
                                                 uintptr_t slide,
                                                 hk_macho_loaded_image_t *out);

// The string at `offset`, or NULL unless it ends before `size`.
static inline const char *hk_macho_string_in(const uint8_t *pool, size_t size,
                                             uint64_t offset) {
    if (offset >= size) {
        return NULL;
    }
    const uint8_t *start = pool + (size_t)offset;
    return memchr(start, 0, size - (size_t)offset) ? (const char *)start : NULL;
}

#endif // HK_RESOLVERS_MACHO_H
