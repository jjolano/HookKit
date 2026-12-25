#include "HKStaticPool.h"

uintptr_t hk_static_pool_claim(hk_static_pool_t *pool, size_t size, uintptr_t near) {
    if (size > pool->slot_size) {
        return 0;
    }
    unsigned best = pool->slot_count;
    uintptr_t best_distance = UINTPTR_MAX;
    for (unsigned i = 0; i < pool->slot_count; i++) {
        const uintptr_t slot = pool->base + i * pool->slot_size;
        const uintptr_t distance = slot > near ? slot - near : near - slot;
        if ((pool->used & (1ull << i)) == 0 && distance < best_distance) {
            best = i;
            best_distance = distance;
        }
    }
    if (best == pool->slot_count) {
        return 0;
    }
    pool->used |= 1ull << best;
    return pool->base + best * pool->slot_size;
}

void hk_static_pool_release(hk_static_pool_t *pool, uintptr_t slot) {
    pool->used &= ~(1ull << ((slot - pool->base) / pool->slot_size));
}

bool hk_static_pool_contains(const hk_static_pool_t *pool, uintptr_t address) {
    return address - pool->base < pool->slot_size * pool->slot_count;
}
