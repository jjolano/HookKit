// Hands out equal slots of a fixed memory region. Knows nothing about
// protections or threads.

#ifndef HK_ENGINES_STATIC_POOL_H
#define HK_ENGINES_STATIC_POOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HK_STATIC_POOL_MAX_SLOTS 64u

typedef struct {
    uintptr_t base;
    size_t slot_size;
    unsigned slot_count;
    uint64_t used;
} hk_static_pool_t;

// The slot nearest to `near`, or 0 when none is free or `size` does not fit.
uintptr_t hk_static_pool_claim(hk_static_pool_t *pool, size_t size, uintptr_t near);
void hk_static_pool_release(hk_static_pool_t *pool, uintptr_t slot);
bool hk_static_pool_contains(const hk_static_pool_t *pool, uintptr_t address);

#endif // HK_ENGINES_STATIC_POOL_H
