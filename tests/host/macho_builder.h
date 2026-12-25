#ifndef HK_TEST_MACHO_BUILDER_H
#define HK_TEST_MACHO_BUILDER_H

#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "test_fixtures.h"
#include "../../src/resolvers/HKMachO.h"

static inline void mb_header(uint8_t *b, uint32_t magic, uint32_t ncmds, uint32_t size) {
    memset(b, 0, magic == HK_MH_MAGIC ? HK_MACHO_HEADER_32_SIZE : HK_MACHO_HEADER_64_SIZE);
    put_u32(b, 0, magic);
    put_u32(b, 4, 0x0100000c);
    put_u32(b, 12, 6);
    put_u32(b, 16, ncmds);
    put_u32(b, 20, size);
}

static inline void mb_command(uint8_t *b, size_t off, uint32_t cmd, uint32_t size) {
    memset(b + off, 0, size);
    put_u32(b, off, cmd);
    put_u32(b, off + 4, size);
}

static inline void mb_segment(uint8_t *b, size_t off, const char *name,
                              uint64_t vmaddr, uint64_t vmsize,
                              uint64_t fileoff, uint64_t filesize, uint32_t nsects) {
    mb_command(b, off, HK_LC_SEGMENT_64, HK_SEGMENT_COMMAND_64_SIZE + nsects * HK_SECTION_64_SIZE);
    memcpy(b + off + 8, name, strlen(name));
    put_u64(b, off + 24, vmaddr);
    put_u64(b, off + 32, vmsize);
    put_u64(b, off + 40, fileoff);
    put_u64(b, off + 48, filesize);
    put_u32(b, off + 64, nsects);
}

static inline void mb_section(uint8_t *b, size_t off, const char *name, const char *segment,
                              uint64_t addr, uint64_t size, uint32_t flags, uint32_t reserved1) {
    memset(b + off, 0, HK_SECTION_64_SIZE);
    memcpy(b + off, name, strlen(name));
    memcpy(b + off + 16, segment, strlen(segment));
    put_u64(b, off + 32, addr);
    put_u64(b, off + 40, size);
    put_u32(b, off + 64, flags);
    put_u32(b, off + 68, reserved1);
}

static inline void mb_nlist(uint8_t *b, size_t off, uint32_t strx,
                            uint8_t type, uint8_t sect, uint64_t value) {
    memset(b + off, 0, sizeof(hk_macho_nlist64_t));
    put_u32(b, off, strx);
    b[off + 4] = type;
    b[off + 5] = sect;
    put_u64(b, off + 8, value);
}

static inline void mb_symtab(uint8_t *b, size_t off, uint32_t symoff, uint32_t nsyms,
                             uint32_t stroff, uint32_t strsize) {
    mb_command(b, off, HK_LC_SYMTAB, HK_SYMTAB_COMMAND_SIZE);
    put_u32(b, off + 8, symoff);
    put_u32(b, off + 12, nsyms);
    put_u32(b, off + 16, stroff);
    put_u32(b, off + 20, strsize);
}

static inline void mb_dysymtab(uint8_t *b, size_t off, uint32_t indirect, uint32_t count) {
    mb_command(b, off, HK_LC_DYSYMTAB, HK_DYSYMTAB_COMMAND_SIZE);
    put_u32(b, off + 56, indirect);
    put_u32(b, off + 60, count);
}

static inline void mb_linkedit_data(uint8_t *b, size_t off, uint32_t cmd,
                                   uint32_t dataoff, uint32_t size) {
    mb_command(b, off, cmd, HK_LINKEDIT_DATA_CMD_SIZE);
    put_u32(b, off + 8, dataoff);
    put_u32(b, off + 12, size);
}

// A root with one edge and one terminal; offsets and terminal length fit one byte.
static inline size_t mb_trie(uint8_t *b, const char *name, const uint8_t *term, size_t len) {
    size_t name_len = strlen(name), node = name_len + 4, p = 0;
    assert(node < 128 && len < 128);
    b[p++] = 0; b[p++] = 1;
    memcpy(b + p, name, name_len); p += name_len;
    b[p++] = 0; b[p++] = (uint8_t)node;
    b[p++] = (uint8_t)len;
    memcpy(b + p, term, len); p += len;
    b[p++] = 0;
    return p;
}

#endif
