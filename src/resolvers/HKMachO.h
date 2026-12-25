// Mach-O container parsing -- Milestone 5. Locates load commands in a
// 64-bit Mach-O image and produces the symbol table view that
// HKSymbolTable.h consumes, closing the path: raw buffer -> LC_SYMTAB ->
// symbol search.
//
// PURE buffer logic over a caller-supplied image. Parsing a Mach-O is
// arithmetic over bytes; only *obtaining* the bytes (mmap, dyld) is
// device-only. So all of this is host-tested against synthetic images.
//
// src/native/hk_symbols.c uses this parser for device-side symbol work.
// This is the single bounded, host-testable load-command walk, with the
// structure layouts declared locally so it also builds off-Apple.
//
// Two robustness properties, both tested:
//   - Every read is bounded by the caller-declared size. A truncated or
//     hostile image cannot cause a read past the buffer, and a malformed
//     cmdsize cannot cause an infinite loop (cmdsize < 8 is rejected, so the
//     cursor always advances).
//   - All multi-byte reads go through memcpy, so a buffer at any alignment
//     is safe to parse. Casting to a struct pointer would be undefined
//     behaviour on a misaligned buffer; a parser handed arbitrary bytes must
//     not assume. The one place alignment still matters is the *typed* nlist
//     pointer handed out by hk_macho_find_symtab_view, which callers
//     dereference -- that one is validated and rejected if misaligned, rather
//     than returned as an unsound pointer.

#ifndef HK_RESOLVERS_MACHO_H
#define HK_RESOLVERS_MACHO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "HKSymbolTable.h"  // hk_symbol_table_view_t

#ifdef __cplusplus
extern "C" {
#endif

// Magic values (<mach-o/loader.h>, <mach-o/fat.h>), declared locally.
#define HK_MH_MAGIC_64 0xfeedfacfu
#define HK_MH_CIGAM_64 0xcffaedfeu
#define HK_MH_MAGIC    0xfeedfaceu
#define HK_MH_CIGAM    0xcefaedfeu
#define HK_FAT_MAGIC   0xcafebabeu
#define HK_FAT_CIGAM   0xbebafecau
#define HK_FAT_MAGIC_64 0xcafebabfu
#define HK_FAT_CIGAM_64 0xbfbafecau
#define HK_MH_EXECUTE  0x2u

// The high byte of cpusubtype carries capability flags (CPU_SUBTYPE_LIB64,
// ptrauth variants), not subtype identity. Slice selection compares the base
// subtype only; cputype still matches exactly.
#define HK_CPU_SUBTYPE_MASK 0xff000000u

static inline bool hk_macho_cpusubtype_matches(uint32_t stored, uint32_t wanted) {
    return (stored & ~HK_CPU_SUBTYPE_MASK) == (wanted & ~HK_CPU_SUBTYPE_MASK);
}

// Load command types used here; more can be added as resolvers need them.
#define HK_LC_SEGMENT            0x01u
#define HK_LC_SYMTAB             0x02u
#define HK_LC_DYSYMTAB           0x0bu
#define HK_LC_SEGMENT_64         0x19u
#define HK_LC_UUID               0x1bu
#define HK_LC_DYLD_INFO          0x22u
#define HK_LC_DYLD_INFO_ONLY     0x80000022u
#define HK_LC_DYLD_EXPORTS_TRIE  0x80000033u
#define HK_LC_DYLD_CHAINED_FIXUPS 0x80000034u

// On-disk sizes of the structures parsed here. Asserted against the real
// Apple layouts in tests/host/test_macho.c.
#define HK_MACHO_HEADER_32_SIZE     28u
#define HK_MACHO_HEADER_64_SIZE     32u
#define HK_LOAD_COMMAND_SIZE         8u
#define HK_SYMTAB_COMMAND_SIZE      24u
#define HK_SEGMENT_COMMAND_32_SIZE  56u
#define HK_SEGMENT_COMMAND_64_SIZE  72u
#define HK_SECTION_64_SIZE          80u
#define HK_LINKEDIT_DATA_CMD_SIZE   16u
#define HK_DYLD_INFO_COMMAND_SIZE   48u
#define HK_DYSYMTAB_COMMAND_SIZE    80u

// Section flag bits that mark a section as containing instructions -- the
// code-vs-data distinction (arm64e signs code pointers, not data pointers).
#define HK_S_ATTR_PURE_INSTRUCTIONS 0x80000000u
#define HK_S_ATTR_SOME_INSTRUCTIONS 0x00000400u

// The low byte of a section's flags is its type.
#define HK_SECTION_TYPE                  0x000000ffu
#define HK_S_NON_LAZY_SYMBOL_POINTERS    0x00000006u
#define HK_S_LAZY_SYMBOL_POINTERS        0x00000007u

// Returns a pointer to the NUL-terminated string at `offset` in `pool`, or
// NULL when the offset is out of range or no terminator lies before `size`.
static inline const char *hk_macho_string_in(const uint8_t *pool, size_t size,
                                             uint64_t offset) {
    if (!pool || offset >= (uint64_t)size) {
        return NULL;
    }
    const uint8_t *start = pool + (size_t)offset;
    return memchr(start, 0, size - (size_t)offset) ? (const char *)start : NULL;
}

typedef enum {
    HK_MACHO_OK = 0,
    HK_MACHO_TOO_SMALL,               // buffer smaller than the structure being read
    HK_MACHO_NOT_MACHO,               // no recognized magic
    HK_MACHO_FAT_UNSUPPORTED,         // universal binary: pick a slice first
    HK_MACHO_BYTE_ORDER_UNSUPPORTED,  // byte-swapped image; no swapping is done
    HK_MACHO_NOT_64_BIT,              // 32-bit Mach-O; this resolver has no 32-bit parser
    HK_MACHO_MALFORMED,               // structurally invalid: commands overrun, bad cmdsize, bad symtab offsets
    HK_MACHO_NOT_FOUND,               // well-formed, but the requested command is absent
} hk_macho_status_t;

typedef struct {
    uint32_t magic;
    uint32_t cputype;
    uint32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
} hk_macho_header_t;

// Validates the magic and that the load-command region fits within `size`.
hk_macho_status_t hk_macho_read_header(const void *image, size_t size,
                                       hk_macho_header_t *out_header);

// Selects an architecture slice from a thin, FAT32, or FAT64 file. cputype
// matches exactly; cpusubtype compares its base value, with the high-byte
// capability flags (CPU_SUBTYPE_LIB64, ptrauth variants) masked on both
// sides. Returned bytes borrow `file` and are fully range-validated.
hk_macho_status_t hk_macho_select_slice(const void *file, size_t file_size,
                                        uint32_t cputype, uint32_t cpusubtype,
                                        const void **out_slice,
                                        size_t *out_slice_size);

hk_macho_status_t hk_macho_copy_uuid(const void *image, size_t size,
                                     uint8_t out_uuid[16]);

// The fixed header fields only. Identical to hk_macho_read_header except that
// it does NOT require the load-command region to lie within `size`.
//
// That difference is the entire point, and it exists for one situation: a
// LOADED image, where the header is mapped but the caller does not yet know
// how far it may safely read. Every loaded-image helper here takes an explicit
// `header_region_size` bound, and the honest bound is
// HK_MACHO_HEADER_64_SIZE + sizeofcmds -- which is readable only from the
// header itself. hk_macho_read_header cannot supply it, because it validates
// that region against a size the caller is still trying to compute; that is
// the wrong order of operations. This is the one that breaks the cycle.
//
// `size` must still cover the fixed header (HK_MACHO_HEADER_64_SIZE), and the
// magic is validated exactly as read_header does -- this is a narrower check,
// not a laxer one.
hk_macho_status_t hk_macho_peek_header(const void *image, size_t size,
                                       hk_macho_header_t *out_header);

// Visits each load command in order. `offset` is the command's offset from
// the start of the image. Returning false stops iteration early (reported as
// HK_MACHO_OK -- an early stop is a caller decision, not an error).
typedef bool (*hk_macho_lc_visit_fn)(void *ctx, uint32_t cmd, size_t offset,
                                     uint32_t cmdsize);
hk_macho_status_t hk_macho_iterate_load_commands(const void *image, size_t size,
                                                 hk_macho_lc_visit_fn visit,
                                                 void *ctx);

// Finds the first load command of type `cmd`. HK_MACHO_NOT_FOUND if absent.
hk_macho_status_t hk_macho_find_load_command(const void *image, size_t size,
                                             uint32_t cmd, size_t *out_offset,
                                             uint32_t *out_cmdsize);

// Builds the symbol table view for HKSymbolTable.h from LC_SYMTAB, with every
// referenced range validated against `size`. The returned view points INTO
// `image`, so it stays valid only as long as the image does.
//
// FILE-IMAGE LAYOUT ONLY, stated because it is a real limitation: LC_SYMTAB's
// symoff/stroff are file offsets, so this is correct for an image laid out as
// on disk. A *loaded* image is
// scattered at segment VM addresses, where the offsets must be translated
// through the __LINKEDIT segment instead. That translation needs segment
// parsing and is deliberately not done here rather than guessed at.
hk_macho_status_t hk_macho_find_symtab_view(const void *image, size_t size,
                                            hk_symbol_table_view_t *out_view);

// ---- segments and sections ---------------------------------------------

typedef struct {
    char segname[17];   // NUL-terminated copy; the on-disk field is 16 bytes
                        // and need not be terminated, so it is never read as
                        // a C string in place.
    uint64_t vmaddr;
    uint64_t vmsize;
    uint64_t fileoff;
    uint64_t filesize;
    uint32_t initprot;
    uint32_t nsects;
    uint32_t flags;
    size_t command_offset;  // offset of the LC_SEGMENT_64 command in the image
    uint32_t cmdsize;
} hk_macho_segment_t;

// Visits every LC_SEGMENT_64 in load-command order. Returning false stops
// early. Needed to work out an image's VM layout -- computing its mapped span,
// or placing each segment at its vmaddr -- which name-by-name lookup cannot do.
typedef bool (*hk_macho_segment_visit_fn)(void *ctx, uint32_t index,
                                          const hk_macho_segment_t *segment);
hk_macho_status_t hk_macho_iterate_segments(const void *image, size_t size,
                                            hk_macho_segment_visit_fn visit, void *ctx);

// Finds the first LC_SEGMENT_64 whose name equals `segname` (compared over at
// most 16 bytes, since the on-disk field is fixed-width and may be
// unterminated). HK_MACHO_NOT_FOUND if absent.
hk_macho_status_t hk_macho_find_segment(const void *image, size_t size,
                                        const char *segname,
                                        hk_macho_segment_t *out_segment);

// Section flags for a 1-based section index, numbered across all segments in
// load-command order -- exactly the numbering an nlist's `n_sect` uses.
// n_sect 0 is NO_SECT and is rejected.
//
// A segment's section array must fit inside the segment command's own cmdsize,
// so a corrupt `nsects` cannot walk off the end.
hk_macho_status_t hk_macho_section_flags(const void *image, size_t size,
                                         uint8_t n_sect, uint32_t *out_flags);

// One section_64, as parsed. `n_sect` numbering matches an nlist's field:
// 1-based, counted across all segments in load-command order.
typedef struct {
    char sectname[17];   // NUL-terminated copies; the on-disk fields are fixed
    char segname[17];    // 16-byte and need not be terminated
    uint64_t addr;       // unslid VM address
    uint64_t size;
    uint32_t offset;     // file offset of the section's contents
    uint32_t flags;
    uint32_t reserved1;  // for symbol-pointer sections: index into the indirect symbol table
} hk_macho_section_t;

// Visits every section in n_sect order. Returning false stops early.
typedef bool (*hk_macho_section_visit_fn)(void *ctx, uint8_t n_sect,
                                          const hk_macho_section_t *section);
hk_macho_status_t hk_macho_iterate_sections(const void *image, size_t size,
                                            hk_macho_section_visit_fn visit, void *ctx);

// Locates LC_DYSYMTAB's indirect symbol table -- the array mapping each
// symbol-pointer slot to a symbol table index. Reports the declared FILE
// offset and entry count without validating them, since what they must be
// validated against differs between file and loaded layouts (see
// HKImportSlots.h, which does that validation).
hk_macho_status_t hk_macho_find_indirect_symbols(const void *image, size_t size,
                                                 uint32_t *out_file_offset,
                                                 uint32_t *out_count);

// Whether a section's flags mark it as containing instructions. The check a
// caller uses to decide whether a resolved symbol is code (and so, on arm64e,
// whether its address should be signed rather than left a plain pointer).
static inline bool hk_macho_section_is_code(uint32_t section_flags) {
    return (section_flags & (HK_S_ATTR_PURE_INSTRUCTIONS | HK_S_ATTR_SOME_INSTRUCTIONS)) != 0;
}

// Classifies a loaded runtime address by bounded section containment.
hk_macho_status_t hk_macho_runtime_address_is_code(const void *header,
                                                   size_t header_region_size,
                                                   uintptr_t slide,
                                                   uintptr_t address,
                                                   bool *out_is_code);

// ---- loaded-image symbol table -----------------------------------------

// Locates __LINKEDIT and computes its mapped base:
//     linkedit_base = slide + vmaddr - fileoff
// Shared by every loaded-image table lookup, so the arithmetic and its guards
// live in one place. HK_MACHO_NOT_FOUND when the image has no __LINKEDIT.
hk_macho_status_t hk_macho_linkedit_mapping(const void *header, size_t region_size,
                                            uintptr_t slide,
                                            hk_macho_segment_t *out_segment,
                                            uintptr_t *out_base,
                                            uint64_t *out_file_start,
                                            uint64_t *out_file_end);

// True if [offset, offset+length) lies within __LINKEDIT's declared file range.
bool hk_macho_within_linkedit(uint64_t offset, uint64_t length,
                              uint64_t file_start, uint64_t file_end);

// The loaded-image counterpart to hk_macho_find_symtab_view, lifting that
// function's file-image-only limitation.
//
// A loaded image is scattered at segment VM addresses, so LC_SYMTAB's file
// offsets do not index the mapped header. They are instead relative to the
// __LINKEDIT segment, whose mapped base is
//     linkedit_base = slide + linkedit.vmaddr - linkedit.fileoff
// and the symbol table lives at linkedit_base + symoff / + stroff. `header`
// is the image's mach header as mapped, `slide` its ASLR slide (on device,
// _dyld_get_image_header / _dyld_get_image_vmaddr_slide).
//
// `header_region_size` bounds only the LOAD-COMMAND parsing -- it is how many
// bytes are safely readable from `header`. The returned view deliberately
// points OUTSIDE that region, into __LINKEDIT, which is the correct result
// for a real loaded image; both referenced ranges are validated to lie within
// __LINKEDIT's declared file range, so a corrupt LC_SYMTAB cannot produce a
// pointer into unrelated memory.
hk_macho_status_t hk_macho_symtab_view_for_loaded_image(const void *header,
                                                        size_t header_region_size,
                                                        uintptr_t slide,
                                                        hk_symbol_table_view_t *out_view);

// The image's mapped VM span: [out_start, out_end) as RUNTIME addresses, i.e.
// segment vmaddrs with `slide` applied. This is what answers "does this
// address belong to that image", which nothing else here can -- a name-by-name
// segment lookup cannot bound an image, and the catalog only records where an
// image's header is, not how far it reaches.
//
// `header_region_size` bounds the load-command parsing exactly as above.
//
// __PAGEZERO IS EXCLUDED, and that is not a detail: the main executable maps
// it at vmaddr 0 with a multi-gigabyte vmsize purely so null-ish dereferences
// fault. Counting it would start every main-executable span at 0 and make
// essentially any address "inside" the image -- the precise opposite of what
// a containment check is for. Zero-length segments are skipped for the same
// reason (they contribute no mapped bytes).
//
// HK_MACHO_NOT_FOUND if the image declares no mappable segment at all.
hk_macho_status_t hk_macho_image_span_for_loaded_image(const void *header,
                                                       size_t header_region_size,
                                                       uintptr_t slide,
                                                       uintptr_t *out_start,
                                                       uintptr_t *out_end);

// What the image catalog and scope check need from a loaded image. This is the
// one reader here that also accepts 32-bit images (armv7/armv7s); everything
// else reports those as HK_MACHO_NOT_64_BIT.
typedef struct {
    uint32_t filetype;
    bool uuid_present;
    uint8_t uuid[16];
    bool mapped;        // some segment is mapped; `start`/`end` are valid
    uintptr_t start;    // same span as hk_macho_image_span_for_loaded_image
    uintptr_t end;
} hk_macho_loaded_image_t;

// `header` must be a mapped image header; its own sizeofcmds bounds the read.
// HK_MACHO_MALFORMED means the header is good but a load command is not:
// `filetype`, and a UUID found before the bad command, are still filled in.
hk_macho_status_t hk_macho_describe_loaded_image(const void *header,
                                                 uintptr_t slide,
                                                 hk_macho_loaded_image_t *out);

// Locates the export trie's byte range. Modern images carry
// LC_DYLD_EXPORTS_TRIE; older ones put export_off/export_size inside
// LC_DYLD_INFO(_ONLY). Both are checked, in that order, so a caller never has
// to know which form an image uses. HK_MACHO_NOT_FOUND if the image has
// neither (or declares an empty trie).
//
// FILE-IMAGE LAYOUT, same as hk_macho_find_symtab_view: the returned offset
// is into `image`. For a loaded image the value is a __LINKEDIT-relative file
// offset and needs the same translation
// hk_macho_symtab_view_for_loaded_image performs.
hk_macho_status_t hk_macho_find_export_trie(const void *image, size_t size,
                                            size_t *out_offset, size_t *out_size);

// Locates the LC_DYLD_CHAINED_FIXUPS payload -- the modern (iOS 15+) import
// mechanism, which the LC_DYSYMTAB indirect-symbol path does not cover.
// HK_MACHO_NOT_FOUND if the image uses the older mechanism instead.
hk_macho_status_t hk_macho_find_chained_fixups(const void *image, size_t size,
                                               size_t *out_offset, size_t *out_size);

// Loaded-image counterpart, translating through __LINKEDIT like the others.
hk_macho_status_t hk_macho_chained_fixups_for_loaded_image(const void *header,
                                                           size_t header_region_size,
                                                           uintptr_t slide,
                                                           const void **out_blob,
                                                           size_t *out_size);

// Loaded-image counterpart: the trie's declared offset is __LINKEDIT-relative,
// so it needs the same translation hk_macho_symtab_view_for_loaded_image
// performs. Returns a pointer into the mapped __LINKEDIT, validated to lie
// within that segment's declared file range.
hk_macho_status_t hk_macho_export_trie_for_loaded_image(const void *header,
                                                        size_t header_region_size,
                                                        uintptr_t slide,
                                                        const void **out_trie,
                                                        size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif // HK_RESOLVERS_MACHO_H
