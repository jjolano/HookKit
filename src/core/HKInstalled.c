// Process-lifetime installed records + the public original-slot/installed-
// hook accessors. See HKInstalled.h for why these records are never freed
// in production.

#include "HKInstalled.h"

#include <pthread.h>
#include <stdlib.h>

// The process-global registry of installed records. Registration happens
// once at commit, never on the replacement's call path.
// ponytail: global registry mutex; commit is not hot, per-record locking would buy nothing.
static pthread_mutex_t g_registry_lock = PTHREAD_MUTEX_INITIALIZER;
static hk_installed_hook_t *g_registry_head;

hk_installed_hook_t *hk_installed_record_alloc(void) {
    return calloc(1, sizeof(hk_installed_hook_t));
}

void hk_installed_record_retain(hk_installed_hook_t *record,
                                const hk_hook_result_t *result) {
    record->result = *result;
    record->retained = true;
    pthread_mutex_lock(&g_registry_lock);
    record->next = g_registry_head;
    g_registry_head = record;
    pthread_mutex_unlock(&g_registry_lock);
}

void hk_installed_reset_for_testing(void) {
    pthread_mutex_lock(&g_registry_lock);
    hk_installed_hook_t *cur = g_registry_head;
    g_registry_head = NULL;
    pthread_mutex_unlock(&g_registry_lock);

    while (cur) {
        hk_installed_hook_t *next = cur->next;
        free(cur);
        cur = next;
    }
}

// --- public accessors (declared in HookKitPlan.h) ---

void *hk_original_slot_load(const hk_original_slot_t *slot) {
    if (!slot) {
        return NULL;
    }
    return __atomic_load_n(&slot->original, __ATOMIC_ACQUIRE);
}

hk_status_t hk_installed_hook_copy_result(const hk_installed_hook_t *installed,
                                          hk_hook_result_t *out_result) {
    if (!installed || !out_result) {
        return HK_STATUS_INVALID_ARGUMENT;
    }
    *out_result = installed->result;
    return HK_STATUS_OK;
}
