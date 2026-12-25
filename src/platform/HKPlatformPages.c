#include "HKPlatformPages.h"

#include <pthread.h>

#include "../engines/HKStaticPool.h"
#include "../native/hk_arm64.h"
#include "../native/hk_native.h"

// One page per slot: protection changes act on whole pages, so sharing one
// would make a neighbour's running trampoline writable, which faults. The slots
// are file-backed, so each costs a page of dylib size.
#define SLOT_SIZE  16384u  // the iOS arm64 page
#define SLOT_COUNT 8u

// const and explicitly initialized so that the linker emits file-backed
// executable __TEXT. As zero-fill, the section could not be made executable.
__attribute__((section("__TEXT,__hktramp"), used, aligned(SLOT_SIZE)))
static const uint8_t g_slots[SLOT_COUNT * SLOT_SIZE] = {0};

// Shared by every runtime in the process, since there is only one section.
static hk_static_pool_t g_pool = {
    .base = (uintptr_t)g_slots, .slot_size = SLOT_SIZE, .slot_count = SLOT_COUNT,
};
static pthread_mutex_t g_pool_lock = PTHREAD_MUTEX_INITIALIZER;

static void return_slot(uintptr_t slot) {
    pthread_mutex_lock(&g_pool_lock);
    hk_static_pool_release(&g_pool, slot);
    pthread_mutex_unlock(&g_pool_lock);
}

static uintptr_t take_slot(size_t size, uintptr_t near, bool require_reach,
                           hk_artifact_mapping_t *mapping) {
    pthread_mutex_lock(&g_pool_lock);
    const uintptr_t slot = hk_static_pool_claim(&g_pool, size, near);
    pthread_mutex_unlock(&g_pool_lock);
    if (slot == 0) {
        return 0;
    }
    // Slots are mapped executable, so building in one needs it writable first.
    if ((require_reach && hk_arm64_branch_size(near, slot) != 4) ||
        !hk_native_reloc_unprotect(slot)) {
        return_slot(slot);
        return 0;
    }
    mapping->kind = HK_MAPPING_STATIC_HOOKKIT_SECTION;
    mapping->base = slot;
    mapping->size = SLOT_SIZE;
    return slot;
}

static uintptr_t alloc_page(void *ctx, size_t size, uintptr_t near,
                            hk_artifact_mapping_t *mapping) {
    (void)ctx;
    // An anonymous executable page is something a scan for hooks looks for.
    const uintptr_t slot = take_slot(size, near, true, mapping);
    if (slot) {
        return slot;
    }
    const uintptr_t page = hk_native_reloc_alloc(size, near, &mapping->size);
    mapping->kind = HK_MAPPING_ANONYMOUS;
    mapping->base = page;
    return page;
}

// Takes a slot out of the target's reach too: it still serves when the
// replacement itself is in reach.
static uintptr_t alloc_static(void *ctx, size_t size, uintptr_t near,
                              hk_artifact_mapping_t *mapping) {
    (void)ctx;
    return take_slot(size, near, false, mapping);
}

static bool seal_page(void *ctx, uintptr_t page, size_t size) {
    (void)ctx;
    (void)size;
    return hk_native_reloc_seal(page);
}

static void free_page(void *ctx, uintptr_t page, size_t size) {
    (void)ctx;
    (void)size;
    if (hk_static_pool_contains(&g_pool, page)) {
        return_slot(page);
    } else {
        hk_native_reloc_free(page);
    }
}

const hk_reloc_pages_t hk_platform_pages = {
    .alloc = alloc_page, .seal = seal_page, .free_page = free_page,
};

const hk_reloc_pages_t hk_platform_static_pages = {
    .alloc = alloc_static, .seal = seal_page, .free_page = free_page,
};
