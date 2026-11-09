// Bounded multi-byte readers for the resolver parsers. memcpy rather than a
// struct-pointer cast: a parser is handed arbitrary bytes at arbitrary
// alignment, and a misaligned typed load is undefined behaviour. The u*
// readers are host-endian (every supported target is little-endian); the be*
// readers swap explicitly for FAT headers.

#ifndef HK_RESOLVERS_BYTE_ORDER_H
#define HK_RESOLVERS_BYTE_ORDER_H

#include <stdint.h>
#include <string.h>

static inline uint16_t hk_read_u16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint32_t hk_read_u32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint64_t hk_read_u64(const uint8_t *p) {
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline uint32_t hk_read_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline uint64_t hk_read_be64(const uint8_t *p) {
    return ((uint64_t)hk_read_be32(p) << 32) | hk_read_be32(p + 4);
}

#endif // HK_RESOLVERS_BYTE_ORDER_H
