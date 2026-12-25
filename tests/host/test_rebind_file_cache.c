#define _GNU_SOURCE

#include <assert.h>
#include "chained_image_fixture.h"
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../../src/engines/HKRebindEngine.h"
#include "../../src/resolvers/HKChainedFixups.h"

// Watches every walk of a chained file, with the cache in view.
static hk_chained_status_t watched_iterate_binds(
    const hk_chained_fixups_t *fixups, const uint8_t *file, size_t file_size,
    const hk_chained_segment_t *segments, uint32_t segment_count,
    hk_chained_bind_visit_fn visit, void *ctx);
#define hk_chained_fixups_iterate_binds watched_iterate_binds
#include "../../src/engines/HKRebindUses.c"
#undef hk_chained_fixups_iterate_binds

#define N_IMAGES 9
#define N_THREADS 4
#define ROUNDS 60

typedef struct {
    uint8_t *live;
    char path[64];
    char symbol[8];   // distinct per image, so cross-image reads misreport
    hk_rebind_image_t target;
} image_t;

static image_t g_images[N_IMAGES];

// pthread_barrier_t is absent on Apple platforms.
static pthread_mutex_t g_round_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_round_cond = PTHREAD_COND_INITIALIZER;
static unsigned g_round_arrived = 0, g_round_generation = 0;

static void round_rendezvous(void) {
    pthread_mutex_lock(&g_round_mutex);
    unsigned generation = g_round_generation;
    if (++g_round_arrived == N_THREADS) {
        g_round_arrived = 0;
        g_round_generation++;
        pthread_cond_broadcast(&g_round_cond);
    } else {
        while (generation == g_round_generation) {
            pthread_cond_wait(&g_round_cond, &g_round_mutex);
        }
    }
    pthread_mutex_unlock(&g_round_mutex);
}

static void make_image(image_t *img, unsigned index) {
    uint8_t uuid[16];
    memset(uuid, 0, sizeof(uuid));
    uuid[0] = (uint8_t)(0xA0 + index);
    uuid[15] = (uint8_t)index;

    img->live = aligned_alloc(64, IMAGE_SIZE);
    assert(img->live);
    memset(img->live, 0, IMAGE_SIZE);
    build_header(img->live, uuid);

    // Pool stores the underscore form; HK_SYMBOL_NAME_C "sN" matches "_sN".
    snprintf(img->symbol, sizeof(img->symbol), "_s%u", index);
    uint8_t *file = aligned_alloc(64, FILE_SIZE);
    assert(file);
    memset(file, 0, FILE_SIZE);
    build_header(file, uuid);
    build_fixups(file, img->symbol);

    bind_slots(img->live);

    snprintf(img->path, sizeof(img->path), "/tmp/hk-rebind-cache-%d-XXXXXX",
             (int)index);
    int fd = mkstemp(img->path);
    assert(fd >= 0);
    assert(write(fd, file, FILE_SIZE) == (ssize_t)FILE_SIZE);
    close(fd);
    free(file);

    // target.path forces the cached file path.
    memset(&img->target, 0, sizeof(img->target));
    img->target.header = img->live;
    img->target.slide = (uintptr_t)img->live - (uintptr_t)VM_BASE;
    img->target.path = img->path;
}

static void check_prepare(image_t *img) {
    hk_import_use_list_t uses = {0};
    hk_rebind_plan_t *plan = NULL;
    assert(hk_rebind_find_uses(&img->target, img->symbol + 1, HK_SYMBOL_NAME_C, &uses) == HK_REBIND_OK);
    assert(hk_rebind_capture(&uses, &plan) == HK_REBIND_OK);
    assert(plan->count == 2 && plan->originals_agree);
    assert(plan->sites[0].use.address == (uintptr_t)img->live + SLOT_IMAGE_OFFSET);
    assert(plan->sites[1].use.address == (uintptr_t)img->live + SLOT_IMAGE_OFFSET + 8);
    assert(hk_pac_strip_code(plan->original) == BASE_ORIGINAL);
    assert(plan->sites[0].use.addend == 5 && plan->sites[1].use.addend == 5);
    free(plan);
    free(uses.items);
}

static void *worker(void *opaque) {
    unsigned seed = (unsigned)(uintptr_t)opaque;
    for (unsigned round = 0; round < ROUNDS; round++) {
        round_rendezvous();
        for (unsigned k = 0; k < N_IMAGES; k++) {
            check_prepare(&g_images[(seed + k) % N_IMAGES]);
        }
    }
    return NULL;
}

// Only while a single thread runs.
static bool g_watching;
static unsigned g_cached_walks, g_uncached_walks;

static hk_chained_status_t watched_iterate_binds(
    const hk_chained_fixups_t *fixups, const uint8_t *file, size_t file_size,
    const hk_chained_segment_t *segments, uint32_t segment_count,
    hk_chained_bind_visit_fn visit, void *ctx) {
    if (g_watching) {
        bool cached = false;
        for (unsigned i = 0; i < CACHED_FILES; i++) {
            cached |= g_cache.files[i].file.slice.base == file;
        }
        // Another thread could evict and unmap the file otherwise.
        assert(!cached || pthread_mutex_trylock(&g_cache.lock) != 0);
        *(cached ? &g_cached_walks : &g_uncached_walks) += 1;
    }
    return hk_chained_fixups_iterate_binds(fixups, file, file_size, segments,
                                           segment_count, visit, ctx);
}

static void test_cached_files_are_walked_under_the_lock(void) {
    g_watching = true;
    check_prepare(&g_images[0]);
    assert(g_uncached_walks == 1 && g_cached_walks == 0);
    check_prepare(&g_images[0]);  // remembered uses need no walk
    assert(g_uncached_walks == 1 && g_cached_walks == 0);
    for (unsigned i = 0; i < CACHED_USES; i++) {
        forget_uses(&g_cache.uses[i]);
    }
    check_prepare(&g_images[0]);
    assert(g_uncached_walks == 1 && g_cached_walks == 1);
    g_watching = false;
    printf("  cached-files-are-walked-under-the-lock: PASS\n");
}

int main(void) {
    for (unsigned i = 0; i < N_IMAGES; i++) {
        make_image(&g_images[i], i);
    }
    test_cached_files_are_walked_under_the_lock();
    for (unsigned i = 0; i < N_IMAGES; i++) {
        check_prepare(&g_images[i]);
    }
    printf("  single-threaded-warmup: PASS\n");

    pthread_t threads[N_THREADS];
    for (unsigned i = 0; i < N_THREADS; i++) {
        assert(pthread_create(&threads[i], NULL, worker,
                              (void *)(uintptr_t)(i * 3 + 1)) == 0);
    }
    for (unsigned i = 0; i < N_THREADS; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }

    for (unsigned i = 0; i < N_IMAGES; i++) {
        unlink(g_images[i].path);
        free(g_images[i].live);
    }
    printf("  concurrent-prepare-under-eviction: PASS (%u threads x %u rounds x %u images)\n",
           N_THREADS, ROUNDS, N_IMAGES);
    printf("all rebind file-cache tests passed\n");
    return 0;
}
