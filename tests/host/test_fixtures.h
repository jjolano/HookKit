// Shared little-endian byte writers for hand-built test fixtures.

#ifndef HK_TEST_FIXTURES_H
#define HK_TEST_FIXTURES_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline void put_u16(uint8_t *b, size_t offset, uint16_t value) {
    memcpy(b + offset, &value, sizeof(value));
}

static inline void put_u32(uint8_t *b, size_t offset, uint32_t value) {
    memcpy(b + offset, &value, sizeof(value));
}

static inline void put_u64(uint8_t *b, size_t offset, uint64_t value) {
    memcpy(b + offset, &value, sizeof(value));
}

#endif // HK_TEST_FIXTURES_H
