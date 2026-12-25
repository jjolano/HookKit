#include "HKIDs.h"

#include <pthread.h>
#include <stdatomic.h>
#include <sys/time.h>
#include <unistd.h>

static uint64_t g_nonce;
static pthread_once_t g_nonce_once = PTHREAD_ONCE_INIT;
static atomic_uint_least64_t g_counter;

static void init_nonce(void) {
    struct timeval now;
    gettimeofday(&now, NULL);
    // The stack address adds what ASLR randomizes.
    g_nonce = ((uint64_t)now.tv_sec << 32) ^ (uint64_t)now.tv_usec ^
              (uint64_t)getpid() ^ (uint64_t)(uintptr_t)&now;
}

hk_id_t hk_id_generate(void) {
    pthread_once(&g_nonce_once, init_nonce);
    return (hk_id_t){
        .high = g_nonce,
        .low = atomic_fetch_add_explicit(&g_counter, 1, memory_order_relaxed) + 1,
    };
}
